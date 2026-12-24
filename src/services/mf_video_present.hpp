#pragma once

#include "mf_video_present_abi.h"
#include "x64arm/windows_opengl.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <span>
#include <stdexcept>

namespace x64arm::mf {

inline bool video_rectangle(const float (&r)[4]) {
    return r[0]>=0 && r[1]>=0 && r[2]<=1 && r[3]<=1 && r[0]<r[2] && r[1]<r[3];
}

// 來源畫面維持 GPU 資源；格式轉換、裁切、縮放和子串流合成皆沿用 Metal 運算與呈現佇列。
class VideoOutput {
    struct Layer {
        MfVideoPixels pixels{};
        std::shared_ptr<GraphicsResource> bytes;
    };
    struct alignas(16) Parameters {
        std::array<std::uint32_t,4> pixels{},options{};
        std::array<float,4> source{},destination{},border{};
    };
    static_assert(sizeof(Parameters)==80);
    std::map<std::uint32_t,Layer> layers_;
    std::shared_ptr<NativeOpenGlContext> native_;
    std::shared_ptr<GraphicsShader> shader_;
    std::array<GraphicsView,2> outputs_{};
    std::uint32_t width_{},height_{};
    void* window_{};
    unsigned shown_{};
    bool displayed_{};

    void ensure_context() {
        if (native_) return;
        native_=make_metal_opengl(nullptr,1,1);
        if (!native_) throw std::runtime_error("無法建立 Metal 視訊呈現後端");
        if (!native_->swap_interval(0)) throw std::runtime_error("無法設定視訊呈現間隔");
    }
    void configure(void* window,std::uint32_t width,std::uint32_t height) {
        ensure_context();
        if (window==window_ && width==width_ && height==height_) return;
        GraphicsResourceDesc desc;
        desc.dimension=3;desc.width=width;desc.height=height;desc.format=28;desc.bind=0xa8;
        std::array<GraphicsView,2> targets;
        for (auto& view:targets) view={native_->graphics_resource(desc),desc.format};
        native_->drawable(window,width,height);
        window_=window;width_=width;height_=height;outputs_=std::move(targets);displayed_=false;
    }
    std::shared_ptr<GraphicsResource> buffer(std::span<const std::uint8_t> data,unsigned bind) {
        GraphicsResourceDesc desc;
        desc.width=static_cast<unsigned>(data.size());desc.bind=bind;desc.initialized=desc.width;
        auto resource=native_->graphics_resource(desc);
        native_->graphics_write(GraphicsView{resource},data,desc.width,desc.width);
        return resource;
    }
    void pass(const Layer& layer,const Parameters& p,unsigned target) {
        if (!shader_) {
            GraphicsModernShader program;
            program.entry="present_video";program.threads={8,8,1};
            program.bindings={{0,0,0},{3,0,1},{1,1,0},{5,0,1}};
            program.source=std::string(
#include "video_unpack_metal.inc"
            )+
#include "mf_video_present_metal.inc"
            ;
            shader_=native_->graphics_compute_source(program);
        }
        auto stage=std::make_shared<GraphicsStage>();
        stage->shader=shader_;
        stage->constants[0]=buffer({reinterpret_cast<const std::uint8_t*>(&p),sizeof(p)},4);
        stage->resources.edit(0)=GraphicsView{layer.bytes};
        stage->resources.edit(1)=outputs_[target^1U];
        stage->resources.edit(1).dimension=4;
        stage->unordered[0]=outputs_[target];
        native_->graphics_dispatch_shared(stage,{(width_+7)/8,(height_+7)/8,1});
    }
    static Parameters parameters(const Layer& layer) {
        const auto& pixel=layer.pixels;
        Parameters p;
        p.pixels={pixel.width,pixel.height,pixel.stride,pixel.format};
        p.options={pixel.flags,pixel.plane_rows,0,0};
        return p;
    }

public:
    void upload(std::uint32_t id,const MfVideoPixels& pixels,std::span<const std::uint8_t> data) {
        if (mf_video_pixel_bytes(&pixels)!=data.size() || data.empty() ||
            (!layers_.contains(id) && layers_.size()>MF_VIDEO_OVERLAY_LIMIT))
            throw std::invalid_argument("視訊樣本配置無效");
        ensure_context();
        auto& target=layers_[id];
        if (target.bytes && target.bytes->desc.width==data.size())
            native_->graphics_write_discard(GraphicsView{target.bytes},data,target.bytes->desc.width,target.bytes->desc.width);
        else target.bytes=buffer(data,8);
        target.pixels=pixels;
    }
    void remove(std::uint32_t id) {layers_.erase(id);}
    void clear() {layers_.clear();displayed_=false;}

