#pragma once
#include "x64arm/memory.hpp"
#include <algorithm>
#include <map>
#include <vector>

namespace x64arm {
// PFN 屬於客體的實體位址空間。相同 backing 的同一頁只配置一次，絕不把宿主指標當成 PFN。
class KernelPhysicalPages {
public:
    static constexpr std::uint64_t page_size=GuestMemory::guest_page_size,mask=page_size-1;
    static constexpr std::uint64_t first_frame=UINT64_C(1)<<20; // 4 GiB 起，避開既有韌體與低端裝置。
    std::uint64_t physical(GuestMemory& memory,std::uint64_t address) {
        refresh(memory);
        auto mapped=memory.query(GuestAddress{address});
        if (!mapped || !mapped->permissions) return 0;
        const auto page=address&~mask;
        if (auto hit=by_guest_.find(page);hit!=by_guest_.end())
            return hit->second*page_size+(address&mask);

        // 同一個 4 KiB 頁可以被保護邊界分段；先辨識每一段的既有別名，再統一發布頁框。
        std::vector<std::pair<std::uint64_t,std::optional<Slice>>> segments;
        std::uint64_t frame=0,cursor=page;
        for (;;) {
            auto region=memory.query(GuestAddress{cursor});
            if (!region) region=memory.next_mapping(GuestAddress{cursor});
            if (!region || (region->base.value&~mask)>page) break;
            auto at=std::max(cursor,region->base.value);
            if (region->permissions) {
                auto slice=memory.backing_slice(GuestAddress{at});
                if (slice) {
                    auto group=by_backing_.find(slice->backing);
                    if (group!=by_backing_.end()) {
                        auto match=group->second.find(bias(*slice,at));
                        if (match!=group->second.end()) frame=match->second;
                    }
                }
                segments.emplace_back(at,std::move(slice));
            }
            const auto remaining=region->size-(at-region->base.value);
            if (remaining>=page_size-(at&mask)) break;
            cursor=at+remaining;
        }
        if (!frame) {
            if (next_frame_>UINT32_MAX) return 0;
            frame=next_frame_++;
        }
        const auto saved=observations_.size();
        try {
            for (const auto& [at,slice]:segments) remember(at,frame,slice);
        } catch (...) {
            observations_.resize(saved);
            generation_=UINT64_MAX; // 下次從最後完整觀測重建索引。
            throw;
        }
        return frame*page_size+(address&mask);
    }

    void bind_locked_alias(GuestMemory& memory,std::uint64_t address,std::uint64_t frame){
        refresh(memory);
        remember(address,frame,memory.backing_slice(GuestAddress{address}));
    }

    std::uint64_t virtual_address(GuestMemory& memory,std::uint64_t physical) {
        refresh(memory);
        auto [begin,end]=by_frame_.equal_range(physical/page_size);
        std::uint64_t fallback=0;
        for (auto it=begin;it!=end;++it) {
            const auto address=(it->second&~mask)+(physical&mask);
            if(memory.backing_slice(GuestAddress{address}))return address;
            if(auto region=memory.query(GuestAddress{address});region && region->permissions)fallback=address;
        }
        return fallback;
    }

    bool assigned_range(std::uint64_t start,std::uint64_t size) const {
        return size && start/page_size<next_frame_ && (start+size-1)/page_size>=first_frame;
    }

    struct View {std::uint64_t address;bool alias;};
    std::optional<View> map(GuestMemory& memory,std::uint64_t physical_start,std::uint64_t size,
                            std::uint64_t destination) {
        struct Part {std::uint64_t offset,length;std::optional<GuestMemory::BackingSlice> slice;};
        std::vector<Part> parts;
        std::uint64_t first=0;
        bool contiguous=true,all_shareable=true;
        for (std::uint64_t offset=0;offset<size;) {
            const auto at=physical_start+offset;
            const auto source=virtual_address(memory,at);
            if (!source) return {};
            auto region=memory.query(GuestAddress{source});
            const auto length=std::min({size-offset,page_size-(at&mask),
                                        region->size-(source-region->base.value)});
            auto slice=memory.backing_slice(GuestAddress{source});
            if (!offset) first=source;
            contiguous&=source==first+offset;
            all_shareable&=slice.has_value();
            parts.push_back({offset,length,std::move(slice)});
            offset+=length;
        }
        // 宿主維護頁、COW 與程式碼頁保留原存取機制。已有連續系統 VA 時直接借用該映射。
        if (!all_shareable) return contiguous?std::optional<View>{{first,false}}:std::nullopt;
        if (!destination || size>memory.remaining_capacity()) return {};
        std::size_t installed=0;
        try {
            for (const auto& part:parts) {
                const auto& slice=*part.slice;
                memory.map_shared(GuestAddress{destination+part.offset},part.length,slice.permissions,
                                  slice.backing,slice.offset);
                installed+=part.length;
            }
            for (const auto& part:parts) {
                if (physical(memory,destination+part.offset)!=physical_start+part.offset)
                    throw std::logic_error("實體記憶體別名的頁框不符");
            }
        } catch (...) {
            if (installed) memory.discard(GuestAddress{destination},installed);
            throw;
        }
        return View{destination,true};
    }

