#pragma once

#include "x64arm/gl_color_table.hpp"

namespace x64arm {
inline constexpr unsigned gl_shared_texture_palette=0x81fb;
inline constexpr unsigned gl_texture_index_size=0x80ed;
inline constexpr unsigned gl_palette_limit=65536;

constexpr unsigned gl_palette_target(unsigned target){
    switch(target){
    case 0xde0:case 0x8063:return 0xde0;
    case 0xde1:case 0x8064:return 0xde1;
    case 0x806f:case 0x8070:return 0x806f;
    case 0x8513:case 0x851b:return 0x8513;
    case gl_shared_texture_palette:return gl_shared_texture_palette;
    default:return 0;
    }
}
constexpr bool gl_palette_proxy(unsigned target){
    const auto binding=gl_palette_target(target);
    return binding && binding!=target;
}
constexpr unsigned gl_palette_proxy_slot(unsigned target){
    return target==0x8063?1U:target==0x8070?2U:target==0x851b?3U:0U;
}
constexpr unsigned gl_index_bits(unsigned format){
    constexpr std::array bits{1U,2U,4U,8U,12U,16U};
    return format>=0x80e2 && format<=0x80e7?bits[format-0x80e2]:0U;
}
constexpr bool gl_index_input_type(unsigned type){return type>=0x1400 && type<=0x1405;}
constexpr unsigned gl_index_proxy_format(unsigned type){return type<=0x1401?0x80e5U:0x80e7U;}
constexpr unsigned gl_palette_subtable_count(unsigned width,unsigned start,unsigned count){
    return start<width?std::min(count,width-start):0U;
}
constexpr unsigned gl_palette_entry_index(unsigned index,unsigned width){return index&(width-1U);}
constexpr unsigned gl_palette_definition_error(unsigned internal,std::int32_t width,bool proxy){
    if(!gl_color_table_base(internal,false))return 0x500;
    if(width<=0 || !std::has_single_bit(static_cast<unsigned>(width)))return 0x501;
    return !proxy && static_cast<unsigned>(width)>gl_palette_limit?0x8031U:0U;
}
constexpr std::array<float,4> gl_palette_rgba(std::array<float,4> entry,unsigned base,bool sampling){
    const auto r=entry[0],a=entry[3];
    switch(base){
    case 0x1906:return {0,0,0,a};
    case 0x1909:return {r,sampling?r:0.F,sampling?r:0.F,1};
    case 0x190a:return {r,sampling?r:0.F,sampling?r:0.F,a};
    case 0x8049:return {r,sampling?r:0.F,sampling?r:0.F,sampling?r:1.F};
    case 0x1907:return {r,entry[1],entry[2],1};
    default:return entry;
    }
}
}