    void show(void* window,const MfVideoOutputLayout& layout) {
        if (!layout.width || !layout.height || layout.width>16384 || layout.height>16384 ||
            std::uint64_t{layout.width}*layout.height>16U*1024U*1024U || !video_rectangle(layout.source) ||
            layout.overlay_count>MF_VIDEO_OVERLAY_LIMIT || (layout.aspect&~3U))
            throw std::invalid_argument("視訊目的配置無效");
        configure(window,layout.width,layout.height);
        const auto color=layout.border;
        const std::array<float,4> border{float(color&255U)/255,float(color>>8&255U)/255,float(color>>16&255U)/255,1};
        const auto reference=layers_.find(0);
        unsigned current=0;
        if (reference==layers_.end()) {
            native_->graphics_clear(outputs_[current],border,0);
            displayed_=false;
        } else {
            const auto& layer=reference->second;
            auto p=parameters(layer);
            std::copy_n(layout.source,4,p.source.begin());
            std::transform(std::begin(layout.destination),std::end(layout.destination),p.destination.begin(),[](auto x){return static_cast<float>(x);});
            auto& [left,top,right,bottom]=p.destination;
            const auto w=right-left,h=bottom-top;
            if (layout.aspect && w>0 && h>0) {
                const auto& [s,t,r,b]=p.source;
                const auto& pixels=layer.pixels;
                const auto numerator=layout.aspect&1U ? pixels.par_x : 1U;
                const auto denominator=layout.aspect&1U ? pixels.par_y : 1U;
                const auto ratio=(r-s)*float(pixels.width)*float(numerator)/((b-t)*float(pixels.height)*float(denominator));
                if (w/h>ratio) { const auto offset=(w-h*ratio)*0.5F;left+=offset;right-=offset; }
                else { const auto offset=(h-w/ratio)*0.5F;top+=offset;bottom-=offset; }
            }
            p.border=border;
            pass(layer,p,current);
            for (std::uint32_t i=0;i<layout.overlay_count;++i) {
                const auto& overlay=layout.overlays[i];
                if (!overlay.identifier || !video_rectangle(overlay.rectangle) || !video_rectangle(overlay.source)) throw std::invalid_argument("視訊子串流位置無效");
                const auto found=layers_.find(overlay.identifier);
                if (found==layers_.end()) continue;
                auto metadata=parameters(found->second);
                metadata.source={overlay.source[0],overlay.source[1],overlay.source[2],overlay.source[3]};
                metadata.destination={left+overlay.rectangle[0]*(right-left),top+overlay.rectangle[1]*(bottom-top),
                                      left+overlay.rectangle[2]*(right-left),top+overlay.rectangle[3]*(bottom-top)};
                metadata.options[2]=1;
                current^=1U;
                pass(found->second,metadata,current);
            }
            displayed_=true;
        }
        shown_=current;
        native_->graphics_present(outputs_[shown_]);
    }

    std::array<std::uint32_t,2> extent() const {return displayed_ ? std::array{width_,height_} : std::array<std::uint32_t,2>{};}
    std::vector<std::uint8_t> snapshot() const {
        if (!displayed_) return {};
        const auto rgba=native_->graphics_read(outputs_[shown_]);
        const auto stride=std::size_t{width_}*4;
        if (rgba.size()!=stride*height_) throw std::runtime_error("Metal 影像擷取大小不符");
        std::vector<std::uint8_t> dib(rgba.size());
        for (std::uint32_t y=0;y<height_;++y) for (std::size_t x=0;x<stride;x+=4) {
            const auto from=std::size_t{height_-1-y}*stride+x,to=std::size_t{y}*stride+x;
            dib[to]=rgba[from+2];dib[to+1]=rgba[from+1];dib[to+2]=rgba[from];dib[to+3]=255;
        }
        return dib;
    }
};
}
