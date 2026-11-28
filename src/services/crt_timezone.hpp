#pragma once
#include "x64arm/memory.hpp"
#include <bit>

namespace x64arm::crt_time {
inline constexpr unsigned timezone_offset=80,daylight_offset=84,names_offset=88,dstbias_offset=160;
struct Timezone {
    std::int32_t west,daylight,bias;
    std::int64_t west_of_utc(bool summer) const {
        return static_cast<std::int64_t>(west)+(summer && daylight?bias:0);
    }
};
inline Timezone timezone(const GuestMemory& memory,GuestAddress base){
    const auto load=[&](unsigned offset){
        return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{base.value+offset},32)));
    };
    return {load(timezone_offset),load(daylight_offset),load(dstbias_offset)};
}
}
