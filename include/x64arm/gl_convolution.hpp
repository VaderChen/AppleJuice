#pragma once

#include "x64arm/gl_color_table.hpp"

namespace x64arm {
inline constexpr unsigned gl_convolution_1d=0x8010,gl_convolution_2d=0x8011,gl_separable_2d=0x8012;
inline constexpr unsigned gl_convolution_border_mode=0x8013,gl_convolution_scale=0x8014,gl_convolution_bias=0x8015;
inline constexpr unsigned gl_convolution_reduce=0x8016,gl_convolution_format=0x8017;
inline constexpr unsigned gl_convolution_width=0x8018,gl_convolution_height=0x8019;
inline constexpr unsigned gl_max_convolution_width=0x801a,gl_max_convolution_height=0x801b;
inline constexpr unsigned gl_post_convolution_scale=0x801c,gl_post_convolution_bias=0x8020;
inline constexpr unsigned gl_convolution_ignore_border=0x8150,gl_convolution_constant_border=0x8151;
inline constexpr unsigned gl_convolution_replicate_border=0x8153,gl_convolution_border_color=0x8154;
inline constexpr unsigned gl_convolution_limit=32;

constexpr bool gl_convolution_target(unsigned target){return target>=gl_convolution_1d && target<=gl_separable_2d;}
constexpr bool gl_convolution_mode(unsigned mode){
    return mode==gl_convolution_reduce || mode==gl_convolution_ignore_border ||
        mode==gl_convolution_constant_border || mode==gl_convolution_replicate_border;
}
constexpr unsigned gl_convolution_parameter_count(unsigned pname){
    if(pname==gl_convolution_scale || pname==gl_convolution_bias || pname==gl_convolution_border_color)return 4;
    return pname==gl_convolution_border_mode || (pname>=gl_convolution_format && pname<=gl_max_convolution_height)?1U:0U;
}
constexpr bool gl_convolution_enum_parameter(unsigned pname){
    return pname==gl_convolution_border_mode || pname==gl_convolution_format;
}
constexpr bool gl_convolution_color_format(unsigned format){
    return format==0x1900 || gl_statistics_output_error(format,0x1406,false)==0;
}
struct GlConvolutionExtent {unsigned width,height;};
constexpr GlConvolutionExtent gl_convolution_extent(GlConvolutionExtent image,GlConvolutionExtent filter,unsigned mode){
    if(mode!=gl_convolution_reduce || !image.width || !image.height)return image;
    const auto reduced=[](unsigned source,unsigned kernel){return source>=kernel?source-kernel+1:0U;};
    return {reduced(image.width,filter.width),reduced(image.height,filter.height)};
}

using GlConvolutionColor=std::array<float,4>;
constexpr GlConvolutionColor gl_convolution_weights(GlConvolutionColor color,unsigned base){
    if(base==0x8049)return {color[0],color[0],color[0],color[0]};
    if(base==0x1909 || base==0x190a)color[1]=color[2]=color[0];
    return color;
}

constexpr GlConvolutionColor gl_convolved_color(std::span<const float> input,GlConvolutionExtent image,
                                                 std::span<const GlConvolutionColor> weights,GlConvolutionExtent filter,
                                                 unsigned mask,unsigned mode,const GlConvolutionColor& border,unsigned x,unsigned y){
    const auto sample=[&](int sx,int sy){
        const auto at=(static_cast<std::size_t>(sy)*image.width+static_cast<unsigned>(sx))*4;
        return GlConvolutionColor{input[at],input[at+1],input[at+2],input[at+3]};
    };
    if(!filter.width || !filter.height)return {};
    const int ix=static_cast<int>(x),iy=static_cast<int>(y);
    const auto last_x=static_cast<int>(image.width)-1,last_y=static_cast<int>(image.height)-1;
    const auto first_x=ix-(mode==gl_convolution_reduce?0:static_cast<int>(filter.width/2));
    const auto first_y=iy-(mode==gl_convolution_reduce?0:static_cast<int>(filter.height/2));
    const bool interior=first_x>=0 && first_y>=0 && first_x+static_cast<int>(filter.width)-1<=last_x &&
        first_y+static_cast<int>(filter.height)-1<=last_y;
    if(!interior && mode==gl_convolution_ignore_border)return sample(ix,iy);
    GlConvolutionColor result{};
    for(unsigned ky=0;ky<filter.height;++ky)for(unsigned kx=0;kx<filter.width;++kx){
        const auto sx=first_x+static_cast<int>(kx),sy=first_y+static_cast<int>(ky);
        const auto in=interior?sample(sx,sy):mode==gl_convolution_replicate_border?
            sample(std::clamp(sx,0,last_x),std::clamp(sy,0,last_y)):
            sx>=0 && sx<=last_x && sy>=0 && sy<=last_y?sample(sx,sy):border;
        const auto& tap=weights[ky*filter.width+kx];
        for(unsigned c=0;c<result.size();++c)result[c]+=in[c]*tap[c];
    }
    if(mask!=15){
        // REDUCE 對未卷積分量保留來源群組，其他模式對應濾波器中心。
        const auto original=sample(ix,iy);
        for(unsigned c=0;c<result.size();++c)if(!(mask&(1U<<c)))result[c]=original[c];
    }
    return result;
}
}
