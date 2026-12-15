#pragma once
#include "builtin_com_registry.hpp"
#include "x64arm/windows_system_paths.hpp"

namespace x64arm::dpnaddr {
// CLSID_DirectPlay8Address {934A9523-A3CA-4BC5-ADA0-D6D95D979421}
inline constexpr com_registry::ClassEntry classes[]{
    {{0x23,0x95,0x4a,0x93,0xca,0xa3,0xc5,0x4b,0xad,0xa0,0xd6,0xd9,0x5d,0x97,0x94,0x21},u"DirectPlay8Address Object",
     u"DirectPlay8.Address.1",u"DirectPlay8.Address"},
};
inline std::u16string server_path(){return std::u16string(windows_system_directory)+u"\\dpnaddr.dll";}
}
