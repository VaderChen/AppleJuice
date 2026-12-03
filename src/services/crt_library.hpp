#pragma once
#include "x64arm/windows_api_sets.hpp"
#include <array>
#include <string_view>
#include <utility>
namespace x64arm {
inline constexpr std::string_view secure_crt_libraries[]{"msvcr80.dll",  "msvcr90.dll",  "msvcr100.dll",
                                              "msvcr110.dll", "msvcr120.dll", "ucrtbase.dll"};
inline constexpr bool secure_crt_library(std::string_view module) {
    for (const auto provider : secure_crt_libraries)
        if (provider == module) return true;
    return false;
}
// Release CRT 的共用 provider；不把任意版本或 debug CRT 名稱視為相同 ABI。
inline constexpr std::array<std::string_view,7> legacy_crt_libraries{
    "msvcr70.dll","msvcr71.dll","msvcr80.dll","msvcr90.dll",
    "msvcr100.dll","msvcr110.dll","msvcr120.dll"};
inline bool legacy_crt_library(std::string_view name) {
    for(const auto library:legacy_crt_libraries)if(name==library)return true;
    return false;
}
inline constexpr std::array<std::string_view,4> modern_crt_libraries{
    "msvcrt.dll","ucrtbase.dll","vcruntime140.dll","vcruntime140_1.dll"};
inline bool crt_library(std::string_view name) {
    for(const auto library:modern_crt_libraries)if(name==library)return true;
    return (name.starts_with("api-ms-win-crt-") && windows_api_set_host(name)=="ucrtbase.dll") || legacy_crt_library(name);
}
// 舊 CRT 的無後綴 time_t 在 Win32 是 32 位元。明確的 32／64 位元入口自行保留其 ABI。
inline std::string_view crt_time_symbol(std::string_view module,std::string_view symbol,bool x86){
    if(!x86 || (module!="msvcrt.dll" && module!="msvcr70.dll" && module!="msvcr71.dll"))return symbol;
    static constexpr std::pair<std::string_view,std::string_view> narrow[]{
        {"time","_time32"},{"gmtime","_gmtime32"},{"localtime","_localtime32"},{"mktime","_mktime32"},
        {"_mkgmtime","_mkgmtime32"},{"difftime","_difftime32"},{"ctime","_ctime32"},{"_wctime","_wctime32"},
        {"_ftime","_ftime32"},{"_utime","_utime32"},{"_wutime","_wutime32"},{"_futime","_futime32"}
    };
    for(const auto& [name,target]:narrow)if(symbol==name)return target;
    return symbol;
}
}
