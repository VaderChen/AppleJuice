#pragma once

#include "x64arm/windows_tokens.hpp"
#include <algorithm>
#include <array>

namespace x64arm::windows_session {
inline constexpr std::uint32_t services=0, console=1;
inline constexpr std::uint64_t assign_primary_token=3,increase_quota=5,tcb=7;
inline constexpr std::array<std::uint8_t,12> system_sid{1,1,0,0,0,0,0,5,18,0,0,0}; // S-1-5-18
inline constexpr std::array<std::uint8_t,28> console_sid{
    1,5,0,0,0,0,0,5,21,0,0,0,0xe8,3,0,0,0xe8,3,0,0,0xe8,3,0,0,0xe8,3,0,0,
}; // S-1-5-21-1000-1000-1000-1000

inline bool console_user(const VirtualToken& token) {
    return std::ranges::equal(token.user.sid,console_sid);
}

inline bool unrestricted_system_service(const VirtualToken& token) {
    return token.session==services && token.integrity>=0x4000 && !token.restriction_check &&
           token.restricted.empty() && !(token.user.attributes&0x10U) &&
           std::ranges::equal(token.user.sid,system_sid);
}
}
