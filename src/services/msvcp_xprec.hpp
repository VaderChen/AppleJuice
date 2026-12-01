#pragma once
#include <string_view>
#include "msvcp_xprec_ops.h"

namespace x64arm::msvcp_xprec {
using std::string_view;
inline constexpr string_view providers[]{"msvcp110.dll","msvcp120.dll","msvcp120_app.dll"};
struct Entry {string_view name,routine;unsigned arguments,wide;};
#define XP_WIDTH(op,argc,scalar) \
    {"_FXp_" #op,"xp32_" #op,argc,0}, \
    {"_Xp_" #op,"xp64_" #op,argc,scalar?4U:0U}, \
    {"_LXp_" #op,"xp64_" #op,argc,scalar?4U:0U}
inline constexpr Entry entries[]{
    XP_WIDTH(getw,2,false), XP_WIDTH(setw,3,true), XP_WIDTH(setn,3,false),
    XP_WIDTH(movx,3,false), XP_WIDTH(ldexpx,3,false), XP_WIDTH(addh,3,true),
    XP_WIDTH(mulh,3,true), XP_WIDTH(addx,4,false), XP_WIDTH(subx,4,false),
    XP_WIDTH(mulx,5,false), XP_WIDTH(invx,3,false), XP_WIDTH(sqrtx,3,false)
};
#undef XP_WIDTH
inline const Entry* find(string_view provider,string_view name){
    if(!name.starts_with("_Xp_") && !name.starts_with("_FXp_") && !name.starts_with("_LXp_"))return nullptr;
    for(auto dll:providers)if(dll==provider){
        for(const auto& row:entries)if(row.name==name)return &row;
        break;
    }
    return nullptr;
}
struct Decimal {
    string_view words,scalar,managed32,managed64,word_routine,scalar_routine;
    bool single;
    string_view spelling(string_view dll,bool x86)const{
        if(dll=="msvcp80.dll")return scalar;
        if(dll=="msvcm80.dll")return x86?managed32:managed64;
        for(auto provider:providers)if(dll==provider)return words;
        return {};
    }
};
inline constexpr Decimal powers[]{
    {"_FDtento","_FDtentox","?_FDtentox@@YAMMJPAH@Z","?_FDtentox@@YAMMJPEAH@Z","xp32_decimal","xp32_scalar_decimal",true},
    {"_Dtento","_Dtentox","?_Dtentox@@YANNJPAH@Z","?_Dtentox@@YANNJPEAH@Z","xp64_decimal","xp64_scalar_decimal",false},
    {"_LDtento","_LDtentox","?_LDtentox@@YAOOJPAH@Z","?_LDtentox@@YAOOJPEAH@Z","xp64_decimal","xp64_scalar_decimal",false}
};
inline const Decimal* decimal(string_view name){
    if(name.size()<6 || name.size()>26 || name.find("tento")==name.npos)return nullptr;
    for(const auto& power:powers)
        if(name==power.words || name==power.scalar || name==power.managed32 || name==power.managed64)return &power;
    return nullptr;
}
}
