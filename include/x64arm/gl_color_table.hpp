#pragma once

#include "x64arm/gl_pixel_statistics.hpp"
#include <bit>
#include <span>

namespace x64arm {
inline constexpr unsigned gl_color_matrix_mode=0x1800,gl_color_matrix=0x80b1;
inline constexpr unsigned gl_color_matrix_depth=0x80b2,gl_max_color_matrix_depth=0x80b3;
inline constexpr unsigned gl_post_matrix_scale=0x80b4,gl_post_matrix_bias=0x80b8;
inline constexpr unsigned gl_transpose_color_matrix=0x84e6,gl_color_matrix_stack_limit=4;
inline constexpr unsigned gl_color_table=0x80d0,gl_proxy_color_table=0x80d3;
inline constexpr unsigned gl_color_table_scale=0x80d6,gl_color_table_bias=0x80d7;
inline constexpr unsigned gl_color_table_format=0x80d8,gl_color_table_width=0x80d9;
inline constexpr unsigned gl_color_table_red_size=0x80da,gl_color_table_luminance_size=0x80de;
inline constexpr unsigned gl_color_table_intensity_size=0x80df,gl_color_table_limit=4096;

constexpr bool gl_regular_color_table(unsigned target){return target>=gl_color_table && target<gl_proxy_color_table;}
constexpr bool gl_proxy_color_table_target(unsigned target){return target>=gl_proxy_color_table && target<gl_color_table_scale;}

constexpr unsigned gl_color_table_base(unsigned internal,bool sgi){
    if(internal>=1 && internal<=4){
        constexpr std::array<unsigned,4> bases{0x1909,0x190a,0x1907,0x1908};
        return sgi?0:bases[internal-1];
    }
    if(internal>=0x8049 && internal<=0x804d)return 0x8049;
    if(sgi && (internal>=0x8800 || internal==0x2a10))return 0;
    return gl_statistics_base_format(internal);
}

constexpr unsigned gl_color_table_definition_error(unsigned internal,std::int32_t width,bool proxy,bool sgi){
    if(!gl_color_table_base(internal,sgi))return 0x500;
    if(width<0 || (width && !std::has_single_bit(static_cast<unsigned>(width))))return 0x501;
    if(!proxy && static_cast<unsigned>(width)>gl_color_table_limit)return 0x8031;
    return 0;
}

constexpr unsigned gl_color_table_parameter_count(unsigned pname){
    if(pname==gl_color_table_scale || pname==gl_color_table_bias)return 4;
    return pname>=gl_color_table_format && pname<=gl_color_table_intensity_size?1U:0U;
}

constexpr unsigned gl_color_table_lookup_mask(unsigned base){
    if(base==0x8049)return 15;
    if(base==0x1909)return 7;
    if(base==0x190a)return 15;
    return gl_statistics_channel_mask(base);
}

constexpr unsigned gl_color_table_bits(unsigned base,unsigned pname){
    if(pname==gl_color_table_intensity_size)return base==0x8049?32U:0U;
    const bool luminance=base==0x1909 || base==0x190a;
    if(pname==gl_color_table_luminance_size)return luminance?32U:0U;
    if(pname<gl_color_table_red_size || pname>=gl_color_table_luminance_size)return 0;
    if(luminance && pname!=gl_color_table_red_size+3)return 0;
    return gl_statistics_channel_mask(base)&(1U<<(pname-gl_color_table_red_size))?32U:0U;
}

constexpr std::array<float,4> gl_color_table_entry(std::array<float,4> rgba,unsigned base,
                                                  const std::array<float,4>& scale,const std::array<float,4>& bias){
    std::array<float,4> entry{};
    const auto mask=base==0x8049?1U:gl_statistics_channel_mask(base);
    for(unsigned channel=0;channel<entry.size();++channel){
        if(!(mask&(1U<<channel)))continue;
        const float value=rgba[channel]*scale[channel]+bias[channel];
        entry[channel]=value>0.F?std::min(value,1.F):0.F;
    }
    return entry;
}

constexpr void gl_color_table_lookup(std::array<float,4>& rgba,unsigned base,std::span<const float> entries){
    const auto width=static_cast<unsigned>(entries.size()/4);
    if(!width)return;
    const auto mask=gl_color_table_lookup_mask(base);
    for(unsigned channel=0;channel<rgba.size();++channel){
        if(!(mask&(1U<<channel)))continue;
        const bool single=base==0x8049 || ((base==0x1909 || base==0x190a) && channel<3);
        const auto index=gl_statistics_bin(rgba[channel],width);
        rgba[channel]=entries[4*index+(single?0U:channel)];
    }
}
}
