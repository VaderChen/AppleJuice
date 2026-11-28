#pragma once
#include "x64arm/windows_address_layout.hpp"
#include <array>
#include <string>
#include <string_view>

namespace x64arm::msvcp_collate {
constexpr auto image_address(bool win32){
    constexpr unsigned slot=45;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(win32?ExecutionMode::X86:ExecutionMode::X64,slot);
}
inline constexpr std::array<std::string_view,3> tables{
    "??_7?$collate@D@std@@6B@","??_7?$collate@G@std@@6B@","??_7?$collate@_W@std@@6B@"};
struct Entry {
    std::string_view x86,x64,target;
    unsigned first,last,kind;
    std::string_view name(bool win32)const{return win32?x86:x64;}
    bool supports(unsigned ver,bool win32)const{
        return ver>=first && ver<=last && (win32 || (ver!=70 && ver!=71)) && (ver!=60 || kind!=2);
    }
    std::string routine(unsigned ver)const{
        if(target.ends_with('_'))return std::string(target)+std::to_string(ver)+"_"+std::to_string(kind);
        return std::string(target);
    }
};
#define COLL_STRING(T) "?AV?$basic_string@" T "U?$char_traits@" T "@std@@V?$allocator@" T "@2@@2@"
#define COLL_ROW(M,T,X,Y,F,A,B,K) {M "?$collate@" T "@std@@" X,M "?$collate@" T "@std@@" Y,F,A,B,K}
#define COLL_PAIR(M,T,R,ARGS,K,TARGET) \
    COLL_ROW("?" M "@",T,"QBE" R "PB" T ARGS,"QEBA" R "PEB" T ARGS,"coll_" M,60,90,K), \
    COLL_ROW("?do_" M "@",T,"MBE" R "PB" T ARGS,"MEBA" R "PEB" T ARGS,TARGET,60,90,K)
#define COLL_FAMILY(T,K) \
    COLL_ROW("??0",T,"QAE@I@Z","QEAA@_K@Z","coll_refs_",60,90,K), \
    COLL_ROW("??0",T,"QAE@ABV_Locinfo@1@I@Z","QEAA@AEBV_Locinfo@1@_K@Z","coll_info_",60,90,K), \
    COLL_ROW("??0",T,"IAE@PBDI@Z","IEAA@PEBD_K@Z","coll_named_",80,90,K), \
    COLL_ROW("??_F",T,"QAEXXZ","QEAAXXZ","coll_default_",60,90,K), \
    COLL_ROW("??1",T,"UAE@XZ","UEAA@XZ","coll_destroy",60,60,K), \
    COLL_ROW("??1",T,"MAE@XZ","MEAA@XZ","coll_destroy",70,90,K), \
    COLL_ROW("?_Init@",T,"IAEXABV_Locinfo@2@@Z","IEAAXAEBV_Locinfo@2@@Z","coll_init_",60,90,K), \
    COLL_ROW("?_Getcat@",T,"SAIXZ","SA_KXZ","coll_cat60",60,60,K), \
    COLL_ROW("?_Getcat@",T,"SAIPAPBVfacet@locale@2@@Z","SA_KPEAPEBVfacet@locale@2@@Z","coll_cat_",70,80,K), \
    COLL_ROW("?_Getcat@",T,"SAIPAPBVfacet@locale@2@PBV42@@Z","SA_KPEAPEBVfacet@locale@2@PEBV42@@Z","coll_cat_",90,90,K), \
    COLL_PAIR("compare",T,"H","000@Z",K,"coll_order_"), \
    COLL_PAIR("transform",T,COLL_STRING(T),"0@Z",K,"coll_key_"), \
    COLL_PAIR("hash",T,"J","0@Z",K,(K==0?"coll_hash8":"coll_hash16"))
inline constexpr Entry entries[]{COLL_FAMILY("D",0),COLL_FAMILY("G",1),COLL_FAMILY("_W",2)};
#undef COLL_FAMILY
#undef COLL_PAIR
#undef COLL_ROW
#undef COLL_STRING
}
