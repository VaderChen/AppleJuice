#pragma once
#include "x64arm/windows_address_layout.hpp"
#include <array>
#include <string_view>

namespace x64arm::msvcp_classic {
inline constexpr unsigned image_slot=38;
static_assert(image_slot<windows_address_layout::private_code_slots);
inline constexpr auto image_address(bool win32){
    return windows_address_layout::private_code_address(win32?ExecutionMode::X86:ExecutionMode::X64,image_slot);
}
enum class Op { Current, Set, Init, InitRef, Classic, Cell, Find, Find60, IsClassic, Default, Empty, Tidy, Construct, NewTransparent, Closure, Destroy, DestroyBody, Copy, CopyBody, NewCopy, MakeAll, MakeExotic, MakeWide, MakeUnsignedShort };
struct Entry {
    Op op;
    std::string_view win32,win64;
    unsigned first,last,arguments;
    bool member,managed;
    std::string_view resident;
};
inline constexpr Entry copy_body{Op::CopyBody,"?_Locimp_ctor@_Locimp@locale@std@@CAXPAV123@ABV123@@Z","?_Locimp_ctor@_Locimp@locale@std@@CAXPEAV123@AEBV123@@Z",80,140,2,false,false,{}};
inline constexpr Entry entries[]{
    {Op::Copy,"??0_Locimp@locale@std@@AAE@ABV012@@Z","??0_Locimp@locale@std@@AEAA@AEBV012@@Z",70,140,1,true,false,{}},
    copy_body,
    {Op::NewCopy,"?_New_Locimp@_Locimp@locale@std@@CAPAV123@ABV123@@Z","?_New_Locimp@_Locimp@locale@std@@CAPEAV123@AEBV123@@Z",110,110,1,false,false,{}},
    {Op::Current,"?_Getgloballocale@locale@std@@CAPAV_Locimp@12@XZ","?_Getgloballocale@locale@std@@CAPEAV_Locimp@12@XZ",80,90,0,false,true,"locale_current"},
    {Op::Set,"?_Setgloballocale@locale@std@@CAXPAX@Z","?_Setgloballocale@locale@std@@CAXPEAX@Z",80,100,1,false,true,{}},
    {Op::Init,"?_Init@locale@std@@CAPAV_Locimp@12@XZ","?_Init@locale@std@@CAPEAV_Locimp@12@XZ",60,90,0,false,true,"locale_init"},
    {Op::InitRef,"?_Init@locale@std@@CAPAV_Locimp@12@_N@Z","?_Init@locale@std@@CAPEAV_Locimp@12@_N@Z",110,110,1,false,false,{}},
    {Op::Classic,"?classic@locale@std@@SAABV12@XZ","?classic@locale@std@@SAAEBV12@XZ",60,90,0,false,true,"locale_classic"},
    {Op::Cell,"?_Clocptr_func@_Locimp@locale@std@@CAAAPAV123@XZ","?_Clocptr_func@_Locimp@locale@std@@CAAEAPEAV123@XZ",80,90,0,false,true,"locale_classic_cell"},
    {Op::Find,"?_Getfacet@locale@std@@QBEPBVfacet@12@I@Z","?_Getfacet@locale@std@@QEBAPEBVfacet@12@_K@Z",70,90,1,true,false,"locale_find"},
    {Op::Find60,"?_Getfacet@locale@std@@QBEPBVfacet@12@I_N@Z","?_Getfacet@locale@std@@QEBAPEBVfacet@12@_K_N@Z",60,60,2,true,false,"locale_find"},
    {Op::IsClassic,"?_Iscloc@locale@std@@QBE_NXZ","?_Iscloc@locale@std@@QEBA_NXZ",60,60,0,true,false,{}},
    {Op::Default,"??0locale@std@@QAE@XZ","??0locale@std@@QEAA@XZ",60,90,0,true,false,{}},
    {Op::Empty,"?empty@locale@std@@SA?AV12@XZ","?empty@locale@std@@SA?AV12@XZ",60,140,1,false,true,{}},
    {Op::Tidy,"?_Tidy@locale@std@@CAXXZ","?_Tidy@locale@std@@CAXXZ",60,60,0,false,false,{}},
    {Op::Construct,"??0_Locimp@locale@std@@AAE@_N@Z","??0_Locimp@locale@std@@AEAA@_N@Z",80,90,1,true,false,{}},
    {Op::Closure,"??_F_Locimp@locale@std@@QAEXXZ","??_F_Locimp@locale@std@@QEAAXXZ",80,90,0,true,false,{}},
    {Op::Destroy,"??1_Locimp@locale@std@@MAE@XZ","??1_Locimp@locale@std@@MEAA@XZ",80,90,0,true,false,{}},
    {Op::DestroyBody,"?_Locimp_dtor@_Locimp@locale@std@@CAXPAV123@@Z","?_Locimp_dtor@_Locimp@locale@std@@CAXPEAV123@@Z",80,90,1,false,true,{}}
};
inline constexpr Entry modern_lifetime[]{
    {Op::Construct,"??0_Locimp@locale@std@@AAE@_N@Z","??0_Locimp@locale@std@@AEAA@_N@Z",120,140,1,true,false,{}},
    {Op::NewTransparent,"?_New_Locimp@_Locimp@locale@std@@CAPAV123@_N@Z","?_New_Locimp@_Locimp@locale@std@@CAPEAV123@_N@Z",120,140,1,false,false,{}},
    {Op::Destroy,"??1_Locimp@locale@std@@MAE@XZ","??1_Locimp@locale@std@@MEAA@XZ",120,140,0,true,false,{}},
    {Op::DestroyBody,"?_Locimp_dtor@_Locimp@locale@std@@CAXPAV123@@Z","?_Locimp_dtor@_Locimp@locale@std@@CAXPEAV123@@Z",120,140,1,false,true,{}}
};
inline constexpr Entry facet_builders[]{
    {Op::MakeAll,"?_Makeloc@_Locimp@locale@std@@CAPAV123@ABV_Locinfo@3@HPAV123@PBV23@@Z","?_Makeloc@_Locimp@locale@std@@CAPEAV123@AEBV_Locinfo@3@HPEAV123@PEBV23@@Z",120,140,4,false,false,{}},
    {Op::MakeExotic,"?_Makexloc@_Locimp@locale@std@@CAXABV_Locinfo@3@HPAV123@PBV23@@Z","?_Makexloc@_Locimp@locale@std@@CAXAEBV_Locinfo@3@HPEAV123@PEBV23@@Z",120,140,4,false,false,{}},
    {Op::MakeWide,"?_Makewloc@_Locimp@locale@std@@CAXABV_Locinfo@3@HPAV123@PBV23@@Z","?_Makewloc@_Locimp@locale@std@@CAXAEBV_Locinfo@3@HPEAV123@PEBV23@@Z",120,140,4,false,false,{}},
    {Op::MakeUnsignedShort,"?_Makeushloc@_Locimp@locale@std@@CAXABV_Locinfo@3@HPAV123@PBV23@@Z","?_Makeushloc@_Locimp@locale@std@@CAXAEBV_Locinfo@3@HPEAV123@PEBV23@@Z",120,140,4,false,false,{}}
};
inline constexpr std::array<std::string_view,2> classic_cell{"?_Clocptr@_Locimp@locale@std@@0PAV123@A","?_Clocptr@_Locimp@locale@std@@0PEAV123@EA"};
inline constexpr std::array<std::string_view,2> current_cell{"?_Global@_Locimp@locale@std@@0PAV123@A","?_Global@_Locimp@locale@std@@0PEAV123@EA"};
inline constexpr std::string_view vtable="??_7_Locimp@locale@std@@6B@";
inline constexpr std::string_view compact_default="internal-msvcp-locale-default";
inline constexpr std::string_view cleanup="internal-msvcp-locale-cleanup";
inline constexpr std::array<std::string_view,2> deletion{"internal-msvcp-locimp-delete32","internal-msvcp-locimp-delete64"};
inline constexpr const Entry* find(unsigned ver,std::string_view symbol,bool x86){
    if(ver<60 || ver>140 || !symbol.starts_with('?') || symbol.find("locale@std@@")==symbol.npos)return nullptr;
    for(const auto& entry:entries)
        if(entry.first<=ver && ver<=entry.last && symbol==(x86?entry.win32:entry.win64))return &entry;
    return nullptr;
}
inline constexpr const Entry* find_lifetime(unsigned ver,std::string_view symbol,bool x86){
    for(const auto& entry:modern_lifetime)
        if(entry.first<=ver && ver<=entry.last && symbol==(x86?entry.win32:entry.win64))return &entry;
    return nullptr;
}
inline constexpr const Entry* find_builder(unsigned ver,std::string_view symbol,bool x86){
    for(const auto& entry:facet_builders)
        if(entry.first<=ver && ver<=entry.last && symbol==(x86?entry.win32:entry.win64))return &entry;
    return nullptr;
}
inline constexpr const Entry* exported(unsigned ver,std::string_view symbol,bool x86){
    if(const auto* entry=find(ver,symbol,x86))return entry;
    if(const auto* entry=find_lifetime(ver,symbol,x86))return entry;
    return find_builder(ver,symbol,x86);
}
inline constexpr unsigned row(unsigned version){return version==60?0:version==70?1:version==71?2:version==80?3:version==90?4:version==100?5:6;}
}
