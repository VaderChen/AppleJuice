#pragma once
#include "msvcp_numeric_dispatch.hpp"
#include "msvcp_money_source.hpp"
#include "msvcp_stream_abi.hpp"
#include <array>
#include <span>

namespace x64arm::msvcp_numeric_lifetime {
constexpr auto image_address(bool win32){
    constexpr unsigned slot=43;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(win32?ExecutionMode::X86:ExecutionMode::X64,slot);
}
constexpr auto money_image_address(bool win32){
    constexpr unsigned slot=44;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(win32?ExecutionMode::X86:ExecutionMode::X64,slot);
}
enum class Op {Refs,Info,Closure,Destroy,Init,Category,MoneyPattern,MoneyInit,MoneyRefs,MoneyClosure,
                PunctRefs,PunctInfo,PunctNamed,PunctClosure,PunctDestroy,PunctCategory,
                PutField,PutString,PutAmount,PutRefs,PutInfo,PutClosure,PutCategory,GetField,GetString,GetAmount,GetRefs,GetInfo,GetClosure,GetCategory};
struct Entry {
    std::string_view x86,x64;
    Op op;unsigned first,last,type;
    std::string_view symbol(bool win32)const{return win32?x86:x64;}
};
#define NL_OWNER(F,N,S,T) "?$" F "_" N "@" T "V?$" S "streambuf_iterator@" T "U?$char_traits@" T "@std@@@std@@@std@@"
#define NL_METHOD(M,C,X,Y,O,F,L,I) Entry{M C X,M C Y,Op::O,F,L,I}
#define NL_CLASS(C,I) \
    NL_METHOD("??0",C,"QAE@I@Z","QEAA@_K@Z",Refs,60,110,I), \
    NL_METHOD("??0",C,"QAE@ABV_Locinfo@1@I@Z","QEAA@AEBV_Locinfo@1@_K@Z",Info,60,110,I), \
    NL_METHOD("??_F",C,"QAEXXZ","QEAAXXZ",Closure,60,110,I), \
    NL_METHOD("??1",C,"UAE@XZ","UEAA@XZ",Destroy,60,60,I), \
    NL_METHOD("??1",C,"MAE@XZ","MEAA@XZ",Destroy,70,110,I), \
    NL_METHOD("?_Init@",C,"IAEXABV_Locinfo@2@@Z","IEAAXAEBV_Locinfo@2@@Z",Init,60,110,I), \
    NL_METHOD("?_Getcat@",C,"SAIXZ","SA_KXZ",Category,60,60,I), \
    NL_METHOD("?_Getcat@",C,"SAIPAPBVfacet@locale@2@@Z","SA_KPEAPEBVfacet@locale@2@@Z",Category,70,80,I), \
    NL_METHOD("?_Getcat@",C,"SAIPAPBVfacet@locale@2@PBV42@@Z","SA_KPEAPEBVfacet@locale@2@PEBV42@@Z",Category,90,110,I)
#define NL_UNIT(T,K) NL_CLASS(NL_OWNER("num","get","i",T),2*K),NL_CLASS(NL_OWNER("num","put","o",T),2*K+1)
#define MONEY_INIT(N,S,T,I) NL_METHOD("?_Init@",NL_OWNER("money",N,S,T),"IAEXABV_Locinfo@2@@Z","IEAAXAEBV_Locinfo@2@@Z",Init,60,90,I)
#define MONEY_PATTERN(T,A,F,L,I) NL_METHOD("?_Makpat@","?$_Mpunct@" T "@std@@","AAEXAAUpattern@money_base@2@" A "@Z","AEAAXAEAUpattern@money_base@2@" A "@Z",MoneyPattern,F,L,I)
#define MONEY_UNIT(T,K) MONEY_INIT("get","i",T,2*K),MONEY_INIT("put","o",T,2*K+1), \
    MONEY_PATTERN(T,"DDD",60,60,2*K),MONEY_PATTERN(T,"III",70,90,2*K), \
    NL_METHOD("?_Init@","?$_Mpunct@" T "@std@@","IAEXABV_Locinfo@2@@Z","IEAAXAEBV_Locinfo@2@@Z",MoneyInit,60,80,2*K), \
    NL_METHOD("?_Init@","?$_Mpunct@" T "@std@@","IAEXABV_Locinfo@2@_N@Z","IEAAXAEBV_Locinfo@2@_N@Z",MoneyInit,90,90,2*K)
inline constexpr std::array entries{NL_UNIT("D",0),NL_UNIT("G",1),NL_UNIT("_W",2),
#include "msvcp_money_lifetime_entries.inc"
#include "msvcp_money_output_entries.inc"
#include "msvcp_money_input_entries.inc"
    MONEY_UNIT("D",0),MONEY_UNIT("G",1),MONEY_UNIT("_W",2),
    NL_METHOD("??0","money_base@std@@","QAE@I@Z","QEAA@_K@Z",MoneyRefs,60,90,0),
    NL_METHOD("??_F","money_base@std@@","QAEXXZ","QEAAXXZ",MoneyClosure,60,90,0),
    NL_METHOD("??1","money_base@std@@","UAE@XZ","UEAA@XZ",Destroy,60,90,0)};
#undef MONEY_UNIT
#undef MONEY_PATTERN
#undef MONEY_INIT
#define NL_TABLES(T) "??_7" NL_OWNER("num","get","i",T) "6B@","??_7" NL_OWNER("num","put","o",T) "6B@"
inline constexpr std::array<std::string_view,6> vtables{NL_TABLES("D"),NL_TABLES("G"),NL_TABLES("_W")};
#undef NL_TABLES
#undef NL_UNIT
#undef NL_CLASS
#undef NL_METHOD
#undef NL_OWNER
inline constexpr std::array versions{60U,70U,71U,80U,90U,100U,110U};
inline constexpr unsigned types(unsigned ver){return ver==60?4:6;}
inline bool supports(const Entry& e,unsigned ver,bool x86){
    return ver>=e.first && ver<=e.last && e.type<types(ver) && (x86 || (ver!=70 && ver!=71));
}
inline const Entry* find(std::string_view symbol,bool win32){
    if(symbol.find("?$num_get@")==symbol.npos && symbol.find("?$num_put@")==symbol.npos &&
       symbol.find("money_base@std@@")==symbol.npos && symbol.find("?$_Mpunct@")==symbol.npos &&
       symbol.find("?$moneypunct@")==symbol.npos && symbol.find("?$money_put@")==symbol.npos && symbol.find("?$money_get@")==symbol.npos && !symbol.starts_with("?_Init@?$money_"))return nullptr;
    for(const auto& e:entries)if(e.symbol(win32)==symbol)return &e;
    return nullptr;
}
inline std::string routine(const Entry& e,unsigned ver){
    if(e.op>=Op::PutField){
        if((e.op==Op::PutCategory || e.op==Op::GetCategory) && ver==60)return "mcat60";
        static constexpr const char* names[]{"mfield","mstring","mamount","mrefs","minfo","mclosure","mcat",
            "gfield","gstring","gamount","grefs","ginfo","gclosure","gcat"};
        return names[static_cast<unsigned>(e.op)-static_cast<unsigned>(Op::PutField)]+std::to_string(ver)+"_"+std::to_string(e.type/2);
    }
    if(e.op>=Op::PunctRefs){
        if(e.op==Op::PunctDestroy)return "mp_destroy";
        if(e.op==Op::PunctCategory && ver==60)return "category60";
        static constexpr const char* operations[]{"refs","info","named","closure","destroy","cat"};
        const bool base=e.x86.find("?$_Mpunct@")!=e.x86.npos;
        return std::string(base?"mb_":"mp_")+operations[static_cast<unsigned>(e.op)-static_cast<unsigned>(Op::PunctRefs)]+
            std::to_string(ver)+"_"+std::to_string(base?e.type/2:e.type);
    }
    if(e.op==Op::MoneyPattern)return ver==60?"money_pattern60":ver<=71?"money_pattern70":"money_pattern80";
    if(e.op==Op::MoneyInit)return "mpinit"+std::to_string(ver)+"_"+std::to_string(e.type/2);
    if(e.op==Op::MoneyRefs || e.op==Op::MoneyClosure)
        return std::string(e.op==Op::MoneyRefs?"moneyrefs":"moneyclosure")+std::to_string(ver);
    static constexpr const char* prefixes[]{"refs","info","closure","destroy","init","category"};
    const std::string prefix=prefixes[static_cast<unsigned>(e.op)];
    if(e.op==Op::Destroy)return ver==110?"destroy11":"destroy_old";
    if(e.op==Op::Init)return ver>=71 && ver<=100?"init_cvt":"init_empty";
    if(e.op==Op::Category && ver==60)return "category60";
    return prefix+std::to_string(ver)+"_"+std::to_string(e.type);
}
inline constexpr unsigned offset(unsigned type,unsigned width){return 7456+type*120+width;}
static_assert(offset(5,8)+14*8<=8192);
}
