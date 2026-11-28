#pragma once
#include "msvcp_lockit_exports.hpp"

namespace x64arm::msvcp_ctype {
struct Entry {
    std::string_view win32,win64,old,modern;
    unsigned first,last;
    std::string_view vc89{};
};
// D 是 char，G 是 unsigned short，_W 是原生 wchar_t。VC6 的寬字元只匯出 G。
#define CTYPE_BIND(name,T,x86,x64,target,first,last) \
    {"?" name "@?$ctype@" T "@std@@" x86,"?" name "@?$ctype@" T "@std@@" x64, \
     "guest_ctype_" target "_old","guest_ctype_" target "_modern",first,last}
#define CTYPE_WIDE(T,minver) \
    CTYPE_BIND("is",T,"QBE_NF" T "@Z","QEBA_NF" T "@Z","wide_is",minver,140), \
    CTYPE_BIND("is",T,"QBEPB" T "PB" T "0PAF@Z","QEBAPEB" T "PEB" T "0PEAF@Z","wide_range",minver,140), \
    CTYPE_BIND("scan_is",T,"QBEPB" T "FPB" T "0@Z","QEBAPEB" T "FPEB" T "0@Z","wide_scan_is",minver,140), \
    CTYPE_BIND("scan_not",T,"QBEPB" T "FPB" T "0@Z","QEBAPEB" T "FPEB" T "0@Z","wide_scan_not",minver,140), \
    CTYPE_BIND("do_scan_is",T,"MBEPB" T "FPB" T "0@Z","MEBAPEB" T "FPEB" T "0@Z","do_scan_is",minver,140), \
    CTYPE_BIND("do_scan_not",T,"MBEPB" T "FPB" T "0@Z","MEBAPEB" T "FPEB" T "0@Z","do_scan_not",minver,140), \
    {"?do_is@?$ctype@" T "@std@@MBE_NF" T "@Z","?do_is@?$ctype@" T "@std@@MEBA_NF" T "@Z","guest_ctype_do_is","guest_ctype_do_is",minver,140}, \
    {"?do_is@?$ctype@" T "@std@@MBEPB" T "PB" T "0PAF@Z","?do_is@?$ctype@" T "@std@@MEBAPEB" T "PEB" T "0PEAF@Z","guest_ctype_do_range","guest_ctype_do_range",minver,140}
#define CTYPE_CASE_METHODS(op,T,tag,target,minver) \
    CTYPE_BIND(op,T,"QBE" T T "@Z","QEBA" T T "@Z",tag "_" target,minver,140), \
    CTYPE_BIND(op,T,"QBEPB" T "PA" T "PB" T "@Z","QEBAPEB" T "PEA" T "PEB" T "@Z",tag "_" target "_range",minver,140), \
    CTYPE_BIND("do_" op,T,"MBE" T T "@Z","MEBA" T T "@Z",tag "_do_" target,minver,140), \
    CTYPE_BIND("do_" op,T,"MBEPB" T "PA" T "PB" T "@Z","MEBAPEB" T "PEA" T "PEB" T "@Z",tag "_do_" target "_range",minver,140)
#define CTYPE_CASE(T,tag,minver) \
    CTYPE_CASE_METHODS("tolower",T,tag,"lower",minver), CTYPE_CASE_METHODS("toupper",T,tag,"upper",minver)
#define CVT_BIND(name,T,x86,x64,target,old,modern,checked,minver,maxver) \
    {"?" name "@?$ctype@" T "@std@@" x86,"?" name "@?$ctype@" T "@std@@" x64, \
     "guest_ctype_" target old,"guest_ctype_" target modern,minver,maxver,checked}
#define CVT_SIGS(T,tag,wn,nn,x86,x64,target,old,modern,checked_scalar,checked_range,minver) \
    CVT_BIND(wn,T,x86 T "D@Z",x64 T "D@Z",tag target "widen_",old,modern,{},minver,140), \
    CVT_BIND(wn,T,x86 "PBDPBD0PA" T "@Z",x64 "PEBDPEBD0PEA" T "@Z",tag target "widen_range_",old,modern,{},minver,140), \
    CVT_BIND(nn,T,x86 "D" T "D@Z",x64 "D" T "D@Z",tag target "narrow_",old,modern,checked_scalar,minver,140), \
    CVT_BIND(nn,T,x86 "PB" T "PB" T "0DPAD@Z",x64 "PEB" T "PEB" T "0DPEAD@Z",tag target "narrow_range_",old,modern,checked_range,minver,140)
#define CVT_BOUNDED(T,tag,wn,nn,x86,x64,part) \
    CVT_BIND(wn,T,x86 "PBDPBD0PA" T "I@Z",x64 "PEBDPEBD0PEA" T "_K@Z",tag part "widen_s","","",{},80,90), \
    CVT_BIND(nn,T,x86 "PB" T "PB" T "0DPADI@Z",x64 "PEB" T "PEB" T "0DPEAD_K@Z",tag part "narrow_s","","",{},80,90)
#define CVT_METHODS(T,tag,first,basefirst,old,modern) \
    CVT_SIGS(T,tag,"widen","narrow","QBE","QEBA","_","old","modern","guest_ctype_" tag "_narrow_vc89","guest_ctype_" tag "_narrow_range_vc89",first), \
    CVT_SIGS(T,tag,"do_widen","do_narrow","MBE","MEBA","_do_",old,modern,{},{},basefirst), \
    CVT_BOUNDED(T,tag,"_Widen_s","_Narrow_s","QBE","QEBA","_"), \
    CVT_BOUNDED(T,tag,"_Do_widen_s","_Do_narrow_s","MBE","MEBA","_do_")
#define CVT_HELPERS(T) \
    CTYPE_BIND("_Dowiden",T,"IBE" T "D@Z","IEBA" T "D@Z","wide_do_widen",71,140), \
    CTYPE_BIND("_Donarrow",T,"IBED" T "D@Z","IEBAD" T "D@Z","wide_do_narrow",71,140)
inline constexpr Entry entries[]{
    CTYPE_BIND("is","D","QBE_NFD@Z","QEBA_NFD@Z","is",60,140),
    CTYPE_BIND("is","D","QBEPBDPBD0PAF@Z","QEBAPEBDPEBD0PEAF@Z","range",60,140),
    CTYPE_BIND("scan_is","D","QBEPBDFPBD0@Z","QEBAPEBDFPEBD0@Z","scan_is",60,140),
    CTYPE_BIND("scan_not","D","QBEPBDFPBD0@Z","QEBAPEBDFPEBD0@Z","scan_not",60,140),
    CTYPE_BIND("table","D","IBEPBFXZ","IEBAPEBFXZ","table",60,90),
    CTYPE_BIND("table","D","QBEPBFXZ","QEBAPEBFXZ","table",100,140),
    {"?classic_table@?$ctype@D@std@@KAPBFXZ","?classic_table@?$ctype@D@std@@KAPEBFXZ","guest_ctype_classic_table","guest_ctype_classic_table",60,90},
    {"?classic_table@?$ctype@D@std@@SAPBFXZ","?classic_table@?$ctype@D@std@@SAPEBFXZ","guest_ctype_classic_table","guest_ctype_classic_table",100,140},
    CTYPE_WIDE("G",60), CTYPE_WIDE("_W",70),
    CTYPE_CASE("D","byte",60), CTYPE_CASE("G","wide",60), CTYPE_CASE("_W","wide",70),
    CVT_METHODS("D","byte",60,70,"plain","plain"),
    CVT_METHODS("G","wide",60,60,"old","modern"),
    CVT_METHODS("_W","wide",70,70,"old","modern"),
    CVT_HELPERS("G"), CVT_HELPERS("_W")
};
#undef CVT_HELPERS
#undef CVT_METHODS
#undef CVT_BOUNDED
#undef CVT_SIGS
#undef CVT_BIND
#undef CTYPE_CASE
#undef CTYPE_CASE_METHODS
#undef CTYPE_WIDE
#undef CTYPE_BIND
inline bool supports(const msvcp_lockit::Module& module,const Entry& entry,bool x86) {
    return !module.managed && module.version>=entry.first && module.version<=entry.last &&
           (x86 || (module.version!=70 && module.version!=71));
}
inline std::string_view target(const Entry& entry,unsigned version) {
    if(version==60){
        if(entry.old=="guest_ctype_byte_widen_old")return "guest_ctype_byte_do_widen_plain";
        if(entry.old=="guest_ctype_byte_narrow_old")return "guest_ctype_byte_do_narrow_plain";
        if(entry.old=="guest_ctype_byte_widen_range_old")return "guest_ctype_byte_do_widen_range_plain";
        if(entry.old=="guest_ctype_byte_narrow_range_old")return "guest_ctype_byte_do_narrow_range_plain";
    }
    if ((version==80 || version==90) && !entry.vc89.empty()) return entry.vc89;
    return version<=100 ? entry.old : entry.modern;
}
inline const Entry* binding(std::string_view name,bool x86) {
    for (const auto& e:entries) if (name==(x86?e.win32:e.win64)) return &e;
    return nullptr;
}
}
