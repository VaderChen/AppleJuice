// Direct3D Retained Mode 的 GPU 填色後端（見 d3drm_raster.hpp）：沿用 OpenGL／D3D9 共用的 Metal 固定管線
// （make_metal_opengl 的離屏 context 與 graphics_fixed_draw 批次頂點），不另建繪圖管線。
// - 色彩（B8G8R8A8）與深度（D32_FLOAT）是自有資源，以 graphics_fixed_targets 設為固定管線的繪製表面；
//   貼圖是 B8G8R8A8 資源，以 graphics_fixed_texture／graphics_fixed_sampler 直接取樣（與 D3D9 相同的路徑）。
// - 頂點以裁切空間座標送入，world＝單位矩陣、view＝裁切→相機、projection＝相機→裁切，固定管線因此得到相機空間 z，
//   霧化（線性／指數／指數平方）與 CPU 版相同公式逐像素計算。
// - 貼圖以 d3drm 貼圖序號＋內容版本快取；色鍵像素上傳為 alpha 0 並以 alpha 測試捨棄。
// - 鏡面色經 color sum 在貼圖後相加；深度測試為 LEQUAL；背面剔除已在 CPU 完成。
// - D3D9 固定管線的半像素位移以極大的 viewport_size 取消，像素中心與 CPU 點陣化一致（+0.5）。
// - GPU 呼叫失敗時保存目前的色彩與深度（rescue），之後的繪製由 CPU 從這份內容接手（recover／read）；
//   尚未送出的批次另存原始多邊形、狀態與貼圖內容，接手時由 CPU 補畫，不會少畫已接受的多邊形。
#include "d3drm_raster.hpp"
#include "x64arm/windows_graphics.hpp"
#include "x64arm/windows_opengl.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <tuple>

namespace x64arm::d3drm::raster {
namespace {
constexpr std::uint32_t gl_texture_2d=0xde1;
constexpr std::uint32_t format_bgra=87,format_depth=40;
constexpr std::size_t texture_cache_limit=256,batch_vertex_limit=1U<<18;
std::uint64_t fbits(float v){return std::bit_cast<std::uint32_t>(v);}
float unit(std::uint32_t c,unsigned shift){return static_cast<float>((c>>shift)&255U)/255.0f;}
constexpr std::array<float,16> identity{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
struct TextureKey {
    std::uint64_t serial{};std::uint32_t generation{};const std::uint32_t* pixels{};int width{},height{};
    bool color_key{},alpha{};std::uint32_t key{};
    auto tie()const{return std::tie(serial,generation,pixels,width,height,color_key,alpha,key);}
    bool operator<(const TextureKey& o)const{return tie()<o.tie();}
    bool operator==(const TextureKey& o)const{return tie()==o.tie();}
};
TextureKey key_of(const Texture& t){
    return {t.serial,t.generation,t.pixels,t.width,t.height,t.color_key,t.alpha,t.color_key?(t.key&0xffffffU):0U};
}
// 一次提交共用的狀態。
struct BatchState {
    std::uint32_t topology{4};          // D3D9 圖元：1 點、2 線段、4 三角形
    bool depth_test{true},depth_write{true},blend{},alpha_test{};float alpha_ref{};
    bool textured{},bilinear{};TextureKey texture;
    bool fog{};std::uint32_t fog_mode{},fog_color{};float fog_start{},fog_end{1},fog_density{1};
    std::array<int,4> rect{};          // x0,y0,x1,y1
    std::array<float,16> eye_to_clip{},clip_to_eye{};
    auto tie()const{return std::tie(topology,depth_test,depth_write,blend,alpha_test,alpha_ref,textured,bilinear,texture,fog,fog_mode,fog_color,fog_start,fog_end,fog_density,rect,eye_to_clip,clip_to_eye);}
    bool operator==(const BatchState& o)const{return tie()==o.tie();}
};
// 後端取樣器描述（52 位元組，與 D3D9 相同）：濾波旗標、U／V／W 定址、LOD 偏移、各向異性、比較、邊框色、LOD 範圍。
std::vector<std::uint8_t> sampler_bytes(bool linear,std::uint32_t address){
    std::vector<std::uint8_t> data(52);
    const auto put=[&](std::size_t at,std::uint32_t v){std::memcpy(data.data()+at,&v,4);};
    put(0,linear?0x14U:0U);put(4,address);put(8,address);put(12,address);put(16,0);put(20,1);put(24,1);
    return data;
}
}

struct Gpu::Impl {
    std::shared_ptr<NativeOpenGlContext> gl;
    int width{},height{};
    bool failed{},drawn{};
    GraphicsView color,depth;
    std::shared_ptr<GraphicsSampler> nearest,linear,clamp_nearest;
    std::map<TextureKey,GraphicsView> textures;
    GraphicsView blit_view;
    bool have_batch{};BatchState batch;std::vector<FixedGraphicsVertex> vertices;
    // 失敗當下的 GPU 內容，交給 CPU 接手。
    bool rescue{};std::vector<std::uint32_t> rescue_color;std::vector<float> rescue_depth;
    // 貼圖的 CPU 內容（與 textures 同步淘汰），供失敗時補畫。
    std::map<TextureKey,std::shared_ptr<const std::vector<std::uint32_t>>> texture_pixels;
    // 目前批次的 CPU 重播資料：送出成功即清除。
    Target pending_target;State pending_state;Texture pending_texture;std::shared_ptr<const std::vector<std::uint32_t>> pending_pixels;
    std::vector<Vertex> pending_vertices;std::vector<std::uint32_t> pending_sizes;

