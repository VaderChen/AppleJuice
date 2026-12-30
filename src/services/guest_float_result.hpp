#pragma once
#include <bit>
#include <cstdint>
#include "x64arm/state.hpp"
#include "x64arm/x87_fp.hpp"
extern "C" {
#include "softfloat.h"
}
namespace x64arm {
// Windows 函式的 FLOAT 回傳值：x86 推入 x87 ST(0)，x64 放在 XMM0 低 32 位元。
inline void guest_float_result(GuestState& state,bool x86,float value){
    if(x86){
        const auto top=((state.x87_status>>11)+7U)&7U;
        const auto converted=f64_to_extF80({std::bit_cast<std::uint64_t>(static_cast<double>(value))});
        state.x87[top]={converted.signif,converted.signExp};
        state.x87_status=static_cast<std::uint16_t>((state.x87_status&~0x3800U)|(top<<11));
        state.x87_tag=static_cast<std::uint16_t>((state.x87_tag&~(3U<<(top*2)))|(x87_tag(state.x87[top])<<(top*2)));
    }else{
        const auto raw=std::bit_cast<std::uint32_t>(value);
        for(unsigned i=0;i<4;++i)state.xmm[0][i]=static_cast<std::uint8_t>(raw>>(8*i));
    }
}
}
