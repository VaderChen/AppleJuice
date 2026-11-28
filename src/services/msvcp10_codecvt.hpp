#pragma once
#include <string_view>

namespace x64arm::msvcp10_codecvt {
struct Entry {
    std::string_view x86, x64, resident;
    unsigned args32,args64;
    bool cdecl;
};
inline constexpr Entry entries[]{
    {"?always_noconv@codecvt_base@std@@QBE_NXZ","?always_noconv@codecvt_base@std@@QEBA_NXZ","dispatch_noconv",0,1,false},
    {"??_Fcodecvt_base@std@@QAEXXZ","??_Fcodecvt_base@std@@QEAAXXZ","",0,1,false},
    {"??0codecvt_base@std@@QAE@I@Z","??0codecvt_base@std@@QEAA@_K@Z","",1,2,false},
    {"?do_always_noconv@codecvt_base@std@@MBE_NXZ","?do_always_noconv@codecvt_base@std@@MEBA_NXZ","identity_true",0,1,false},
    {"?do_encoding@codecvt_base@std@@MBEHXZ","?do_encoding@codecvt_base@std@@MEBAHXZ","identity_one",0,1,false},
    {"?do_max_length@codecvt_base@std@@MBEHXZ","?do_max_length@codecvt_base@std@@MEBAHXZ","identity_one",0,1,false},
    {"??1codecvt_base@std@@UAE@XZ","??1codecvt_base@std@@UEAA@XZ","",0,1,false},
    {"?encoding@codecvt_base@std@@QBEHXZ","?encoding@codecvt_base@std@@QEBAHXZ","dispatch_encoding",0,1,false},
    {"?max_length@codecvt_base@std@@QBEHXZ","?max_length@codecvt_base@std@@QEBAHXZ","dispatch_max",0,1,false},
    {"?_Getcat@?$codecvt@DDH@std@@SAIPAPBVfacet@locale@2@PBV42@@Z","?_Getcat@?$codecvt@DDH@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z","",2,2,true},
    {"?_Init@?$codecvt@DDH@std@@IAEXABV_Locinfo@2@@Z","?_Init@?$codecvt@DDH@std@@IEAAXAEBV_Locinfo@2@@Z","",1,2,false},
    {"??_F?$codecvt@DDH@std@@QAEXXZ","??_F?$codecvt@DDH@std@@QEAAXXZ","",0,1,false},
    {"??0?$codecvt@DDH@std@@QAE@ABV_Locinfo@1@I@Z","??0?$codecvt@DDH@std@@QEAA@AEBV_Locinfo@1@_K@Z","",2,3,false},
    {"??0?$codecvt@DDH@std@@QAE@I@Z","??0?$codecvt@DDH@std@@QEAA@_K@Z","",1,2,false},
    {"?do_in@?$codecvt@DDH@std@@MBEHAAHPBD1AAPBDPAD3AAPAD@Z","?do_in@?$codecvt@DDH@std@@MEBAHAEAHPEBD1AEAPEBDPEAD3AEAPEAD@Z","identity_transfer",7,8,false},
    {"?do_length@?$codecvt@DDH@std@@MBEHABHPBD1I@Z","?do_length@?$codecvt@DDH@std@@MEBAHAEBHPEBD1_K@Z","identity_length",4,5,false},
    {"?do_out@?$codecvt@DDH@std@@MBEHAAHPBD1AAPBDPAD3AAPAD@Z","?do_out@?$codecvt@DDH@std@@MEBAHAEAHPEBD1AEAPEBDPEAD3AEAPEAD@Z","identity_transfer",7,8,false},
    {"?do_unshift@?$codecvt@DDH@std@@MBEHAAHPAD1AAPAD@Z","?do_unshift@?$codecvt@DDH@std@@MEBAHAEAHPEAD1AEAPEAD@Z","identity_unshift",4,5,false},
    {"??1?$codecvt@DDH@std@@MAE@XZ","??1?$codecvt@DDH@std@@MEAA@XZ","",0,1,false},
    {"?in@?$codecvt@DDH@std@@QBEHAAHPBD1AAPBDPAD3AAPAD@Z","?in@?$codecvt@DDH@std@@QEBAHAEAHPEBD1AEAPEBDPEAD3AEAPEAD@Z","dispatch_in",7,8,false},
    {"?length@?$codecvt@DDH@std@@QBEHABHPBD1I@Z","?length@?$codecvt@DDH@std@@QEBAHAEBHPEBD1_K@Z","dispatch_length",4,5,false},
    {"?out@?$codecvt@DDH@std@@QBEHAAHPBD1AAPBDPAD3AAPAD@Z","?out@?$codecvt@DDH@std@@QEBAHAEAHPEBD1AEAPEBDPEAD3AEAPEAD@Z","dispatch_out",7,8,false},
    {"?unshift@?$codecvt@DDH@std@@QBEHAAHPAD1AAPAD@Z","?unshift@?$codecvt@DDH@std@@QEBAHAEAHPEAD1AEAPEAD@Z","dispatch_unshift",4,5,false},
    {"?_Init@locale@std@@CAPAV_Locimp@12@XZ","?_Init@locale@std@@CAPEAV_Locimp@12@XZ","",0,0,true},
    {"?classic@locale@std@@SAABV12@XZ","?classic@locale@std@@SAAEBV12@XZ","",0,0,true},
    {"?_Decref@facet@locale@std@@QAEPAV123@XZ","?_Decref@facet@locale@std@@QEAAPEAV123@XZ","facet_release",0,1,false},
    {"?_Getcat@facet@locale@std@@SAIPAPBV123@PBV23@@Z","?_Getcat@facet@locale@std@@SA_KPEAPEBV123@PEBV23@@Z","",2,2,true},
    {"?_Incref@facet@locale@std@@QAEXXZ","?_Incref@facet@locale@std@@QEAAXXZ","facet_retain",0,1,false},
    {"??_Ffacet@locale@std@@QAEXXZ","??_Ffacet@locale@std@@QEAAXXZ","",0,1,false},
    {"??0facet@locale@std@@IAE@I@Z","??0facet@locale@std@@IEAA@_K@Z","",1,2,false},
    {"??1facet@locale@std@@UAE@XZ","??1facet@locale@std@@UEAA@XZ","",0,1,false},
};
inline bool facet_reference(std::string_view name) {
    return name.starts_with("?_Incref@facet@locale@std@@") || name.starts_with("?_Decref@facet@locale@std@@");
}
inline const Entry* find(std::string_view name){
    if(name.find("codecvt")==name.npos && name.find("@locale@std@@")==name.npos)return nullptr;
    for(const auto& entry:entries)if(name==entry.x86 || name==entry.x64)return &entry;
    return nullptr;
}
}
