#pragma once
#include <string_view>

namespace x64arm::crt_port_io {
struct Entry {std::string_view name; unsigned arguments;};
inline constexpr Entry entries[]{
    {"_inp",1},{"_inpw",1},{"_inpd",1},{"_outp",2},{"_outpw",2},{"_outpd",2}
};
inline constexpr bool matches(std::string_view name){
    if(!name.starts_with("_in") && !name.starts_with("_out"))return false;
    for(const auto& entry:entries)if(entry.name==name)return true;
    return false;
}
}