    void call(GlOperation op,std::initializer_list<std::uint64_t> args,std::span<const std::uint8_t> data={}){
        std::vector<std::uint64_t> values(args);
        (void)gl->execute(op,values,data,{});
    }
    void enable(std::uint32_t cap,bool on){call(on?GlOperation::Enable:GlOperation::Disable,{cap});}
    // ARGB 整數的小端位元組序即 B8G8R8A8；色鍵像素 alpha 0，不用貼圖 alpha 時不透明。
    GraphicsView make_texture(const std::uint32_t* pixels,int w,int h,bool color_key,std::uint32_t key,bool alpha){
        const auto count=static_cast<std::size_t>(w)*static_cast<std::size_t>(h);
        std::vector<std::uint8_t> bytes(count*4U);
        for(std::size_t i=0;i<count;++i){
            auto c=pixels[i];
            const std::uint32_t a=color_key && (c&0xffffffU)==key?0U:alpha?(c>>24):255U;
            c=(c&0xffffffU)|(a<<24);
            std::memcpy(bytes.data()+i*4,&c,4);
        }
        GraphicsResourceDesc desc;desc.dimension=3;desc.width=static_cast<std::uint32_t>(w);desc.height=static_cast<std::uint32_t>(h);
        desc.format=format_bgra;desc.bind=0x8;desc.initialized=static_cast<std::uint32_t>(bytes.size());
        GraphicsView view{gl->graphics_resource(desc),format_bgra,0,1};view.dimension=4;
        if(!view.resource)throw std::runtime_error("d3drm GPU 無法建立貼圖");
        gl->graphics_write(view,bytes,static_cast<std::uint32_t>(w)*4U,static_cast<std::uint32_t>(bytes.size()));
        return view;
    }
    const GraphicsView& texture_for(const Texture& t){
        const auto key=key_of(t);
        if(const auto found=textures.find(key);found!=textures.end())return found->second;
        // 淘汰前先送出目前批次（批次可能正使用將被釋放的貼圖）。
        flush();
        // 同一貼圖物件的舊版本與超過上限的快取釋放（資源由後端在 GPU 用完後回收）。
        for(auto it=textures.begin();it!=textures.end();){
            if(textures.size()>=texture_cache_limit || (it->first.serial==key.serial && key.serial!=0)){texture_pixels.erase(it->first);it=textures.erase(it);}
            else ++it;
        }
        const auto count=static_cast<std::size_t>(t.width)*static_cast<std::size_t>(t.height);
        auto copy=std::make_shared<const std::vector<std::uint32_t>>(t.pixels,t.pixels+count);
        auto view=make_texture(t.pixels,t.width,t.height,t.color_key,key.key,t.alpha);
        texture_pixels[key]=std::move(copy);
        return textures.emplace(key,std::move(view)).first->second;
    }
    void viewport(const std::array<int,4>& r){
        const int x=std::clamp(r[0],0,width),y0=std::clamp(r[1],0,height),x1=std::clamp(r[2],x,width),y1=std::clamp(r[3],y0,height);
        // GL 視埠原點在左下；繪製表面第 0 列是上緣。
        call(GlOperation::Viewport,{static_cast<std::uint32_t>(x),static_cast<std::uint32_t>(height-y1),static_cast<std::uint32_t>(x1-x),static_cast<std::uint32_t>(y1-y0)});
        call(GlOperation::Scissor,{static_cast<std::uint32_t>(x),static_cast<std::uint32_t>(height-y1),static_cast<std::uint32_t>(x1-x),static_cast<std::uint32_t>(y1-y0)});
        enable(0xc11,true);
    }
    void bind_texture(const GraphicsView* view,const std::shared_ptr<GraphicsSampler>& sampler){
        if(view){
            if(!gl->graphics_fixed_texture(*view) || !gl->graphics_fixed_sampler(sampler))throw std::runtime_error("d3drm GPU 無法綁定貼圖");
            call(GlOperation::TexEnvi,{0x2300,0x2200,0x2100}); // GL_MODULATE
            enable(gl_texture_2d,true);
        }else{
            (void)gl->graphics_fixed_texture({});
            enable(gl_texture_2d,false);
        }
    }
    void apply(const BatchState& b,const GraphicsView* texture){
        viewport(b.rect);
        enable(0xb44,false);                                 // 剔除已在 CPU 完成
        call(GlOperation::ShadeModel,{0x1d01});
        call(GlOperation::ColorMask,{1,1,1,1});
        enable(0xb71,b.depth_test);call(GlOperation::DepthFunc,{0x203});call(GlOperation::DepthMask,{b.depth_write?1U:0U});
        enable(0xbe2,b.blend);if(b.blend)call(GlOperation::BlendFunc,{0x302,0x303});
        enable(0xbc0,b.alpha_test);if(b.alpha_test)call(GlOperation::AlphaFunc,{b.alpha_ref>0?0x206U:0x204U,fbits(b.alpha_ref)});
        enable(0x8458,true);                                 // 鏡面色（secondary）在貼圖後相加
        bind_texture(b.textured?texture:nullptr,b.bilinear?linear:nearest);
        enable(0xb60,b.fog);
        if(b.fog){
            call(GlOperation::Fogi,{0xb65,b.fog_mode==1?0x800U:b.fog_mode==2?0x801U:0x2601U});
            call(GlOperation::Fogf,{0xb63,fbits(b.fog_start)});call(GlOperation::Fogf,{0xb64,fbits(b.fog_end)});call(GlOperation::Fogf,{0xb62,fbits(b.fog_density)});
            const std::array<float,4> fog_color{unit(b.fog_color,16),unit(b.fog_color,8),unit(b.fog_color,0),1};
            std::array<std::uint64_t,1> pname{0xb66};
            (void)gl->execute(GlOperation::Fogfv,pname,std::span(reinterpret_cast<const std::uint8_t*>(fog_color.data()),sizeof fog_color),{});
        }
    }
    void flush(){
        if(!have_batch || vertices.empty()){vertices.clear();forget();return;}
        const auto b=batch;
        const GraphicsView* texture=nullptr;
        if(b.textured){
            const auto found=textures.find(b.texture);
            if(found==textures.end()){vertices.clear();forget();return;} // 不會發生：加入批次前已上傳
            texture=&found->second;
        }
        apply(b,texture);
        FixedGraphicsDraw draw;
        draw.vertices=vertices;
        draw.transforms={identity,b.clip_to_eye,b.eye_to_clip};
        // 極大的視埠尺寸使固定管線的 D3D9 半像素位移趨近 0。
        draw.viewport_size={1e30f,1e30f};
        draw.topology=b.topology;
        gl->graphics_fixed_draw(draw);
        vertices.clear();drawn=true;forget();
    }
    void forget(){pending_vertices.clear();pending_sizes.clear();pending_pixels.reset();}
    // GPU 失敗後由 CPU 補畫尚未送出的批次（只補一次）。
    void replay(){
        std::size_t at=0;
        for(const auto n:pending_sizes){
            if(at+n>pending_vertices.size())break;
            draw_polygon_cpu(pending_target,pending_state,std::span<const Vertex>(pending_vertices).subspan(at,n));
            at+=n;
        }
        forget();
    }
    // 送出並等待所有命令後讀回整個色彩緩衝（B8G8R8A8，自上而下、列距為寬度×4）。
    std::vector<std::uint8_t> read_color(){
        call(GlOperation::Finish,{});
        auto bytes=gl->graphics_read(color);
        if(bytes.size()<static_cast<std::size_t>(width)*static_cast<std::size_t>(height)*4U)throw std::runtime_error("d3drm GPU 讀回大小不符");
        return bytes;
    }
    // 失敗當下保存 GPU 上已完成的內容；讀不到時 CPU 只能沿用舊緩衝。
    void snapshot(){
        rescue=false;rescue_color.clear();rescue_depth.clear();
        try{
            const auto count=static_cast<std::size_t>(width)*static_cast<std::size_t>(height);
            const auto c=read_color();
            const auto z=gl->graphics_read(depth);
            if(z.size()<count*4U)return;
            rescue_color.resize(count);rescue_depth.resize(count);
            for(std::size_t i=0;i<count;++i){std::uint32_t v=0;std::memcpy(&v,c.data()+i*4,4);rescue_color[i]=v|0xff000000U;}
            std::memcpy(rescue_depth.data(),z.data(),count*4U);
            rescue=true;
        }catch(const std::exception&){rescue_color.clear();rescue_depth.clear();}
    }
    template<class F> void guarded(F&& f){
        if(failed)return;
        try{f();}
        catch(const std::exception&){failed=true;vertices.clear();have_batch=false;snapshot();}
    }
    // 把保存的內容交給 CPU 緩衝（只交一次）。
    bool restore(std::uint32_t* color_out,float* depth_out,int w,int h){
        if(!rescue || w!=width || h!=height)return false;
        const auto count=static_cast<std::size_t>(w)*static_cast<std::size_t>(h);
        if(color_out)std::memcpy(color_out,rescue_color.data(),count*4U);
        if(depth_out)std::memcpy(depth_out,rescue_depth.data(),count*4U);
        rescue=false;rescue_color=std::vector<std::uint32_t>();rescue_depth=std::vector<float>();
        return true;
    }
};

std::unique_ptr<Gpu> Gpu::create(int width,int height){
    if(const char* value=std::getenv("X64ARM_D3DRM_GPU");value && value[0]=='0' && !value[1])return nullptr;
    if(width<=0 || height<=0 || width>16384 || height>16384)return nullptr;
    auto impl=std::make_unique<Impl>();
    try{
        impl->gl=make_metal_opengl(nullptr,static_cast<std::uint32_t>(width),static_cast<std::uint32_t>(height));
        if(!impl->gl || !impl->gl->fixed_vertex_supported())return nullptr;
        impl->width=width;impl->height=height;
        GraphicsResourceDesc desc;desc.dimension=3;desc.width=static_cast<std::uint32_t>(width);desc.height=static_cast<std::uint32_t>(height);
        desc.format=format_bgra;desc.bind=0x28;
        impl->color={impl->gl->graphics_resource(desc),format_bgra};
        desc.format=format_depth;desc.bind=0x40;
        impl->depth={impl->gl->graphics_resource(desc),format_depth};
        if(!impl->color.resource || !impl->depth.resource)return nullptr;
        impl->gl->graphics_fixed_targets(impl->color,impl->depth);
        impl->nearest=impl->gl->graphics_sampler(sampler_bytes(false,1));
        impl->linear=impl->gl->graphics_sampler(sampler_bytes(true,1));
        impl->clamp_nearest=impl->gl->graphics_sampler(sampler_bytes(false,3));
        if(!impl->nearest || !impl->linear || !impl->clamp_nearest)return nullptr;
        // 初始內容與 CPU 緩衝相同：黑色、深度 1。
        impl->call(GlOperation::ClearColor,{fbits(0),fbits(0),fbits(0),fbits(1)});
        impl->call(GlOperation::ClearDepth,{std::bit_cast<std::uint64_t>(1.0)});
        impl->call(GlOperation::DepthMask,{1});impl->call(GlOperation::ColorMask,{1,1,1,1});
        impl->enable(0xc11,false);
        impl->call(GlOperation::Clear,{0x4100});
    }catch(const std::exception&){return nullptr;}
    return std::unique_ptr<Gpu>(new Gpu(std::move(impl)));
}
Gpu::Gpu(std::unique_ptr<Impl> impl):impl_(std::move(impl)){}
Gpu::~Gpu()=default;
bool Gpu::usable()const noexcept{return impl_ && !impl_->failed;}

void Gpu::clear(const Target& t,bool color,std::uint32_t value,bool depth){
    if(!color && !depth)return;
    impl_->guarded([&]{
        impl_->flush();
        impl_->viewport({t.x0,t.y0,t.x1,t.y1});
        impl_->call(GlOperation::ColorMask,{1,1,1,1});
        impl_->call(GlOperation::ClearColor,{fbits(unit(value,16)),fbits(unit(value,8)),fbits(unit(value,0)),fbits(1)});
        impl_->call(GlOperation::ClearDepth,{std::bit_cast<std::uint64_t>(1.0)});
        impl_->call(GlOperation::DepthMask,{1});
        impl_->call(GlOperation::Clear,{(color?0x4000U:0U)|(depth?0x100U:0U)});
        impl_->drawn=true;
    });
}

void Gpu::polygon(const Target& t,const State& s,std::span<const Vertex> poly){
    if(poly.size()<(s.fill==Fill::Points?1U:s.fill==Fill::Wireframe?2U:3U))return;
    impl_->guarded([&]{
        BatchState b;
        b.topology=s.fill==Fill::Points?1U:s.fill==Fill::Wireframe?2U:4U;
        b.depth_test=s.depth_test;b.depth_write=s.depth_test && s.depth_write;
        const bool textured=s.texture && s.texture->pixels && s.texture->width>0 && s.texture->height>0;
        const bool texture_alpha=textured && s.texture->alpha;
        b.blend=s.blend || texture_alpha;
        // CPU 版：混色時 alpha≤0 的像素不寫入；色鍵（最近點）捨棄 alpha 0 的貼圖像素；雙線性色鍵以 0.5 覆蓋率為界。
        const bool keyed=textured && s.texture->color_key;
        b.alpha_test=b.blend || keyed;
        b.alpha_ref=keyed && !b.blend && s.texture->bilinear?0.5f:0.0f;
        if(textured){b.textured=true;b.bilinear=s.texture->bilinear;b.texture=key_of(*s.texture);(void)impl_->texture_for(*s.texture);}
        b.fog=s.fog && (s.fog_mode==1 || s.fog_mode==2 || s.fog_end>s.fog_start);
        if(b.fog){b.fog_mode=s.fog_mode;b.fog_color=s.fog_color;b.fog_start=s.fog_start;b.fog_end=s.fog_end;b.fog_density=s.fog_density;}
        b.rect={t.x0,t.y0,t.x1,t.y1};
        b.eye_to_clip=t.eye_to_clip;b.clip_to_eye=t.clip_to_eye;
        if(!impl_->have_batch || !(impl_->batch==b) || impl_->vertices.size()+poly.size()*3>batch_vertex_limit){
            impl_->flush();impl_->batch=b;impl_->have_batch=true;
            // 批次的 CPU 重播狀態：裁切已完成，平面著色已套用在頂點上。
            auto& i=*impl_;
            i.pending_target=t;i.pending_target.gpu=nullptr;
            i.pending_state=s;i.pending_state.planes.clear();i.pending_state.flat=false;i.pending_state.texture=nullptr;
            if(textured){
                const auto found=i.texture_pixels.find(b.texture);
                if(found!=i.texture_pixels.end()){
                    i.pending_pixels=found->second;i.pending_texture=*s.texture;i.pending_texture.pixels=i.pending_pixels->data();
                    i.pending_state.texture=&i.pending_texture;
                }
            }
        }
        const auto convert=[](const Vertex& v){
            FixedGraphicsVertex f{};
            f.position={v.x,v.y,v.z,v.w};f.color={v.r,v.g,v.b,v.a};f.texcoord={v.u,v.v,0,1};f.secondary={v.sr,v.sg,v.sb,0};
            return f;
        };
        auto& out=impl_->vertices;
        switch(s.fill){
        case Fill::Solid:for(std::size_t k=1;k+1<poly.size();++k){out.push_back(convert(poly[0]));out.push_back(convert(poly[k]));out.push_back(convert(poly[k+1]));}break;
        case Fill::Wireframe:for(std::size_t k=0;k<poly.size();++k){out.push_back(convert(poly[k]));out.push_back(convert(poly[(k+1)%poly.size()]));}break;
        case Fill::Points:for(const auto& v:poly)out.push_back(convert(v));break;
        }
        // 最後才記入重播資料：前面失敗時這個多邊形由呼叫端直接以 CPU 繪製，不會重畫兩次。
        impl_->pending_vertices.insert(impl_->pending_vertices.end(),poly.begin(),poly.end());
        impl_->pending_sizes.push_back(static_cast<std::uint32_t>(poly.size()));
    });
}

void Gpu::blit(const Target& t,const std::uint32_t* pixels,int width,int height){
    if(!pixels || width<=0 || height<=0)return;
    impl_->guarded([&]{
        impl_->flush();
        impl_->blit_view=impl_->make_texture(pixels,width,height,false,0,false);
        BatchState b;b.topology=4;b.depth_test=false;b.depth_write=false;b.rect={t.x0,t.y0,t.x1,t.y1};
        b.eye_to_clip=identity;b.clip_to_eye=identity;
        impl_->apply(b,nullptr);
        impl_->bind_texture(&impl_->blit_view,impl_->clamp_nearest);
        // CPU 版以目的像素左緣取樣（floor((x-x0)×W/w)）；最近點取樣在像素中心，貼圖座標往回移半個目的像素。
        const auto dw=static_cast<float>(std::max(1,t.x1-t.x0)),dh=static_cast<float>(std::max(1,t.y1-t.y0));
        const float u0=-0.5f/dw+1e-4f/static_cast<float>(width),v0=-0.5f/dh+1e-4f/static_cast<float>(height),u1=u0+1,v1=v0+1;
        // 視埠四角：上緣對應影像第 0 列。
        const auto corner=[](float x,float y,float u,float v){FixedGraphicsVertex f{};f.position={x,y,0,1};f.color={1,1,1,1};f.texcoord={u,v,0,1};return f;};
        const std::array<FixedGraphicsVertex,6> quad{corner(-1,1,u0,v0),corner(1,1,u1,v0),corner(1,-1,u1,v1),corner(-1,1,u0,v0),corner(1,-1,u1,v1),corner(-1,-1,u0,v1)};
        FixedGraphicsDraw draw;draw.vertices=quad;draw.transforms={identity,identity,identity};draw.viewport_size={1e30f,1e30f};draw.topology=4;
        impl_->gl->graphics_fixed_draw(draw);
        impl_->have_batch=false;impl_->drawn=true;
    });
}

void Gpu::recover(const Target& t){
    if(!impl_->failed)return;
    (void)impl_->restore(t.color,t.depth,t.width,t.height);
    impl_->replay();
}

bool Gpu::read(std::uint32_t* color,float* depth,int width,int height,bool with_depth){
    if(!color || width!=impl_->width || height!=impl_->height)return false;
    if(impl_->failed){(void)impl_->restore(color,depth,width,height);impl_->replay();return false;}
    with_depth=with_depth && depth;
    bool ok=false;
    impl_->guarded([&]{
        impl_->flush();
        if(!impl_->drawn && !with_depth){ok=true;return;}
        const auto bytes=impl_->read_color();
        const auto count=static_cast<std::size_t>(width)*static_cast<std::size_t>(height);
        std::vector<std::uint8_t> z;
        if(with_depth){
            // D32_FLOAT 與 CPU 深度緩衝的 float 排列相同。
            z=impl_->gl->graphics_read(impl_->depth);
            if(z.size()<count*4U)throw std::runtime_error("d3drm GPU 深度讀回大小不符");
        }
        // B8G8R8A8：小端位元組序即 ARGB 整數；輸出一律不透明。
        for(std::size_t i=0;i<count;++i){std::uint32_t v=0;std::memcpy(&v,bytes.data()+i*4,4);color[i]=v|0xff000000U;}
        if(with_depth)std::memcpy(depth,z.data(),count*4U);
        impl_->drawn=false;ok=true;
    });
    // 讀回本身失敗時 guarded 已保存內容（若能讀到），交給 CPU，再補畫尚未送出的批次。
    if(!ok){(void)impl_->restore(color,depth,width,height);impl_->replay();}
    return ok;
}
}
