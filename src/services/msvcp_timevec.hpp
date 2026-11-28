#pragma once
#include <string_view>

namespace x64arm::msvcp_timevec {
enum class Method { Adopt, Transfer, Destroy, Assign, Get, Default, Names, WideNames };
struct Entry {
    std::string_view x86,x64,resident;
    Method method;
    unsigned parameters; // 不含 this；回傳物件的隱藏指標也是一個參數。
};
inline constexpr Entry entries[]{
    {"??0_Timevec@std@@QAE@PAX@Z","??0_Timevec@std@@QEAA@PEAX@Z","guest_timevec_adopt",Method::Adopt,1},
    {"??0_Timevec@std@@QAE@ABV01@@Z","??0_Timevec@std@@QEAA@AEBV01@@Z",{},Method::Transfer,1},
    {"??1_Timevec@std@@QAE@XZ","??1_Timevec@std@@QEAA@XZ",{},Method::Destroy,0},
    {"??4_Timevec@std@@QAEAAV01@ABV01@@Z","??4_Timevec@std@@QEAAAEAV01@AEBV01@@Z",{},Method::Assign,1},
    {"?_Getptr@_Timevec@std@@QBEPAXXZ","?_Getptr@_Timevec@std@@QEBAPEAXXZ","guest_timevec_get",Method::Get,0},
    {"??_F_Timevec@std@@QAEXXZ","??_F_Timevec@std@@QEAAXXZ","guest_timevec_default",Method::Default,0},
    {"?_Gettnames@_Locinfo@std@@QBE?AV_Timevec@2@XZ","?_Gettnames@_Locinfo@std@@QEBA?AV_Timevec@2@XZ",{},Method::Names,1},
    {"?_W_Gettnames@_Locinfo@std@@QBE?AV_Timevec@2@XZ","?_W_Gettnames@_Locinfo@std@@QEBA?AV_Timevec@2@XZ",{},Method::WideNames,1}
};
inline const Entry* binding(std::string_view symbol,bool x86) {
    if(symbol.find("_Timevec@")==symbol.npos)return nullptr;
    for(const auto& entry:entries)if((x86?entry.x86:entry.x64)==symbol)return &entry;
    return nullptr;
}
}
