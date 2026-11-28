#pragma once
#include <string_view>

namespace x64arm::msvcp_container {
enum class Op { Init, Copy, Assign, Destroy, First, Orphan, Swap, EmptyAssign, EmptyOrphan, EmptySwap };
struct Member {
    std::string_view x86,x64,routine;
    Op op;
    unsigned parameters;
};
inline constexpr Member members[]{
    {"??0_Container_base12@std@@QAE@XZ","??0_Container_base12@std@@QEAA@XZ","guest_container_init",Op::Init,0},
    {"??0_Container_base12@std@@QAE@ABU01@@Z","??0_Container_base12@std@@QEAA@AEBU01@@Z","guest_container_copy",Op::Copy,1},
    {"??4_Container_base12@std@@QAEAAU01@ABU01@@Z","??4_Container_base12@std@@QEAAAEAU01@AEBU01@@Z","guest_container_assign",Op::Assign,1},
    {"??1_Container_base12@std@@QAE@XZ","??1_Container_base12@std@@QEAA@XZ",{},Op::Destroy,0},
    {"?_Getpfirst@_Container_base12@std@@QBEPAPAU_Iterator_base12@2@XZ","?_Getpfirst@_Container_base12@std@@QEBAPEAPEAU_Iterator_base12@2@XZ","guest_container_first",Op::First,0},
    {"?_Orphan_all@_Container_base12@std@@QAEXXZ","?_Orphan_all@_Container_base12@std@@QEAAXXZ",{},Op::Orphan,0},
    {"?_Swap_all@_Container_base12@std@@QAEXAAU12@@Z","?_Swap_all@_Container_base12@std@@QEAAXAEAU12@@Z",{},Op::Swap,1},
    {"??4_Container_base0@std@@QAEAAU01@ABU01@@Z","??4_Container_base0@std@@QEAAAEAU01@AEBU01@@Z","guest_container_assign",Op::EmptyAssign,1},
    {"?_Orphan_all@_Container_base0@std@@QAEXXZ","?_Orphan_all@_Container_base0@std@@QEAAXXZ","guest_container_empty_orphan",Op::EmptyOrphan,0},
    {"?_Swap_all@_Container_base0@std@@QAEXAAU12@@Z","?_Swap_all@_Container_base0@std@@QEAAXAEAU12@@Z","guest_container_empty_swap",Op::EmptySwap,1}
};
inline bool provider(std::string_view module){
    return module=="msvcp100.dll" || module=="msvcp110.dll" || module=="msvcp120.dll" || module=="msvcp120_app.dll";
}
inline const Member* member(std::string_view symbol,bool x86){
    if(symbol.find("_Container_base")==symbol.npos)return nullptr;
    for(const auto& item:members)if((x86?item.x86:item.x64)==symbol)return &item;
    return nullptr;
}
}
