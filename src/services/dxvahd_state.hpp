#pragma once

#include "x64arm/windows_abi.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>

namespace x64arm::dxvahd {
inline constexpr std::string_view device_family="internal-dxvahd-device",processor_family="internal-dxvahd-processor";
inline constexpr WindowsServiceDescriptor device_methods[]{
    {device_family,"QueryInterface",3},{device_family,"AddRef",1},{device_family,"Release",1},
    {device_family,"CreateVideoSurface",10,0,0,0xfe},
    {device_family,"GetVideoProcessorDeviceCaps",2},
    {device_family,"GetVideoProcessorOutputFormats",3,0,0,2},
    {device_family,"GetVideoProcessorInputFormats",3,0,0,2},
    {device_family,"GetVideoProcessorCaps",3,0,0,2},
    {device_family,"GetVideoProcessorCustomRates",4,0,0,4},
    {device_family,"GetVideoProcessorFilterRange",3,0,0,2},
    {device_family,"CreateVideoProcessor",3},
};
inline constexpr WindowsServiceDescriptor processor_methods[]{
    {processor_family,"QueryInterface",3},{processor_family,"AddRef",1},{processor_family,"Release",1},
    {processor_family,"SetVideoProcessBltState",4,0,0,6},{processor_family,"GetVideoProcessBltState",4,0,0,6},
    {processor_family,"SetVideoProcessStreamState",5,0,0,14},{processor_family,"GetVideoProcessStreamState",5,0,0,14},
    {processor_family,"VideoProcessBltHD",5,0,0,12},
};
inline constexpr std::array<std::uint8_t,16> device_iid{0xfd,0x2d,0xf1,0x95,0x7e,0xd7,0xbe,0x49,0x81,0x5f,0x57,0xd5,0x79,0x63,0x4d,0x6d};
inline constexpr std::array<std::uint8_t,16> processor_iid{0xf4,0xed,0xf4,0x95,0x03,0x6e,0xd7,0x4c,0xbe,0x1b,0x30,0x75,0xd6,0x65,0xaa,0x52};
// 本後端的漸進式 RGB 處理器識別碼；應用程式經 GetVideoProcessorCaps 取得。
inline constexpr std::array<std::uint8_t,16> progressive_rgb_guid{0x81,0x39,0x48,0xa2,0x66,0x52,0x84,0x43,0xba,0x58,0xaa,0x11,0xd5,0x3c,0xe2,0x74};
inline constexpr std::array<std::uint32_t,2> input_formats{21,22}; // A8R8G8B8、X8R8G8B8
inline constexpr std::array<std::uint32_t,1> output_formats{22}; // X8R8G8B8
inline constexpr std::uint32_t not_available=0x8876086aU;

// 客體 COM 物件的 vtable 後方保存不含指標的持久處理狀態，字組可直接對應 DXVA-HD 的 ABI。
struct StateValue {unsigned offset,words;};
inline constexpr std::array<StateValue,5> blit_states{{{0,5},{5,5},{10,1},{11,2},{13,3}}};
inline constexpr std::array<StateValue,10> stream_states{{
    {16,1},{17,1},{18,1},{19,4},{23,5},{28,5},{33,2},{0,0},{35,3},{38,5},
}};
inline constexpr unsigned state_words=43;
inline constexpr auto default_state=[] {
    std::array<std::uint32_t,state_words> values{};
    constexpr auto one=std::bit_cast<std::uint32_t>(1.0f);
    values[9]=one; // RGB 背景預設黑色，全不透明。
    values[14]=values[15]=1; // 關閉 constriction，預設 1×1。
    values[21]=values[22]=1; // 自訂速率欄位的預設分數。
    values[34]=values[37]=one; // 平面 alpha 及 luma key 上界。
    std::fill(values.begin()+39,values.end(),1); // 兩個預設像素長寬比分數。
    return values;
}();

using Rect=std::array<std::int32_t,4>;
inline bool nonempty(const Rect& value) {return value[0]<value[2] && value[1]<value[3];}
inline Rect intersect(const Rect& first,const Rect& second) {
    return {std::max(first[0],second[0]),std::max(first[1],second[1]),
            std::min(first[2],second[2]),std::min(first[3],second[3])};
}
inline Rect rect_words(const std::array<std::uint32_t,5>& values) {
    return {std::bit_cast<std::int32_t>(values[1]),std::bit_cast<std::int32_t>(values[2]),
            std::bit_cast<std::int32_t>(values[3]),std::bit_cast<std::int32_t>(values[4])};
}
inline bool in_unit_range(std::uint32_t value) {
    const auto number=std::bit_cast<float>(value);
    return number>=0.0f && number<=1.0f;
}
inline std::uint32_t bgra(const std::array<std::uint32_t,5>& values) {
    const auto channel=[&](unsigned i) {return static_cast<std::uint32_t>(std::lround(std::bit_cast<float>(values[i])*255));};
    return 0xff000000U | (channel(1)<<16) | (channel(2)<<8) | channel(3);
}

inline bool validate_state(bool stream,unsigned index,const std::array<std::uint32_t,5>& words) {
    const auto first=words[0];
    if(!stream) {
        switch(index) {
        case 0: return !first || nonempty(rect_words(words));
        case 1: return !first && std::ranges::all_of(std::span(words).subspan(1),in_unit_range);
        case 2: return (first&~5U)==0; // RGB 全色域，矩陣與用途提示對 RGB 不影響像素。
        case 3: case 4: return first==0; // OPAQUE；關閉 constriction。
        }
    } else {
        switch(index) {
        case 0: return std::ranges::find(input_formats,first)!=input_formats.end();
        case 1: return first==0; // Progressive。
        case 2: return (first&~5U)==0;
        case 3: return first==0 && !words[1]; // 正常幀率，無重複幀。
        case 4: case 5: return !first || nonempty(rect_words(words));
        case 6: return in_unit_range(words[1]) && (!first || words[1]==0x3f800000U);
        case 8: case 9: return first==0; // 可明確關閉 luma key 與不同像素長寬比。
        }
    }
    return false;
}
}
