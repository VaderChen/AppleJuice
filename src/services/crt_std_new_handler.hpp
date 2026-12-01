#pragma once
#include <string>
#include <string_view>

namespace x64arm::crt_std_new {
inline constexpr std::string_view set_handler="?set_new_handler@std@@YAP6AXXZP6AXXZ@Z";
inline constexpr std::string_view reset_handler="?set_new_handler@std@@YAP6AXXZH@Z";
inline constexpr std::string_view get_handler="?get_new_handler@std@@YAP6AXXZXZ";
struct NewOverload { std::string_view x86, x64; unsigned arguments; };
inline constexpr NewOverload allocation_overloads[]{
    {"??2@YAPAXI@Z","??2@YAPEAX_K@Z",1}, {"??_U@YAPAXI@Z","??_U@YAPEAX_K@Z",1},
    {"??2@YAPAXIHPBDH@Z","??2@YAPEAX_KHPEBDH@Z",4}, {"??_U@YAPAXIHPBDH@Z","??_U@YAPEAX_KHPEBDH@Z",4}
};
struct Provider {
    std::string_view library, crt, prefix;
    unsigned slot;
    bool has_reset;
    unsigned version;
    bool supports(const NewOverload& op) const {return op.arguments==1 || version>=80;}
};
inline constexpr Provider providers[]{
#define CRT_STD_NEW(tag, library, crt, slot, reset, version) {library,crt,#tag "_",slot,reset,version},
#include "crt_std_new_handlers.inc"
#undef CRT_STD_NEW
};
// 系統 STL 的 setter 轉送 VC14。其 x86／x64 模組另公開同一欄位的 getter。
inline constexpr Provider system_stl{"msvcp_win.dll",{},"vc14_",0,false,140};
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
    if(symbol==get_handler){
        if(dll==system_stl.library)return {&system_stl,"std_get_handler"};
        if(const auto* p=library(dll))return {p,p->version>=110?"std_get_handler":""};
    } else if(symbol==set_handler || symbol==reset_handler) {
        if(const auto* p=library(dll)){
            if((p->version<80 && !x86) || (symbol==reset_handler && !p->has_reset))return {p,{}};
            return {p,symbol==set_handler?"std_set_handler":"std_reset_handler"};
        }
    } else if(symbol.starts_with("??")) {
        for(const auto& name:allocation_overloads){
            if(symbol!=name.x86 && symbol!=name.x64)continue;
            if(const auto* p=runtime(dll)){
                if((p->version<80 && !x86) || !p->supports(name) || symbol!=(x86?name.x86:name.x64))return {p,{},true};
                // 發行 CRT 的四參數 cdecl 入口由呼叫端清理，檔名、行號與區塊類別只在偵錯 CRT 中保存。
                return {p,"cpp_new",true};
            }
        }
    }
    return {};
}
}
