#pragma once
#include "builtin_com_registry.hpp"
#include "x64arm/windows_system_paths.hpp"

namespace x64arm::quartz {
using Guid=std::array<std::uint8_t,16>;
constexpr Guid make_guid(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){
    Guid g{};for(unsigned i=0;i<4;++i)g[i]=static_cast<std::uint8_t>(a>>(8*i));
    for(unsigned i=0;i<2;++i){g[4+i]=static_cast<std::uint8_t>(b>>(8*i));g[6+i]=static_cast<std::uint8_t>(c>>(8*i));}
    for(unsigned i=0;i<8;++i)g[8+i]=d[i];return g;
}
constexpr Guid clsid_filter_graph=make_guid(0xe436ebb3,0x524f,0x11ce,{0x9f,0x53,0x00,0x20,0xaf,0x0b,0xa7,0x70}),
    clsid_filter_graph_no_thread=make_guid(0xe436ebb8,0x524f,0x11ce,{0x9f,0x53,0x00,0x20,0xaf,0x0b,0xa7,0x70}),
    clsid_async_reader=make_guid(0xe436ebb5,0x524f,0x11ce,{0x9f,0x53,0x00,0x20,0xaf,0x0b,0xa7,0x70}),
    clsid_dsound_render=make_guid(0x79376820,0x07d0,0x11cf,{0xa2,0x4d,0x00,0x20,0xaf,0xd7,0x97,0x67}),
    clsid_audio_render=make_guid(0xe30629d1,0x27e5,0x11ce,{0x87,0x5d,0x00,0x60,0x8c,0xb7,0x80,0x66}),
    clsid_video_mixing_renderer9=make_guid(0x51b4abf3,0x748f,0x4e3b,{0xa2,0x76,0xc8,0x28,0x33,0x0e,0x92,0x6a});
// 類別工廠、內建安裝與自我註冊均由同一份可建立類別清單決定。
inline constexpr com_registry::ClassEntry classes[]{
    {clsid_filter_graph,u"Filter Graph"}, {clsid_filter_graph_no_thread,u"Filter Graph no thread"},
    {clsid_dsound_render,u"DirectSound Audio Renderer"}, {clsid_audio_render,u"Wave Audio Renderer"},
    {clsid_video_mixing_renderer9,u"Video Mixing Renderer 9"}
};
inline std::u16string server_path(){return std::u16string(windows_system_directory)+u"\\quartz.dll";}
}

namespace x64arm::qasf {
inline constexpr auto clsid_dmo_wrapper=quartz::make_guid(0x94297043,0xbd82,0x4dfd,{0xb0,0xde,0x81,0x77,0x73,0x9c,0x6d,0x20});
inline constexpr com_registry::ClassEntry classes[]{
    {clsid_dmo_wrapper,u"DMO Wrapper Filter"}
};
inline std::u16string server_path(){return std::u16string(windows_system_directory)+u"\\qasf.dll";}
}
