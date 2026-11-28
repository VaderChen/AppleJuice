#pragma once
#include <string_view>

namespace x64arm::crt_x87 {
struct Entry {std::string_view name;unsigned stack_bytes;};
inline constexpr Entry entries[]{
#define X87_MEMORY(name,op,width,bytes) {#name,bytes},
#define X87_LEAF(name,op) {#name,0},
#define X87_REGISTER(name) {#name,0},
#include "crt_x87_operations.inc"
#undef X87_MEMORY
#undef X87_LEAF
#undef X87_REGISTER
};
inline constexpr std::string_view providers[]{"msvcrt.dll","msvcrt20.dll","msvcrt40.dll","msvcrtd.dll",
                                              "msvcr70.dll","msvcr71.dll","msvcr80.dll","msvcr90.dll"};
inline bool arithmetic(std::string_view name){
    if(!name.starts_with("_adj_") && !name.starts_with("_safe_f"))return false;
    for(const auto& entry:entries)if(entry.name==name)return true;
    return false;
}
}
