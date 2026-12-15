#pragma once
#include "builtin_com_registry.hpp"
#include "x64arm/windows_system_paths.hpp"

namespace x64arm::dplay_classes {
// CLSID_DirectPlay {D1EB6D20-8923-11D0-9D97-00A0C90A43CB}、CLSID_DirectPlayLobby {2FE8F810-B2A5-11D0-A787-0000F803ABFC}（dplayx.dll）
inline constexpr com_registry::ClassEntry classes[]{
    {{0x20,0x6d,0xeb,0xd1,0x23,0x89,0xd0,0x11,0x9d,0x97,0x00,0xa0,0xc9,0x0a,0x43,0xcb},u"DirectPlay Object"},
    {{0x10,0xf8,0xe8,0x2f,0xa5,0xb2,0xd0,0x11,0xa7,0x87,0x00,0x00,0xf8,0x03,0xab,0xfc},u"DirectPlayLobby Object"},
};
inline std::u16string server_path(){return std::u16string(windows_system_directory)+u"\\dplayx.dll";}
}
