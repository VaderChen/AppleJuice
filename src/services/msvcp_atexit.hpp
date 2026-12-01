#pragma once
#include <string_view>

namespace x64arm::msvcp_atexit {
struct Provider {
    std::string_view dll;
    const char* registration;
    const char* module_entry;
    bool legacy;
    constexpr std::string_view symbol()const{return legacy?"_Atexit":"?_Atexit@@YAXP6AXXZ@Z";}
};
inline constexpr Provider providers[]{
#define STL_ATEXIT(tag,dll,legacy) {dll,#tag "_register_exit",#tag "_module_main",legacy},
#include "msvcp_atexit_providers.inc"
#undef STL_ATEXIT
};
inline const Provider* module(std::string_view name,bool win32){
    if(!name.starts_with("msvc"))return nullptr;
    for(const auto& p:providers)if(name==p.dll && (win32 || !p.legacy))return &p;
    return nullptr;
}
inline const Provider* find(std::string_view dll,std::string_view symbol,bool win32){
    if(symbol!="_Atexit" && symbol!="?_Atexit@@YAXP6AXXZ@Z")return nullptr;
    const auto* p=module(dll,win32);
    return p && p->symbol()==symbol?p:nullptr;
}
}
