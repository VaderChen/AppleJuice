#pragma once
#include "msvcp_time_lifetime.hpp"
#include "msvcp_conversion_facets.hpp"

namespace x64arm::msvcp_facet_base {
inline constexpr std::string_view tables[]{"??_7facet@locale@std@@6B@","??_7_Facet_base@std@@6B@"};
inline constexpr std::string_view cleanup="internal-msvcp-registered-facets";
enum class Op {Base, Copy, Assign, BaseDestroy, Refs, Default, Destroy, Retain, Release, Category, Register, StaticRegister};
struct Entry {
    std::string_view x86,x64;
    Op op;
    unsigned first,last,args;
    bool stat{};
    std::string_view name(bool win32)const{return win32?x86:x64;}
};
inline constexpr Entry entries[]{
    {"??0_Facet_base@std@@QAE@XZ","??0_Facet_base@std@@QEAA@XZ",Op::Base,110,140,0},
    {"??0_Facet_base@std@@QAE@ABV01@@Z","??0_Facet_base@std@@QEAA@AEBV01@@Z",Op::Copy,110,140,1},
    {"??4_Facet_base@std@@QAEAAV01@ABV01@@Z","??4_Facet_base@std@@QEAAAEAV01@AEBV01@@Z",Op::Assign,110,140,1},
    {"??1_Facet_base@std@@UAE@XZ","??1_Facet_base@std@@UEAA@XZ",Op::BaseDestroy,110,140,0},
    {"??0facet@locale@std@@IAE@I@Z","??0facet@locale@std@@IEAA@_K@Z",Op::Refs,60,140,1},
    {"??_Ffacet@locale@std@@QAEXXZ","??_Ffacet@locale@std@@QEAAXXZ",Op::Default,60,140,0},
    {"??1facet@locale@std@@UAE@XZ","??1facet@locale@std@@UEAA@XZ",Op::Destroy,60,100,0},
    {"??1facet@locale@std@@MAE@XZ","??1facet@locale@std@@MEAA@XZ",Op::Destroy,110,140,0},
    {"?_Incref@facet@locale@std@@UAEXXZ","?_Incref@facet@locale@std@@UEAAXXZ",Op::Retain,110,140,0},
    {"?_Decref@facet@locale@std@@UAEPAV_Facet_base@3@XZ","?_Decref@facet@locale@std@@UEAAPEAV_Facet_base@3@XZ",Op::Release,110,140,0},
    {"?_Getcat@facet@locale@std@@SAIXZ","?_Getcat@facet@locale@std@@SA_KXZ",Op::Category,60,60,0,true},
    {"?_Getcat@facet@locale@std@@SAIPAPBV123@@Z","?_Getcat@facet@locale@std@@SA_KPEAPEBV123@@Z",Op::Category,70,80,1,true},
    {"?_Getcat@facet@locale@std@@SAIPAPBV123@PBV23@@Z","?_Getcat@facet@locale@std@@SA_KPEAPEBV123@PEBV23@@Z",Op::Category,90,140,2,true},
    {"?_Register@facet@locale@std@@QAEXXZ","?_Register@facet@locale@std@@QEAAXXZ",Op::Register,70,80,0},
    {"?facet_Register@facet@locale@std@@CAXPAV123@@Z","?facet_Register@facet@locale@std@@CAXPEAV123@@Z",Op::StaticRegister,80,80,1,true}
};
inline unsigned row(unsigned ver){return ver==140?8:ver==120?7:ver==110?6:ver==100?5:ver==90?4:ver==80?3:ver==71?2:ver==70?1:0;}
inline bool owning(unsigned version){return version<=80 || version>=110;}
inline constexpr unsigned table_offset(unsigned which,unsigned p){return msvcp_conversion_facets::table_offset(msvcp_legacy_cvt::Kind::Wide,0)+11*8+which*4*8+p;}
inline const Entry* find(unsigned ver,std::string_view name,bool win32){
    if(!ver || (!win32 && (ver==70 || ver==71)) || (name.find("facet@locale@")==name.npos && name.find("_Facet_base@std@@")==name.npos))return nullptr;
    for(const auto& e:entries)if(ver>=e.first && ver<=e.last && name==e.name(win32))return &e;
    return nullptr;
}
inline std::string routine(unsigned ver,Op op){
    constexpr std::string_view names[]{"facet_base_ctor","facet_base_copy","facet_base_assign","facet_base_destroy",
        "facet_construct","facet_default","facet_destroy","facet_retain32","facet_release32","facet_category"};
    if(op==Op::Register || op==Op::StaticRegister)return {};
    auto name=std::string(names[static_cast<unsigned>(op)]);
    if(op==Op::Category || op==Op::Assign || op==Op::Retain || op==Op::Release)return name;
    return name+"_"+std::to_string(row(ver));
}
}
