#pragma once
#include <array>
#include <cstdint>
#include <optional>

namespace x64arm {
inline constexpr unsigned wgl_sample_buffers=0x2041,wgl_samples=0x2042;
struct WglWindowFormats {
    static constexpr std::array sample_counts{2U,4U,8U};
    std::array<unsigned,sample_counts.size()+1> samples{1};
    unsigned count{1};
    bool metal{};

    WglWindowFormats(std::uint32_t mask,bool metal_backend):metal(metal_backend){
        if(metal)for(const auto sample:sample_counts)if(mask&(1U<<sample))samples[count++]=sample;
    }
    bool contains(unsigned format)const{return format!=0 && format<=count;}
};
// 傳統 PFD 與 ARB 查詢使用相同的實際 drawable 格式。
inline std::array<std::uint8_t,40> wgl_pixel_format(const WglWindowFormats& formats){
    std::array<std::uint8_t,40> p{};
    p[0]=40;p[2]=1;p[4]=0x25;p[9]=24;
    p[10]=p[12]=p[14]=p[16]=8;p[11]=16;p[13]=8;p[17]=24;
    p[23]=formats.metal?32:24;p[24]=8;
    // 累積緩衝：Metal 後端提供每分量 16 位元的 RGBA；宿主 OpenGL 後端畫在離屏 FBO，沒有累積緩衝。
    if(formats.metal){p[18]=64;p[19]=p[20]=p[21]=p[22]=16;}
    return p;
}
struct WglFormatAttribute {int value{};bool minimum{},ignored{},main_plane_only{};};
inline std::optional<WglFormatAttribute> wgl_format_attribute(const WglWindowFormats& formats,unsigned index,unsigned attribute){
    const auto p=wgl_pixel_format(formats);
    switch(attribute){
    case 0x2000:return WglFormatAttribute{static_cast<int>(formats.count),false,true,true};
    case 0x2001:return WglFormatAttribute{1,false,false,true};
    case 0x2002:case 0x2004:case 0x2005:case 0x2006:return WglFormatAttribute{0,false,false,true};
    case 0x2003:return WglFormatAttribute{0x2027}; // 完整硬體加速。
    case 0x2007:return WglFormatAttribute{0x202a,false,false,true}; // 不保證不同後端交換後的後緩衝內容。
    case 0x2008:case 0x2009:return WglFormatAttribute{0,true,false,true};
    case 0x200a:case 0x200b:case 0x2037:case 0x2038:case 0x2039:case 0x203a:case 0x203b:return WglFormatAttribute{0,false,true};
    case 0x200c:case 0x200d:case 0x200e:return WglFormatAttribute{1,false,true}; // 無 overlay，選擇時忽略。
    case 0x200f:return WglFormatAttribute{0};
    case 0x2010:case 0x2011:return WglFormatAttribute{1};
    case 0x2012:return WglFormatAttribute{0};
    case 0x2013:return WglFormatAttribute{0x202b};
    case 0x2014:return WglFormatAttribute{p[10]+p[12]+p[14],true}; // 不包含 alpha。
    case 0x2015:return WglFormatAttribute{p[10],true};case 0x2016:return WglFormatAttribute{p[11],false,true};
    case 0x2017:return WglFormatAttribute{p[12],true};case 0x2018:return WglFormatAttribute{p[13],false,true};
    case 0x2019:return WglFormatAttribute{p[14],true};case 0x201a:return WglFormatAttribute{p[15],false,true};
    case 0x201b:return WglFormatAttribute{p[16],true};case 0x201c:return WglFormatAttribute{p[17],false,true};
    case 0x201d:case 0x201e:case 0x201f:case 0x2020:case 0x2021:return WglFormatAttribute{p[18+attribute-0x201d],true};
    case 0x2024:return WglFormatAttribute{0,true};
    case 0x2022:return WglFormatAttribute{p[23],true};case 0x2023:return WglFormatAttribute{p[24],true};
    case wgl_sample_buffers:case wgl_samples:{
        const auto samples=formats.contains(index)?formats.samples[index-1]:1;
        return WglFormatAttribute{attribute==wgl_sample_buffers?static_cast<int>(samples>1):
            static_cast<int>(samples>1?samples:0),true};
    }
    default:return {};
    }
}
}
