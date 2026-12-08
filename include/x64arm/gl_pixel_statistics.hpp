#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>

namespace x64arm {
inline constexpr unsigned gl_histogram=0x8024,gl_proxy_histogram=0x8025,gl_histogram_width=0x8026;
inline constexpr unsigned gl_minmax=0x802e;

constexpr unsigned gl_statistics_base_format(unsigned format){
    if(format==0x1906 || (format>=0x803b && format<=0x803e) || format==0x8816 || format==0x881c)return 0x1906;
    if(format==0x1909 || (format>=0x803f && format<=0x8042) || format==0x8818 || format==0x881e)return 0x1909;
    if(format==0x190a || (format>=0x8043 && format<=0x8048) || format==0x8819 || format==0x881f)return 0x190a;
    if(format==0x1907 || format==0x2a10 || (format>=0x804e && format<=0x8054) ||
       format==0x8815 || format==0x881b || format==0x8c40 || format==0x8c41)return 0x1907;
    if(format==0x1908 || (format>=0x8055 && format<=0x805b) ||
       format==0x8814 || format==0x881a || format==0x8c42 || format==0x8c43)return 0x1908;
    return 0;
}

constexpr unsigned gl_statistics_channel_mask(unsigned base){
    switch(base){
    case 0x1906:return 8;
    case 0x1909:return 1;
    case 0x190a:return 9;
    case 0x1907:return 7;
    case 0x1908:return 15;
    default:return 0;
    }
}

constexpr unsigned gl_statistics_bin(float value,unsigned width){
    return width && value>0.F?static_cast<unsigned>(std::min(value,1.F)*static_cast<float>(width-1)+0.5F):0U;
}

constexpr unsigned gl_statistics_ext_query_mask(unsigned format){
    if(format>=0x1903 && format<=0x1906)return 1U<<(format-0x1903);
    if(format==0x1907)return 7;
    if(format==0x1908 || format==0x8000)return 15;
    if(format==0x1909)return 1;
    if(format==0x190a)return 9;
    return 0;
}

constexpr unsigned gl_statistics_output_error(unsigned format,unsigned type,bool ext){
    const bool ext_format=gl_statistics_ext_query_mask(format)!=0;
    const bool scalar=type>=0x1400 && type<=0x1406;
    if(ext)return ext_format && scalar?0U:0x500U;
    if(!ext_format && format!=0x80e0 && format!=0x80e1 && format!=0x8227)return 0x500;
    if(scalar || type==0x140b)return 0;
    switch(type){
    case 0x8032:case 0x8362:case 0x8363:case 0x8364:case 0x8c3b:
        return format==0x1907?0U:0x502U;
    case 0x8033:case 0x8034:case 0x8035:case 0x8036:case 0x8365:case 0x8366:case 0x8367:case 0x8368:
        return format==0x1908 || format==0x80e1?0U:0x502U;
    default:return 0x500;
    }
}

constexpr std::int32_t gl_histogram_fixed_parameter(unsigned pname,std::int32_t value){
    if(pname==0x8027)return value;
    const auto scaled=std::int64_t{value}*65536;
    return static_cast<std::int32_t>(std::clamp(scaled,std::int64_t{INT32_MIN},std::int64_t{INT32_MAX}));
}

template<class T>
constexpr std::array<T,4> gl_statistics_color(std::array<T,4> values,unsigned base,T missing_alpha){
    if(!(gl_statistics_channel_mask(base)&8))values[3]=missing_alpha;
    return values;
}

struct GlPixelExtrema {
    std::array<float,4> minimum,maximum;
    constexpr GlPixelExtrema(){reset();}
    constexpr void reset(unsigned mask=15){
        for(unsigned channel=0;channel<minimum.size();++channel){
            if(!(mask&(1U<<channel)))continue;
            minimum[channel]=std::numeric_limits<float>::max();
            maximum[channel]=std::numeric_limits<float>::lowest();
        }
    }
    constexpr void observe(const std::array<float,4>& rgba,unsigned mask){
        for(unsigned channel=0;channel<rgba.size();++channel){
            if(!(mask&(1U<<channel)))continue;
            minimum[channel]=std::min(minimum[channel],rgba[channel]);
            maximum[channel]=std::max(maximum[channel],rgba[channel]);
        }
    }
};
}
