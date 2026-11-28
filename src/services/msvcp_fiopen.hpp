#pragma once
#include <span>
#include <string_view>

namespace x64arm::msvcp_fiopen {
using std::string_view;
struct Overload {
    string_view win32,win64;
    unsigned arguments;
    bool wide;
    constexpr string_view name(bool x86) const {return x86?win32:win64;}
};
inline constexpr Overload vc6[]{
    {"?__Fiopen@std@@YAPAU_iobuf@@PBDH@Z","?__Fiopen@std@@YAPEAU_iobuf@@PEBDH@Z",2,false}};
inline constexpr Overload vc7[]{{"?_Fiopen@std@@YAPAU_iobuf@@PBDH@Z",{},2,false}};
inline constexpr Overload shared[]{
    {"?_Fiopen@std@@YAPAU_iobuf@@PBDHH@Z","?_Fiopen@std@@YAPEAU_iobuf@@PEBDHH@Z",3,false},
    {"?_Fiopen@std@@YAPAU_iobuf@@PBGHH@Z","?_Fiopen@std@@YAPEAU_iobuf@@PEBGHH@Z",3,true},
    {"?_Fiopen@std@@YAPAU_iobuf@@PB_WHH@Z","?_Fiopen@std@@YAPEAU_iobuf@@PEB_WHH@Z",3,true}};
inline constexpr string_view owners[]{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll",
    "msvcp90.dll","msvcp100.dll","msvcp110.dll","msvcp120.dll","msvcp140.dll"};
inline constexpr std::span<const Overload> overloads(string_view dll,bool x86){
    if(dll=="msvcp60.dll")return vc6;
    if(dll=="msvcp70.dll" && x86)return vc7;
    if(dll=="msvcp71.dll" && x86)return std::span(shared).first(1);
    for(auto modern:std::span(owners).subspan(3))if(dll==modern)return shared;
    return {};
}
inline constexpr bool family(string_view name){
    return name.starts_with("?_Fiopen@std@@") || name.starts_with("?__Fiopen@std@@");
}
inline constexpr const Overload* find(string_view dll,string_view name,bool x86){
    for(const auto& entry:overloads(dll,x86))if(entry.name(x86)==name)return &entry;
    return nullptr;
}
}
