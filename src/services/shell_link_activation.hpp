#pragma once

#include <array>
#include <cstdint>

namespace x64arm::shell_link_activation {
inline constexpr std::array<std::uint8_t,16> class_id{1,0x14,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
inline constexpr char16_t module_path[]=u"C:\\Windows\\System32\\applejuice-shell-link.dll";
}
