#pragma once
#include "builtin_com_registry.hpp"
#include "x64arm/windows_system_paths.hpp"

namespace x64arm::dxfile {
inline constexpr com_registry::ClassEntry classes[]{
    {{0x43,0xec,0x16,0x45,0x20,0x8f,0xd0,0x11,0x9b,0x6d,0,0,0xc0,0x78,0x1b,0xc3},u"DirectX File Object"},
};
inline std::u16string server_path(){return std::u16string(windows_system_directory)+u"\\d3dxof.dll";}
}
