#pragma once
#include "kernel_physical_pages.hpp"

namespace x64arm {
// 記錄 MDL 持有的原生頁鎖。anchor 讓客體快照也保有相同頁框之間的別名。
class KernelMdlPages {
public:
    struct Layout {
        std::uint64_t mdl,start,length,offset;
        unsigned unit;
        std::uint8_t bits;
        std::uint64_t flags() const {return mdl+unit+2;}
        std::uint64_t mapped() const {return mdl+3*unit;}
        std::uint64_t pfns() const {return mdl+(unit==4?28:48);}
        std::uint64_t span() const {return (offset+length+4095)&~UINT64_C(4095);}
    };
    static Layout layout(GuestMemory& memory,std::uint64_t mdl,bool x86){
        const unsigned unit=x86?4:8;
        const std::uint8_t bits=x86?32:64;
        memory.check(GuestAddress{mdl},x86?28:48,Access::Read);
        return {mdl,memory.load(GuestAddress{mdl+4*unit},bits),memory.load(GuestAddress{mdl+5*unit},32),
                memory.load(GuestAddress{mdl+5*unit+4},32),unit,bits};
    }

    void lock(GuestMemory& memory,KernelPhysicalPages& physical,const Layout& l,std::uint64_t anchor,
              std::uint64_t selection,std::uint64_t limit,Access access){
        const auto flags=memory.load(GuestAddress{l.flags()},16);
        if(!anchor || !l.length || l.offset>=4096 || (!selection && (l.start&4095)) ||
           locks_.contains(l.mdl) || (flags&(1|2|4|16)))
            throw std::invalid_argument("MDL 無法再次鎖定或範圍無效");
        const auto count=l.span()/4096;
        memory.check(GuestAddress{l.pfns()},count*l.unit,Access::Write);
        memory.check(GuestAddress{l.flags()},2,Access::Write);
        if(selection)memory.check(GuestAddress{selection},count*8,Access::Read);
        if(!memory.range_available(GuestAddress{anchor},l.span()))throw std::bad_alloc();

        struct Page {std::uint64_t source,relative,length;};
        std::vector<Page> pages;
        for(std::uint64_t i=0;i<count;++i){
            const auto base=selection?memory.load(GuestAddress{selection+i*8},64):l.start+i*4096;
            const auto offset=i?0:l.offset;
            const auto length=std::min(UINT64_C(4096)-offset,l.offset+l.length-i*4096-offset);
            if((base&4095) || (!selection && base<l.start) || base>=limit || length+offset>limit-base)
                throw MemoryFault(GuestAddress{base},access,length,"MDL 頁面超出客體範圍");
            memory.check(GuestAddress{base+offset},length,access);
            // 若整頁原本就屬於同一映射，鎖定完整頁框。部分提交或跨權限時只探測 MDL 指定範圍。
            const auto region=memory.query(GuestAddress{base});
            if(region && region->size-(base-region->base.value)>=4096)
                pages.push_back({base,i*4096,4096});
            else pages.push_back({base+offset,i*4096+offset,length});
        }
        Record record{memory.identity(),anchor,l.span(),{}};
        std::vector<std::uint64_t> pfns;
        bool installed=false;
        try{
            for(const auto& page:pages){
                auto slices=memory.pin_data_pages(GuestAddress{page.source},page.length,access);
                const auto frame=physical.physical(memory,page.source)/4096;
                if(!frame)throw std::bad_alloc();
                pfns.push_back(frame);
                auto at=page.relative;
                for(auto& slice:slices){
                    const auto& b=slice.storage;
                    memory.map_shared(GuestAddress{anchor+at},b.size,b.permissions,b.backing,b.offset);
                    installed=true;
                    physical.bind_locked_alias(memory,anchor+at,frame);
                    const auto size=b.size;
                    record.segments.push_back({at,size,std::move(slice.lease)});
                    at+=size;
                }
            }
            locks_.emplace(l.mdl,std::move(record));
            for(std::size_t i=0;i<pfns.size();++i)memory.store(GuestAddress{l.pfns()+i*l.unit},l.bits,pfns[i]);
            memory.store(GuestAddress{l.flags()},16,(flags&~0x80U)|2U|(access==Access::Write?0x80U:0U));
        }catch(...){
            locks_.erase(l.mdl);
            if(installed)memory.discard(GuestAddress{anchor},l.span());
            throw;
        }
    }

