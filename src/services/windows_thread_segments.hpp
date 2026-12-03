#pragma once
#include <array>
#include <cstdint>

namespace x64arm::thread_segments {
// ES、CS、SS、DS、FS、GS 的 Windows 使用者模式選擇器。
inline constexpr std::array<std::uint16_t,6> x86{0x23,0x1b,0x23,0x23,0x3b,0};
inline constexpr std::array<std::uint16_t,6> x64{0x2b,0x33,0x2b,0x2b,0x53,0x2b};
inline constexpr unsigned code=1, stack=2, teb=4;
inline constexpr std::uint16_t compatibility_code=0x23;
}
