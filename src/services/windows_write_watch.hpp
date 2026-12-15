#pragma once
#include "x64arm/windows_runtime.hpp"
#include "x64arm/memory.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <utility>
#include <vector>

namespace x64arm::detail {
// 沿用核心 COW 的首次寫入陷入：原生 AOT、直譯及宿主寫入都經同一記憶體契約。
// VirtualQuery 仍依原本保護值回報 MEM_PRIVATE，COW 只用作內部追蹤。
template<class Action>
void visit_write_watch(RuntimeState& runtime,std::uint64_t begin,std::uint64_t end,Action action){
    auto it=runtime.virtual_regions.upper_bound(begin);
    if(it!=runtime.virtual_regions.begin())--it;
    for(;it!=runtime.virtual_regions.end() && it->first<end;++it){
        auto& region=it->second;const auto limit=it->first+region.size;
        if(region.write_watch && limit>begin)action(region,std::max(begin,it->first),std::min(end,limit));
    }
}
inline void collect_write_watch(RuntimeState& runtime,const GuestMemory& memory,std::uint64_t begin,std::uint64_t end){
    visit_write_watch(runtime,begin,end,[&](VirtualRegion& region,std::uint64_t first,std::uint64_t last){
        for(auto at=first&~UINT64_C(4095);at<last;at+=4096){
            const auto mapping=memory.query(GuestAddress{at});
            if(mapping && (mapping->permissions&permission(Access::Write)) && !memory.is_copy_on_write(GuestAddress{at}))region.written_pages.insert(at);
        }
    });
}
inline void arm_write_watch(RuntimeState& runtime,GuestMemory& memory,std::uint64_t begin,std::uint64_t end){
    std::vector<GuestMemory::Mapping> ranges;
    visit_write_watch(runtime,begin,end,[&](VirtualRegion& region,std::uint64_t first,std::uint64_t last){
        for(auto at=first&~UINT64_C(4095);at<last;at+=4096){
            const auto mapping=memory.query(GuestAddress{at});
            if(!mapping || !(mapping->permissions&permission(Access::Write)) || region.written_pages.contains(at) || memory.is_copy_on_write(GuestAddress{at}))continue;
            if(!ranges.empty() && ranges.back().base.value+ranges.back().size==at && ranges.back().permissions==mapping->permissions)ranges.back().size+=4096;
            else ranges.push_back({GuestAddress{at},4096,mapping->permissions});
        }
    });
    for(const auto& range:ranges)memory.make_copy_on_write(range.base,range.size,range.permissions);
}
inline void reset_write_watch(RuntimeState& runtime,GuestMemory& memory,std::uint64_t begin,std::uint64_t end){
    visit_write_watch(runtime,begin,end,[](VirtualRegion& region,std::uint64_t first,std::uint64_t last){
        region.written_pages.erase(region.written_pages.lower_bound(first&~UINT64_C(4095)),region.written_pages.lower_bound(last));
    });
    arm_write_watch(runtime,memory,begin,end);
}
// 診斷：X64ARM_TRACE_WRITE_WATCH=1 依監看區域累計 Reset／Get 次數與回報的已寫入頁數，每 1024 次印前 8 個區域。
// 只在協調者（全停或持獨占映射鎖）呼叫。
inline void trace_write_watch(std::uint64_t base,std::uint64_t size,bool query,std::uint64_t pages,std::uint64_t reset_bytes){
    static const bool enabled=std::getenv("X64ARM_TRACE_WRITE_WATCH")!=nullptr;
    if(!enabled)return;
    struct Item{std::uint64_t size{},resets{},gets{},pages{},reset_bytes{};};
    static std::map<std::uint64_t,Item> items;static std::uint64_t calls=0;
    auto& item=items[base];item.size=size;
    if(query){++item.gets;item.pages+=pages;}else{++item.resets;item.reset_bytes+=reset_bytes;}
    if(++calls%1024)return;
    std::vector<std::pair<std::uint64_t,Item>> rows(items.begin(),items.end());
    std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){return a.second.resets+a.second.gets>b.second.resets+b.second.gets;});
    std::fprintf(stderr,"[write_watch] calls=%llu regions=%zu\n",static_cast<unsigned long long>(calls),items.size());
    for(std::size_t i=0;i<std::min<std::size_t>(rows.size(),8);++i)
        std::fprintf(stderr,"[write_watch]   base=%#llx size=%llu resets=%llu reset_kib=%llu gets=%llu pages=%llu\n",static_cast<unsigned long long>(rows[i].first),
            static_cast<unsigned long long>(rows[i].second.size),static_cast<unsigned long long>(rows[i].second.resets),
            static_cast<unsigned long long>(rows[i].second.reset_bytes>>10),static_cast<unsigned long long>(rows[i].second.gets),
            static_cast<unsigned long long>(rows[i].second.pages));
}
// 範圍必須完整落在同一個以 MEM_WRITE_WATCH 配置的區域內；不合法時回 end()。
inline auto find_write_watch(RuntimeState& runtime,std::uint64_t address,std::uint64_t size,std::uint64_t limit){
    const auto none=runtime.virtual_regions.end();
    if(!size || address>=limit || size>limit-address)return none;
    auto found=runtime.virtual_regions.upper_bound(address);
    if(found==runtime.virtual_regions.begin())return none;
    --found;
    if(!found->second.write_watch || address-found->first>=found->second.size || size>found->second.size-(address-found->first))return none;
    return found;
}
// ResetWriteWatch 的完整語義，回傳 Win32 錯誤碼（0 成功）；完整路徑與協調者本地路徑共用。
inline std::uint32_t reset_write_watch_request(RuntimeState& runtime,GuestMemory& memory,std::uint64_t address,std::uint64_t size,std::uint64_t limit){
    try{
        const auto found=find_write_watch(runtime,address,size,limit);
        if(found==runtime.virtual_regions.end())return 87;
        const auto begin=address&~UINT64_C(4095),end=(address+size+4095)&~UINT64_C(4095);
        reset_write_watch(runtime,memory,begin,end);trace_write_watch(found->first,found->second.size,false,0,end-begin);return 0;
    }catch(const MemoryFault&){return 998;}catch(const std::bad_alloc&){return 8;}catch(const std::invalid_argument&){return 87;}
}
}
