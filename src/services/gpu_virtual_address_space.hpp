#pragma once
#include "x64arm/gpu_virtual_mapping.hpp"
#include <algorithm>
#include <iterator>
#include <map>

namespace x64arm {
// 同一程序的 Metal 資源與 WDDM 位址保留共用 40 位元空間。呼叫端持有 GPU 配額鎖。
class GpuVirtualAddressSpace {
    using PageTable=std::map<std::uint64_t,GpuVaBinding>;
    struct Domain {
        std::uint64_t id{},owner{};
        bool reserved{};
        PageTable pages;
    };
    struct Range {
        std::uint64_t end;
        std::shared_ptr<Domain> domain;
        std::weak_ptr<const void> native_storage{};
        std::uint64_t native_bytes{};
    };
    using Ranges=std::map<std::uint64_t,Range>;
public:
    static constexpr std::uint64_t limit=UINT64_C(1)<<40;
    static constexpr std::uint64_t granularity=65536,page=4096;
    static constexpr std::uint32_t invalid=0xc000000dU,no_memory=0xc0000017U;

    std::uint64_t allocate(std::uint64_t base,std::uint64_t minimum,std::uint64_t maximum,
                           std::uint64_t bytes,bool native){
        return allocate_range(base,minimum,maximum,bytes,granularity,native,true,0);
    }

    void release_native(std::uint64_t base){
        const auto it=ranges_.find(base);
        if(it==ranges_.end() || it->second.domain)return;
        if(native_spare_){ranges_.erase(it);return;}
        // 最多沿用一個原生區間節點。立即解除舊儲存體的弱參照，避免保留控制區塊。
        native_spare_=ranges_.extract(it);
        native_spare_.mapped()=Range{};
    }

    bool bind_native_storage(std::uint64_t base,std::uint64_t bytes,std::weak_ptr<const void> storage){
        const auto it=ranges_.find(base);
        if(it==ranges_.end() || it->second.domain || !bytes || bytes>it->second.end-base || storage.expired())return false;
        it->second.native_storage=std::move(storage);
        it->second.native_bytes=bytes;
        return true;
    }

    bool release_guest(std::uint64_t base,std::uint64_t bytes){
        if(!valid_span(base,bytes))return false;
        auto first=ranges_.upper_bound(base);
        if(first==ranges_.begin())return false;
        --first;
        if(!first->second.domain || first->second.end<=base)return false;
        const auto end=base+bytes;
        auto last=first;
        while(last->second.end<end){
            const auto adjacent=last->second.end;
            if(++last==ranges_.end() || last->first!=adjacent || !last->second.domain)return false;
        }
        if(last->second.end>end)ranges_.emplace(end,last->second);
        auto after=ranges_.lower_bound(end);
        if(first->first<base){
            first->second.end=base;
            ++first;
        }
        ranges_.erase(first,after);
        return true;
    }

    std::uint32_t map(std::uint64_t base,std::uint64_t minimum,std::uint64_t maximum,std::uint64_t bytes,
                      const GpuVaBinding& binding,std::uint64_t& result){
        if(!bytes || bytes%page || base%page ||
           (!base && (minimum%page || maximum%page || (maximum && maximum<=minimum))))return invalid;
        auto found=base?containing(base):ranges_.end();
        const bool fresh=found==ranges_.end();
        if(fresh){
            base=allocate_range(base,minimum,maximum,bytes,page,false,false,binding.allocation_id());
            if(!base)return no_memory;
            found=ranges_.find(base);
        }
        const auto& range=found->second;
        if(!range.domain || bytes>range.end-base || (!fresh && !range.domain->reserved && !binding.allocation))
            return invalid;
        try{assign(range.domain->pages,base,base+bytes,binding.slice(binding.anchor,base));}
        catch(...){if(fresh)ranges_.erase(found);throw;}
        result=base;
        return 0;
    }

    void release_allocation(std::uint64_t allocation){
        std::erase_if(ranges_,[&](const auto& item){
            return item.second.domain && item.second.domain->owner==allocation;
        });
    }

    GpuVaPage resolve(std::uint64_t address)const{
        const auto it=containing(address);
        if(it==ranges_.end())return {};
        if(!it->second.domain){
            const auto offset=address-it->first;
            if(offset<it->second.native_bytes)if(auto storage=it->second.native_storage.lock())
                return {std::move(storage),0,offset,it->second.native_bytes-offset,1,0};
            return {};
        }
        const auto& pages=it->second.domain->pages;
        const auto next=pages.upper_bound(address);
        const auto end=next==pages.end()?it->second.end:std::min(next->first,it->second.end);
        const auto b=at(pages,address).slice(address,address);
        if(b.decommitted())return {{},0,0,end-address,8,0};
        auto storage=b.storage.lock();
        if(b.allocation && !storage)return {{},0,0,end-address,8,0};
        return {std::move(storage),b.allocation_id(),b.offset+b.phase,
                b.tile?std::min(end-address,b.tile-b.phase):end-address,b.protection,b.driver_protection};
    }

    bool prepare(GpuVaUpdate& batch)const{
        std::uint64_t destination{},source{};
        const auto matches=[&](std::uint64_t address,std::uint64_t size,std::uint64_t& id){
            if(!valid_span(address,size))return false;
            const auto it=containing(address);
            if(it==ranges_.end() || !it->second.domain || !it->second.domain->reserved ||
               size>it->second.end-address || (id && id!=it->second.domain->id))return false;
            id=it->second.domain->id;
            return true;
        };
        for(const auto& op:batch.operations){
            if(!matches(op.destination,op.size,destination))return false;
            if(op.kind==GpuVaOperation::Copy && !matches(op.source,op.size,source))return false;
        }
        batch.destination_id=destination;
        batch.source_id=source;
        return destination!=0;
    }

