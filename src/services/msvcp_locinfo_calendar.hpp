#pragma once
#include <string_view>

namespace x64arm::msvcp_locinfo_calendar {
inline constexpr std::string_view date_order_member(bool x86){
    return x86?"?_Getdateorder@_Locinfo@std@@QBEHXZ":"?_Getdateorder@_Locinfo@std@@QEBAHXZ";
}
inline constexpr std::string_view date_order_free="?_Getdateorder@@YAHXZ";
inline bool date_order(std::string_view name,bool x86){
    return name=="_Getdateorder" || name==date_order_free || name==date_order_member(x86);
}
struct Entry {
    std::string_view x86,x64,crt;
    unsigned slot;
};
inline constexpr Entry entries[]{
    {"?_Getdays@_Locinfo@std@@QBEPBDXZ","?_Getdays@_Locinfo@std@@QEBAPEBDXZ","_Getdays",0},
    {"?_Getmonths@_Locinfo@std@@QBEPBDXZ","?_Getmonths@_Locinfo@std@@QEBAPEBDXZ","_Getmonths",1},
    {"?_W_Getdays@_Locinfo@std@@QBEPBGXZ","?_W_Getdays@_Locinfo@std@@QEBAPEBGXZ","_W_Getdays",2},
    {"?_W_Getmonths@_Locinfo@std@@QBEPBGXZ","?_W_Getmonths@_Locinfo@std@@QEBAPEBGXZ","_W_Getmonths",3}
};
inline const Entry* binding(std::string_view name,bool x86){
    if(name.find("@_Locinfo@")==name.npos)return nullptr;
    for(const auto& entry:entries)if((x86?entry.x86:entry.x64)==name)return &entry;
    return nullptr;
}
}
