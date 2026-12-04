#pragma once
#include "x64arm/memory.hpp"
#include <algorithm>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif

namespace x64arm {
// 讀取原始 backing，不重新查詢可能已被釋放或挪用的客體位址。
inline bool read_kmt_pinned_bytes(std::span<const GuestMemory::PinnedSlice> pages,std::span<std::uint8_t> out){
    for(const auto& page:pages){
        const auto& slice=page.storage;
        if(slice.size>out.size())return false;
        const auto* src=slice.backing->data()+slice.offset;
        if(slice.backing->external()){
#ifdef __APPLE__
            // 檔案映射可被外部程序截短，由核心回報錯誤而不直接碰觸失效的頁。
            mach_vm_size_t copied=0;
            if(mach_vm_read_overwrite(mach_task_self(),reinterpret_cast<mach_vm_address_t>(src),slice.size,
                    reinterpret_cast<mach_vm_address_t>(out.data()),&copied)!=KERN_SUCCESS || copied!=slice.size)return false;
#else
            if(!slice.backing->stable_shared())return false;
            std::copy_n(src,slice.size,out.data());
#endif
        }else std::copy_n(src,slice.size,out.data());
        out=out.subspan(slice.size);
    }
    return out.empty();
}

inline bool write_kmt_pinned_bytes(std::span<const GuestMemory::PinnedSlice> pages,std::span<const std::uint8_t> in){
    for(const auto& page:pages){
        const auto& slice=page.storage;
        if(slice.size>in.size() || !(slice.permissions&permission(Access::Write)))return false;
        auto* dst=slice.backing->data()+slice.offset;
        if(slice.backing->external() && !slice.backing->stable_shared()){
#ifdef __APPLE__
            if(mach_vm_write(mach_task_self(),reinterpret_cast<mach_vm_address_t>(dst),
                    reinterpret_cast<vm_offset_t>(in.data()),static_cast<mach_msg_type_number_t>(slice.size))!=KERN_SUCCESS)return false;
#else
            return false;
#endif
        }else std::copy_n(in.data(),slice.size,dst);
        in=in.subspan(slice.size);
    }
    return in.empty();
}
}
