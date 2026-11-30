#pragma once
#include <string>
#include <string_view>

namespace x64arm::crt_std_new {
inline constexpr std::string_view set_handler="?set_new_handler@std@@YAP6AXXZP6AXXZ@Z";
inline constexpr std::string_view reset_handler="?set_new_handler@std@@YAP6AXXZH@Z";
struct NewOverload { std::string_view x86, x64; };
inline constexpr NewOverload allocation_overloads[]{
    {"??2@YAPAXI@Z","??2@YAPEAX_K@Z"}, {"??_U@YAPAXI@Z","??_U@YAPEAX_K@Z"}
};
struct Provider {
    std::string_view library, crt, prefix;
    unsigned slot;
    bool has_reset, win32_only;
};
inline constexpr Provider providers[]{
#define CRT_STD_NEW(tag, library, crt, slot, reset, win32) {library,crt,#tag "_",slot,reset,win32},
#include "crt_std_new_handlers.inc"
#undef CRT_STD_NEW
};
inline const Provider* library(std::string_view dll) {
    if(dll=="msvcp120_app.dll")dll="msvcp120.dll";
    for(const auto& p:providers)if(dll==p.library)return &p;
    return nullptr;
}
inline const Provider* runtime(std::string_view dll) {
    if(dll=="msvcr120_app.dll")dll="msvcr120.dll";
    for(const auto& p:providers)if(dll==p.crt)return &p;
    return nullptr;
}
// 空的 routine 代表這個版本或架構沒有該多載，禁止退回共用 CRT 的同名入口。
struct Binding {
    const Provider* owner{};
    std::string_view routine{};
    bool allocation{};
    std::string guest_name() const { return std::string(owner->prefix)+std::string(routine); }
    std::string_view family() const { return allocation?owner->crt:owner->library; }
};
inline Binding bind(std::string_view dll,std::string_view symbol,bool x86) {
    if(symbol==set_handler || symbol==reset_handler) {
        if(const auto* p=library(dll)){
            if((p->win32_only && !x86) || (symbol==reset_handler && !p->has_reset))return {p,{}};
            return {p,symbol==set_handler?"std_set_handler":"std_reset_handler"};
        }
    } else if(symbol.starts_with("??")) {
        for(const auto& name:allocation_overloads){
            if(symbol!=name.x86 && symbol!=name.x64)continue;
            if(const auto* p=runtime(dll)){
                if((p->win32_only && !x86) || symbol!=(x86?name.x86:name.x64))return {p,{},true};
                return {p,"cpp_new",true};
            }
        }
    }
    return {};
}
}
