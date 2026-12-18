#pragma once
#include "x64arm/memory.hpp"
#include "guest_crt_state.h"
#include "guest_heap_cache_layout.h"
#include "kernel_identity_layout.h"
#include "srw_held_layout.h"
#include <cstdint>
// SRW 鎖字組編碼（客體常式、worker、協調者共用）：bit0 獨占持有、bit1 宿主有等待者、bit2 起為共用持有數。沒有等待者的獨占鎖為 1（與 Windows 相同）。
// 獨占持有者另記在該執行緒的 TEB 私有頁（srw_held_layout.h），只供優先權繼承找出對象。
namespace x64arm::detail::srw_word {
static_assert(X64ARM_GUEST_HEAP_CACHE_COUNT_OFFSET+X64ARM_GUEST_HEAP_CACHE_CLASSES+1<=X64ARM_SRW_HELD_X64_OFFSET &&
              X64ARM_SRW_HELD_X64_OFFSET+X64ARM_SRW_HELD_X64_MASK+8<=0x4b00 && X64ARM_SRW_HELD_X86_OFFSET>=KI_TEB32_THREAD+0x100 &&
              X64ARM_SRW_HELD_X86_OFFSET+X64ARM_SRW_HELD_X86_MASK+4<=0x3fb0,"SRW 持有記錄須位於 TEB 私有頁的空白區");
constexpr std::uint64_t held_cell(std::uint64_t teb,std::uint64_t address,bool x86) noexcept {
    return teb+(x86?X64ARM_SRW_HELD_X86_OFFSET+(address&X64ARM_SRW_HELD_X86_MASK):X64ARM_SRW_HELD_X64_OFFSET+(address&X64ARM_SRW_HELD_X64_MASK));
}
inline bool holds(GuestMemory& memory,std::uint64_t teb,std::uint64_t address,bool x86) noexcept {
    try{return teb && memory.load(GuestAddress{held_cell(teb,address,x86)},x86?32:64)==address;}catch(...){return false;}
}
inline void note_held(GuestMemory& memory,std::uint64_t teb,std::uint64_t address,bool x86) noexcept {
    try{if(teb)memory.store(GuestAddress{held_cell(teb,address,x86)},x86?32:64,address);}catch(...){}
}
inline void drop_held(GuestMemory& memory,std::uint64_t teb,std::uint64_t address,bool x86) noexcept {
    try{if(holds(memory,teb,address,x86))memory.store(GuestAddress{held_cell(teb,address,x86)},x86?32:64,0);}catch(...){}
}
}
