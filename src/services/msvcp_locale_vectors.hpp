#pragma once
#include <string_view>
#include "x64arm/windows_runtime.hpp"

namespace x64arm::msvcp_locale_vectors {
struct Entry {std::string_view x86,x64,helper;};
inline constexpr Entry entries[]{
    {"?_Getcoll@_Locinfo@std@@QBE?AU_Collvec@@XZ","?_Getcoll@_Locinfo@std@@QEBA?AU_Collvec@@XZ","_Getcoll"},
    {"?_Getctype@_Locinfo@std@@QBE?AU_Ctypevec@@XZ","?_Getctype@_Locinfo@std@@QEBA?AU_Ctypevec@@XZ","_Getctype"},
    {"?_Getcvt@_Locinfo@std@@QBE?AU_Cvtvec@@XZ","?_Getcvt@_Locinfo@std@@QEBA?AU_Cvtvec@@XZ","_Getcvt"},
    {"?_Getlconv@_Locinfo@std@@QBEPBUlconv@@XZ","?_Getlconv@_Locinfo@std@@QEBAPEBUlconv@@XZ","localeconv"}
};
inline const Entry* member(std::string_view symbol,bool x86){
    if(!symbol.starts_with("?_Get") || symbol.find("@_Locinfo@")==symbol.npos)return nullptr;
    for(const auto& e:entries)if(symbol==(x86?e.x86:e.x64))return &e;
    return nullptr;
}
inline bool legacy(std::string_view module){
    return module=="msvcp60.dll" || module=="msvcp70.dll" || module=="msvcp71.dll" ||
           module=="msvcp80.dll" || module=="msvcp90.dll" || module=="msvcp100.dll";
}
inline std::uint64_t packed(const CrtLocaleCategory& c){
    return std::uint64_t{c.lcid}|(std::uint64_t{c.codepage}<<32);
}
inline std::array<std::uint8_t,44> conversion(const CrtLocaleCategory& c){
    std::array<std::uint8_t,44> bytes{};
    for(unsigned i=0;i<4;++i){
        bytes[i]=static_cast<std::uint8_t>(c.codepage>>(i*8));
        bytes[4+i]=static_cast<std::uint8_t>(c.maximum_character_bytes>>(i*8));
    }
    bytes[8]=c.codepage==0;
    for(unsigned i=0;i<256;++i)if(c.lead[i])bytes[12+i/8]|=1U<<(i%8);
    return bytes;
}
inline std::string_view resident(std::string_view module,std::string_view symbol,bool x86){
    const auto* entry=member(symbol,x86);
    const auto helper=entry?entry->helper:symbol;
    if(!legacy(module)){
        const bool modern=module=="msvcp110.dll" || module=="msvcp120.dll" || module=="msvcp140.dll";
        if(modern && helper=="_Getcvt")return entry?"guest_locinfo_cvt_vector":"guest_cvt_vector";
        return {};
    }
    if(helper=="_Getcoll")return entry?"guest_locinfo_coll_lcid":"guest_coll_lcid";
    if(helper=="_Getcvt")return entry?"guest_locinfo_cvt_lcid":"guest_cvt_lcid";
    return {};
}
}
