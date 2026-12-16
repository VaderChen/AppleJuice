#pragma once
#include "x64arm/memory.hpp"
#include <atomic>
#include <cstdint>
#include <optional>

// 存放在客體記憶體的 32 位元 COM 參照計數（D3D11／DXGI 的身分計數格、D3D12 物件的計數欄位）。
// x64 的 AddRef 與非最後一次 Release 由客體常式直接以原子指令完成，宿主讀寫同一格也一律使用原子操作；
// 格位不在可原生存取的單頁內時退回一般讀寫（此時沒有客體常式能同時存取）。
namespace x64arm::detail::guest_reference {
inline std::uint32_t* cell(GuestMemory& memory,std::uint64_t address) noexcept {
    const auto window=memory.native_window(GuestAddress{address},3);
    return window.data && window.after>=4 && !(reinterpret_cast<std::uintptr_t>(window.data)&3U)?reinterpret_cast<std::uint32_t*>(window.data):nullptr;
}
inline std::uint32_t count(GuestMemory& memory,std::uint64_t address) {
    if(auto* value=cell(memory,address))return std::atomic_ref(*value).load(std::memory_order_acquire);
    return static_cast<std::uint32_t>(memory.load(GuestAddress{address},32));
}
// 原子地加一或減一並回傳新值。加一時已達上限、減一時不大於 floor 則不修改並回傳空值
//（floor=1 只做非最後一次 Release；floor=0 允許降到 0）。
inline std::optional<std::uint32_t> adjust(GuestMemory& memory,std::uint64_t address,bool increment,std::uint32_t floor=0) {
    const auto blocked=[&](std::uint32_t value){return increment?value==UINT32_MAX:value<=floor;};
    if(auto* target=cell(memory,address)){
        std::atomic_ref value(*target);auto current=value.load(std::memory_order_relaxed);
        do{if(blocked(current))return std::nullopt;}
        while(!value.compare_exchange_weak(current,increment?current+1:current-1,std::memory_order_acq_rel,std::memory_order_relaxed));
        return increment?current+1:current-1;
    }
    const auto current=static_cast<std::uint32_t>(memory.load(GuestAddress{address},32));
    if(blocked(current))return std::nullopt;
    const auto next=increment?current+1:current-1;memory.store(GuestAddress{address},32,next);return next;
}
}