    void apply(const GpuVaUpdate& batch){
        // 只複製本批實際修改的頁表。讀取同一保留區時，可看到前一項修改。
        Domain* destination=nullptr;
        PageTable staged;
        for(const auto& op:batch.operations){
            const auto end=op.destination+op.size;
            for(auto it=overlapping(op.destination);it!=ranges_.end() && it->first<end;++it){
                const auto& range=it->second;
                if(!range.domain || range.domain->id!=batch.destination_id)continue;
                if(!destination){destination=range.domain.get();staged=destination->pages;}
                const auto first=std::max(it->first,op.destination),last=std::min(range.end,end);
                if(op.kind!=GpuVaOperation::Copy){
                    auto value=op.binding;
                    value.anchor=op.destination;
                    if(value.allocation && (value.storage.expired() || value.decommitted()))value={};
                    assign(staged,first,last,value.slice(first,first));
                }
            }
            if(op.kind==GpuVaOperation::Copy && destination){
                // 先截取所有來源，再寫回目的，重疊複製及已釋放的子區間均不影響其他頁。
                struct Copy {std::uint64_t first,last;GpuVaBinding value;};
                std::vector<Copy> portions;
                const auto source_end=op.source+op.size;
                for(auto it=overlapping(op.source);it!=ranges_.end() && it->first<source_end;++it){
                    const auto& range=it->second;
                    if(!range.domain || range.domain->id!=batch.source_id)continue;
                    const auto& pages=range.domain.get()==destination?staged:range.domain->pages;
                    auto first=std::max(it->first,op.source);
                    const auto last=std::min(source_end,range.end);
                    while(first<last){
                        const auto next=pages.upper_bound(first);
                        const auto stop=next==pages.end()?last:std::min(next->first,last);
                        const auto target=op.destination+(first-op.source);
                        portions.push_back({target,target+(stop-first),at(pages,first).slice(first,target)});
                        first=stop;
                    }
                }
                for(const auto& part:portions){
                    for(auto it=overlapping(part.first);it!=ranges_.end() && it->first<part.last;++it){
                        if(it->second.domain.get()!=destination)continue;
                        const auto first=std::max(it->first,part.first),last=std::min(it->second.end,part.last);
                        assign(staged,first,last,part.value.slice(first,first));
                    }
                }
            }
        }
        if(destination)destination->pages.swap(staged);
    }
private:
    static bool valid_span(std::uint64_t base,std::uint64_t bytes){
        return bytes && base<limit && bytes<=limit-base && !(base%page) && !(bytes%page);
    }
    static GpuVaBinding at(const PageTable& table,std::uint64_t address){
        const auto it=table.upper_bound(address);
        return it==table.begin()?GpuVaBinding{}:std::prev(it)->second;
    }
    static void assign(PageTable& table,std::uint64_t first,std::uint64_t end,const GpuVaBinding& value){
        // 先插入邊界，配置失敗時保留原映射。已有的尾端邊界屬於下一段。
        const auto after=at(table,end);
        auto [tail,inserted]=table.try_emplace(end,after);
        try{
            const auto head=table.insert_or_assign(first,value).first;
            table.erase(std::next(head),tail);
        }catch(...){if(inserted)table.erase(tail);throw;}
    }
    Ranges::const_iterator containing(std::uint64_t address)const{
        auto it=ranges_.upper_bound(address);
        if(it==ranges_.begin())return ranges_.end();
        --it;
        return it->second.end>address?it:ranges_.end();
    }
    Ranges::const_iterator overlapping(std::uint64_t address)const{
        const auto it=containing(address);
        return it==ranges_.end()?ranges_.lower_bound(address):it;
    }
    std::uint64_t allocate_range(std::uint64_t base,std::uint64_t minimum,std::uint64_t maximum,
                                 std::uint64_t bytes,std::uint64_t alignment,bool native,bool reserved,
                                 std::uint64_t owner){
        auto candidate=base?base:std::max(minimum,granularity);
        const auto end=base || !maximum?limit:std::min(maximum,limit);
        const auto align=[&](std::uint64_t at){return (at+alignment-1)&~(alignment-1);};
        auto next=ranges_.upper_bound(candidate);
        if(next!=ranges_.begin() && std::prev(next)->second.end>candidate){
            if(base)return 0;
            candidate=align(std::prev(next)->second.end);
        }
        while(candidate<end && bytes<=end-candidate){
            if(next==ranges_.end() || candidate+bytes<=next->first){
                if(native && native_spare_){
                    native_spare_.key()=candidate;
                    native_spare_.mapped().end=candidate+bytes;
                    ranges_.insert(next,std::move(native_spare_));
                    return candidate;
                }
                std::shared_ptr<Domain> domain;
                if(!native){
                    domain=std::make_shared<Domain>();
                    domain->id=++sequence_;domain->reserved=reserved;domain->owner=owner;
                }
                ranges_.emplace_hint(next,candidate,Range{candidate+bytes,std::move(domain)});
                return candidate;
            }
            if(base)return 0;
            candidate=align(next->second.end);
            ++next;
        }
        return 0;
    }
    Ranges ranges_;
    Ranges::node_type native_spare_;
    std::uint64_t sequence_{};
};
}
