#pragma once
#include <string>
#include <string_view>

namespace x64arm::msvcp_launch {
using std::string_view;
constexpr string_view table="??_7_Pad@std@@6B@";
constexpr bool owner(string_view dll){return dll=="msvcp110.dll" || dll=="msvcp120.dll";}
struct Entry {
    string_view x86,x64,routine;
    unsigned arguments; // Win32 的顯式參數個數，this 由 ECX 傳入。
    bool member;
};
constexpr Entry entries[]{
    {"??0_Pad@std@@QAE@XZ","??0_Pad@std@@QEAA@XZ","construct",0,true},
    {"??0_Pad@std@@QAE@ABV01@@Z","??0_Pad@std@@QEAA@AEBV01@@Z","copy",1,true},
    {"??4_Pad@std@@QAEAAV01@ABV01@@Z","??4_Pad@std@@QEAAAEAV01@AEBV01@@Z","assign",1,true},
    {"??1_Pad@std@@QAE@XZ","??1_Pad@std@@QEAA@XZ","destroy",0,true},
    {"?_Launch@_Pad@std@@QAEXPAU_Thrd_imp_t@@@Z","?_Launch@_Pad@std@@QEAAXPEAU_Thrd_imp_t@@@Z","launch",1,true},
    {"?_Release@_Pad@std@@QAEXXZ","?_Release@_Pad@std@@QEAAXXZ","release",0,true},
    {"_Do_call","_Do_call","invoke",1,false}
};
inline const Entry* find(string_view name){
    if(name!="_Do_call" && name.find("_Pad@std@@")==name.npos)return nullptr;
    for(const auto& e:entries)if(e.x86==name || e.x64==name)return &e;
    return nullptr;
}
inline std::string target(string_view dll,const Entry& e){
    if(e.routine=="invoke")return "stl_invoke";
    return "pad_"+std::string(e.routine)+(dll=="msvcp110.dll"?"110":"120");
}
constexpr string_view services[]{"_Cnd_init","_Mtx_init","_Mtx_lock","_Mtx_unlock","_Mtx_destroy",
    "_Cnd_destroy","_Thrd_start","_Cnd_wait","_Cnd_signal","?_Throw_C_error@std@@YAXH@Z"};
}
