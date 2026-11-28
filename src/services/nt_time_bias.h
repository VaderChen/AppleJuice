#pragma once
// KUSER_SHARED_DATA.TimeZoneBias，以 100 ns 為單位的 KSYSTEM_TIME。
#define X64ARM_TIME_ZONE_BIAS_ADDRESS 0x7ffe0020

#ifndef __ASSEMBLER__
#include "x64arm/memory.hpp"
#include "x64arm/windows_address_layout.hpp"

namespace x64arm::nt_time {
static_assert(X64ARM_TIME_ZONE_BIAS_ADDRESS == windows_address_layout::shared_user_data + 0x20);
inline std::uint64_t bias(const GuestMemory& memory) {
    return memory.load(GuestAddress{X64ARM_TIME_ZONE_BIAS_ADDRESS},64);
}
inline std::uint64_t convert(const GuestMemory& memory,std::uint64_t ticks,bool to_system) {
    const auto offset=bias(memory);
    return to_system ? ticks+offset : ticks-offset;
}
}
#endif
