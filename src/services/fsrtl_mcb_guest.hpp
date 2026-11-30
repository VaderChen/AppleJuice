#pragma once
#include "x64arm/windows_address_layout.hpp"
#include <string_view>

namespace x64arm::fsrtl_mcb {
inline constexpr auto image_address(bool x86) {
    constexpr unsigned slot = 53;
    static_assert(slot < windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86 ? ExecutionMode::X86 : ExecutionMode::X64, slot);
}
inline bool service(std::string_view name) {
    return name.starts_with("FsRtl") && name.find("Mcb") != name.npos;
}
}
