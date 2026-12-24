#pragma once
#include "msvcp_facet_base.hpp"
#include "msvcp_legacy_codecvt_wide.hpp"
#include "msvcp_classic_locale.hpp"
#include "msvcp_ctype_lifetime.hpp"
#include "msvcp_time_lifetime.hpp"
#include "msvcp_numeric_lifetime.hpp"
#include "msvcp_collate.hpp"
#include "msvcp_conversion_facets.hpp"
#include "msvcp_basic_ios_exports.hpp"
#include <algorithm>

namespace x64arm::msvcp_numpunct {
enum class Op {Construct,Info,Named,Closure,Destroy,Init,Category};
struct Lifetime {std::string_view x86,x64; Op op; unsigned first,last,kind,params;};
#define PUNCT_LIFE(M,T,K,A,B,O,V,W,P) {M "?$numpunct@" T "@std@@" A,M "?$numpunct@" T "@std@@" B,Op::O,V,W,K,P}
#define PUNCT_LIVES(T,K) \
    PUNCT_LIFE("??0",T,K,"QAE@I@Z","QEAA@_K@Z",Construct,60,90,1), \
    PUNCT_LIFE("??0",T,K,"QAE@ABV_Locinfo@1@I@Z","QEAA@AEBV_Locinfo@1@_K@Z",Info,60,80,2), \
    PUNCT_LIFE("??0",T,K,"QAE@ABV_Locinfo@1@I_N@Z","QEAA@AEBV_Locinfo@1@_K_N@Z",Info,90,90,3), \
    PUNCT_LIFE("??0",T,K,"IAE@PBDI@Z","IEAA@PEBD_K@Z",Named,80,80,2), \
    PUNCT_LIFE("??0",T,K,"IAE@PBDI_N@Z","IEAA@PEBD_K_N@Z",Named,90,90,3), \
    PUNCT_LIFE("??_F",T,K,"QAEXXZ","QEAAXXZ",Closure,60,90,0), \
    PUNCT_LIFE("??1",T,K,"UAE@XZ","UEAA@XZ",Destroy,60,60,0), \
    PUNCT_LIFE("??1",T,K,"MAE@XZ","MEAA@XZ",Destroy,70,90,0), \
    PUNCT_LIFE("?_Init@",T,K,"IAEXABV_Locinfo@2@@Z","IEAAXAEBV_Locinfo@2@@Z",Init,60,80,1), \
    PUNCT_LIFE("?_Init@",T,K,"IAEXABV_Locinfo@2@_N@Z","IEAAXAEBV_Locinfo@2@_N@Z",Init,90,90,2), \
    PUNCT_LIFE("?_Getcat@",T,K,"SAIXZ","SA_KXZ",Category,60,60,0), \
    PUNCT_LIFE("?_Getcat@",T,K,"SAIPAPBVfacet@locale@2@@Z","SA_KPEAPEBVfacet@locale@2@@Z",Category,70,80,1), \
    PUNCT_LIFE("?_Getcat@",T,K,"SAIPAPBVfacet@locale@2@PBV42@@Z","SA_KPEAPEBVfacet@locale@2@PEBV42@@Z",Category,90,90,2)
inline constexpr Lifetime lifetime[]{PUNCT_LIVES("D",0),PUNCT_LIVES("G",1),PUNCT_LIVES("_W",2)};
#undef PUNCT_LIVES
#undef PUNCT_LIFE
inline constexpr bool supports(const Lifetime& e,unsigned ver,bool win32){
    return ver>=e.first && ver<=e.last && !(ver==60 && e.kind==2) && (win32 || (ver!=70 && ver!=71));
}
inline const Lifetime* binding(std::string_view symbol,bool win32){
    if(symbol.find("?$numpunct@")==symbol.npos)return nullptr;
    for(const auto& e:lifetime)if((win32?e.x86:e.x64)==symbol)return &e;
    return nullptr;
}
inline constexpr std::string_view delete32="internal-msvcp-numpunct-delete32",delete64="internal-msvcp-numpunct-delete64";
inline bool deleting(std::string_view family){return family==delete32 || family==delete64;}
inline constexpr std::array<std::string_view,3> vtables{"??_7?$numpunct@D@std@@6B@","??_7?$numpunct@G@std@@6B@","??_7?$numpunct@_W@std@@6B@"};
inline constexpr unsigned slots=6;
}

namespace x64arm::msvcp_legacy_ios {
inline constexpr std::string_view table="??_7ios_base@std@@6B@";
inline constexpr std::string_view deleters[]={"internal-msvcp-ios-delete32","internal-msvcp-ios-delete64"};
}

