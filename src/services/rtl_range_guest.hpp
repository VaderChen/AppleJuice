#pragma once
#include "x64arm/windows_address_layout.hpp"
#include <string_view>

namespace x64arm::rtl_range {
inline constexpr auto image_address(bool x86) {
    constexpr unsigned slot = 52;
    static_assert(slot < windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86 ? ExecutionMode::X86 : ExecutionMode::X64, slot);
}
inline bool range_service(std::string_view name) {
    return name.starts_with("Rtl") && name.find("Range") != name.npos;
}
}