    void build_nonpaged_mdl(GuestMemory& memory,std::uint64_t mdl,bool x86) {
        const unsigned unit=x86?4:8;
        const std::uint8_t bits=x86?32:64;
        const std::uint64_t header=x86?28:48;
        const auto start=memory.load(GuestAddress{mdl+4*unit},bits);
        const auto length=memory.load(GuestAddress{mdl+5*unit},32);
        const auto offset=memory.load(GuestAddress{mdl+5*unit+4},32);
        const auto limit=x86?static_cast<std::uint64_t>(UINT32_MAX):UINT64_MAX;
        if ((start&mask) || offset>mask || start>limit-offset ||
            (length && length-1>limit-(start+offset)))
            throw std::invalid_argument("非分頁 MDL 位址範圍無效");
        auto base=start+offset;
        if (length) memory.check(GuestAddress{base},length,Access::Read);
        const auto count=(offset+length+mask)/page_size;
        memory.check(GuestAddress{mdl},header+count*unit,Access::Write);
        for (std::uint64_t i=0;i<count;++i) {
            const auto address=i?start+i*page_size:base;
            const auto pa=physical(memory,address);
            if (!pa) throw std::invalid_argument("非分頁 MDL 缺少對應的客體頁面");
            memory.store(GuestAddress{mdl+header+i*unit},bits,pa/page_size);
        }
        const GuestAddress flags{mdl+unit+2};
        memory.store(GuestAddress{mdl+3*unit},bits,base);
        memory.store(flags,16,memory.load(flags,16)|4U);
    }

private:
    using Slice=GuestMemory::BackingSlice;
    struct Observation {
        std::uint64_t address,frame;
        std::weak_ptr<MemoryBacking> backing;
        std::size_t offset;
        bool shareable;
    };
    static std::int64_t bias(const Slice& slice,std::uint64_t address) {
        return static_cast<std::int64_t>(slice.offset)-static_cast<std::int64_t>(address&mask);
    }
    void remember(std::uint64_t address,std::uint64_t frame,const std::optional<Slice>& slice) {
        observations_.push_back({address,frame,slice?slice->backing:nullptr,slice?slice->offset:0,slice.has_value()});
        by_guest_[address&~mask]=frame;
        by_frame_.emplace(frame,address);
        if (slice) by_backing_[slice->backing][bias(*slice,address)]=frame;
    }
    void refresh(GuestMemory& memory) {
        const auto identity=memory.identity(),generation=memory.native_borrow_generation();
        if (identity_==identity && generation_==generation) return;
        KernelPhysicalPages current;
        current.next_frame_=next_frame_;
        current.identity_=identity;
        current.generation_=generation;
        using OrphanPages=std::map<std::int64_t,std::uint64_t>;
        std::map<std::shared_ptr<MemoryBacking>,OrphanPages,std::owner_less<>> orphaned;
        for (const auto& old:observations_) {
            auto mapping=memory.query(GuestAddress{old.address});
            auto slice=memory.backing_slice(GuestAddress{old.address});
            auto owner=old.backing.lock();
            const bool same=old.shareable==slice.has_value() &&
                (!slice || (slice->offset==old.offset && slice->backing==owner));
            if (mapping && mapping->permissions && (identity_!=identity || same)) {
                current.remember(old.address,old.frame,slice);
            } else if (owner && identity_==identity) {
                const auto origin=static_cast<std::int64_t>(old.offset)-static_cast<std::int64_t>(old.address&mask);
                orphaned[owner][origin]=old.frame;
            } else if (mapping && slice && old.shareable && !owner && !current.by_frame_.contains(old.frame)) {
                // 私有 backing 被引擎合併或重建，且舊儲存已無其他擁有者，保留此 VA 的頁框。
                current.remember(old.address,old.frame,slice);
            }
        }
        // 原 VA 消失時，其他先前未經查詢的檢視仍能保有同一個頁框。索引只持有弱引用。
        if (!orphaned.empty()) {
            for (auto r=memory.next_mapping(GuestAddress{0});r;r=memory.next_mapping(GuestAddress{r->base.value+r->size})) {
                auto slice=memory.backing_slice(r->base);
                if (!slice) continue;
                auto group=orphaned.find(slice->backing);
                if (group==orphaned.end()) continue;
                const auto start=static_cast<std::int64_t>(slice->offset);
                const auto end=start+static_cast<std::int64_t>(slice->size);
                auto it=group->second.upper_bound(start-static_cast<std::int64_t>(page_size));
                for (;it!=group->second.end() && it->first<end;++it) {
                    const auto offset=std::max(start,it->first);
                    const auto address=r->base.value+static_cast<std::uint64_t>(offset-start);
                    if ((address&mask)!=static_cast<std::uint64_t>(offset-it->first)) continue;
                    if (!current.by_guest_.contains(address&~mask))
                        current.remember(address,it->second,memory.backing_slice(GuestAddress{address}));
                }
            }
        }
        *this=std::move(current);
    }
    std::uint64_t identity_{},generation_{},next_frame_{first_frame};
    std::vector<Observation> observations_;
    std::map<std::uint64_t,std::uint64_t> by_guest_;
    std::multimap<std::uint64_t,std::uint64_t> by_frame_;
    std::map<std::weak_ptr<MemoryBacking>,std::map<std::int64_t,std::uint64_t>,std::owner_less<>> by_backing_;
};
}