    // GuestMemory 複製時會複製 backing 並保留同一快照內的別名；從新 anchor 重新取得原生鎖。
    void rebind(GuestMemory& memory){
        for(auto& [mdl,lock]:locks_){
            if(lock.identity==memory.identity())continue;
            auto replacement=lock.segments;
            for(auto& part:replacement){
                auto pins=memory.pin_data_pages(GuestAddress{lock.anchor+part.offset},part.length,Access::Read);
                if(pins.size()!=1)throw std::logic_error("快照改變了已鎖定頁段的邊界");
                part.lease=std::move(pins.front().lease);
            }
            lock.segments=std::move(replacement);
            lock.identity=memory.identity();
        }
    }

    static bool map_frames(GuestMemory& memory,KernelPhysicalPages& physical,const Layout& l,
                           std::uint64_t base,bool readonly=false){
        if(!base || !l.length || l.offset>=4096 || !memory.range_available(GuestAddress{base},l.span()))return false;
        std::uint64_t installed=0;
        try{
            const auto pfns=l.pfns();
            while(installed<l.length){
                const auto cursor=l.offset+installed;
                const auto within=cursor&KernelPhysicalPages::mask;
                const auto count=std::min(l.length-installed,KernelPhysicalPages::page_size-within);
                const auto frame=memory.load(GuestAddress{pfns+(cursor/KernelPhysicalPages::page_size)*l.unit},l.bits);
                if(frame>UINT64_MAX/KernelPhysicalPages::page_size)break;
                const auto pa=frame*KernelPhysicalPages::page_size;
                const auto destination=base+(cursor&~KernelPhysicalPages::mask);
                // 正常頁以整頁映射；對只有部分位元組已提交的客體配置，保留相鄰的保護空洞。
                auto view=physical.map(memory,pa,KernelPhysicalPages::page_size,destination);
                const bool full_page=view && view->alias;
                if((!view || !view->alias) && count<KernelPhysicalPages::page_size)
                    view=physical.map(memory,pa+within,count,base+cursor);
                if(!view || !view->alias)break;
                installed+=count;
                if(readonly){
                    const auto start=view->address;
                    const auto bytes=start==destination && full_page?KernelPhysicalPages::page_size:count;
                    memory.protect(GuestAddress{start},bytes,permission(Access::Read));
                }
            }
            if(installed==l.length)return true;
        }catch(...){
            if(installed)memory.discard(GuestAddress{base},l.span());
            throw;
        }
        if(installed)memory.discard(GuestAddress{base},l.span());
        return false;
    }

    struct View {
        std::uint64_t mdl{},base{},span{};
        bool user{};
        std::uint64_t advanced{};
        void advance(GuestMemory& memory,std::uint64_t bytes,std::uint64_t pages_bytes){
            if(pages_bytes){
                memory.discard(GuestAddress{base},pages_bytes);
                base+=pages_bytes;
                span-=pages_bytes;
            }
            advanced+=bytes;
        }
        void unmap(GuestMemory& memory) const {
            if(span)memory.discard(GuestAddress{base},span);
        }
    };
    std::map<std::uint64_t,View> views;
    std::uint64_t map_view(GuestMemory& memory,KernelPhysicalPages& physical,const Layout& l,
                           std::uint64_t base,bool user,bool readonly){
        const auto flags=memory.load(GuestAddress{l.flags()},16);
        if(!user){
            memory.check(GuestAddress{l.flags()},2,Access::Write);
            memory.check(GuestAddress{l.mapped()},l.unit,Access::Write);
        }
        if(!map_frames(memory,physical,l,base,readonly))return 0;
        const auto data=base+l.offset;
        try{
            views.emplace(data,View{l.mdl,base,l.span(),user});
            if(!user){
                memory.store(GuestAddress{l.mapped()},l.bits,data);
                memory.store(GuestAddress{l.flags()},16,flags|1U|((flags&16)?32U:0U));
            }
        }catch(...){
            views.erase(data);
            memory.discard(GuestAddress{base},l.span());
            throw;
        }
        return data;
    }
    bool owns(std::uint64_t mdl) const {return locks_.contains(mdl);}
    // 搜尋孔洞時仍保留已前移 view 的原位址，讓原始與調整後的映射指標都可正確解除。
    std::pair<std::uint64_t,std::uint64_t> conflict(std::uint64_t address,std::uint64_t size) const {
        std::pair<std::uint64_t,std::uint64_t> bounds{};
        const auto include=[&](std::uint64_t base,std::uint64_t end){
            if(end<=address || end<=base || (base>address && base-address>=size))return;
            bounds.first=bounds.second?std::min(bounds.first,base):base;
            bounds.second=std::max(bounds.second,end);
        };
        for(const auto& [mdl,lock]:locks_)include(lock.anchor,lock.anchor+lock.span);
        for(const auto& [data,view]:views)include(data&~KernelPhysicalPages::mask,view.base+view.span);
        return bounds;
    }
    auto find_view(std::uint64_t mdl,std::uint64_t address){
        auto view=views.find(address);
        if(view!=views.end() && view->second.mdl==mdl)return view;
        return std::find_if(views.begin(),views.end(),[&](const auto& item){
            return item.second.mdl==mdl && item.first+item.second.advanced==address;
        });
    }

