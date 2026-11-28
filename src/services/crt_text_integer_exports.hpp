#pragma once
#include "crt_text_integer.h"
#include <string_view>

namespace x64arm::crt_text_integer {
struct Operation {
    std::string_view name;
    unsigned flags, arguments;
    constexpr bool internal() const {return name.starts_with("old_") || name.starts_with("system_") || name.starts_with("early_");}
};
inline constexpr Operation operations[]{
#define CRT_DECIMAL(name,T,flags)   {#name,(flags)|CrtIntDecimal,1},
#define CRT_DECIMAL_L(name,T,flags) {#name,(flags)|CrtIntDecimal|CrtIntLocale,2},
#define CRT_RADIX(name,T,flags)     {#name,(flags),3},
#define CRT_RADIX_L(name,T,flags)   {#name,(flags)|CrtIntLocale,4},
#include "crt_text_integer_entries.inc"
#undef CRT_DECIMAL
#undef CRT_DECIMAL_L
#undef CRT_RADIX
#undef CRT_RADIX_L
};
inline constexpr std::string_view debug_exports[]{
    "atoi","atol","_atoi64","_wtoi","_wtol","_wtoi64","strtol","strtoul","wcstol","wcstoul"
};
inline constexpr const Operation* operation(std::string_view name) {
    for(const auto& op:operations)if(op.name==name)return &op;
    return nullptr;
}
/* 公開別名已正規化。早期 CRT 累積十進位值時會保留低位元，
 * 舊版的無號轉換溢位也會套用負號。UCRT 的有號及無號結果皆飽和。 */
inline constexpr std::string_view versioned(std::string_view module,std::string_view name) {
    const bool system=module=="msvcrt.dll";
    const bool early=module=="msvcrtd.dll" || module=="msvcr70.dll" || module=="msvcr71.dll";
    if(!system && !early && !(module.starts_with("msvcr") && module.ends_with(".dll")))return {};
    if(system || early){
        if(name=="atoi" || name=="atol")return early?"old_atoi":"system_atoi";
        if(early && name=="_atoi64")return "old_atoi64";
        if(early && (name=="_wtoi" || name=="_wtol"))return "old_wtoi";
        if(name=="_wtoi64")return early?"old_wtoi64":"system_wtoi64";
        if(system && name=="_wtoi64_l")return "system_wtoi64_l";
    }
    if(early){
        if(name=="strtol")return "early_strtol";
        if(name=="strtoll")return "early_strtoll";
        if(name=="strtoul")return "early_strtoul";
        if(name=="strtoull")return "early_strtoull";
        if(name=="wcstol")return "early_wcstol";
        if(name=="wcstoll")return "early_wcstoll";
        if(name=="wcstoul")return "early_wcstoul";
        if(name=="wcstoull")return "early_wcstoull";
    }
    if(name=="strtoul")return "old_strtoul";
    if(name=="strtoull")return "old_strtoull";
    if(name=="wcstoul")return "old_wcstoul";
    if(name=="wcstoull")return "old_wcstoull";
    if(name=="_strtoul_l")return "old_strtoul_l";
    if(name=="_strtoull_l")return "old_strtoull_l";
    if(name=="_wcstoul_l")return "old_wcstoul_l";
    if(name=="_wcstoull_l")return "old_wcstoull_l";
    return {};
}
}
