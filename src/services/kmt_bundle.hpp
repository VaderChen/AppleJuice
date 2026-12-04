#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace x64arm::kmt_bundle {
inline constexpr unsigned maximum_members=3;
inline constexpr std::size_t maximum_bytes=64U*1024*1024;
inline constexpr std::uint32_t storage_type=0x40000000U;
inline constexpr std::array<std::uint32_t,4> access={0x20005U,0x20012U,0x20008U,0xf001fU};

struct Attributes {
    std::u16string name;
    std::vector<std::uint8_t> security;
    bool inherit{};
};
}
