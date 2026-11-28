#pragma once
#include <string_view>
namespace x64arm::msvcp_time_get_order {
struct Entry {
    std::string_view x86,x64;
    bool vc6,dispatch;
};
#define MSVCP_TIME_ORDER(elem,method,access,result,vc6,dispatch) \
    {"?" method "@?$time_get@" elem "V?$istreambuf_iterator@" elem "U?$char_traits@" elem "@std@@@std@@@std@@" access "BE" result "XZ", \
     "?" method "@?$time_get@" elem "V?$istreambuf_iterator@" elem "U?$char_traits@" elem "@std@@@std@@@std@@" access "EBA" result "XZ",vc6,dispatch}
#define MSVCP_TIME_ORDER_PAIR(elem,result,vc6) \
    MSVCP_TIME_ORDER(elem,"date_order","Q",result,vc6,true), \
    MSVCP_TIME_ORDER(elem,"do_date_order","M",result,vc6,false)
inline constexpr Entry entries[]{
    MSVCP_TIME_ORDER_PAIR("D","H",true),MSVCP_TIME_ORDER_PAIR("G","H",true),
    MSVCP_TIME_ORDER_PAIR("D","?AW4dateorder@time_base@2@",false),
    MSVCP_TIME_ORDER_PAIR("G","?AW4dateorder@time_base@2@",false),
    MSVCP_TIME_ORDER_PAIR("_W","?AW4dateorder@time_base@2@",false)
};
#undef MSVCP_TIME_ORDER_PAIR
#undef MSVCP_TIME_ORDER
inline const Entry* binding(std::string_view name,bool x86){
    if(!name.starts_with("?date_order@") && !name.starts_with("?do_date_order@"))return nullptr;
    for(const auto& entry:entries)if((x86?entry.x86:entry.x64)==name)return &entry;
    return nullptr;
}
inline bool modern(std::string_view module){
    return module=="msvcp110.dll" || module=="msvcp120.dll" || module=="msvcp120_app.dll" ||
           module=="msvcp140.dll" || module=="msvcp_win.dll";
}
// VC11 起多了 AM／PM 字串指標，facet 的兩個參考計數方法亦成為虛擬函式。
inline constexpr unsigned modern_order_slot=5;
inline unsigned field(std::string_view module){return modern(module)?modern_order_slot:4U;}
inline unsigned virtual_slot(std::string_view module){return modern(module)?3U:1U;}
inline std::string_view routine(const Entry& entry,std::string_view module){
    if(entry.dispatch)return modern(module)?"guest_time_order_dispatch3":"guest_time_order_dispatch1";
    if(entry.vc6)return "guest_time_order_vc6";
    return modern(module)?"guest_time_order_read5":"guest_time_order_read4";
}
}