    std::uint32_t advance(GuestMemory& memory,const Layout& l,std::uint32_t bytes,View* reserved){
        if(bytes>l.length)return 0xc00000f0U; // STATUS_INVALID_PARAMETER_2
        if(!bytes)return 0;
        const auto position=l.offset+bytes;
        const auto offset=position&KernelPhysicalPages::mask;
        const auto dropped=position-offset;
        const auto remaining=l.length-bytes;
        const auto flags=memory.load(GuestAddress{l.flags()},16);
        const auto mapped=memory.load(GuestAddress{l.mapped()},l.bits);
        const auto old_pages=l.span()/4096;
        const auto keep=old_pages-dropped/4096;
        const bool extra_ptes=dropped && (flags&1) && !(flags&4) && (!(flags&16) || (flags&32));
        const auto extra=(extra_ptes && (flags&0x200))?
            memory.load(GuestAddress{l.pfns()+old_pages*l.unit},l.bits):0;
        memory.check(GuestAddress{l.mdl},l.unit==4?28:48,Access::Write);
        if(dropped){
            memory.check(GuestAddress{l.pfns()+dropped/4096*l.unit},keep*l.unit,Access::Read);
            memory.check(GuestAddress{l.pfns()},(keep+extra_ptes)*l.unit,Access::Write);
        }
        rebind(memory);
        if(dropped){
            memory.move(GuestAddress{l.pfns()},GuestAddress{l.pfns()+dropped/4096*l.unit},keep*l.unit);
            if(extra_ptes){
                memory.store(GuestAddress{l.pfns()+keep*l.unit},l.bits,extra+dropped/4096);
                memory.store(GuestAddress{l.flags()},16,flags|0x200U);
            }
            if(auto record=locks_.find(l.mdl);record!=locks_.end()){
                auto& lock=record->second;
                memory.discard(GuestAddress{lock.anchor},dropped);
                lock.anchor+=dropped;
                lock.span-=dropped;
                std::erase_if(lock.segments,[&](const Segment& segment){return segment.offset<dropped;});
                for(auto& segment:lock.segments)segment.offset-=dropped;
            }
        }
        for(auto& [data,view]:views)if(view.mdl==l.mdl)view.advance(memory,bytes,dropped);
        if(reserved)reserved->advance(memory,bytes,dropped);
        if(mapped)memory.store(GuestAddress{l.mapped()},l.bits,mapped+(reserved?dropped:bytes));
        memory.store(GuestAddress{l.mdl+4*l.unit},l.bits,l.start+dropped);
        memory.store(GuestAddress{l.mdl+5*l.unit},32,remaining);
        memory.store(GuestAddress{l.mdl+5*l.unit+4},32,offset);
        return 0;
    }
    void unlock(GuestMemory& memory,const Layout& l){
        auto it=locks_.find(l.mdl);
        if(it==locks_.end())throw std::invalid_argument("MDL 未鎖定");
        memory.check(GuestAddress{l.mapped()},l.unit,Access::Write);
        memory.check(GuestAddress{l.flags()},2,Access::Write);
        for(auto view=views.begin();view!=views.end();){
            if(view->second.mdl!=l.mdl){++view;continue;}
            view->second.unmap(memory);
            view=views.erase(view);
        }
        if(it->second.span)memory.discard(GuestAddress{it->second.anchor},it->second.span);
        locks_.erase(it);
        memory.store(GuestAddress{l.mapped()},l.bits,0);
        const auto flags=memory.load(GuestAddress{l.flags()},16);
        memory.store(GuestAddress{l.flags()},16,flags&~0x2a3U);
    }
private:
    struct Segment {std::uint64_t offset,length;std::shared_ptr<void> lease;};
    struct Record {std::uint64_t identity,anchor,span;std::vector<Segment> segments;};
    std::map<std::uint64_t,Record> locks_;
};
}
