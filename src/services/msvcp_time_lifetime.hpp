#pragma once
#include "msvcp_stream_abi.hpp"
#include "msvcp_streambuf_vtables.hpp"
#include <array>
#include <span>

namespace x64arm::msvcp_time_lifetime {
#define TIME_TYPE(T) "?$time_get@" T "V?$istreambuf_iterator@" T "U?$char_traits@" T "@std@@@std@@@std@@"
#define TIME_OUTPUT(T) "?$time_put@" T "V?$ostreambuf_iterator@" T "U?$char_traits@" T "@std@@@std@@@std@@"
enum class Op {Construct,Info,Named,Closure,Destroy,Init,WideValues,Tidy,Category,Format};
struct Entry {
    std::string_view x86,x64;
    Op op;
    unsigned first,last,kind,params;
    std::string_view symbol(bool win32)const{return win32?x86:x64;}
};
#define TIME_LIFE(M,T,K,A,B,O,V,W,P) {M TIME_TYPE(T) A,M TIME_TYPE(T) B,Op::O,V,W,K,P}
#define TIME_COMMON(MAC,T,K) \
    MAC("??0",T,K,"QAE@I@Z","QEAA@_K@Z",Construct,60,140,1), \
    MAC("??0",T,K,"QAE@ABV_Locinfo@1@I@Z","QEAA@AEBV_Locinfo@1@_K@Z",Info,60,140,2), \
    MAC("??0",T,K,"IAE@PBDI@Z","IEAA@PEBD_K@Z",Named,80,140,2), \
    MAC("??_F",T,K,"QAEXXZ","QEAAXXZ",Closure,60,140,0), \
    MAC("??1",T,K,"UAE@XZ","UEAA@XZ",Destroy,60,60,0), \
    MAC("??1",T,K,"MAE@XZ","MEAA@XZ",Destroy,70,140,0), \
    MAC("?_Init@",T,K,"IAEXABV_Locinfo@2@@Z","IEAAXAEBV_Locinfo@2@@Z",Init,60,140,1), \
    MAC("?_Getcat@",T,K,"SAIXZ","SA_KXZ",Category,60,60,0), \
    MAC("?_Getcat@",T,K,"SAIPAPBVfacet@locale@2@@Z","SA_KPEAPEBVfacet@locale@2@@Z",Category,70,80,1), \
    MAC("?_Getcat@",T,K,"SAIPAPBVfacet@locale@2@PBV42@@Z","SA_KPEAPEBVfacet@locale@2@PEBV42@@Z",Category,90,140,2)
#define TIME_LIVES(T,K) TIME_COMMON(TIME_LIFE,T,K), \
    TIME_LIFE("??$_Getvals@_W@",T,K,"IAEX_WABV_Locinfo@1@@Z","IEAAX_WAEBV_Locinfo@1@@Z",WideValues,110,140,2), \
    TIME_LIFE("?_Tidy@",T,K,"AAEXXZ","AEAAXXZ",Tidy,70,140,0)
#define TIME_PUT_LIFE(M,T,K,A,B,O,V,W,P) {M TIME_OUTPUT(T) A,M TIME_OUTPUT(T) B,Op::O,V,W,K,P}
#define TIME_FORMAT(T,K,F,V,W) TIME_PUT_LIFE("?do_put@",T,K, \
    "MBE?AV?$ostreambuf_iterator@" T "U?$char_traits@" T "@std@@@2@V32@AAVios_base@2@" F "PBUtm@@DD@Z", \
    "MEBA?AV?$ostreambuf_iterator@" T "U?$char_traits@" T "@std@@@2@V32@AEAVios_base@2@" F "PEBUtm@@DD@Z",Format,V,W,0)
inline constexpr Entry entries[]{TIME_LIVES("D",0),TIME_LIVES("G",1),TIME_LIVES("_W",2),
    TIME_COMMON(TIME_PUT_LIFE,"D",0),TIME_COMMON(TIME_PUT_LIFE,"G",1),TIME_COMMON(TIME_PUT_LIFE,"_W",2),
    TIME_FORMAT("D",0,"",60,60),TIME_FORMAT("G",1,"",60,60),TIME_FORMAT("D",0,"D",70,140),
    TIME_FORMAT("G",1,"G",70,140),TIME_FORMAT("_W",2,"_W",70,140)};
