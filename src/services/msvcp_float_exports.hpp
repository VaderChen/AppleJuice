#pragma once
#include "msvcp_lockit_exports.hpp"

namespace x64arm::msvcp_float {
using std::string_view;
constexpr auto image_address(bool x86){
    constexpr unsigned slot=46;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,slot);
}
enum class Operation { Classify, Normalize, Scale, Unscale, Truncate, Polynomial, WordAddress };
struct Entry {
    string_view plain,win32,win64,target;
    Operation op;
    unsigned arguments;
    constexpr string_view name(bool managed,bool x86) const {
        return managed?(x86?win32:win64):plain;
    }
};
#define PART(name,sig32,sig64,routine,op,count) {name,"?" name "@@YAF" sig32 "@Z","?" name "@@YAF" sig64 "@Z",routine,Operation::op,count}
inline constexpr Entry entries[]{
    PART("_Dtest","PAN","PEAN","_dtest",Classify,1),
    PART("_FDtest","PAM","PEAM","_fdtest",Classify,1),
    PART("_LDtest","PAO","PEAO","_dtest",Classify,1),
    PART("_Dnorm","PAG","PEAG","normalize64",Normalize,1),
    PART("_FDnorm","PAG","PEAG","normalize32",Normalize,1),
    PART("_Dscale","PANJ","PEANJ","scale64",Scale,2),
    PART("_FDscale","PAMJ","PEAMJ","scale32",Scale,2),
    PART("_LDscale","PAOJ","PEAOJ","scale64",Scale,2),
    PART("_Dunscale","PAFPAN","PEAFPEAN","unscale64",Unscale,2),
    PART("_FDunscale","PAFPAM","PEAFPEAM","unscale32",Unscale,2),
    PART("_LDunscale","PAFPAO","PEAFPEAO","unscale64",Unscale,2),
    {"_Dint","","","truncate64",Operation::Truncate,2},
    {"_FDint","","","truncate32",Operation::Truncate,2},
    {"_LDint","","","truncate64",Operation::Truncate,2},
    {"_FPlsw","","","low_word",Operation::WordAddress,1},
    {"_FPmsw","","","high_word32",Operation::WordAddress,1},
    {"_Plsw","","","low_word",Operation::WordAddress,1},
    {"_Pmsw","","","high_word64",Operation::WordAddress,1},
    {"_LPlsw","","","low_word",Operation::WordAddress,1},
    {"_LPmsw","","","high_word64",Operation::WordAddress,1},
    {"_Poly","?_Poly@@YANNPBNH@Z","?_Poly@@YANNPEBNH@Z","stl_polynomial",Operation::Polynomial,3},
    {"_LPoly","?_LPoly@@YAOOPBOH@Z","?_LPoly@@YAOOPEBOH@Z","stl_polynomial",Operation::Polynomial,3},
};
#undef PART
inline constexpr bool provides(const msvcp_lockit::Module& m,Operation op){
    if(m.managed && m.version!=80)return false;
    switch(op){
    case Operation::Classify:return true;
    case Operation::Unscale:return m.version==80 || m.version==110 || m.version==120;
    case Operation::WordAddress:return !m.managed && m.version==120;
    case Operation::Truncate:return m.version==110 || m.version==120;
    default:return m.version<=120;
    }
}
inline const Entry* find(string_view symbol){
    if(symbol.starts_with('?'))symbol.remove_prefix(1);
    if(!symbol.starts_with("_D") && !symbol.starts_with("_FD") && !symbol.starts_with("_LD") &&
       !symbol.starts_with("_P") && !symbol.starts_with("_FP") && !symbol.starts_with("_LP"))return nullptr;
    const auto name=symbol.substr(0,symbol.find('@'));
    for(const auto& entry:entries)if(name==entry.plain)return &entry;
    return nullptr;
}
}
