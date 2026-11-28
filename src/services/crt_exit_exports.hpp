#pragma once
#include "x64arm/windows_abi.hpp"
#include <string_view>

namespace x64arm::crt_exit_exports {
struct Provider {
    std::string_view module;
    bool has_hook, win32_only;
};
inline constexpr Provider providers[]{
    {"msvcrt.dll",true,false}, {"msvcrtd.dll",true,true},
    {"msvcr70.dll",true,true}, {"msvcr71.dll",true,true}, {"msvcr80.dll",true,false},
    {"msvcr90.dll",true,false}, {"msvcr100.dll",false,false}, {"msvcr110.dll",false,false},
    {"msvcr120.dll",false,false}
};
inline constexpr const Provider* provider(std::string_view module){
    if(!module.starts_with("msvcr"))return nullptr;
    for(const auto& p:providers)if(p.module==module)return &p;
    return nullptr;
}
// 可寫頁末端保留 _onexit_table_t 的三個客體指標，接著是 DWORD 錯誤輸出模式。
inline constexpr unsigned state_offset=4096-32;
inline constexpr std::string_view hook(std::string_view module,bool x86){
    if(module=="crtdll.dll" && x86)return "_aexit_rtn_dll";
    const auto* p=provider(module);
    return p && p->has_hook && (x86 || !p->win32_only)?"_aexit_rtn":"";
}
std::span<const WindowsServiceDescriptor> descriptors();
}
