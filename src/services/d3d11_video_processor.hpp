#pragma once
// ID3D11VideoProcessorEnumerator／ID3D11VideoProcessor／處理器視圖與 ID3D11VideoContext::VideoProcessor* 的狀態、能力與繪製。
// COM 入口在 d3d11_video_processor.inc；轉換與縮放由 compute 核心完成，像素解包與 MF 視訊呈現共用（video_unpack_metal.inc）。

#include "dxvahd_state.hpp"
#include "x64arm/windows_opengl.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

namespace x64arm::d3d11_video {
using Rect=dxvahd::Rect;
using dxvahd::intersect;
using dxvahd::nonempty;

inline constexpr unsigned max_streams=8,filter_count=8;
// D3D11_VIDEO_PROCESSOR_DEVICE_CAPS：RGB 範圍轉換、YCbCr 矩陣轉換、標稱範圍。
inline constexpr std::uint32_t device_caps=0x4U|0x8U|0x10U;
// D3D11_VIDEO_PROCESSOR_FEATURE_CAPS：輸出 alpha 填滿、旋轉、串流平面 alpha。
inline constexpr std::uint32_t feature_caps=0x1U|0x40U|0x80U;
// 沒有提供的能力（濾鏡、去交錯、幀率轉換、立體、亮度鍵、調色盤）仍保存狀態供讀回，繪製時不套用。
inline constexpr std::uint32_t filter_caps=0;

// 解包格式（video_unpack_metal.inc）：DXGI 格式 → 來源格式碼；不支援回傳 UINT32_MAX。
inline std::uint32_t unpack_format(std::uint32_t dxgi) {
    switch(dxgi){case 103:return 2;case 87:return 1;case 88:return 0;case 28:return 8;default:return UINT32_MAX;}
}
inline bool input_format(std::uint32_t dxgi) {return unpack_format(dxgi)!=UINT32_MAX;}
// 輸出：B8G8R8A8、B8G8R8X8、R8G8B8A8、R10G10B10A2、R16G16B16A16_FLOAT。
inline bool output_format(std::uint32_t dxgi) {return dxgi==87 || dxgi==88 || dxgi==28 || dxgi==24 || dxgi==10;}
inline std::uint32_t format_support(std::uint32_t dxgi) {return (input_format(dxgi)?1U:0U)|(output_format(dxgi)?2U:0U);}

// D3D11_VIDEO_PROCESSOR_COLOR_SPACE 位元欄：Usage:1、RGB_Range:1、YCbCr_Matrix:1、YCbCr_xvYCC:1、Nominal_Range:2。
inline bool rgb_limited(std::uint32_t color_space) {return (color_space>>1)&1U;}
inline bool bt709(std::uint32_t color_space) {return (color_space>>2)&1U;}
inline bool ycbcr_full(std::uint32_t color_space) {return ((color_space>>4)&3U)==2;}

struct Stream {
    std::uint32_t frame_format{},color_space{},output_rate{};
    bool repeat_frame{};std::array<std::uint32_t,2> custom_rate{};
    bool source_enabled{},destination_enabled{};Rect source{},destination{};
    bool alpha_enabled{};float alpha{1};
    std::vector<std::uint32_t> palette;
    bool aspect_enabled{};std::array<std::uint32_t,2> source_aspect{1,1},destination_aspect{1,1};
    bool luma_key_enabled{};float luma_lower{},luma_upper{};
    bool stereo_enabled{};std::uint32_t stereo_format{};bool left_view_frame0{true},base_view_frame0{true};std::uint32_t flip_mode{};std::int32_t mono_offset{};
    bool auto_processing{true};
    std::array<bool,filter_count> filter_enabled{};std::array<std::int32_t,filter_count> filter_level{};
    bool rotation_enabled{};std::uint32_t rotation{};
    // 上一次上傳的來源位元組緩衝；大小相同時原地更新。
    std::shared_ptr<GraphicsResource> bytes;
};
struct State {
    bool target_enabled{};Rect target{};
    bool background_ycbcr{};std::array<float,4> background{0,0,0,1};
    std::uint32_t color_space{};
    std::uint32_t alpha_fill_mode{},alpha_fill_stream{};
    bool constriction_enabled{};std::array<std::int32_t,2> constriction{};
    bool stereo_enabled{};
    std::array<Stream,max_streams> streams;
    // 與輸出同格式、同大小的兩張工作貼圖（compute 可寫）；結果再複製到輸出視圖。
    std::array<GraphicsView,2> scratch;std::shared_ptr<GraphicsResource> empty;
};

// 背景色轉成輸出色彩空間的 RGBA。YCbCr 的分量順序是 Cr、Cb、Y、A（D3D11_VIDEO_COLOR_YCbCrA），以 8 位元碼值除以 255 表示。
inline std::array<float,4> background_rgba(const State& state) {
    auto color=state.background;
    if(state.background_ycbcr){
        const bool full=ycbcr_full(state.color_space),hd=bt709(state.color_space);
        const float y=color[2]*255.0F,cb=color[1]*255.0F,cr=color[0]*255.0F;
        const float l=(y-(full?0.0F:16.0F))/(full?255.0F:219.0F),u=(cb-128.0F)/(full?255.0F:224.0F),v=(cr-128.0F)/(full?255.0F:224.0F);
        const std::array<float,3> rgb=hd?std::array{l+1.5748F*v,l-0.187324F*u-0.468124F*v,l+1.8556F*u}
            :std::array{l+1.402F*v,l-0.344136F*u-0.714136F*v,l+1.772F*u};
        for(unsigned i=0;i<3;++i){
            const auto value=std::clamp(rgb[i],0.0F,1.0F);
            color[i]=rgb_limited(state.color_space)?value*(219.0F/255.0F)+16.0F/255.0F:value;
        }
    }
    return color;
}

struct alignas(16) Parameters {
    std::array<std::uint32_t,4> pixels{},options{};
    std::array<float,4> source{},destination{},target{},background{},blend{};
};
static_assert(sizeof(Parameters)==112);
// 一次 Blt 的一層：來源位元組（沒有串流時為空）與核心參數。
struct Pass {std::vector<std::uint8_t> bytes;Parameters parameters;unsigned stream{};};

inline constexpr std::uint32_t mode_first=1,mode_fill=2,mode_source_limited=4,mode_output_limited=8;

// 在後端執行一次 VideoProcessorBlt：必要時先取回輸出原內容，逐層合成後複製回輸出視圖。
// shader 由同一裝置的處理器共用（第一次使用時建立）。不內聯：避免以值捕獲撐大 D3D11 分派函式的堆疊框架。
[[gnu::noinline]] inline std::function<void(NativeOpenGlContext&)> blit_command(
    std::shared_ptr<State> state,std::shared_ptr<std::shared_ptr<GraphicsShader>> shader,GraphicsView output,
    std::uint32_t width,std::uint32_t height,std::vector<Pass> passes,bool keep_previous) {
    return [state=std::move(state),shader=std::move(shader),output=std::move(output),width,height,passes=std::move(passes),keep_previous](NativeOpenGlContext& native) mutable {
        if(!*shader){
            GraphicsModernShader program;
            program.entry="process_video";program.threads={8,8,1};
            program.bindings={{0,0,0},{3,0,1},{1,1,0},{5,0,1}};
            program.source=std::string(
#include "video_unpack_metal.inc"
            )+
#include "d3d11_video_processor_metal.inc"
            ;
            *shader=native.graphics_compute_source(program);
        }
        auto& scratch=state->scratch;
        if(!scratch[0].resource || scratch[0].resource->desc.width!=width || scratch[0].resource->desc.height!=height || scratch[0].format!=output.format){
            GraphicsResourceDesc desc;
            desc.dimension=3;desc.width=width;desc.height=height;desc.format=output.format;desc.bind=0xa8;
            for(auto& view:scratch)view={native.graphics_resource(desc),desc.format};
        }
        const auto buffer=[&](std::span<const std::uint8_t> data,unsigned bind){
            GraphicsResourceDesc desc;
            desc.width=static_cast<std::uint32_t>(data.size());desc.bind=bind;desc.initialized=desc.width;
            auto resource=native.graphics_resource(desc);
            native.graphics_write(GraphicsView{resource},data,desc.width,desc.width);
            return resource;
        };
        if(!state->empty){const std::array<std::uint8_t,16> zero{};state->empty=buffer(zero,8);}
        unsigned current=0;
        // 目標矩形以外的像素與「保留原 alpha」取自輸出的原內容。
        if(keep_previous)native.graphics_copy(scratch[1],output,{0,0,0},{0,0,0,width,height,1});
        for(auto& pass:passes){
            std::shared_ptr<GraphicsResource> bytes=state->empty;
            if(!pass.bytes.empty()){
                auto& cached=state->streams[pass.stream].bytes;
                if(cached && cached->desc.width==pass.bytes.size())
                    native.graphics_write_discard(GraphicsView{cached},pass.bytes,cached->desc.width,cached->desc.width);
                else cached=buffer(pass.bytes,8);
                bytes=cached;
            }
            auto stage=std::make_shared<GraphicsStage>();
            stage->shader=*shader;
            stage->constants[0]=buffer({reinterpret_cast<const std::uint8_t*>(&pass.parameters),sizeof(pass.parameters)},4);
            stage->resources.edit(0)=GraphicsView{std::move(bytes)};
            stage->resources.edit(1)=scratch[current^1U];
            stage->resources.edit(1).dimension=4;
            stage->unordered[0]=scratch[current];
            native.graphics_dispatch_shared(stage,{(width+7)/8,(height+7)/8,1});
            current^=1U;
        }
        native.graphics_copy(output,scratch[current^1U],{0,0,0},{0,0,0,width,height,1});
    };
}

} // namespace x64arm::d3d11_video
