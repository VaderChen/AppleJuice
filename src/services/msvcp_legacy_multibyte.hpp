#pragma once
#include <string>
#include <string_view>

namespace x64arm::msvcp_legacy_mb {
struct Entry { std::string_view name, routine; unsigned arguments; };
inline constexpr std::string_view owners[]{"msvcp60.dll","msvcp70.dll","msvcp71.dll"};
inline constexpr Entry conversions[]{
    {"btowc","legacy_btowc",1},{"wctob","legacy_wctob",1},
    {"mbrlen","legacy_mbrlen",3},{"mbrtowc","legacy_mbrtowc",4},{"wcrtomb","legacy_wcrtomb",3},
    {"mbsrtowcs","legacy_mbsrtowcs",4},{"wcsrtombs","legacy_wcsrtombs",4}
};
inline constexpr const char* transform_routine(std::string_view name){
    if(name=="wctrans")return "legacy_wctrans";
    if(name=="towctrans")return "legacy_towctrans";
    return nullptr;
}
inline std::string routine(std::string_view dll,std::string_view name,bool win32){
    if(dll!=owners[0] && (!win32 || (dll!=owners[1] && dll!=owners[2])))return {};
    for(const auto& entry:conversions)if(name==entry.name){
        std::string result(entry.routine);
        if(name=="mbrlen" || name=="mbrtowc" || name=="mbsrtowcs")result+=dll.substr(5,2);
        return result;
    }
    return {};
}
}
