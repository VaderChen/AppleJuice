#pragma once
#include <string_view>

namespace x64arm::ucrt_float {
struct Entry {
    std::string_view name, optional, routine;
    unsigned arguments, wide;
};
#define BOTH(name,routine,count,wide) {#name,"_o_" #name,#routine,count,wide}
#define BASE(name,routine,count,wide) {#name,{},#routine,count,wide}
inline constexpr Entry entries[]{
    BOTH(_d_int,ucrt_int64,2,0), BOTH(_fd_int,ucrt_int32,2,0), BOTH(_ld_int,ucrt_int64,2,0),
    BOTH(_dnorm,normalize64,1,0), BASE(_fdnorm,normalize32,1,0),
    BOTH(_dscale,scale64,2,0), BOTH(_fdscale,scale32,2,0), BOTH(_ldscale,scale64,2,0),
    BOTH(_dunscale,unscale64,2,0), BASE(_fdunscale,unscale32,2,0), BOTH(_ldunscale,unscale64,2,0),
    BOTH(_dpoly,ucrt_poly64,3,1), BOTH(_fdpoly,ucrt_poly32,3,0), BOTH(_ldpoly,ucrt_poly64,3,1),
    BASE(_dexp,ucrt_exp64,3,2), BOTH(_fdexp,ucrt_exp32,3,0), BOTH(_ldexp,ucrt_exp64,3,2),
    BOTH(_dlog,ucrt_log64,2,1), BOTH(_fdlog,ucrt_log32,2,0), BOTH(_ldlog,ucrt_log64,2,1),
    BOTH(_dsin,ucrt_sin64,2,1), BOTH(_fdsin,ucrt_sin32,2,0), BOTH(_ldsin,ucrt_sin64,2,1),
};
#undef BASE
#undef BOTH
inline const Entry* find(std::string_view symbol) {
    if(symbol.size()<5 || symbol.front()!='_')return nullptr;
    for(const auto& entry:entries)if(entry.name==symbol || entry.optional==symbol)return &entry;
    return nullptr;
}
}
