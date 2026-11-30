#pragma once
#include "x64arm/windows_address_layout.hpp"

namespace x64arm::icu_converter_catalog {
// 擴充區的槽位由高到低配置，起始位址之後的第二個 64 KiB 為槽位 56。
inline constexpr std::size_t first_slot = 57, image_slots = 2;
static_assert(first_slot < windows_address_layout::private_code_slots);
constexpr std::uint64_t image_address(bool x86) noexcept {
    return windows_address_layout::private_code_address(x86 ? ExecutionMode::X86 : ExecutionMode::X64, first_slot);
}
}
