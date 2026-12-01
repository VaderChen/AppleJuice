#pragma once
#include "x64arm/guest_callback.hpp"
#include <string_view>

namespace x64arm {
class GuestMemory;
struct RuntimeState;
namespace msvcp_tss {
inline constexpr std::string_view providers[]{"msvcp110.dll","msvcp120.dll","msvcp120_app.dll"};
struct Entry {std::string_view name;unsigned arguments;};
inline constexpr Entry entries[]{{"_Tss_create",2},{"_Tss_delete",1},{"_Tss_get",1},{"_Tss_set",2}};
inline bool provides(std::string_view dll,std::string_view name){
    if(!name.starts_with("_Tss_"))return false;
    for(auto provider:providers)if(provider==dll){
        for(const auto& entry:entries)if(entry.name==name)return true;
        break;
    }
    return false;
}
void append_destructors(bool x86,const RuntimeState&,GuestMemory&,std::vector<GuestCallback>&);
}
}
