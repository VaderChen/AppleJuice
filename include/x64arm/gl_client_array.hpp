#pragma once
#include <array>

namespace x64arm {
// 頂點、法線、主色、紋理座標、邊旗標、色彩索引、霧座標及次色。
inline constexpr unsigned gl_fixed_texture_units=8,gl_texture0=0x84c0;
inline constexpr unsigned gl_fog_coord_array=6,gl_secondary_color_array=7,gl_extra_texture_array=8;
inline constexpr unsigned gl_client_array_count=gl_extra_texture_array+gl_fixed_texture_units-1;

constexpr unsigned gl_texture_array(unsigned unit){return unit?gl_extra_texture_array+unit-1:3;}
constexpr unsigned gl_array_texture_unit(unsigned index){return index>=gl_extra_texture_array?index-gl_extra_texture_array+1:0;}
inline constexpr auto gl_fixed_draw_arrays=[]{
    std::array<unsigned,6+gl_fixed_texture_units-1> indices{0,1,2,3,gl_fog_coord_array,gl_secondary_color_array};
    for(unsigned unit=1;unit<gl_fixed_texture_units;++unit)indices[5+unit]=gl_texture_array(unit);
    return indices;
}();
}
