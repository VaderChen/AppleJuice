#pragma once
#include <string_view>
namespace x64arm::legacy_decimal {
struct Provider {std::string_view facet,crt,suffix;};
constexpr Provider providers[]{
    {"msvcp60.dll","msvcrt.dll","60"},
    {"msvcp70.dll","msvcr70.dll","70"},
    {"msvcp71.dll","msvcr71.dll","71"},
};
constexpr std::string_view members[]{"_Stod","_Stof","_Stold"};
inline const Provider* provider(std::string_view dll){
    for(const auto& item:providers)if(item.facet==dll)return &item;
    return nullptr;
}
inline bool conversion(std::string_view name){return name=="_Stod" || name=="_Stof" || name=="_Stold";}
struct CrtEntry {std::string_view name;bool wide,with_end,localized;};
constexpr CrtEntry crt_entries[]{
    {"atof",false,false,false},{"strtod",false,true,false},{"wcstod",true,true,false},{"_wtof",true,false,false},
    {"_atof_l",false,false,true},{"_strtod_l",false,true,true},{"_wcstod_l",true,true,true},{"_wtof_l",true,false,true},
};
inline bool exports(std::string_view dll,const CrtEntry& entry){
    if(dll=="msvcrt.dll")return true;
    if(entry.localized)return false;
    if(dll=="msvcrtd.dll")return entry.name!="_wtof";
    return dll=="msvcr70.dll" || dll=="msvcr71.dll";
}
}
