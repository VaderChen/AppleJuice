#pragma once
#include "x64arm/memory.hpp"
#include <algorithm>
#include <atomic>
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#endif

namespace x64arm {
// 駐留頁的原客體位址可能已重用。僅沿頁鎖保有的 backing 取得每段實際宿主位址。
template<class Flush>
bool visit_kmt_cache_range(std::span<const GuestMemory::PinnedSlice> pages,std::size_t offset,
                           std::size_t length,Flush flush){
    if(!length)return true;
    for(const auto& page:pages){
        const auto& slice=page.storage;
        if(offset>=slice.size){offset-=slice.size;continue;}
        const auto count=std::min(length,slice.size-offset);
        if(!flush(std::span(slice.backing->data()+slice.offset+offset,count)))return false;
        length-=count;
        if(!length)return true;
        offset=0;
    }
    return false;
}
inline bool flush_kmt_allocation_cache(std::span<const GuestMemory::PinnedSlice> pages,
                                       std::size_t offset,std::size_t length){
    return visit_kmt_cache_range(pages,offset,length,[](std::span<std::uint8_t> bytes){
#ifdef __APPLE__
        return sys_cache_control(kCacheFunctionFlushDcache,bytes.data(),bytes.size())==0;
#else
        // 無 Metal 的宿主使用 CPU 一致性記憶體。
        (void)bytes;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        return true;
#endif
    });
}
}
