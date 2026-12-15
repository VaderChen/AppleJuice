#pragma once
#include "builtin_com_registry.hpp"
#include "x64arm/windows_system_paths.hpp"

namespace x64arm::dpnathelp {
// CLSID_DirectPlayNATHelpUPnP {B9C2E9C4-68C1-4D42-A7A1-E76A26982AD6}（dpnhupnp.dll）
inline constexpr com_registry::ClassEntry upnp_classes[]{
    {{0xc4,0xe9,0xc2,0xb9,0xc1,0x68,0x42,0x4d,0xa7,0xa1,0xe7,0x6a,0x26,0x98,0x2a,0xd6},u"DirectPlay NAT Helper UPnP Object",
     u"DirectPlayNATHelp.UPnP.1",u"DirectPlayNATHelp.UPnP"},
};
// CLSID_DirectPlayNATHelpPAST {963AB779-16A1-477C-A36D-CB5E711938F7}（dpnhpast.dll）
inline constexpr com_registry::ClassEntry past_classes[]{
    {{0x79,0xb7,0x3a,0x96,0xa1,0x16,0x7c,0x47,0xa3,0x6d,0xcb,0x5e,0x71,0x19,0x38,0xf7},u"DirectPlay NAT Helper PAST Object",
     u"DirectPlayNATHelp.PAST.1",u"DirectPlayNATHelp.PAST"},
};
inline std::u16string upnp_server_path(){return std::u16string(windows_system_directory)+u"\\dpnhupnp.dll";}
inline std::u16string past_server_path(){return std::u16string(windows_system_directory)+u"\\dpnhpast.dll";}
}
