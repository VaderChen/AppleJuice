#pragma once
#include <algorithm>
#include <cstddef>
#include <mach/mach.h>
#include <mach/mach_vm.h>

namespace x64arm {
// 呼叫端持有已鎖定的頁面。相鄰的宿主位址可能屬於不同 VM 區域，
// Metal 的單一零複製緩衝不能跨區，亦不能略過查詢時遇到的空洞。
inline std::size_t metal_buffer_span(const void* data,std::size_t bytes,std::size_t page){
    const auto address=reinterpret_cast<mach_vm_address_t>(data);
    if(!data || !page || address%page || bytes<page)return 0;
    auto start=address;
    mach_vm_size_t length{};
    natural_t depth=~0U;
    vm_region_submap_info_data_64_t info{};
    mach_msg_type_number_t count=VM_REGION_SUBMAP_INFO_COUNT_64;
    if(mach_vm_region_recurse(mach_task_self(),&start,&length,&depth,
            reinterpret_cast<vm_region_recurse_info_t>(&info),&count)!=KERN_SUCCESS ||
       info.is_submap || start>address || address-start>=length)return 0;
    const auto span=std::min(bytes,static_cast<std::size_t>(length-(address-start)));
    return span-span%page;
}
}
