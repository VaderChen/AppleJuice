#pragma once
#include <string_view>

namespace x64arm::msvcp_locinfo_lifetime {
// VC10 起的 _Locinfo 內含 _Lockit 與 _Yarn，VC11 新增兩個寬字元名稱快取。
inline unsigned yarn_count(std::string_view module){return module=="msvcp100.dll"?4U:6U;}
inline bool wide_saved_name(std::string_view module){return module=="msvcp140.dll" || module=="msvcp_win.dll";}
struct Entry {
    std::string_view x86,x64;
    unsigned parameters; // 成員不含 this；靜態入口含明示的物件指標。
    bool is_static;
};
inline constexpr Entry entries[]{
    {"??0_Locinfo@std@@QAE@HPBD@Z","??0_Locinfo@std@@QEAA@HPEBD@Z",2,false},
    {"??0_Locinfo@std@@QAE@PBD@Z","??0_Locinfo@std@@QEAA@PEBD@Z",1,false},
    {"??1_Locinfo@std@@QAE@XZ","??1_Locinfo@std@@QEAA@XZ",0,false},
    {"??_F_Locinfo@std@@QAEXXZ","??_F_Locinfo@std@@QEAAXXZ",0,false},
    {"?_Addcats@_Locinfo@std@@QAEAAV12@HPBD@Z","?_Addcats@_Locinfo@std@@QEAAAEAV12@HPEBD@Z",2,false},
    {"?_Locinfo_Addcats@_Locinfo@std@@SAAAV12@PAV12@HPBD@Z","?_Locinfo_Addcats@_Locinfo@std@@SAAEAV12@PEAV12@HPEBD@Z",3,true},
    {"?_Locinfo_ctor@_Locinfo@std@@SAXPAV12@HPBD@Z","?_Locinfo_ctor@_Locinfo@std@@SAXPEAV12@HPEBD@Z",3,true},
    {"?_Locinfo_ctor@_Locinfo@std@@SAXPAV12@PBD@Z","?_Locinfo_ctor@_Locinfo@std@@SAXPEAV12@PEBD@Z",2,true},
    {"?_Locinfo_dtor@_Locinfo@std@@SAXPAV12@@Z","?_Locinfo_dtor@_Locinfo@std@@SAXPEAV12@@Z",1,true},
    {"?_Getname@_Locinfo@std@@QBEPBDXZ","?_Getname@_Locinfo@std@@QEBAPEBDXZ",0,false}
};
inline bool provider(std::string_view module){
    return module=="msvcp100.dll" || module=="msvcp110.dll" || module=="msvcp120.dll" ||
           module=="msvcp120_app.dll" || module=="msvcp140.dll" || module=="msvcp_win.dll";
}
inline const Entry* binding(std::string_view name,bool x86){
    if(name.find("_Locinfo@std@@")==name.npos)return nullptr;
    for(const auto& entry:entries)if(name==(x86?entry.x86:entry.x64))return &entry;
    return nullptr;
}
// VC6～VC9 以 basic_string 值回傳名稱。VC6 另有逐欄複製建構，VC9 可直接以 string 建構。
inline constexpr Entry legacy_name{
    "?_Getname@_Locinfo@std@@QBE?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@2@XZ",
    "?_Getname@_Locinfo@std@@QEBA?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@2@XZ",1,false};
inline constexpr Entry legacy_copy{"??0_Locinfo@std@@QAE@ABV01@@Z","??0_Locinfo@std@@QEAA@AEBV01@@Z",1,false};
inline constexpr Entry legacy_assign{"??4_Locinfo@std@@QAEAAV01@ABV01@@Z","??4_Locinfo@std@@QEAAAEAV01@AEBV01@@Z",1,false};
inline constexpr Entry legacy_string{
    "??0_Locinfo@std@@QAE@ABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@1@@Z",
    "??0_Locinfo@std@@QEAA@AEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@1@@Z",1,false};
inline constexpr Entry legacy_static_string{
    "?_Locinfo_ctor@_Locinfo@std@@SAXPAV12@ABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@2@@Z",
    "?_Locinfo_ctor@_Locinfo@std@@SAXPEAV12@AEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@2@@Z",2,true};
inline unsigned legacy_version(std::string_view dll){
    if(dll=="msvcp60.dll")return 60;
    if(dll=="msvcp70.dll")return 70;
    if(dll=="msvcp71.dll")return 71;
    if(dll=="msvcp80.dll" || dll=="msvcm80.dll")return 80;
    if(dll=="msvcp90.dll" || dll=="msvcm90.dll")return 90;
    return 0;
}
inline const Entry* legacy_binding(std::string_view module,std::string_view name,bool x86){
    if(name.find("_Locinfo@std@@")==name.npos)return nullptr;
    const auto version=legacy_version(module);
    if(!version || (!x86 && (version==70 || version==71)))return nullptr;
    const bool managed=module.starts_with("msvcm");
    const auto matches=[&](const Entry& e){return (x86?e.x86:e.x64)==name && (!managed || e.is_static);};
    if(matches(legacy_name))return &legacy_name;
    if(version==60 && matches(legacy_copy))return &legacy_copy;
    if(version==60 && matches(legacy_assign))return &legacy_assign;
    if(version==90 && matches(legacy_string))return &legacy_string;
    if(version==90 && matches(legacy_static_string))return &legacy_static_string;
    if(name.starts_with("?_Getname@"))return nullptr;
    for(const auto& entry:entries)if(matches(entry) && (!entry.is_static || version>=80))return &entry;
    return nullptr;
}
inline std::string_view resident(std::string_view module,std::string_view name,bool x86){
    if(!name.starts_with("?_Getname@_Locinfo@") || !provider(module) || !binding(name,x86))return {};
    return yarn_count(module)==4?"guest_locinfo_name4":"guest_locinfo_name6";
}
}
