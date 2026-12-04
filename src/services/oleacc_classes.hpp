#pragma once
#include "builtin_com_registry.hpp"
#include "x64arm/windows_system_paths.hpp"

namespace x64arm::oleacc {
inline constexpr com_registry::ClassEntry classes[]{
    {{0x0b,0x35,0xf8,0xb5,0x48,0x05,0xb1,0x48,0xa6,0xee,0x88,0xbd,0x00,0xb4,0xa5,0xe7},u"AccPropServices"},
};
inline std::u16string server_path(){return std::u16string(windows_system_directory)+u"\\oleacc.dll";}
}
