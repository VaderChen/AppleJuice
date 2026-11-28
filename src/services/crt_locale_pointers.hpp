#pragma once
#include "x64arm/host_services.hpp"
#include "x64arm/windows_runtime.hpp"

namespace x64arm {
// _locale_t 指向 threadlocinfo；舊版與 UCRT 的 LC 分類陣列及表格欄位位置不同。
struct CrtLocalePointers {
    std::uint64_t lconv,pctype;
};
inline std::uint64_t crt_locale_pctype_cell(std::uint64_t info,bool legacy,unsigned p){
    return legacy?info+80+30*p:info;
}
inline CrtLocalePointers crt_locale_pointers(const GuestMemory& memory,const CrtLocaleObject& locale,unsigned p){
    const auto bits=static_cast<std::uint8_t>(8*p);
    const auto ptr=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto info=ptr(locale.storage);
    if(locale.legacy){
        const auto refs=info+72+24*p+8;
        return {ptr(refs+3*p),ptr(crt_locale_pctype_cell(info,true,p))};
    }
    const auto categories=(info+p+20+p-1)&~std::uint64_t(p-1);
    return {ptr(categories+27*p),ptr(info)};
}
}
