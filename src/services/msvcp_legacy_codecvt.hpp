#pragma once
#include "msvcp10_codecvt.hpp"

namespace x64arm::msvcp_legacy_codecvt {
using Entry=msvcp10_codecvt::Entry;
struct Variant {Entry entry;unsigned first,last;};

// VC6 的 length 接受可寫 state，寬字元的來源指標型別也與 VC7～9 不同。
inline constexpr Variant variants[]{
    {{"?in@?$codecvt@GDH@std@@QBEHAAHPBD1AAPBDPAG3AAPAG@Z","?in@?$codecvt@GDH@std@@QEBAHAEAHPEBD1AEAPEBDPEAG3AEAPEAG@Z","dispatch_in",7,8,false},60,90},
    {{"?in@?$codecvt@_WDH@std@@QBEHAAHPBD1AAPBDPA_W3AAPA_W@Z","?in@?$codecvt@_WDH@std@@QEBAHAEAHPEBD1AEAPEBDPEA_W3AEAPEA_W@Z","dispatch_in",7,8,false},70,90},
    {{"?length@?$codecvt@GDH@std@@QBEHABHPBD1I@Z","?length@?$codecvt@GDH@std@@QEBAHAEBHPEBD1_K@Z","dispatch_length",4,5,false},70,90},
    {{"?length@?$codecvt@_WDH@std@@QBEHABHPBD1I@Z","?length@?$codecvt@_WDH@std@@QEBAHAEBHPEBD1_K@Z","dispatch_length",4,5,false},70,90},
    {{"?out@?$codecvt@GDH@std@@QBEHAAHPBG1AAPBGPAD3AAPAD@Z","?out@?$codecvt@GDH@std@@QEBAHAEAHPEBG1AEAPEBGPEAD3AEAPEAD@Z","dispatch_out",7,8,false},60,90},
    {{"?out@?$codecvt@_WDH@std@@QBEHAAHPB_W1AAPB_WPAD3AAPAD@Z","?out@?$codecvt@_WDH@std@@QEBAHAEAHPEB_W1AEAPEB_WPEAD3AEAPEAD@Z","dispatch_out",7,8,false},70,90},
    {{"?unshift@?$codecvt@GDH@std@@QBEHAAHPAD1AAPAD@Z","?unshift@?$codecvt@GDH@std@@QEBAHAEAHPEAD1AEAPEAD@Z","dispatch_unshift",4,5,false},70,90},
    {{"?unshift@?$codecvt@_WDH@std@@QBEHAAHPAD1AAPAD@Z","?unshift@?$codecvt@_WDH@std@@QEBAHAEAHPEAD1AEAPEAD@Z","dispatch_unshift",4,5,false},70,90},
    {{"?do_length@?$codecvt@DDH@std@@MBEHAAHPBD1I@Z","?do_length@?$codecvt@DDH@std@@MEBAHAEAHPEBD1_K@Z","identity_length",4,5,false},60,60},
    {{"?length@?$codecvt@DDH@std@@QBEHAAHPBD1I@Z","?length@?$codecvt@DDH@std@@QEBAHAEAHPEBD1_K@Z","dispatch_length",4,5,false},60,60},
    {{"?length@?$codecvt@GDH@std@@QBEHAAHPBG1I@Z","?length@?$codecvt@GDH@std@@QEBAHAEAHPEBG1_K@Z","dispatch_length",4,5,false},60,60},
};

template<class Visit> void each(unsigned version,Visit visit){
    for(const auto& entry:msvcp10_codecvt::entries){
        if(entry.resident.empty() || entry.x86.find("codecvt")==entry.x86.npos)continue;
        if(version==60 && (entry.x86.starts_with("?unshift@") || entry.x86.starts_with("?do_unshift@") ||
                           entry.x86.starts_with("?length@") || entry.x86.starts_with("?do_length@")))continue;
        visit(entry);
    }
    for(const auto& v:variants)if(v.first<=version && version<=v.last)visit(v.entry);
}
inline const Entry* find(unsigned version,std::string_view symbol){
    if(version<60 || version>90 || !symbol.starts_with('?') || symbol.find("codecvt")==symbol.npos)return nullptr;
    const Entry* found=nullptr;
    each(version,[&](const Entry& entry){if(symbol==entry.x86 || symbol==entry.x64)found=&entry;});
    return found;
}
inline std::string_view routine(unsigned version,const Entry& entry){
    if(version==60 && entry.resident=="dispatch_length")return "dispatch_length_vc6";
    if(version<=71 && entry.resident=="identity_unshift")return "identity_unshift_vc7";
    return entry.resident;
}
inline const Entry& canonical(const Entry& legacy){
    // char、wchar_t 與 unsigned short 在公開包裝層傳遞相同指標及 size_t，轉換由物件的虛擬槽決定。
    for(const auto& entry:msvcp10_codecvt::entries)if(entry.resident==legacy.resident)return entry;
    return legacy;
}
}