namespace x64arm::msvcp_facet_tables {
inline constexpr unsigned punct_area=msvcp_time_lifetime::table_area-3*(msvcp_numpunct::slots+1)*8;
inline constexpr unsigned conversion_area=punct_area-4*9*8;
inline constexpr unsigned classic_area=conversion_area-2*8;
inline constexpr unsigned table_area=classic_area-4*16*8;
inline constexpr unsigned legacy_ios_area=table_area-2*8;
inline constexpr unsigned basic_ios_area=legacy_ios_area-3*4*8;
struct LocaleTable {
    std::string_view vc12,vc14;
    unsigned slots;
    constexpr std::string_view symbol(unsigned version)const{return version==120?vc12:vc14;}
};
inline constexpr LocaleTable modern_locale_tables[]{
    {"??_7?$codecvt@DDH@std@@6B@","??_7?$codecvt@DDU_Mbstatet@@@std@@6B@",10},
    {"??_7?$codecvt@GDH@std@@6B@","??_7?$codecvt@GDU_Mbstatet@@@std@@6B@",10},
    {"??_7?$codecvt@_WDH@std@@6B@","??_7?$codecvt@_WDU_Mbstatet@@@std@@6B@",10},
    {{},"??_7?$codecvt@_SDU_Mbstatet@@@std@@6B@",10},
    {{},"??_7?$codecvt@_UDU_Mbstatet@@@std@@6B@",10},
    {"??_7codecvt_base@std@@6B@","??_7codecvt_base@std@@6B@",6},
    {msvcp_classic::vtable,msvcp_classic::vtable,3},
};
// 此頁前段是 VC10／VC11 的 codecvt 與 VC11 起各版共有的 facet 基底；VC12／VC14 自有的表接在其後，不可重疊。
inline constexpr unsigned modern_locale_area=msvcp_facet_base::table_offset(std::size(msvcp_facet_base::tables),0);
inline constexpr unsigned modern_locale_stride=11*8;
static_assert(modern_locale_area+std::size(modern_locale_tables)*modern_locale_stride<=12288);
template<unsigned Version,std::size_t N> inline constexpr auto with_basic_ios(std::array<std::string_view,N> old){
    constexpr auto count=msvcp_basic_ios::count(Version);
    std::array<std::string_view,N+count> result{};
    std::copy_n(msvcp_basic_ios::tables.begin(),count,std::copy(old.begin(),old.end(),result.begin()));
    return result;
}
template<std::size_t N> inline constexpr auto with_ctype(std::array<std::string_view,N> old){
    std::array<std::string_view,N+4> result{};
    std::copy(msvcp_ctype_lifetime::tables.begin(),msvcp_ctype_lifetime::tables.end(),std::copy(old.begin(),old.end(),result.begin()));
    return result;
}
template<unsigned Version> inline constexpr auto legacy(){
    constexpr auto old=msvcp_time_lifetime::own_tables(Version==60?"msvcp60.dll":"msvcp90.dll");
    constexpr unsigned punctuation=Version==60?2:3;
    std::array<std::string_view,old.size()+punctuation+msvcp_legacy_cvt::kind_count(Version)+(Version>=80)+1> result{};
    std::copy(old.begin(),old.end(),result.begin());
    auto end=std::copy_n(msvcp_numpunct::vtables.begin(),punctuation,result.begin()+old.size());
    std::copy_n(msvcp_legacy_cvt::tables.begin(),msvcp_legacy_cvt::kind_count(Version),end);
    if constexpr(Version>=80)result[result.size()-2]=msvcp_classic::vtable;
    result.back()=msvcp_legacy_ios::table;
    if constexpr(Version==60){
        std::array<std::string_view,result.size()+3> full{};
        std::copy_n(msvcp_ctype_lifetime::tables.begin(),3,std::copy(result.begin(),result.end(),full.begin()));
        return with_basic_ios<60>(full);
    }else return with_basic_ios<Version>(with_ctype(result));
}
inline constexpr auto vc10=[]{
    constexpr auto old=with_ctype(msvcp_time_lifetime::owned_time_tables);
    std::array<std::string_view,old.size()+1> result{};
    std::copy(old.begin(),old.end(),result.begin());
    result.back()=msvcp_legacy_ios::table;
    return with_basic_ios<100>(result);
}();
inline constexpr auto vc6=legacy<60>();
inline constexpr auto vc7=legacy<70>();
inline constexpr auto vc8=legacy<80>();
template<unsigned Version,std::size_t N> constexpr auto with_numeric(std::array<std::string_view,N> old){
    constexpr auto count=msvcp_numeric_lifetime::types(Version);
    std::array<std::string_view,N+count> out{};
    std::copy_n(msvcp_numeric_lifetime::vtables.begin(),count,std::copy(old.begin(),old.end(),out.begin()));
    return out;
}
inline constexpr unsigned collate_area=basic_ios_area-3*5*8;
template<unsigned Version,std::size_t N> constexpr auto with_collate(std::array<std::string_view,N> old){
    constexpr unsigned count=Version==60?2:3;
    std::array<std::string_view,N+count> out{};
    std::copy_n(msvcp_collate::tables.begin(),count,std::copy(old.begin(),old.end(),out.begin()));
    return out;
}
inline constexpr auto numeric6=with_collate<60>(with_numeric<60>(vc6));
inline constexpr auto numeric7=with_collate<70>(with_numeric<70>(vc7));
inline constexpr auto numeric8=with_collate<80>(with_numeric<80>(vc8));
inline constexpr auto numeric10=with_numeric<100>(vc10);
template<unsigned First> constexpr auto with_codecvt(){
    constexpr auto& tables=msvcp_legacy_cvt::tables;
    std::array<std::string_view,numeric10.size()+tables.size()-First+1> out{};
    std::copy(tables.begin()+First,tables.end(),std::copy(numeric10.begin(),numeric10.end(),out.begin()));
    out.back()=msvcp_classic::vtable;
    return out;
}
inline constexpr auto conversion10=with_codecvt<2>();
template<unsigned Count,std::size_t N> constexpr auto with_facet_base(const std::array<std::string_view,N>& old){
    std::array<std::string_view,N+Count> out{};
    std::copy_n(msvcp_facet_base::tables,Count,std::copy(old.begin(),old.end(),out.begin()));
    return out;
}
inline constexpr auto conversion11=with_facet_base<2>(with_codecvt<0>());
template<unsigned Version> constexpr auto modern_facet(){
    constexpr auto common=with_facet_base<2>(vc10);
    constexpr auto count=std::ranges::count_if(modern_locale_tables,[](const auto& entry){return !entry.symbol(Version).empty();});
    std::array<std::string_view,common.size()+count> result{};
    auto next=std::copy(common.begin(),common.end(),result.begin());
    for(const auto& entry:modern_locale_tables)if(const auto symbol=entry.symbol(Version);!symbol.empty())*next++=symbol;
    return result;
}
inline constexpr auto facet12=modern_facet<120>();
inline constexpr auto facet14=modern_facet<140>();
inline constexpr auto facet6=with_facet_base<1>(numeric6);
inline constexpr auto facet7=with_facet_base<1>(numeric7);
inline constexpr auto facet8=with_facet_base<1>(numeric8);
inline std::span<const std::string_view> own_tables(std::string_view dll){
    const auto ver=msvcp_detail::stream_version(dll);
    if(ver==100)return conversion10;
    if(ver==110)return conversion11;
    if(dll=="msvcp120.dll")return facet12;
    if(dll=="msvcp140.dll")return facet14;
    if(ver==60)return facet6;
    if(ver==70 || ver==71)return facet7;
    if(ver==80)return facet8;
    if(ver==90)return numeric8;
    if(dll=="msvcp_win.dll"){
        static constexpr std::array system{msvcp_time_lifetime::vtables.back(),msvcp_time_lifetime::base_table};
        return system;
    }
    return msvcp_time_lifetime::own_tables(dll);
}
inline unsigned table_offset(std::string_view symbol,unsigned p,std::string_view dll={}){
    if(dll=="msvcp120.dll" || dll=="msvcp140.dll"){
        const auto version=msvcp_detail::stream_version(dll);
        for(unsigned i=0;i<std::size(modern_locale_tables);++i)
            if(symbol==modern_locale_tables[i].symbol(version))return modern_locale_area+i*modern_locale_stride+p;
    }
    for(unsigned i=0;i<2;++i)if(symbol==msvcp_facet_base::tables[i])return msvcp_facet_base::table_offset(i,p);
    if(symbol==msvcp_time_lifetime::base_table)return collate_area-4*8+p;
    const auto& collate=msvcp_collate::tables;
    if(const auto it=std::ranges::find(collate,symbol);it!=collate.end())return collate_area+static_cast<unsigned>(it-collate.begin())*5*8+p;
    const auto& numeric=msvcp_numeric_lifetime::vtables;
    if(const auto it=std::ranges::find(numeric,symbol);it!=numeric.end())return msvcp_numeric_lifetime::offset(static_cast<unsigned>(it-numeric.begin()),p);
    const auto& typed=msvcp_basic_ios::tables;
    if(const auto it=std::ranges::find(typed,symbol);it!=typed.end())return basic_ios_area+static_cast<unsigned>(it-typed.begin())*4*8+p;
    if(symbol==msvcp_legacy_ios::table)return legacy_ios_area+p;
    if(symbol==msvcp_classic::vtable)return classic_area+p;
    const auto& ctype=msvcp_ctype_lifetime::tables;
    if(const auto it=std::ranges::find(ctype,symbol);it!=ctype.end())return table_area+static_cast<unsigned>(it-ctype.begin())*16*8+p;
    const auto& conversions=msvcp_legacy_cvt::tables;
    if(const auto it=std::find(conversions.begin(),conversions.end(),symbol);it!=conversions.end()){
        const unsigned kind=static_cast<unsigned>(it-conversions.begin());
        if(dll=="msvcp100.dll" || dll=="msvcp110.dll")
            return msvcp_conversion_facets::table_offset(static_cast<msvcp_legacy_cvt::Kind>(kind),p);
        return conversion_area+kind*9*8+p;
    }
    const auto& tables=msvcp_numpunct::vtables;
    if(const auto it=std::find(tables.begin(),tables.end(),symbol);it!=tables.end())
        return punct_area+static_cast<unsigned>(it-tables.begin())*(msvcp_numpunct::slots+1)*8+p;
    return msvcp_time_lifetime::table_offset(symbol,p);
}
}
