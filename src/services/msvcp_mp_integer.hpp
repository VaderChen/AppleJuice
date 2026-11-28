#pragma once
#include <string_view>

namespace x64arm::msvcp_mp_integer {
using std::string_view;
struct Entry {
    string_view tr1_x86,tr1_x64,std_x86,std_x64,routine;
    unsigned arguments,wide;
    string_view name(bool tr1,bool x86)const{
        if(tr1)return x86?tr1_x86:tr1_x64;
        return x86?std_x86:std_x64;
    }
};
#define MP_ENTRY(op, result, tail, routine, count, mask) \
    {"?_MP_" op "@tr1@std@@YA" result "QA_K" tail "@Z","?_MP_" op "@tr1@std@@YA" result "QEA_K" tail "@Z", \
     "?_MP_" op "@std@@YA" result "QA_K" tail "@Z","?_MP_" op "@std@@YA" result "QEA_K" tail "@Z",routine,count,mask}
inline constexpr Entry entries[]{
    MP_ENTRY("Add","X","_K","mp_add",2,2),
    MP_ENTRY("Get","_K","","mp_get",1,0),
    MP_ENTRY("Mul","X","_K1","mp_mul",3,6),
    MP_ENTRY("Rem","X","_K","mp_rem",2,2)
};
#undef MP_ENTRY
struct Provider {
    string_view dll;
    bool tr1,legacy;
    constexpr string_view random_device() const {
        return tr1?"?_Random_device@tr1@std@@YAIXZ":"?_Random_device@std@@YAIXZ";
    }
    constexpr string_view gamma(unsigned precision) const {
        constexpr string_view names[][3]{
            {"?_XLgamma@std@@YAMM@Z","?_XLgamma@std@@YANN@Z","?_XLgamma@std@@YAOO@Z"},
            {"?_XLgamma@tr1@std@@YAMM@Z","?_XLgamma@tr1@std@@YANN@Z","?_XLgamma@tr1@std@@YAOO@Z"}
        };
        return names[tr1][precision];
    }
    constexpr string_view rng_abort(bool x86) const {
        if(tr1)return x86?"?_Rng_abort@tr1@std@@YAXPBD@Z":"?_Rng_abort@tr1@std@@YAXPEBD@Z";
        return x86?"?_Rng_abort@std@@YAXPBD@Z":"?_Rng_abort@std@@YAXPEBD@Z";
    }
};
inline constexpr Provider providers[]{
    {"msvcp90.dll",true,true},{"msvcp100.dll",true,true},
    {"msvcp110.dll",false,true},{"msvcp120.dll",false,true},{"msvcp120_app.dll",false,true},
    {"msvcp140.dll",false,false},{"msvcp_win.dll",false,false}
};
struct Gamma {
    string_view routine;
    bool legacy;
};
constexpr Gamma gamma_binding(string_view module,string_view symbol){
    for(const auto& p:providers)if(p.dll==module){
        for(unsigned i=0;i<3;++i)if(p.gamma(i)==symbol){
            if(p.legacy)return {i?"random_lgamma":"random_lgammaf",true};
            return {i?"lgamma":"lgammaf",false};
        }
    }
    return {};
}
inline string_view routine(string_view dll,string_view symbol,bool x86){
    for(const auto& p:providers)if(p.dll==dll)
        for(const auto& e:entries)if(e.name(p.tr1,x86)==symbol)
            return p.legacy && e.routine=="mp_add"?"mp_add_legacy":e.routine;
    return {};
}
}