inline constexpr std::array<std::string_view,3> vtables{"??_7" TIME_TYPE("D") "6B@","??_7" TIME_TYPE("_W") "6B@","??_7" TIME_TYPE("G") "6B@"};
inline constexpr std::array<std::string_view,3> put_vtables{"??_7" TIME_OUTPUT("D") "6B@","??_7" TIME_OUTPUT("G") "6B@","??_7" TIME_OUTPUT("_W") "6B@"};
#undef TIME_OUTPUT
#undef TIME_PUT_LIFE
#undef TIME_FORMAT
#undef TIME_COMMON
#undef TIME_LIVES
#undef TIME_LIFE
#undef TIME_TYPE
inline bool supports(const Entry& e,unsigned ver,bool win32){
    return !(e.op==Op::Named && e.kind==0 && e.x86.find("?$time_put@")!=e.x86.npos) &&
           ver>=e.first && ver<=e.last && !(ver==60 && e.kind==2) && (win32 || (ver!=70 && ver!=71));
}
inline bool output(std::string_view s){return s.find("?$time_put@")!=s.npos;}
inline const Entry* binding(std::string_view symbol,bool win32){
    if(!output(symbol) && symbol.find("?$time_get@")==symbol.npos)return nullptr;
    for(const auto& e:entries)if(e.symbol(win32)==symbol)return &e;
    return nullptr;
}
inline constexpr std::string_view families[]{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll","msvcp100.dll",
                                             "msvcp110.dll","msvcp120.dll","msvcp120_app.dll","msvcp140.dll","msvcp_win.dll"};
inline constexpr std::string_view base_table="??_7time_base@std@@6B@";
struct BaseMember {
    std::string_view x86,x64,routine;
    unsigned arguments;
    constexpr std::string_view name(bool win32)const{return win32?x86:x64;}
};
inline constexpr BaseMember base_members[]{
    {"??0time_base@std@@QAE@I@Z","??0time_base@std@@QEAA@_K@Z","time_refs_",1},
    {"??_Ftime_base@std@@QAEXXZ","??_Ftime_base@std@@QEAAXXZ","time_default_",0},
    {"??1time_base@std@@UAE@XZ","??1time_base@std@@UEAA@XZ","time_destroy_",0}
};
inline const BaseMember* base_member(std::string_view name,bool win32){
    for(const auto& e:base_members)if(e.name(win32)==name)return &e;
    return nullptr;
}
inline unsigned base_parent(unsigned ver){return ver<110?0U:ver<140?1U:2U;}
inline std::string base_routine(const BaseMember& e,std::string_view dll){
    const auto version=msvcp_detail::stream_version(dll);
    if(dll=="msvcp120_app.dll")dll="msvcp120.dll";
    const auto row=std::find(std::begin(families),std::end(families),dll)-std::begin(families);
    return std::string(e.routine)+std::to_string(e.routine=="time_destroy_"?base_parent(version):static_cast<unsigned>(row));
}
inline constexpr std::array owned_time_tables{vtables[0],put_vtables[0],put_vtables[1],vtables[1],put_vtables[2]};
inline constexpr std::span<const std::string_view> own_tables(std::string_view dll){
    const unsigned ver=msvcp_detail::stream_version(dll);
    if(!ver || dll=="msvcp120_app.dll")return {};
    if(dll=="msvcp_win.dll")return std::span(vtables).last(1);
    return std::span(owned_time_tables).first(ver==60?3:5);
}
inline unsigned kind(std::string_view s){return (s.find("time_get@D")!=s.npos || s.find("time_put@D")!=s.npos)?0:(s.find("time_get@G")!=s.npos || s.find("time_put@G")!=s.npos)?1:2;}
inline unsigned slots(unsigned ver){return ver>=110?10:ver==100?8:7;}
inline unsigned object_size(unsigned ver,unsigned p){
    const unsigned raw=(ver>=110?5:4)*p+(ver==60?0:4)+(ver>=110?44:ver>=71?8:0);
    return (raw+p-1)/p*p;
}
inline bool put_conversion(unsigned ver,unsigned kind){return (ver>=71 && ver<=100) || (ver==70 && kind==2);}
inline unsigned put_size(unsigned ver,unsigned kind,unsigned p){return 3*p+(put_conversion(ver,kind)?8:0);}
inline unsigned put_slots(unsigned ver){return ver>=110?4:2;}
inline constexpr unsigned get_area=msvcp_streambuf::table_area-3*11*8;
inline constexpr unsigned table_area=get_area-3*5*8;
inline unsigned offset(unsigned kind,unsigned p){return get_area+kind*11*8+p;}
inline unsigned table_offset(std::string_view symbol,unsigned p){return output(symbol)?table_area+kind(symbol)*5*8+p:offset(kind(symbol),p);}
inline constexpr std::array<std::string_view,3> put_delete32{"internal-msvcp-time-put-delete32d","internal-msvcp-time-put-delete32g","internal-msvcp-time-put-delete32w"};
inline constexpr std::array<std::string_view,3> put_delete64{"internal-msvcp-time-put-delete64d","internal-msvcp-time-put-delete64g","internal-msvcp-time-put-delete64w"};
inline constexpr std::string_view delete32="internal-msvcp-time-delete32",delete64="internal-msvcp-time-delete64";
inline bool deleting(std::string_view family){return family==delete32 || family==delete64 || family.starts_with("internal-msvcp-time-put-delete");}
}
