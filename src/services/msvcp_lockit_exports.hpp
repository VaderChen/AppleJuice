#pragma once
#include "x64arm/windows_address_layout.hpp"
#include <string>
#include <string_view>

namespace x64arm::msvcp_lockit {
inline constexpr std::size_t image_slot=30,image_slots=2;
static_assert(image_slot+image_slots<=windows_address_layout::original_private_code_slots);
inline constexpr auto image_address(bool x86){
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,image_slot);
}
struct Module {std::string_view name,group; unsigned version; bool managed;};
inline constexpr Module modules[]{
    {"msvcp60.dll","vc6",60,false},{"msvcp70.dll","vc7",70,false},{"msvcp71.dll","vc71",71,false},
    {"msvcp80.dll","vc8",80,false},{"msvcp90.dll","vc9",90,false},
    {"msvcm80.dll","vc8",80,true},{"msvcm90.dll","vc9",90,true},
    {"msvcp100.dll","modern",100,false},{"msvcp110.dll","modern",110,false},
    {"msvcp120.dll","modern",120,false},{"msvcp120_app.dll","modern",120,false},
    {"msvcp140.dll","modern",140,false},{"msvcp_win.dll","modern",140,false}
};
struct Entry {std::string_view win32,win64,routine; unsigned first,last; bool member;};
inline constexpr Entry entries[]{
    {"??0_Init_locks@std@@QAE@XZ","??0_Init_locks@std@@QEAA@XZ","init_construct",80,140,true},
    {"??1_Init_locks@std@@QAE@XZ","??1_Init_locks@std@@QEAA@XZ","init_destroy",80,140,true},
    {"??4_Init_locks@std@@QAEAAV01@ABV01@@Z","??4_Init_locks@std@@QEAAAEAV01@AEBV01@@Z","init_assign",80,140,true},
    {"?_Init_locks_ctor@_Init_locks@std@@CAXPAV12@@Z","?_Init_locks_ctor@_Init_locks@std@@CAXPEAV12@@Z","init_retain",80,140,false},
    {"?_Init_locks_dtor@_Init_locks@std@@CAXPAV12@@Z","?_Init_locks_dtor@_Init_locks@std@@CAXPEAV12@@Z","init_release",80,140,false},
    {"??0_Lockit@std@@QAE@XZ","??0_Lockit@std@@QEAA@XZ","construct",60,140,true},
    {"??0_Lockit@std@@QAE@H@Z","??0_Lockit@std@@QEAA@H@Z","construct_kind",70,140,true},
    {"??1_Lockit@std@@QAE@XZ","??1_Lockit@std@@QEAA@XZ","destroy",60,140,true},
    {"??4_Lockit@std@@QAEAAV01@ABV01@@Z","??4_Lockit@std@@QEAAAEAV01@AEBV01@@Z","assign",60,60,true},
    {"?_Lockit_ctor@_Lockit@std@@CAXPAV12@@Z","?_Lockit_ctor@_Lockit@std@@CAXPEAV12@@Z","default_object",80,140,false},
    {"?_Lockit_ctor@_Lockit@std@@CAXPAV12@H@Z","?_Lockit_ctor@_Lockit@std@@CAXPEAV12@H@Z","enter_object",80,140,false},
    {"?_Lockit_dtor@_Lockit@std@@CAXPAV12@@Z","?_Lockit_dtor@_Lockit@std@@CAXPEAV12@@Z","leave_object",80,140,false},
    {"?_Lockit_ctor@_Lockit@std@@SAXH@Z","?_Lockit_ctor@_Lockit@std@@SAXH@Z","enter",80,140,false},
    {"?_Lockit_dtor@_Lockit@std@@SAXH@Z","?_Lockit_dtor@_Lockit@std@@SAXH@Z","leave",80,140,false}
};
inline bool supports(const Module& m,const Entry& e,bool x86){
    return m.version>=e.first && m.version<=e.last && !(m.managed && e.member) && (x86 || (m.version!=70 && m.version!=71));
}
inline const Module* module(std::string_view name){
    for(const auto& m:modules)if(m.name==name)return &m;
    return nullptr;
}
inline std::string routine(const Module& m,const Entry& e){
    if(e.routine=="init_assign")return "guest_lockit_init_assign";
    return "guest_lockit_"+std::string(m.group)+"_"+std::string(e.routine);
}
}
