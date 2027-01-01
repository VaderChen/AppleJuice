#include "x64arm/gpu_timeline.hpp"
#include "x64arm/memory.hpp"
#include "../../services/adapter_multisampling.hpp"
#include "../../services/graphics_initial_upload.hpp"
#include "../../services/texture_transform.hpp"
#include "../../services/texture_image.hpp"
#include "metal_shared_frame.hpp"
#include "metal_command_encoder.hpp"
#include "metal_gpu_counter.hpp"
#include "metal_clock_calibration.hpp"
#include "metal_frame_timing.hpp"
#include "metal_kmt_arrivals.hpp"
#include "metal_buffer_span.hpp"
#include "kmt_fence_log.hpp"
#include "x64arm/gpu_virtual_mapping.hpp"
#include "metal_stencil.hpp"
#include "metal_gl_shared_names.hpp"
#include "packed_float.hpp"
#include "x64arm/glsl.hpp"
#include "x64arm/gl_tessellation.hpp"
#include "x64arm/gl_spirv.hpp"
#include "fixed_metal_library.hpp"
#include "opengl_lighting.hpp"
#include "metal_gpu_pace.hpp"
#include "resource_usage.hpp"
#include "x64arm/windows_opengl.hpp"
#include "x64arm/gl_pixel_statistics.hpp"
#include "x64arm/gl_color_table.hpp"
#include "x64arm/gl_texture_palette.hpp"
#include "x64arm/gl_program_pipeline.hpp"
#include "x64arm/gl_convolution.hpp"
#include "x64arm/windows_opengl_reset.hpp"
#include "x64arm/gpu_memory.hpp"
#include "x64arm/kmt_command_context.hpp"
#include "x64arm/bounded_cache.hpp"
#include "x64arm/resource_cache.hpp"
#include <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <IOKit/IOKitLib.h>
#include "x64arm/gl_draw_indices.hpp"
#include "x64arm/gl_feedback_draw.hpp"
#include "x64arm/shared_wake.hpp"
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <MetalFX/MetalFX.h>
#import <VideoToolbox/VideoToolbox.h>
#import <CoreVideo/CoreVideo.h>
#import <CoreMedia/CoreMedia.h>
#include "../../services/graphics_view_flags.hpp"
#include "../../services/d3d12_geometry_stream.hpp"
#include "../../services/compact_bytes.hpp"
#include "../../services/shader_memory_cache.hpp"
#include "../../services/glsl_binary_codec.hpp"
#import "metal_hud.hpp"
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/CATransaction.h>
#include "application.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <set>
#include <map>
#include <numeric>
#include <optional>
#include <type_traits>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>
#include <tuple>
#include <deque>
#include <chrono>
#include <cstdlib>
#include <regex>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <fstream>
#include <filesystem>
#include <unistd.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <sstream>
#include <hlslcc.h>
#include <stdexcept>

#include "metal_texture_prelude.hpp"
namespace x64arm { namespace {
using namespace metal_gl;
// 呈現與繪圖提交同為互動工作；std::thread 預設的一般 QoS 在宿主有其他工作時容易錯過螢幕更新。
// 只在執行緒建立時設定，不在逐幀路徑反覆切換。0 保留同成品的診斷對照。
void metal_present_thread_start(const char* name){
    (void)pthread_setname_np(name);
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_PRESENT_QOS");return !value || std::string_view(value)!="0";}();
    if(enabled)(void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
}
// 診斷可縮小或停用快取，不能放大正式上限。計帳涵蓋索引與鍵，Metal 私有配置由筆數限制。
std::size_t metal_cache_entries(const char* name,std::size_t limit){
    const auto* text=std::getenv(name);if(!text || !*text)return limit;
    std::size_t value{};const auto end=text+std::strlen(text);const auto parsed=std::from_chars(text,end,value);
    return parsed.ec==std::errc{} && parsed.ptr==end?std::min(value,limit):limit;
}
Matrix identity(){Matrix m{};m[0]=m[5]=m[10]=m[15]=1;return m;}
// glEnable／glDisable／glIsEnabled／glGet* 共用的可切換能力：ALPHA_TEST、DEPTH_TEST、BLEND、SCISSOR_TEST、TEXTURE_2D、CULL_FACE、
// STENCIL_TEST、RESCALE_NORMAL、POLYGON_OFFSET_*、光照相關，以及 GL_AUTO_NORMAL 與 GL_MAP1_*／GL_MAP2_* 求值器開關（由 GLU NURBS 與求值器讀取）。
bool toggle_cap(unsigned cap){
    // GL_DITHER（1.1）與 GL_MULTISAMPLE（1.3）初值為啟用；Metal 不做抖動、多重取樣目標固定以多重取樣光柵化，狀態保存供查詢與堆疊還原。
    return cap==0xb71 || cap==0xb90 || cap==0x8910 || cap==0xbc0 || cap==0xbe2 || cap==0xc11 || cap==0xde1 || cap==0xde0 || cap==0xb44 || cap==0xb60 || cap==0x8458 || cap==0x8037 || cap==0x2a01 || cap==0x2a02 || cap==0xbd0 || cap==0xb10 || cap==0x8861 || (cap>=0x809d && cap<=0x80a0) ||
        lighting_cap(cap) || (cap>=0xc60 && cap<=0xc63) || cap==0xb24 || cap==0xb42 || cap==0xbf1 || cap==0xbf2 || cap==0xd80 || (cap>=0xd90 && cap<=0xd98) || (cap>=0xdb0 && cap<=0xdb8) ||
        cap==gl_primitive_restart || cap==gl_primitive_restart_fixed || cap==gl_sample_mask || cap==gl_sample_shading ||
        cap==gl_rasterizer_discard || cap==gl_rescale_normal || cap==0x8642 || cap==0x8643 ||
        cap==gl_histogram || cap==gl_minmax || gl_regular_color_table(cap) || gl_convolution_target(cap) ||
        cap==gl_shared_texture_palette;
}
Matrix multiply(const Matrix& a,const Matrix& b){Matrix m{};for(unsigned c=0;c<4;++c)for(unsigned r=0;r<4;++r)for(unsigned k=0;k<4;++k)m[c*4+r]+=a[k*4+r]*b[c*4+k];return m;}
// 第十個 float4 合併次要色彩的 RGB 與獨立的霧化座標。
struct Vertex {
    Vec position{},color{},texcoord{},normal{},ambient{},diffuse{},specular{},emission{},shininess{},secondary_fog{};
    std::array<Vec,gl_fixed_texture_units-1> extra_texcoords{};
};
static_assert(sizeof(Vertex)==(10+gl_fixed_texture_units-1)*16);
static_assert(sizeof(Material)==6*16);
struct Fog {Vec color{};float density{1},start{},end{1},index{};unsigned mode{0x800},source{0x8452};};
struct PointParameters {
    std::array<float,3> attenuation{1,0,0};
    float minimum{},maximum{64},fade_threshold{1};
    unsigned sprite_origin{0x8ca2},sprite_r_mode{};
};

struct GlCompressedBlocks {
    std::vector<std::uint8_t> bytes;
    std::shared_ptr<GpuMemoryReservation> lease;
};
struct GlCompressedImage {
    unsigned width{},height{},depth{1},format{};
    std::shared_ptr<const GlCompressedBlocks> blocks;
    std::span<const std::uint8_t> bytes;
};
struct GlCompressedStorage {
    std::vector<std::shared_ptr<const GlCompressedImage>> levels;
    std::uint64_t revision{1},native_revision{};
    id<MTLTexture> native{nil};
    std::shared_ptr<GpuMemoryReservation> lease;
};
struct GlVolumeLevel {
    id<MTLTexture> native{nil};
    std::shared_ptr<GpuMemoryReservation> lease;
    unsigned level{},width{},height{},depth{},format{};
};
struct GlTextureRegion {
    unsigned level{},x{},y{},z{},width{},height{},depth{};
};
struct GlTexturePalette {
    unsigned format{0x1908},base{0x1908};
    std::shared_ptr<GpuMemoryReservation> lease;
    std::vector<float> entries;
    unsigned width()const{return static_cast<unsigned>(entries.size()/4);}
};
struct GlIndexedImage {
    unsigned width{},height{},depth{},format{};
    std::shared_ptr<GpuMemoryReservation> lease;
    std::vector<std::uint16_t> indices;
};
struct GlCubeLevel {
    std::array<GlVolumeLevel,gl_cube_face_count> faces{};
    std::array<std::shared_ptr<const GlCompressedImage>,gl_cube_face_count> compressed{};
    GlVolumeLevel cube;
    id<MTLTexture> layered_view{nil};
};
struct GlCubeStorage {
    std::map<unsigned,GlCubeLevel> levels;
    GlVolumeLevel mip_chain;
};
const GlVolumeLevel* gl_cube_face(const GlCubeStorage* storage,unsigned level,unsigned face){
    if(!storage)return nullptr;
    const auto found=storage->levels.find(level);
    return found==storage->levels.end()?nullptr:&found->second.faces[face];
}
struct GlMultisampleImage {
    unsigned width{},height{},layers{},samples{};
    bool fixed{true},immutable{};
};
struct GlBuffer;
struct GlTextureBufferView {
    id<MTLTexture> native{nil};
    std::shared_ptr<GraphicsResource> resource;
};
struct GlTextureBuffer {
    std::shared_ptr<GlBuffer> source;
    std::uint64_t offset{},size{}; // size 為零表示跟隨整份緩衝區的長度。
    unsigned format{0x8040};
    std::shared_ptr<GraphicsResource> expanded;
    std::uint64_t expanded_generation{};
};
inline constexpr std::array<unsigned,4> gl_identity_swizzle{0x1903,0x1904,0x1905,0x1906};
constexpr unsigned gl_texture_binding_target(unsigned pname){
    switch(pname){
    case 0x8068:return 0xde0;
    case 0x8069:return 0xde1;
    case 0x806a:return 0x806f;
    case 0x8514:return gl_texture_cube;
    case 0x8c1c:return gl_texture_1d_array;
    case 0x8c1d:return gl_texture_2d_array;
    case 0x900a:return gl_texture_cube_array;
    case 0x8c2c:return gl_texture_buffer;
    case 0x9104:return gl_texture_2d_ms;
    case 0x9105:return gl_texture_2d_ms_array;
    default:return 0;
    }
}
struct GlSamplerParameters {
    unsigned min{0x2702},mag{0x2601},s{0x2901},t{0x2901},r{0x2901};
    float anisotropy{1},lod_bias{},min_lod{-1000},max_lod{1000};
    unsigned compare_mode{},compare_func{0x203};
    // 整數邊框色依指定型別保存完整 32 位元。規格僅定義相容型別的取樣與查詢。
    GlTextureParameterType border_type{gl_texture_float};
    std::array<std::uint32_t,4> border{};
    double border_component(unsigned index)const{
        if(border_type==gl_texture_unsigned)return border[index];
        if(border_type==gl_texture_signed)return std::bit_cast<std::int32_t>(border[index]);
        return std::bit_cast<float>(border[index]);
    }
};
using GlObjectLabel=std::shared_ptr<const std::string>;
struct GlSampler : GlSamplerParameters {
    explicit GlSampler(unsigned name):name(name){}
    unsigned name;
    GlObjectLabel label;
};
struct GlTextureParameters : GlSamplerParameters {
    unsigned base_level{},max_level{1000},depth_mode{0x1909};
    float priority{1};
    bool generate_mipmap{};
    std::array<unsigned,4> swizzle=gl_identity_swizzle;
};
struct GlTextureViewRange {
    unsigned first_level{},levels{},first_layer{},layers{};
};
struct Texture : GlTextureParameters {
    bool created{};
    id<MTLTexture> native;
    std::shared_ptr<GpuMemoryReservation> lease;
    std::map<unsigned,unsigned> formats;
    std::shared_ptr<const GlTexturePalette> palette;
    std::map<std::pair<unsigned,unsigned>,std::shared_ptr<GlIndexedImage>> indexed;
    std::shared_ptr<const GlTexturePalette> sampled_palette;
    GlVolumeLevel indexed_sample;
    GlMultisampleImage multisample;
    GlTextureBuffer buffer_texture;
    std::map<unsigned,GlVolumeLevel> volume_levels;
    GlVolumeLevel volume_mips;
    std::shared_ptr<GlCubeStorage> cube;
    std::map<unsigned,std::shared_ptr<const GlCompressedImage>> compressed;
    std::shared_ptr<GlCompressedStorage> compressed_storage;
    id<MTLTexture> compressed_texture;
    std::shared_ptr<GpuMemoryReservation> compressed_lease;
    std::uint64_t compressed_revision{};
    unsigned compressed_format{},compressed_base{},immutable_levels{};
    GlTextureViewRange view;
    __weak id<MTLTexture> swizzle_source,swizzle_view;
    // 第一次綁定的目標（GL_TEXTURE_1D 0x0DE0／GL_TEXTURE_2D 0x0DE1）；之後綁到其他目標為 INVALID_OPERATION。1D 以高度 1 的 Metal 2D 貼圖保存。
    unsigned target{};
    GlObjectLabel label;
    unsigned visible_levels()const{return view.levels?view.levels:immutable_levels;}
    unsigned effective_base()const{return visible_levels()?std::min(base_level,visible_levels()-1):base_level;}
    unsigned effective_max()const{return visible_levels()?std::clamp(max_level,effective_base(),visible_levels()-1):max_level;}
};
const GlIndexedImage* gl_indexed_image(const Texture& texture,unsigned target,unsigned level){
    const auto found=texture.indexed.find({target,level});
    return found!=texture.indexed.end()?found->second.get():nullptr;
}
void gl_clear_indexed_image(Texture& texture,unsigned target,unsigned level){
    if(texture.indexed.erase({target,level})){
        texture.indexed_sample={};
        texture.sampled_palette.reset();
    }
}
GlCompressedImage gl_compressed_window(const GlCompressedImage& image,unsigned format,unsigned first,unsigned depth){
    const auto stride=gl_compressed_plane_bytes(format,image.width,image.height);
    return {image.width,image.height,depth,format,image.blocks,image.bytes.subspan(first*stride,depth*stride)};
}

std::shared_ptr<const GlCompressedImage> gl_compressed_image(const Texture& texture,unsigned target,unsigned level){
    if(texture.compressed_storage){
        if(level>=texture.view.levels)return {};
        const auto& image=texture.compressed_storage->levels[texture.view.first_level+level];
        const bool face=gl_is_cube_face(target);
        const auto first=texture.view.first_layer+(face?target-gl_cube_positive_x:0U);
        const auto depth=target==0x806f?image->depth:face?1U:texture.view.layers;
        if(first==0 && depth==image->depth && texture.compressed_format==image->format)return image;
        return std::make_shared<GlCompressedImage>(gl_compressed_window(*image,texture.compressed_format,first,depth));
    }
    if(gl_is_cube_face(target)){
        if(!texture.cube)return {};
        const auto found=texture.cube->levels.find(level);
        return found==texture.cube->levels.end()?nullptr:found->second.compressed[target-gl_cube_positive_x];
    }
    const auto found=texture.compressed.find(level);
    return found==texture.compressed.end()?nullptr:found->second;
}
void gl_set_compressed_cube_face(GlCubeLevel& level,unsigned face,std::shared_ptr<const GlCompressedImage> image){
    level.faces[face]={nil,{},0,image->width,image->height,1,image->format};
    level.compressed[face]=std::move(image);
    level.cube={};
    level.layered_view=nil;
}
bool gl_cube_complete(const Texture& texture,unsigned mip){
    if(texture.compressed_storage)return texture.target==gl_texture_cube && mip<texture.view.levels;
    if(!texture.cube)return false;
    const auto found=texture.cube->levels.find(mip);
    if(found==texture.cube->levels.end())return false;
    const auto& faces=found->second.faces;
    const auto& first=faces.front();
    if(!first.format || !first.width || first.width!=first.height)return false;
    return std::all_of(faces.begin(),faces.end(),[&](const auto& face){
        return face.format==first.format && face.width==first.width && face.height==first.height;
    });
}
// 貼圖視圖從有效基底層級起算，Metal 取樣器只套用視圖範圍內的 LOD。macOS 26 起可直接套用 LOD 偏移。
inline void gl_sampler_detail(MTLSamplerDescriptor* sampler,const GlSamplerParameters& parameters){
    sampler.maxAnisotropy=static_cast<NSUInteger>(std::round(parameters.anisotropy));
    const float last=sampler.lodMaxClamp;
    sampler.lodMinClamp=std::clamp(parameters.min_lod,0.F,last);
    sampler.lodMaxClamp=std::clamp(parameters.max_lod,sampler.lodMinClamp,last);
    if(parameters.compare_mode==0x884e)sampler.compareFunction=static_cast<MTLCompareFunction>(parameters.compare_func-0x200);
    if(parameters.s==0x812d || parameters.t==0x812d || parameters.r==0x812d){
        const auto r=parameters.border_component(0),g=parameters.border_component(1);
        const auto b=parameters.border_component(2),a=parameters.border_component(3);
        sampler.borderColor=a<=0?MTLSamplerBorderColorTransparentBlack:
            r>=1 && g>=1 && b>=1 && a>=1?MTLSamplerBorderColorOpaqueWhite:MTLSamplerBorderColorOpaqueBlack;
    }
    if(@available(macOS 26.0,*))sampler.lodBias=parameters.lod_bias;
}
struct TextureEnvironment {unsigned mode{};Vec color{};bool point_coord_replace{};};
struct alignas(16) GlFixedTextureStage {
    Vec color{};
    std::array<unsigned,4> state{};
};
static_assert(sizeof(GlFixedTextureStage)==32);
struct GlFixedTextureBinding {
    id<MTLTexture> image{nil};
    id<MTLSamplerState> sampler{nil};
    std::shared_ptr<GpuMemoryReservation> lease;
    GlFixedTextureStage stage;
    unsigned format{};
};
struct GlFixedFragmentTextures {
    GlFixedTextureBinding base;
    std::array<GlFixedTextureBinding,gl_fixed_texture_units-1> extra;
    bool multitexture{},point_replace_extra{};
};
struct GlFixedFragmentState {
    MTLPrimitiveType primitive{};
    unsigned height{},sample_coverage{UINT32_MAX},output_clamp_mask{};
    bool clearing{},fixed_graphics{},direct_texture{},point_sprite{},point_smooth{},logic{};
    bool programmable_vertex{},alpha_test{},alpha_to_one{};
    float alpha_scale{};
};
struct GlStencilFace {
    unsigned function{0x207},read_mask{UINT32_MAX},write_mask{UINT32_MAX},fail{0x1e00},depth_fail{0x1e00},pass{0x1e00};
    std::int32_t reference{};
};
struct GlStencil {
    GlStencilFace front,back,extension_back;
    unsigned clear{};
    bool extension_back_selected{};
};
// glPixelTransfer（GL_PIXEL_MODE_BIT）：色彩與深度的縮放／偏移、索引位移與 MAP_COLOR／MAP_STENCIL。
struct GlColorScaleBias {Vec scale{1,1,1,1},bias{};};
struct PixelTransferState {
    std::array<float,4> scale{1,1,1,1},bias{};
    float depth_scale{1},depth_bias{};
    int index_shift{},index_offset{};
    bool map_color{},map_stencil{};
    std::array<GlColorScaleBias,3> color_tables;
    GlColorScaleBias post_matrix;
    GlColorScaleBias post_convolution;
    struct ConvolutionParameters {GlColorScaleBias filter;Vec border{};unsigned mode{gl_convolution_reduce};};
    std::array<ConvolutionParameters,3> convolution;
};
// glTexGen 的單一座標：模式、物件平面與已換到眼座標的平面。
struct TexGen {unsigned mode{0x2400};std::array<double,4> object{},eye{};};
struct GlDrawBufferState {
    unsigned color_mask{15};
    bool blend_enabled{};
    std::array<unsigned,4> factors{1,0,1,0};
    std::array<unsigned,2> equations{0x8006,0x8006};
};
bool gl_second_blend_factor(unsigned factor){return factor==0x8589 || (factor>=0x88f9 && factor<=0x88fb);}
bool gl_uses_second_blend_source(const GlDrawBufferState& buffer){
    return std::any_of(buffer.factors.begin(),buffer.factors.end(),gl_second_blend_factor);
}
unsigned gl_draw_buffer_values(const GlDrawBufferState& buffer,unsigned pname,std::array<unsigned,4>& values){
    switch(pname){
    case 0xbe2:values[0]=buffer.blend_enabled;break;
    case 0xbe1:case 0x80c9:values[0]=buffer.factors[0];break;
    case 0xbe0:case 0x80c8:values[0]=buffer.factors[1];break;
    case 0x80cb:values[0]=buffer.factors[2];break;
    case 0x80ca:values[0]=buffer.factors[3];break;
    case 0x8009:values[0]=buffer.equations[0];break;
    case 0x883d:values[0]=buffer.equations[1];break;
    case 0xc23:
        for(unsigned i=0;i<values.size();++i)values[i]=(buffer.color_mask>>i)&1U;
        return 4;
    default:return 0;
    }
    return 1;
}
constexpr bool gl_front_color_buffer(unsigned value){
    return value==0x400 || value==0x404 || value==0x406 || value==0x408;
}
constexpr bool gl_back_color_buffer(unsigned value){
    return value==0x402 || value==0x405 || value==0x406 || value==0x408;
}
MTLColorWriteMask gl_color_write_mask(unsigned mask){
    return (mask&1U?MTLColorWriteMaskRed:0)|(mask&2U?MTLColorWriteMaskGreen:0)|
           (mask&4U?MTLColorWriteMaskBlue:0)|(mask&8U?MTLColorWriteMaskAlpha:0);
}
constexpr Vec gl_pack_color_components(Vec rgba,unsigned format,bool sum_luminance){
    switch(format){
    case 0x1904:return {rgba[1],0,0,0};
    case 0x1905:return {rgba[2],0,0,0};
    case 0x1906:return {rgba[3],0,0,0};
    case 0x1909:case 0x190a:return {sum_luminance?rgba[0]+rgba[1]+rgba[2]:rgba[0],rgba[3],0,0};
    case 0x8000:return {rgba[3],rgba[2],rgba[1],rgba[0]};
    case 0x80e0:case 0x80e1:std::swap(rgba[0],rgba[2]);break;
    default:break;
    }
    return rgba;
}
constexpr bool gl_float_read_type(unsigned type){
    return type==0x1406 || type==0x140b || type==0x8c3b;
}
using GlViewportValues=std::array<double,4>;
struct GlViewportState {
    GlViewportValues box{};
    std::array<int,4> scissor{};
    std::array<double,2> depth{0,1};
    bool scissor_enabled{};
};
struct State {
    Vec color{1,1,1,1},texcoord{0,0,0,1},normal{0,0,1,0},clear{};
    Vec secondary_color{0,0,0,1};float fog_coord{};
    std::array<Light,8> lights=default_lights();std::array<Material,2> materials;
    Fog fog;
    std::array<unsigned,gl_hint_targets.size()> hints=[] {
        std::array<unsigned,gl_hint_targets.size()> values;
        values.fill(0x1100); // GL_DONT_CARE
        return values;
    }();
    GlStencil stencil;PixelTransferState transfer;
    // glClearAccum（GL_ACCUM_BUFFER_BIT）與 glLogicOp（GL_COLOR_BUFFER_BIT）。
    Vec accum_clear{};unsigned logic_op{0x1503};
    double depth_clear{1};bool depth_write{true};
    std::array<float,2> polygon_offset{};
    // DRAW_BUFFERi 的狀態隨索引保存，附件名稱由 framebuffer 的 glDrawBuffers 對應。
    std::array<GlDrawBufferState,gl_draw_buffer_count> draw_buffers{};
    Vec blend_color{};
    unsigned clamp_vertex{1},clamp_fragment{gl_fixed_only},clamp_read{gl_fixed_only};
    unsigned index_mask{UINT32_MAX};float line_width{1},point_size{1};std::array<float,2> pixel_zoom{1,1};unsigned render_mode{0x1c00};
    PointParameters point;
    unsigned texture_color_op{4},texture_alpha_op{4},texture_arguments{};
    bool texture_combine_enabled{};
    std::array<TextureEnvironment,gl_texture_unit_count> environments{};unsigned alpha_func{0x207};float alpha_ref{};
    struct VolumeUnit {unsigned binding{};bool enabled{};};
    std::array<VolumeUnit,std::tuple_size_v<decltype(environments)>> volume_units{};
    std::array<std::array<unsigned,2>,std::tuple_size_v<decltype(environments)>> multisample_units{};
    unsigned cull_face{0x405},front_face{0x901};
    unsigned shade_model{0x1d01},provoking_vertex{gl_last_vertex_convention};
    unsigned depth_func{0x201},binding{},matrix_mode{0x1700},read_buffer{0x405},clip_control{};
    std::array<unsigned,gl_draw_buffer_count> window_draw_buffers{0x405};
    std::array<GlViewportState,gl_viewport_limit> viewports{};
    std::set<unsigned> enabled{0xbd0,0x809d};
    float sample_coverage{1};
    float min_sample_shading{};
    bool sample_coverage_invert{};
    std::uint32_t sample_mask{UINT32_MAX};
    // RGBA 像素格式下索引與邊旗標只保存、查詢與還原；光柵位置依模型視圖、投影與視埠換算成視窗座標。
    double current_index{1},clear_index{},raster_index{1},raster_distance{};bool edge_flag{true},raster_valid{true};
    Vec raster_position{0,0,0,1},raster_color{1,1,1,1},raster_texcoord{0,0,0,1},raster_secondary_color{0,0,0,1};
    unsigned list_base{};
    // GL_TEXTURE_1D 的綁定；名稱 0 對應 MetalGl::texture_1d_default 槽，與 2D 的預設貼圖分開。
    struct TextureUnit {
        unsigned binding_1d{},binding_cube{},binding_buffer{},target_mask{},texgen_mask{};
        std::array<unsigned,3> array_bindings{};
        Vec coord{0,0,0,1},raster_coord{0,0,0,1};
        std::array<TexGen,4> texgen{{{0x2400,{1,0,0,0},{1,0,0,0}},{0x2400,{0,1,0,0},{0,1,0,0}},{},{}}};
    };
    std::array<TextureUnit,std::tuple_size_v<decltype(environments)>> texture_units{};
    Vec light_model_ambient{.2F,.2F,.2F,1};bool light_model_local{},light_model_two_side{};unsigned light_model_color_control{0x81f9};
    unsigned color_material_face{0x408},color_material_mode{0x1602};
    // glMapGrid1／2：{分段數,起點,終點}、{u 分段,u1,u2,v 分段,v1,v2}。
    std::array<double,3> grid1{1,0,1};std::array<double,6> grid2{1,0,1,1,0,1};
    // glClipPlane：GL_CLIP_PLANE0～7 的眼座標平面（GL_TRANSFORM_BIT）。
    std::array<std::array<double,4>,8> clip_planes{};
    // glLineStipple（GL_LINE_BIT）與 glPolygonStipple（GL_POLYGON_STIPPLE_BIT）：預設全部繪製。
    unsigned line_stipple_factor{1},line_stipple_pattern{0xffff};std::array<std::uint32_t,32> polygon_stipple=[]{std::array<std::uint32_t,32> rows{};rows.fill(UINT32_MAX);return rows;}();
};
struct Array {int size{};unsigned type{};std::vector<std::uint8_t> bytes;bool enabled{};};
using FixedArrays=std::array<Array,gl_client_array_count>;
// 同一個檢視可同時掛多個繪圖內容（例如程式先後建立兩個裝置）：layers 依掛接順序記錄各自的圖層，卸除時把檢視交還仍在使用者。
struct ViewUse {unsigned count{};CALayer* original;bool wanted{};std::vector<CALayer*> layers;};
std::map<void*,ViewUse> metal_view_users;
#include "metal_gl_reset.inc"
// 命令緩衝只是被別處的 GPU 錯誤復原波及（IOGPU InnocentVictim：其他程序或佇列的命令故障，系統重設 GPU 時丟棄了在途批次），
// 自己沒有故障的 encoder：裝置仍可用，只遺失這一批的結果（等同一幀內容未定義），不中止客體。
// 10 秒內超過 16 次視為持續性故障，仍交回呼叫端報錯。
static bool metal_innocent_victim(id<MTLCommandBuffer> command){
    if(command.status!=MTLCommandBufferStatusError || !command.error)return false;
    if(!metal_gpu_innocent_victim(command.error))return false;
    NSString* text=command.error.localizedDescription;
    static std::mutex mutex;static std::deque<std::chrono::steady_clock::time_point> recent;
    const std::lock_guard lock(mutex);const auto now=std::chrono::steady_clock::now();
    while(!recent.empty() && now-recent.front()>std::chrono::seconds(10))recent.pop_front();
    if(recent.size()>=16)return false;
    recent.push_back(now);
    std::fprintf(stderr,"[metal-innocent-victim] 丟棄被 GPU 錯誤復原波及的命令緩衝 %s：%s\n",command.label?command.label.UTF8String:"?",text.UTF8String);
    return true;
}
std::uint64_t metal_stall_threshold_us();
// 完成回呼與編碼執行緒不直接等磁碟。先留下當下的時間，背景工作只持有整行的副本，
// 不延長命令緩衝或資源生命週期。只有開啟診斷且實際有輸出才建立佇列。
class MetalTraceOutput {
    dispatch_queue_t queue_=dispatch_queue_create("x64arm.metal.trace",DISPATCH_QUEUE_SERIAL);
    dispatch_semaphore_t space_=dispatch_semaphore_create(4096);
    std::atomic<bool> failed_{};
public:
    ~MetalTraceOutput(){
        dispatch_sync(queue_,^{});
        if(failed_.load(std::memory_order_relaxed))std::fputs("Metal 診斷寫入失敗，紀錄不完整。\n",stderr);
    }
    void write(std::FILE* file,std::array<char,384> text,std::size_t size){
        // 寫入端長期跟不上時才讓產生端等待，保持有界且不漏掉任何一筆長幀。
        dispatch_semaphore_wait(space_,DISPATCH_TIME_FOREVER);
        dispatch_async(queue_,^{
            if(std::fwrite(text.data(),1,size,file)!=size)failed_.store(true,std::memory_order_relaxed);
            dispatch_semaphore_signal(space_);
        });
    }
};
[[gnu::format(printf,2,3)]] void metal_trace_line(std::FILE* file,const char* format,...){
    static const bool sync=[] {const char* value=std::getenv("X64ARM_METAL_TRACE_SYNC");return value && *value=='1';}();
    va_list args;va_start(args,format);
    std::array<char,384> text{};
    const int size=sync?-1:std::vsnprintf(text.data(),text.size(),format,args);
    va_end(args);
    if(size<0 || static_cast<std::size_t>(size)>=text.size()){
        va_start(args,format);std::vfprintf(file,format,args);va_end(args);return;
    }
    static MetalTraceOutput output;
    output.write(file,text,static_cast<std::size_t>(size));
}
// 與既有長幀紀錄共用門檻；只在診斷時量 CPU，區分實際工作與等待。
class MetalStallScope {
    const char* name_;std::uint64_t shader_,ticket_,started_{},cpu_{};unsigned stage_;
    static std::uint64_t cpu_now(){timespec value{};return clock_gettime(CLOCK_THREAD_CPUTIME_ID,&value)==0?
        static_cast<std::uint64_t>(value.tv_sec)*1000000000+static_cast<std::uint64_t>(value.tv_nsec):0;}
public:
    explicit MetalStallScope(const char* name,std::uint64_t shader=0,unsigned stage=UINT32_MAX,std::uint64_t ticket=0):name_(name),shader_(shader),ticket_(ticket),stage_(stage){
        if(metal_stall_threshold_us()){cpu_=cpu_now();started_=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}}
    ~MetalStallScope(){finish();}
    // 同一筆提交分段計時，沿用執行緒、批次序號與門檻。未開啟追蹤時不讀取時鐘。
    void next(const char* name){
        if(!started_)return;
        finish();name_=name;cpu_=cpu_now();started_=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    }
    void finish(){
        if(!started_)return;
        const auto elapsed=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started_;
        started_=0;
        if(elapsed/1000<metal_stall_threshold_us())return;
        const auto cpu=cpu_now();const auto now=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        metal_trace_line(stderr,"slow_service pid=%d thread=0 host_thread=%llu shader=%llu ticket=0x%llx stage=%u cpu_us=%llu duration_us=%llu end_unix_us=%lld name=stall:%s\n",
            static_cast<int>(::getpid()),static_cast<unsigned long long>(std::hash<std::thread::id>{}(std::this_thread::get_id())),
            static_cast<unsigned long long>(shader_),static_cast<unsigned long long>(ticket_),stage_,static_cast<unsigned long long>(cpu_ && cpu>=cpu_?(cpu-cpu_)/1000:0),
            static_cast<unsigned long long>(elapsed/1000),static_cast<long long>(now),name_);
    }
};
#include "metal_library_cache.inc"
#include "metal_programmable_types.inc"
static std::uint32_t metal_batch_limit();
id<MTLTexture> metal_shader_texture(const GraphicsView&);

#include "metal_gl_program_types.inc"
struct GlImmediateVertices {
    GlVertexArray generic;
    FixedArrays conventional;
    unsigned count{};
};
struct CapturedGlDraw {
    FixedArrays fixed;
    std::optional<GlVertexArray> attributes;
    std::size_t bytes{};
};
struct Command {
    GlOperation op;
    std::vector<std::uint64_t> args;
    std::vector<std::uint8_t> data;
    std::shared_ptr<CapturedGlDraw> draw{};
    std::size_t size()const{return sizeof(Command)+args.size()*sizeof(args[0])+data.size()+(draw?draw->bytes:0);}
};
struct GlDisplayList {std::vector<Command> commands;GlObjectLabel label;};
#include "metal_immediate_present.inc"
#include "metal_frame_interpolation.inc"
#include "metal_interpolation_present.inc"
// 長幀診斷：X64ARM_TRACE_STALLS=<毫秒門檻>（未設定時關閉）時，編碼端單一工作與單一命令緩衝的 GPU 時間超過門檻就輸出一行，
// 格式與 slow_service 相同（end_unix_us 為輸出時刻），可和 Present 時間對照。
std::uint64_t metal_stall_threshold_us(){static const std::uint64_t value=[]()->std::uint64_t{const auto* text=std::getenv("X64ARM_TRACE_STALLS");
    return text?std::max<std::uint64_t>(1,std::strtoull(text,nullptr,10))*1000:0;}();return value;}
void metal_stall_note(const char* name,std::uint64_t duration_us,const char* operation=nullptr){
    if(!metal_stall_threshold_us() || duration_us<metal_stall_threshold_us())return;
    const auto now=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    metal_trace_line(stderr,"slow_service pid=%d thread=0 duration_us=%llu end_unix_us=%lld operation=%s name=stall:%s\n",static_cast<int>(::getpid()),
        static_cast<unsigned long long>(duration_us),static_cast<long long>(now),operation?operation:"none",name);
}
#include "metal_command_thread.inc"
#include "metal_upload_lane.inc"
class MetalGl final:public NativeOpenGlContext {
    MetalSharedFrame exported_frame_;
    id<MTLDevice> device_;id<MTLCommandQueue> queue_;id<MTLLibrary> library_;
    id<MTLTexture> color_,front_,depth_;id<MTLCommandBuffer> commands_;
    id<MTLTexture> window_ms_color_,window_ms_front_,window_ms_depth_;
    const unsigned window_samples_;
    bool window_swapped_{};
    // 2 倍放大（X64ARM_PRESENT_UPSCALE=2）：呈現時以 MetalFX 空間放大把 color_ 放大到顯示表面的大小。
    // 放大器不可用（macOS 13 以前或裝置不支援）時 present_scale_ 維持 1，由系統依視圖大小縮放。
    id present_scaler_=nil;id<MTLTexture> present_upscaled_=nil,present_upscaled_generated_=nil;unsigned present_scale_=1;
    // 畫面內插（見 metal_frame_interpolation.inc）：graphics_present 取得生成畫面後交給 swap 先行呈現。尺寸改變時重建。
    std::unique_ptr<MetalFrameInterpolation> interpolation_;std::atomic<bool> interpolation_active_{false};bool interpolation_tried_=false;
    // 程式不要求垂直同步（呈現間隔 0）而兩組呈現快照都還在送出時，這一張不交給內插器也不送出（見 interpolation_skip）。
    bool interpolation_drop_=false;
    bool interpolation_skip(){
        // 內插把真實幀率壓在更新率的一半；讀取畫面這類以數百 FPS 空轉、進度逐幀推進的階段會被拖慢數倍
        //（FINAL FANTASY VII REBIRTH 讀檔 107 → 459 秒）。程式自己不等垂直同步時，來不及送出的畫面直接略過，程式不被擋住；
        // 幀率低於更新率一半的一般場景永遠有空的快照，行為不變。X64ARM_PRESENT_INTERPOLATION_DROP=0 恢復一律等待。
        static const bool enabled=[] {const char* text=std::getenv("X64ARM_PRESENT_INTERPOLATION_DROP");return !text || std::string_view(text)!="0";}();
        return enabled && interval_==0 && interpolation_ && interpolation_presenter_ && !interpolation_presenter_->ready();
    }
    bool interpolation_fed_=false; // 交換鏈呈現（graphics_present）已把這張畫面交給內插器；直接呼叫 swap 的 D3D9／OpenGL 由 swap 自己交付。 // interpolation_active_：這個表面已建立內插器（才強制垂直同步、每幀取兩個 drawable）。
    id<MTLTexture> interpolated_=nil;static inline std::atomic<std::uint64_t> interpolated_frames_{0},interpolation_missed_{0};
    CFTimeInterval present_last_=0,present_interval_=0;
    // 遊戲自己的升頻（XeSS／FSR）啟用時停用內建的補幀與 2 倍放大：drawable 回到交換鏈尺寸（由系統縮放到視窗大小），
    // 補幀器拆除；遊戲銷毀升頻情境後重建。只在狀態改變時處理，先送出並等待在途工作，避免與呈現執行緒的快照交錯。
    bool external_upscaler_=false;
    void sync_external_upscaler(){
        const bool external=game_upscaler_active();if(external==external_upscaler_)return;
        flush(true);finish_immediate_present();external_upscaler_=external;present_scaler_reset(width_,height_);
        if(layer_){layer_.drawableSize=CGSizeMake(width_*present_scale_,height_*present_scale_);layer_.displaySyncEnabled=interval_!=0;}
        std::fprintf(stderr,"[present] 遊戲升頻%s：內建補幀與 2 倍放大%s\n",external?"啟用":"關閉",external?"停用":"恢復");
    }
    void present_scaler_reset(unsigned w,unsigned h){
        present_scaler_=nil;present_upscaled_=nil;present_upscaled_generated_=nil;present_scale_=1;
        interpolation_presenter_.reset();present_queue_active_.store(false,std::memory_order_release);interpolation_.reset();interpolation_active_.store(false,std::memory_order_release);interpolation_tried_=false;interpolated_=nil;present_last_=0;present_interval_=0;
        const auto scale=external_upscaler_?1U:native_present_upscale();if(scale<2)return;
        if(@available(macOS 13.0,*)){
            if(![MTLFXSpatialScalerDescriptor supportsDevice:device_])return;
            auto descriptor=[MTLFXSpatialScalerDescriptor new];descriptor.inputWidth=w;descriptor.inputHeight=h;descriptor.outputWidth=w*scale;descriptor.outputHeight=h*scale;
            descriptor.colorTextureFormat=MTLPixelFormatBGRA8Unorm;descriptor.outputTextureFormat=MTLPixelFormatBGRA8Unorm;
            descriptor.colorProcessingMode=MTLFXSpatialScalerColorProcessingModePerceptual;
            id<MTLFXSpatialScaler> scaler=[descriptor newSpatialScalerWithDevice:device_];if(!scaler)return;
            auto target=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w*scale height:h*scale mipmapped:NO];
            target.storageMode=MTLStorageModePrivate;target.usage=scaler.outputTextureUsage|MTLTextureUsageShaderRead;
            auto output=[device_ newTextureWithDescriptor:target],generated=[device_ newTextureWithDescriptor:target];if(!output || !generated)return;
            present_scaler_=scaler;present_upscaled_=output;present_upscaled_generated_=generated;present_scale_=scale;
        }
    }
    bool commands_gpu_work_{};
    id<MTLEvent> handoff_event_;std::uint64_t handoff_value_{};
    // 只借用這批 graphics_pending_ 已保留的實體身分。提交時一併移到 Flight，退役後不再使用。
    const GraphicsObject* pending_handoff_{};
    static bool present_handoff_enabled(){
        static const bool enabled=[] {const auto* v=std::getenv("X64ARM_METAL_PRESENT_SIGNAL");return !v || std::string_view(v)!="0";}();
        return enabled;
    }
    NSView* view_{};CAMetalLayer* layer_{};
    std::unique_ptr<MetalImmediatePresenter> immediate_presenter_;
    std::unique_ptr<MetalInterpolationPresenter> interpolation_presenter_; // 畫面內插或垂直同步時的呈現執行緒（見 metal_interpolation_present.inc）。
    std::atomic<bool> present_queue_active_{false}; // 呈現執行緒存在（供其他執行緒的就緒查詢讀取）。
    bool immediate_unavailable_{};
    static bool immediate_present_enabled(){static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_IMMEDIATE_PRESENT");return !value || std::string_view(value)=="1";}();return enabled;}
    static bool upscaled_immediate_present() noexcept {static const bool enabled=[]{const char* value=std::getenv("X64ARM_METAL_UPSCALE_IMMEDIATE");return !value || std::string_view(value)!="0";}();return enabled;}
    void finish_immediate_present(){interpolation_presenter_.reset();present_queue_active_.store(false,std::memory_order_release);if(immediate_presenter_){immediate_presenter_->finish();immediate_presenter_->report();immediate_presenter_.reset();}}
    std::shared_ptr<GpuMemoryReservation> surface_;
    std::vector<std::shared_ptr<GpuMemoryReservation>> pending_leases_;
    // 固定與可程式化 OpenGL 共用 context 配額，不隨 program 數目相乘。
    BoundedCache<id<MTLRenderPipelineState>> gl_pipelines_{2U<<20,metal_cache_entries("X64ARM_METAL_GL_PIPELINE_CACHE_ENTRIES",512)};
    std::array<id<MTLFunction>,2> gl_legacy_vertex_functions_{};
    id<MTLFunction> gl_legacy_pixel_vertex_{nil};
    bool fixed_targets_set_{};GraphicsView fixed_color_,fixed_depth_,fixed_texture_;std::shared_ptr<GraphicsSampler> fixed_sampler_;
    std::array<std::uint32_t,12> fixed_stencil_{};
    std::shared_ptr<GraphicsResource> fixed_visibility_;std::uint32_t fixed_visibility_offset_{};
    struct GlQueryRange {std::shared_ptr<GraphicsResource> buffer;unsigned first{},count{};};
    struct GlQuery {
        unsigned name{},target{};
        std::vector<GlQueryRange> ranges;
        std::shared_ptr<const std::atomic<bool>> done;
        std::shared_ptr<const GraphicsTimestampFuture> start,end;
        std::uint64_t result{};
        GlObjectLabel label;
        bool ready()const{
            return (!done || done->load(std::memory_order_acquire)) &&
                   (!start || start->done.load(std::memory_order_acquire)) &&
                   (!end || end->done.load(std::memory_order_acquire));
        }
    };
    struct GlVisibilitySlot {std::shared_ptr<GraphicsResource> buffer;unsigned offset{};MTLVisibilityResultMode mode{MTLVisibilityResultModeCounting};};
    std::map<unsigned,std::shared_ptr<GlQuery>> gl_queries_;
    std::shared_ptr<GlQuery> gl_occlusion_query_,gl_elapsed_query_,gl_conditional_query_,gl_feedback_query_;
    bool gl_conditional_discard_{};
    std::shared_ptr<GraphicsResource> gl_visibility_pool_;
    unsigned next_gl_query_{1},gl_visibility_cursor_{};
    GlVisibilitySlot gl_visibility_slot();
    std::uint64_t gl_query(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    void gl_poll_query(const GlQuery&);
    void gl_wait_query(GlQuery&,const char*);
    std::uint64_t gl_query_result(GlQuery&);
    struct GlSync {
        id<MTLSharedEvent> event;
        std::shared_ptr<OpenGlSyncCompletion> completion=std::make_shared<OpenGlSyncCompletion>();
        std::shared_ptr<SharedWake> wake;
        GlObjectLabel label;
        OpenGlSyncResult status()const;
    };
    GlSharedNames<std::shared_ptr<GlSync>> gl_syncs_;
    std::uint64_t gl_sync(GlOperation,std::span<const std::uint64_t>,std::span<std::uint8_t>);
    GlSharedNames<Texture,true> textures_;
    Texture volume_default_,cube_default_,texture_buffer_default_;
    std::array<Texture,3> array_defaults_;
    std::array<GlTextureBufferView,3> texture_buffer_fallbacks_;
    unsigned texture_buffer_alignment_{};
    std::uint64_t gl_texture_buffer_direct_{},gl_texture_buffer_expanded_{};
    std::array<std::uint64_t,2> gl_native_indirect_draws_{};
    std::array<Texture,2> multisample_default_;
    std::array<Texture,6> multisample_fallback_;
    GlVolumeLevel volume_fallback_;
    GlVolumeLevel cube_fallback_;
    static constexpr unsigned max_volume_size=2048;
    struct TextureLevelInfo {
        unsigned width{},height{},format{};
        std::array<unsigned,4> bits{};
        unsigned depth{},luminance{},intensity{};
        bool compressed{};
        std::size_t compressed_bytes{};
        unsigned volume_depth{};
        unsigned samples{};
        bool fixed_samples{true};
    };
    std::map<unsigned,TextureLevelInfo> proxy_levels_;
    std::array<TextureLevelInfo,2> multisample_proxy_;
    std::uint64_t gl_native_bc_uploads_{},gl_decoded_bc_uploads_{};
    void texture_level(GlOperation,std::span<const std::uint64_t>,std::span<std::uint8_t>);
    static TextureLevelInfo gl_level_info(unsigned width,unsigned height,unsigned depth,unsigned internal,MTLPixelFormat);
    MetalPendingObjects graphics_pending_;
    // 診斷（X64ARM_METAL_LABELS）：本批次編碼過的命令；GPU 不完成時列出，間接命令另讀出參數（GPU 端可能才寫入）。
    struct HangBinding {std::string tag;id<MTLBuffer> buffer;std::uint64_t first{},count{};unsigned format{};};
    struct HangLabel {std::string name;id<MTLBuffer> buffer;std::uint64_t offset{};unsigned words{};std::vector<HangBinding> bindings{};std::uint64_t vertices{};};
    // GPU 剖析的階段時間戳：頂點（分箱）與片段各自的起訖，只在剖析模式配置。
    id<MTLCounterSampleBuffer> hang_samples_;
    id<MTLCounterSampleBuffer> gpu_profile_samples(unsigned count=4){
        static id<MTLCounterSet> counters=nil;static bool checked=false;
        if(!checked){checked=true;if([device_ supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary])for(id<MTLCounterSet> set in device_.counterSets)if([set.name isEqualToString:MTLCommonCounterSetTimestamp])counters=set;}
        if(!counters)return nil;
        auto descriptor=[MTLCounterSampleBufferDescriptor new];descriptor.counterSet=counters;descriptor.sampleCount=count;descriptor.storageMode=MTLStorageModeShared;
        NSError* error=nil;return [device_ newCounterSampleBufferWithDescriptor:descriptor error:&error];
    }
    // 非同步剖析（metal_gpu_profile_async）：每個命令緩衝一個時間戳緩衝，encoder 依建立順序各取一段索引（繪製 4 個：頂點起訖、片段起訖；
    // 運算 2 個：encoder 起訖）。label 是 encoder 建立時 hang_labels_ 的位置，標籤區間到下一段為止。
    double commands_begin_{};
    static std::FILE* metal_timeline(){return gpu_timeline();}
    struct ProfileSegment {std::size_t label{};unsigned base{};bool compute{};};
    static constexpr unsigned kProfileSamples=2048;
    id<MTLCounterSampleBuffer> profile_buffer_;unsigned profile_used_{};std::vector<ProfileSegment> profile_segments_;
    std::optional<unsigned> profile_reserve(bool compute){
        if(!metal_gpu_profile_async())return std::nullopt;
        const unsigned count=compute?2U:4U;
        if(!profile_buffer_){profile_buffer_=gpu_profile_samples(kProfileSamples);profile_used_=0;}
        if(!profile_buffer_ || profile_used_+count>kProfileSamples)return std::nullopt;
        const auto base=profile_used_;profile_used_+=count;profile_segments_.push_back({hang_labels_.size(),base,compute});return base;
    }
    // GPU 剖析的鍵：第一個標籤（去掉 dispatch 群組數），加上 draw 次數級距與第一個 draw 的著色器。
    static std::string metal_gpu_profile_key(const std::vector<HangLabel>& labels){
        if(labels.empty())return {};
        std::string key=labels.front().name;
        if(key.rfind("cs ",0)==0){if(const auto last=key.rfind(' ');last>2)key.resize(last);return key;}
        unsigned draws=0;const std::string* first_draw=nullptr;
        for(const auto& label:labels)if(label.name.rfind("draw",0)==0 || label.name=="indirect-draw"){if(!draws)first_draw=&label.name;++draws;}
        if(!draws)return key;
        if(key.rfind("pass",0)!=0)key="pass ?";
        if(draws<=2 && first_draw)return key+" "+*first_draw;
        unsigned bucket=4;while(bucket<draws)bucket*=4;
        return key+" draws<="+std::to_string(bucket);
    }
    struct Flight {id<MTLCommandBuffer> command;std::vector<std::shared_ptr<GpuMemoryReservation>> leases;MetalPendingObjects objects;std::vector<Texture> textures;std::shared_ptr<std::atomic<bool>> done;std::shared_ptr<MetalFenceRelays> relays;std::vector<HangLabel> labels;
        const GraphicsObject* return_signal{};
        bool light{}; // 命令很少，不占在途名額（見 flights_full）
        bool frame{}; // 這一批以呈現交接結尾＝一幀的最後一批
    };
    std::deque<Flight> flights_;std::size_t heavy_flights_{},queued_frames_{};
    std::vector<HangLabel> hang_labels_;
    void hang_note(const std::string& name,id<MTLBuffer> buffer=nil,std::uint64_t offset=0,unsigned words=0){hang_labels_.push_back({name,buffer,offset,words});}
    static std::string hang_describe(const HangLabel& label){
        auto text=label.name;
        if(label.buffer && label.buffer.contents && label.offset+label.words*4<=label.buffer.length){
            const auto* values=reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(label.buffer.contents)+label.offset);
            text+=" args=";for(unsigned i=0;i<label.words;++i)text+=(i?",":"")+std::to_string(values[i]);
        }else if(label.buffer)text+=" args=private";
        for(const auto& binding:label.bindings){
            text+=" {"+binding.tag+" fmt"+std::to_string(binding.format)+" len"+std::to_string(binding.buffer.length)+" first"+std::to_string(binding.first)+" count"+std::to_string(binding.count);
            if(binding.buffer.contents){
                const auto end=std::min<std::uint64_t>(binding.buffer.length,binding.count?binding.first+binding.count:binding.buffer.length);
                const auto* bytes=static_cast<const std::uint8_t*>(binding.buffer.contents);std::uint32_t top=0;std::uint64_t nonzero=0;
                for(auto at=binding.first;at+4<=end;at+=4){std::uint32_t value;std::memcpy(&value,bytes+at,4);top=std::max(top,value);nonzero+=value!=0;}
                text+=" umax"+std::to_string(top)+" nz"+std::to_string(nonzero)+" head";
                for(auto at=binding.first;at+4<=end && at<binding.first+48;at+=4){std::uint32_t value;std::memcpy(&value,bytes+at,4);text+=","+std::to_string(value);}
            }
            text+="}";
        }
        hang_dump(label);
        return text;
    }
    // 診斷 X64ARM_METAL_HANG_DUMP_DIR=<目錄>＋X64ARM_METAL_HANG_DUMP_KEYS=<內容雜湊,…>：GPU 卡住時把命中著色器的各繫結範圍
    // （每個最多 4 MiB）寫成 <序號>-<雜湊>-<tag>.bin，內容是卡住當下的記憶體，用來核對迴圈次數等資料。
    static void hang_dump(const HangLabel& label){
        static const char* const dir=std::getenv("X64ARM_METAL_HANG_DUMP_DIR");static const char* const keys=std::getenv("X64ARM_METAL_HANG_DUMP_KEYS");
        if(!dir || !keys || label.name.size()<19)return;
        const auto hash=label.name.substr(3,16);
        if(std::string_view(keys)!="*" && std::string_view(keys).find(hash)==std::string_view::npos)return;
        static std::atomic<unsigned> serial{0};const auto index=serial++;if(index>=256)return;
        for(const auto& binding:label.bindings){
            if(!binding.buffer.contents || binding.first>=binding.buffer.length)continue;
            const auto end=std::min<std::uint64_t>(binding.buffer.length,binding.count?binding.first+binding.count:binding.buffer.length);
            const auto size=std::min<std::uint64_t>(end-binding.first,4u<<20);
            char name[64];std::snprintf(name,sizeof name,"/%03u-%s-%s.bin",index,hash.c_str(),binding.tag.c_str());
            if(auto* out=std::fopen((std::string(dir)+name).c_str(),"wb")){std::fwrite(static_cast<const std::uint8_t*>(binding.buffer.contents)+binding.first,1,size,out);std::fclose(out);}
        }
    }
    // glDeleteTextures 後仍可能被已編碼／在途命令引用的紋理（連同 GPU 額度）：送出時掛到該批次，批次完成才釋放，
    // 不必為刪除整個同步等 GPU（D3D9 每次把第 0 層貼圖設為 NULL 都會刪除名稱 1）。X64ARM_METAL_DELETE_SYNC=1 恢復同步。
    std::vector<Texture> retired_textures_;
    std::size_t flight_limit_{3},flight_peak_{};bool flight_explicit_{};
    // 在途名額的自動調整（見 tune_flights）；呼叫端或診斷指定固定值時不調整。
    static constexpr std::size_t flight_base=3,flight_most=6;
    bool flight_fixed_{};unsigned flight_window_{},flight_waited_{},flight_starved_{},flight_calm_{};
    unsigned retired_batches_{};
    std::uint64_t wait_count_{},wait_ns_{},resource_wait_count_{};
    std::uint64_t constant_upload_skips_{},constant_upload_saved_bytes_{};
    // 鍵為數百位元組的二進位欄位串接；有序 map 每次查找要做十幾次長字串比較，改為雜湊。
    std::unordered_map<std::string,id<MTLRenderPipelineState>> graphics_pipelines_;
    // 只有編碼端碰觸表格。編譯回呼只持有單一結果，不延長整個裝置或繪製快照的生命期。
    struct QueuedPipeline {
        id<MTLFunction> vertex,fragment;
        id<MTLRenderPipelineState> pipeline;
        std::atomic<bool> done{};
        dispatch_semaphore_t finished=dispatch_semaphore_create(0); // 完成時發出一次，讓等待端能定時醒來準備後面的管線
        std::uint64_t expires{};
        std::atomic<std::uint64_t> created{}; // 送出到完成的時間（奈秒），診斷用
        bool slow{},warm{}; // warm：由 graphics_warm_step 建立，完成後即釋放。
    };
    // D3D12 管線預熱（見 graphics_warm_step），只有編碼端碰觸。
    // variant：這條管線還在等的著色器變體（見 shader_variant）；warm_variant_ 是目前這次預熱剛排入或正在等的變體。
    struct WarmEntry {GraphicsPipelineWarm item;std::shared_ptr<MetalPendingLibrary> variant;bool variant_only{};}; // variant_only：超過預熱上限，只先編好變體
    std::deque<WarmEntry> warm_queue_;unsigned warm_accepted_{};bool warm_pending_{},warming_{},warm_variant_only_{};std::shared_ptr<MetalPendingLibrary> warm_variant_;
    std::unordered_set<std::uint64_t> warm_drawn_;std::map<std::array<std::uint32_t,4>,std::shared_ptr<GraphicsResource>> warm_targets_;
    std::map<std::string,std::shared_ptr<QueuedPipeline>> queued_pipelines_;
    template<bool prepare> void graphics_draw_impl(const GraphicsDraw&);
    template<bool prepare,class Source> id<MTLFunction> shader_variant(MetalShader&,const std::string& key,const char* name,const char* label,Source&&);
    std::size_t prepare_queued_pipelines(const MetalShader* waiting=nullptr,std::size_t from=0);
    void await_pipeline(QueuedPipeline&,std::size_t& from);
    std::unordered_map<MetalFastPipelineKey,MetalFastPipeline,MetalFastPipelineHash> fast_pipelines_;
    std::deque<std::string> graphics_pipeline_order_;
    std::deque<MetalFastPipelineKey> fast_pipeline_order_;
    // 依管線序號直接定位最近用過的計畫，省去整把鍵的雜湊；指向 fast_pipelines_ 的節點，該表增刪時整批清空。
    std::array<const std::pair<const MetalFastPipelineKey,MetalFastPipeline>*,1024> fast_plan_slots_{};
    void clear_fast_pipelines(){fast_plan_slots_.fill(nullptr);fast_pipelines_.clear();}
    const MetalFastPipeline* fast_plan(const MetalFastPipelineKey&);
    id<MTLDepthStencilState> plan_depth_state(const MetalFastPipeline&,const GraphicsDraw&,bool stencil);
    std::unordered_map<MetalPipelineInputKey,MetalPipelineInputs,MetalPipelineInputKey::Hash> pipeline_inputs_;
    std::uint64_t input_plan_hits_{},input_plan_misses_{},input_plan_fallbacks_{};
    const MetalPipelineInputs* pipeline_inputs(const GraphicsDraw&);
    std::shared_ptr<MetalBufferPool> discard_pool_{std::make_shared<MetalBufferPool>()};
    std::shared_ptr<MetalBufferPool> geometry_private_pool_{std::make_shared<MetalBufferPool>(std::size_t{256}<<20)},geometry_shared_pool_{std::make_shared<MetalBufferPool>(std::size_t{256}<<20)};std::uint64_t discard_in_place_{},discard_staged_{};std::atomic<std::uint64_t> discard_stage_hits_{},discard_stage_misses_{},discard_alias_{};
    MetalTimestampPool timestamp_pool_;
    // UAV 清除的來源緩衝（見 metal_unordered_clear.inc）。
    struct ClearSource {std::array<std::uint8_t,16> pattern{};unsigned size{};id<MTLBuffer> buffer;std::uint64_t used{};};
    std::vector<ClearSource> clear_sources_;std::uint64_t clear_source_clock_{};
    id<MTLBuffer> metal_clear_source(const std::array<std::uint8_t,16>&,unsigned,std::size_t);
    std::shared_ptr<std::atomic<bool>> commands_done_;
    std::shared_ptr<MetalFenceRelays> commands_relays_;
    #include "metal_state_cache.inc"
    std::map<std::array<unsigned,4>,std::shared_ptr<GraphicsResource>> discard_depth_;
    // 未綁定頂點緩衝的替代：4 KiB 全零緩衝（D3D 規範讀未綁定的頂點緩衝得到 0）。
    std::shared_ptr<GraphicsResource> zero_vertices_;
    std::map<std::string,std::shared_ptr<MetalGeometryPipeline>> geometry_pipelines_;
    // GS 的 mesh 路徑：依（併入的 VS 序號或 0、GS 序號）快取 object／mesh 函式（nullptr 表示不適用或建立失敗，改走 compute 展開）。
    std::map<std::pair<std::uint64_t,std::uint64_t>,std::shared_ptr<const MetalGeometryMesh>> geometry_meshes_;int mesh_supported_{-1};
    std::map<std::string,id<MTLComputePipelineState>> stream_copy_pipelines_;
    std::uint64_t stream_gpu_draws_{},stream_gpu_bytes_{},geometry_mesh_draws_{};
    id<MTLComputePipelineState> indirect_count_pipeline_{};std::uint64_t indirect_count_masks_{},indirect_count_batches_{};
    id<MTLComputePipelineState> predicate_pipeline_{},predicated_write_pipeline_{};
    id<MTLComputePipelineState> occlusion_resolve_pipeline_{};bool occlusion_resolve_failed_{};
    id<MTLComputePipelineState> scatter_pipeline_{};bool scatter_failed_{};
    std::map<std::string,std::shared_ptr<MetalTessellationPipeline>> tessellation_pipelines_;
    bool reduction_pipelines_flushed_{}; // MIN／MAX 模擬旗標翻轉後已清除管線快取。
    std::shared_ptr<MetalShader> reduction_variant(const GraphicsStage&);
    std::array<std::shared_ptr<MetalShader>,2> depth24_empty_; // 沒有像素著色器的繪製使用的 D24 量化函式
    std::shared_ptr<MetalShader> depth24_shader(MetalShader*,unsigned mode);
    unsigned depth24_prepare(const GraphicsDraw&,const std::shared_ptr<GraphicsShader>& pixel,std::shared_ptr<MetalShader>& replacement);
    std::uint64_t reduction_shaders_{},reduction_uses_{}; // 診斷：另編的模擬版著色器數、使用它的繪製與派送次數
    std::map<std::string,std::string> tessellation_failures_;
    std::set<std::array<std::uint64_t,3>> tessellation_modern_only_; // HLSLcc 無法轉譯的 VS／HS／DS 組合（著色器序號）。
    // MetalFX 時間性升頻器：每個呼叫端歷史編號一個，格式或尺寸改變時重建（歷史隨之清空）。
    // width、height：建立時的輸入尺寸（dynamic 時為上限）；mask：反應遮罩格式，0 表示沒有。
    struct TemporalScaler {std::string key;id scaler;std::array<id<MTLTexture>,6> staging{};std::uint32_t width{},height{};bool dynamic{};MTLPixelFormat mask{MTLPixelFormatInvalid};};
    std::map<std::uint64_t,TemporalScaler> temporal_scalers_;
    std::atomic<std::uint64_t> shader_serial_{}; // 背景編譯與協調者都會配發
    // 背景著色器編譯（X64ARM_SHADER_ASYNC）：背景佇列轉譯與編譯後放進下方快取；工作表以票號（內容雜湊）登記進行中的工作，
    // 失敗的內容改由同步路徑重做以回報原錯誤。DXBC 容器以內容鍵分段上鎖，讓同一份內容不重複建立；shader_compile_mutex_ 只序列化
    // HLSLcc 與 D3D9 的轉譯本身，取自共享快取的結果與 DXIL／SM5.1 不需要它。順序固定為內容鎖在前、轉譯鎖在後。快取命中兩者都不取。
    std::recursive_mutex shader_compile_mutex_;
    std::array<std::recursive_mutex,16> shader_content_mutexes_;
    std::recursive_mutex& shader_translation_mutex(std::uint64_t key,std::uint32_t stage,std::span<const std::uint8_t> bytes){
        return metal_independent_shader(stage,bytes)?shader_content_mutexes_[(key^key>>32)%shader_content_mutexes_.size()]:shader_compile_mutex_;
    }
    bool shader_warm_started_{}; // 與 shader_warm_ 同受 shader_cache_mutex_ 保護
    std::shared_ptr<MetalWarmLibraries> shader_warm_;
    std::mutex shader_jobs_mutex_;
    std::unordered_map<std::uint64_t,std::shared_ptr<SharedWake>> shader_jobs_;
    std::unordered_set<std::uint64_t> shader_failed_;
    std::array<dispatch_queue_t,5> shader_queues_{};std::size_t shader_lane_{}; // 受 shader_jobs_mutex_ 保護
    // 著色器依內容共用（D3D9 legacy、D3D10／11 HLSLcc、D3D12 DXIL 同一入口）：命中時回傳同一物件，轉譯與 Metal 編譯
    // 只做一次，render pipeline 快取（以 serial 為鍵）也能跨 PSO 重用。之後會修改物件的呼叫端改用 graphics_shader_private。
    std::mutex shader_cache_mutex_;std::unordered_map<std::uint64_t,std::vector<std::shared_ptr<MetalShader>>> shader_cache_;std::deque<std::uint64_t> shader_cache_order_;
    std::shared_ptr<GraphicsShader> graphics_shader_create(std::uint32_t,std::span<const std::uint8_t>,std::uint32_t shadow_samplers=0,std::span<const GraphicsStaticSampler> statics={});
    // 靜態取樣器變體（graphics_shader_static_samplers）：鍵為內容雜湊混入靜態取樣器內容，受 shader_cache_mutex_ 保護。
    struct SamplerVariant {std::vector<GraphicsStaticSampler> samplers;std::shared_ptr<MetalShader> shader;};
    std::unordered_map<std::uint64_t,std::vector<SamplerVariant>> static_sampler_shaders_;
    FixedArrays arrays_;
    State state_;
    GlProgrammable gl_;
    bool gl_immediate_programmable_{};
    std::optional<GlImmediateVertices> gl_immediate_vertices_;
    std::optional<std::uint64_t> programmable_execute(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    // 求值器（metal_evaluators.inc）：map 定義不屬於 GL_EVAL_BIT，不隨 PushAttrib 保存。
    struct EvalMap {double u1{0},u2{1},v1{0},v2{1};unsigned uorder{1},vorder{1};std::vector<double> points;};
    std::map<unsigned,EvalMap> eval_maps_;
    const EvalMap& eval_map(unsigned);
    std::array<double,4> eval_value(unsigned,double,double,std::array<double,4>*,std::array<double,4>*);
    void eval_vertex(double,double,bool);
    std::uint64_t evaluator(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    // 選取與回饋模式（metal_select.inc）：命中紀錄與回饋值只在 RenderMode 離開時交給服務層。
    static constexpr std::size_t max_name_stack_depth=128;
    struct SelectState {std::uint32_t size{};bool buffer{},hit{},overflow{};std::vector<std::uint32_t> names,records;std::uint32_t hits{};double min_z{},max_z{};};
    struct FeedbackState {std::uint32_t size{},type{0x0600};bool buffer{},overflow{};std::vector<float> values;};
public:
    struct FeedbackVertex {std::array<double,4> clip{},eye{};Vec color{0,0,0,1},texcoord{0,0,0,1};};
private:
    SelectState select_;FeedbackState feedback_;
    std::array<double,4> window_coordinates(const std::array<double,4>&)const;
    void select_hit(double);void write_hit_record();void feedback_values(std::initializer_list<double>);void feedback_vertex(const FeedbackVertex&);
    void raster_feedback(unsigned token);void feedback_primitive();
    std::uint64_t select_feedback(GlOperation,std::span<const std::uint64_t>,std::span<std::uint8_t>);
    // 使用者剪裁面（metal_clip.inc）：GL_MAX_CLIP_PLANES 為 8，與可程式路徑的 gl_ClipDistance 數量相同。
    static constexpr unsigned max_clip_planes=8;
    std::uint64_t clip_plane(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    std::array<Vec,9> clip_uniform(bool clearing)const;
    // 像素傳輸、glDrawPixels／glCopyPixels 與 glReadPixels 的一般格式（metal_pixel_transfer.inc）。
    struct PixelStore {bool swap{},lsb{};std::size_t row{},skip_rows{},skip_pixels{},align{4};};
    struct PixelGeometry {bool bitmap{};std::size_t element{},group{},stride{};};
    // kind：1 色彩（每像素 RGBA）、2 深度、3 模板、5 深度與模板（每像素兩個分量）。
    static constexpr unsigned pixel_depth_stencil=5;
    struct PixelImage {unsigned width{},height{},kind{};std::vector<float> values;bool discarded{};};
    struct PixelDraw {unsigned kind{};id<MTLTexture> image{nil};std::array<float,8> params{};};
    std::array<std::vector<float>,10> pixel_maps_=[]{std::array<std::vector<float>,10> maps;for(auto& map:maps)map.assign(1,0.F);return maps;}();
    struct GlColorTableInfo {unsigned width{},format{0x1908},base{};};
    struct GlColorTable {GlColorTableInfo info;std::vector<float> entries;};
    std::array<GlColorTable,3> color_tables_;
    std::array<GlColorTableInfo,3> proxy_color_tables_;
    std::array<GlColorTableInfo,4> proxy_palettes_;
    std::shared_ptr<const GlTexturePalette> shared_palette_;
    const std::shared_ptr<const GlTexturePalette>& gl_active_palette(const Texture&)const;
    std::uint64_t gl_palette_command(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    void gl_index_texture(Texture&,unsigned target,unsigned internal,const GlTextureRegion&,unsigned format,unsigned type,
                          std::span<const std::uint8_t>,bool define,bool probe,unsigned border=0);
    GlVolumeLevel gl_sample_indexed(Texture&,unsigned target,unsigned min_filter);
    std::uint64_t color_table_command(GlOperation,std::span<const std::uint64_t>,
                                      std::span<const std::uint8_t>,std::span<std::uint8_t>);
    unsigned color_table_lookup_flags()const;
    void color_table_transfer(Vec&,unsigned flags)const;
    bool color_matrix_active()const;
    struct ConvolutionFilter {
        unsigned width{},height{},format{0x1908},base{0x1908};
        std::vector<float> row,column;
        std::vector<Vec> weights;
    };
    std::array<ConvolutionFilter,3> convolution_filters_;
    std::uint64_t convolution_command(GlOperation,std::span<const std::uint64_t>,
                                      std::span<const std::uint8_t>,std::span<std::uint8_t>);
    int active_convolution(unsigned dimensions)const;
    GlConvolutionExtent convolution_extent(GlConvolutionExtent,int filter)const;
    void apply_convolution(PixelImage&,int filter,unsigned imaging,bool clamp,bool indexed);
    bool convolved_read_pixels(std::span<const std::uint64_t>,std::span<std::uint8_t>,int filter);
    struct GlHistogramState {unsigned width{},format{0x1908},base{};bool sink{};};
    GlHistogramState histogram_,proxy_histogram_;
    std::vector<std::array<std::uint32_t,4>> histogram_bins_;
    GlPixelExtrema pixel_extrema_;
    unsigned minmax_format_{0x1908},minmax_base_{0x1908};
    bool minmax_sink_{},pixel_transfer_readback_bypass_{};
    PixelDraw pixel_draw_;
    PixelStore pixel_store(bool pack,unsigned width,bool canonical)const;
    static PixelGeometry pixel_geometry(const PixelStore&,unsigned format,unsigned type);
    std::pair<std::size_t,std::size_t> volume_pixel_layout(bool pack,unsigned width,unsigned height,unsigned format,unsigned type)const;
    bool color_transfer_active()const;
    void color_transfer(Vec&,bool clamp,unsigned imaging)const;
    bool pixel_statistics_active()const;
    bool pixel_statistics_sink()const;
    bool observe_pixel_statistics(const std::array<float,4>&);
    std::uint64_t pixel_statistics(GlOperation,std::span<const std::uint64_t>,std::span<std::uint8_t>);
    std::uint64_t pack_histogram(unsigned format,unsigned type,bool ext,std::span<std::uint8_t>);
    std::int64_t index_transfer(std::int64_t)const;std::array<float,4> index_to_rgba(std::int64_t)const;std::int64_t stencil_transfer(std::int64_t)const;float depth_transfer(float)const;
    std::uint64_t pixel_transfer(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    std::optional<std::vector<float>> pixel_transfer_query(unsigned pname)const;
    std::optional<PixelImage> unpack_image(unsigned width,unsigned height,unsigned format,unsigned type,std::span<const std::uint8_t>,
                                           bool canonical,bool clamp_color=true,bool apply_transfer=true,unsigned convolution_dimensions=0);
    PixelImage unpack_depth_stencil_image(unsigned width,unsigned height,unsigned type,std::span<const std::uint8_t>,bool canonical);
    std::optional<PixelImage> read_depth_stencil_image(std::span<const std::uint64_t>);
    bool read_packed_depth_stencil(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    bool has_depth_stencil(bool read)const;
    std::pair<std::vector<std::uint64_t>,std::vector<std::uint8_t>> pixels_record(std::span<const std::uint64_t>,std::span<const std::uint8_t>);
    template<class Emit> void window_space(Emit&& emit,const GlBoundStage* raster_fragment=nullptr);
    void draw_pixel_image(const PixelImage&);
    void draw_depth_stencil_image(const PixelImage&,id<MTLTexture>);
    void draw_pixels(std::span<const std::uint64_t>,std::span<const std::uint8_t>);void copy_pixels(std::span<const std::uint64_t>);
    std::vector<float> read_color(std::int32_t x,std::int32_t y,unsigned width,unsigned height);
    std::vector<float> read_depth_stencil(std::int32_t x,std::int32_t y,unsigned width,unsigned height,bool stencil);
    std::uint64_t pack_pixels(std::span<const float>,unsigned channels,unsigned width,unsigned height,unsigned format,unsigned type,
                             bool luminance_sum,std::span<std::uint8_t>,bool clamp_color=false);
    bool read_pixels(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    bool read_pixels_without_transfer(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    void pixel_depth_stencil_state(MTLDepthStencilDescriptor*)const;
    // 累積緩衝與邏輯運算（metal_accumulation.inc）。
    id<MTLTexture> accum_{nil};std::shared_ptr<GpuMemoryReservation> accum_lease_;id<MTLComputePipelineState> accum_pipeline_{nil};
    std::uint64_t accumulation(GlOperation,std::span<const std::uint64_t>);
    std::optional<std::vector<float>> accumulation_query(unsigned pname)const;
    bool logic_active(bool clearing,bool fixed)const;
    void ensure_accum();void accum_compute(unsigned op,float value,Vec clear);void accum_dispatch(unsigned op,float value,Vec clear,MTLScissorRect region);void accum_return(float value);
    // 點畫（metal_stipple.inc）。
    std::uint64_t stipple(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    void line_stipple_counters(std::vector<Vertex>&,bool independent);
    std::array<std::uint32_t,36> stipple_uniform(MTLPrimitiveType,bool clearing)const;
    // 綁定與具名貼圖的共用讀回（metal_get_tex_image.inc）。
    std::uint64_t gl_texture_readback(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    // glTexGen（metal_texgen.inc）。
    std::uint64_t texgen(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    void apply_texgen(const Vec&,Vec&,const State::TextureUnit&);
    std::uint64_t gl_indexed_buffers(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    std::uint64_t gl_transform_feedback(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    bool gl_set_feedback_buffer(GlTransformFeedback&,unsigned,const OpenGlIndexedBufferRequest&,bool,unsigned);
    std::uint64_t gl_uniform_block_query(GlProgram&,GlOperation,std::span<const std::uint64_t>,
                                         std::span<const std::uint8_t>,std::span<std::uint8_t>);
    std::uint64_t gl_program_interface(const GlProgram&,GlOperation,std::span<const std::uint64_t>,
                                       std::span<const std::uint8_t>,std::span<std::uint8_t>);
    id<MTLBuffer> gl_uniform_zero_buffer();
    id<MTLBuffer> gl_uniform_zero_{nil};
    std::shared_ptr<GpuMemoryReservation> gl_uniform_zero_lease_;
    std::shared_ptr<GlBuffer> gl_buffer(unsigned);
    std::shared_ptr<GraphicsResource> gl_buffer_resource(const std::shared_ptr<GlBuffer>&);
    void gl_make_storage_writable(const std::shared_ptr<GlBuffer>&);
    void gl_wait_storage_write(const std::shared_ptr<GlBuffer>&);
    std::uint64_t gl_memory_barrier(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    std::array<unsigned,3> gl_compute_local_size_limits()const;
    unsigned gl_compute_max_invocations()const;
    std::uint64_t gl_compute_limits(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    void gl_dispatch_compute(GlOperation,std::span<const std::uint64_t>);
    void gl_buffer_update(const std::shared_ptr<GlBuffer>&,std::span<const std::uint8_t>,std::uint32_t);
    void gl_buffer_fill(const std::shared_ptr<GlBuffer>&,std::size_t,std::size_t,const std::array<std::uint8_t,16>&,unsigned);
    std::optional<std::pair<unsigned,unsigned>> gl_buffer_clear_pattern(unsigned,unsigned,unsigned,bool,
        std::span<const std::uint8_t>,std::array<std::uint8_t,16>&);
    std::uint64_t gl_vertex_array_control(std::span<const std::uint64_t>,std::span<const std::uint8_t>);
    std::uint64_t gl_vertex_array_state(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    std::optional<unsigned> gl_vertex_format_error(unsigned,unsigned,bool,unsigned,unsigned)const;
    bool gl_vertex_pointer(GlVertexArray&,unsigned,unsigned,unsigned,bool,unsigned,std::uint64_t,
                           unsigned,std::shared_ptr<GlBuffer>,bool);
    std::optional<std::uint64_t> vertex_buffers_execute(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    static std::array<double,4> gl_vertex_array_values(const GlVertexAttribute&,std::span<const std::uint8_t>);
    std::uint64_t gl_prepare_array_element(unsigned,std::span<std::uint8_t>);
    void gl_apply_array_element_attributes(std::span<const std::uint8_t>);
    void gl_release_deleted_shader(unsigned name);
    void gl_release_deleted_program(unsigned name);
    void gl_bind_program(unsigned name,std::shared_ptr<GlProgram> program={});
    void gl_link(GlProgram&);
    void gl_replace_pipeline_program(GlPipelineProgram&,unsigned,std::shared_ptr<GlProgram> = {});
    void gl_delete_program_pipeline(unsigned);
    std::uint64_t gl_program_pipeline(GlOperation,std::span<const std::uint64_t>,
                                     std::span<const std::uint8_t>,std::span<std::uint8_t>);
    std::array<GlBoundStage,2> gl_graphics_stages(const GlProgramPipeline*)const;
    GlBoundStage gl_graphics_stage(const GlProgramPipeline*,unsigned)const;
    GlBoundStage gl_current_graphics_stage(unsigned)const;
    bool gl_fixed_vertex_program()const;
    GlProgramStage* gl_raster_fragment(const GlBoundStage&);
    bool gl_programmable_draw_bound()const;
    unsigned gl_draw_conventional_array_mask()const;
    GlProgram* gl_uniform_program()const;
    GlProgramStage* gl_pipeline_fragment(GlProgramPipeline&,const std::array<GlBoundStage,2>&,std::string&);
    GlTessellationAdapter* gl_pipeline_tessellation(GlProgramPipeline&,const GlBoundStage&,
                                                    const GlBoundStage&,const GlBoundStage&,std::string&);
    void gl_install_program(GlProgram&,const GlProgramLinkInputs&,std::span<const std::uint8_t> binary={});
    GlProgramStage* gl_active_subroutine_stage(unsigned);
    void gl_invalidate_subroutine_selection();
    GlSubroutineSelection& gl_subroutine_selection(GlProgramStage&);
    std::uint64_t gl_subroutines_execute(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    std::uint64_t gl_write_uniform(std::span<const std::uint64_t>,std::span<const std::uint8_t>);
    void gl_stencil_command(GlOperation,std::span<const std::uint64_t>);
    std::optional<double> gl_stencil_value(unsigned);
    unsigned gl_stencil_bits();
    void gl_stencil(MTLDepthStencilDescriptor*,bool polygons,bool clearing=false,unsigned clear_mask=0);
    void gl_stencil_references(id<MTLRenderCommandEncoder>,bool polygons,bool clearing=false);
    void texture_environment(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    void gl_draw(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,const GlVertexArray* captured=nullptr,
                 std::span<const Vertex> fixed_vertices={},std::span<const Material> back_materials={},const FixedArrays* captured_conventional=nullptr,
                 const GlBoundStage* raster_fragment=nullptr);
    void fixed_gl_draw(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,const FixedArrays&);
    void capture_gl_draw(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>);
    void gl_draw_once(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,bool&,const GlVertexArray*,
                      std::span<const Vertex>,std::span<const Material>,const FixedArrays*,const GlBoundStage*);
    void gl_capture_immediate_vertex(Vec,const GlCurrentVertexAttribute*);
    void gl_texture(std::span<const std::uint64_t>,std::span<const std::uint8_t>,bool subimage=false,
                    Texture* object=nullptr,bool probe=false,bool convolution=true,bool transfer=true);
    std::uint64_t gl_define_texture_image(std::span<const std::uint64_t>,std::span<const std::uint8_t>);
    std::uint64_t gl_texture_sub_image(std::span<const std::uint64_t>,std::span<const std::uint8_t>);
    std::optional<GlVolumeLevel> gl_texture_image(const Texture&,unsigned target,unsigned level);
    void gl_copy_texture_slice(Texture&,unsigned target,const GlTextureRegion&,int source_x,int source_y,bool convolution=true);
    struct GlImageObject {
        Texture* texture{};
        GlVolumeLevel renderbuffer;
        unsigned target{},level{},layers{};
    };
    struct GlImagePlane {
        GlVolumeLevel image;
        std::shared_ptr<const GlCompressedImage> compressed;
        unsigned slice{},depth_plane{};
    };
    std::optional<GlImageObject> gl_image_object(unsigned,unsigned,unsigned);
    std::optional<GlImagePlane> gl_image_plane(const GlImageObject&,unsigned);
    bool gl_image_copy_complete(const GlImageObject&);
    void gl_image_written(const GlImageObject&);
    std::uint64_t gl_clear_texture_image(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>);
    void gl_copy_image_data(std::span<const std::uint64_t>);
    GlVolumeLevel make_gl_texture_2d(unsigned width,unsigned height,unsigned internal,MTLPixelFormat,unsigned texel,
                                    unsigned levels,unsigned target=0xde1,unsigned layers=1,bool viewable=false);
    GlVolumeLevel gl_texture_array_layer(const Texture&,unsigned level,unsigned layer);
    id<MTLTexture> gl_texture_array_fallback(unsigned target);
    std::array<GlVolumeLevel,3> texture_array_fallbacks_;
    void gl_texture_view(std::span<const std::uint64_t>);
    GlVolumeLevel sample_gl_texture_2d(Texture&,unsigned min_filter);
    void gl_immutable_texture_storage(std::span<const std::uint64_t>);
    bool gl_generate_native_mips(const GlVolumeLevel&,unsigned count,unsigned slices,const char* label);
    bool gl_generate_texture_2d_mips(Texture&,bool automatic=false);
    void gl_multisample_storage(std::span<const std::uint64_t>);
    bool gl_multisample_array_supported()const;
    Texture gl_multisample_texture(MTLPixelFormat,unsigned,unsigned,unsigned,unsigned,bool,unsigned);
    const Texture& gl_multisample_sampler(const GlslSampler&,unsigned);
    void gl_volume_texture(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,
                           Texture* object=nullptr,bool probe=false,unsigned convolution_dimensions=0);
    GlVolumeLevel make_gl_volume(unsigned width,unsigned height,unsigned depth,unsigned internal,MTLPixelFormat,
                                 unsigned texel,unsigned levels,bool viewable=false);
    GlVolumeLevel sample_gl_volume(Texture&,unsigned min_filter);
    const GlVolumeLevel& gl_volume_fallback();
    bool generate_gl_volume_mips(Texture&,bool automatic=false);
    GlVolumeLevel make_gl_cube(unsigned size,unsigned internal,unsigned levels);
    GlCubeLevel gl_cube_views(const GlVolumeLevel&,unsigned mip);
    GlCubeLevel* gl_complete_cube_level(Texture&,unsigned level);
    void gl_cube_texture(std::span<const std::uint64_t>,std::span<const std::uint8_t>,bool subimage,
                         Texture* object=nullptr,bool regenerate=true,bool probe=false,unsigned convolution_dimensions=2);
    GlVolumeLevel sample_gl_cube(Texture&,unsigned min_filter);
    GlVolumeLevel sample_gl_compressed_cube(Texture&,unsigned min_filter);
    bool generate_gl_cube_mips(Texture&,bool automatic=false);
    std::uint64_t gl_compressed_command(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>);
    std::shared_ptr<const GlCompressedImage> gl_make_compressed(unsigned format,unsigned width,unsigned height,
        std::span<const std::uint8_t>,unsigned depth=1);
    std::shared_ptr<const GlCompressedImage> gl_patch_compressed(const GlCompressedImage&,const GlTextureRegion&,std::span<const std::uint8_t>);
    std::shared_ptr<const GlCompressedImage> gl_patch_compressed_pixels(const GlCompressedImage&,
        const GlTextureRegion&,std::span<const std::uint8_t>,unsigned format,unsigned texel);
    void gl_store_compressed(Texture&,unsigned level,unsigned format,unsigned width,unsigned height,std::span<const std::uint8_t>,unsigned depth=1);
    void gl_update_compressed(Texture&,unsigned level,unsigned x,unsigned y,unsigned width,unsigned height,std::span<const std::uint8_t>,unsigned z=0,unsigned depth=1);
    void gl_update_compressed_cube(Texture&,const GlTextureRegion&,std::span<const std::uint8_t>);
    void gl_update_compressed_pixels(Texture&,const GlTextureRegion&,std::span<const std::uint8_t>,unsigned format,unsigned texel);
    std::vector<std::shared_ptr<const GlCompressedImage>> gl_compressed_mips(const GlCompressedImage&,unsigned count,bool shrink_depth=true);
    bool gl_generate_compressed_mips(Texture&,unsigned base,bool automatic=false);
    void gl_upload_compressed(id<MTLTexture>,const GlCompressedImage&,unsigned mip,unsigned slice);
    id<MTLTexture> gl_sample_compressed(Texture&,unsigned min_filter,bool volume=false);
    std::vector<std::uint8_t> gl_convert_blocks(std::span<const std::uint8_t>,unsigned source_format,unsigned width,unsigned height,unsigned target_format,unsigned out_width,unsigned out_height,unsigned filter);
    std::vector<std::uint8_t> gl_decompress_region(const GlCompressedImage&,const GlTextureRegion&);
    // 未綁名稱時，各貼圖目標使用同一 context 的預設物件。
    static constexpr unsigned texture_1d_default=0xfffffffeU;
    Texture& volume_at_unit(unsigned unit){
        const auto id=state_.volume_units[unit].binding;
        const auto found=textures_.find(id);
        return id && found!=textures_.end()?found->second:volume_default_;
    }
    Texture* bound_texture(unsigned target,unsigned unit){
        if(const auto array=gl_texture_array_index(target);array!=3){
            const auto found=textures_.find(state_.texture_units[unit].array_bindings[array]);
            return found!=textures_.end() && found->second.target==target?&found->second:&array_defaults_[array];
        }
        if(gl_is_multisample_target(target)){
            const bool array=target==gl_texture_2d_ms_array;
            const auto found=textures_.find(state_.multisample_units[unit][array]);
            return found!=textures_.end() && found->second.target==target?&found->second:&multisample_default_[array];
        }
        if(target==0x806f)return &volume_at_unit(unit);
        if(target==gl_texture_buffer){
            const auto found=textures_.find(state_.texture_units[unit].binding_buffer);
            return found!=textures_.end() && found->second.target==target?&found->second:&texture_buffer_default_;
        }
        if(target==gl_texture_cube){
            const auto id=state_.texture_units[unit].binding_cube;
            const auto found=textures_.find(id);
            return id && found!=textures_.end()?&found->second:&cube_default_;
        }
        if(target==0xde1)return &textures_[unit==gl_.active_texture?state_.binding:gl_.texture_units[unit]];
        if(target==0xde0){
            const auto id=state_.texture_units[unit].binding_1d;
            return &textures_[id?id:texture_1d_default];
        }
        return nullptr;
    }
    Texture* bound_texture(unsigned target){return bound_texture(target,gl_.active_texture);}
    Texture* gl_default_texture(unsigned target);
    Texture* gl_texture_for_command(unsigned selector,unsigned name,unsigned& target,bool level_query=false,Texture* uncreated=nullptr);
    static constexpr std::array gl_texture_targets{0xde0U,0xde1U,0x806fU,gl_texture_cube,gl_texture_2d_ms,
        gl_texture_2d_ms_array,gl_texture_buffer,gl_texture_1d_array,gl_texture_2d_array,gl_texture_cube_array};
    unsigned* gl_texture_binding(unsigned target,unsigned unit);
    void gl_bind_texture(unsigned unit,unsigned target,unsigned name);
    void gl_bind_texture_units(std::span<const std::uint64_t>,std::span<const std::uint8_t>);
    unsigned gl_texture_buffer_alignment();
    void gl_bind_texture_buffer(std::span<const std::uint64_t>);
    std::optional<unsigned> gl_texture_buffer_level_parameter(const Texture&,unsigned pname);
    GlTextureBufferView sample_gl_texture_buffer(Texture&,unsigned sampler);
    std::uint64_t gl_texture_parameter(bool query,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    std::uint64_t gl_sampler_objects(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    const GlSamplerParameters& gl_sampling_state(const Texture&,unsigned unit)const;
    unsigned gl_bound_sampler(unsigned unit)const;
    id<MTLTexture> gl_swizzled_texture(Texture&,id<MTLTexture>);
    using GlDrawAttachments=std::array<const GlAttachment*,gl_draw_buffer_count+2>;
    using GlAttachmentRoots=std::array<id<MTLTexture>,gl_draw_buffer_count+2>;
    struct GlDrawTexture {
        id<MTLTexture> native{nil};
        std::shared_ptr<GpuMemoryReservation> lease;
        std::shared_ptr<GraphicsResource> buffer;
        std::shared_ptr<MetalSampler> sampler;
    };
    struct GlTextureSnapshot {
        id<MTLTexture> source,native;
        std::shared_ptr<GpuMemoryReservation> lease;
    };
    MTLRenderPassDescriptor* gl_pass(unsigned color_count,bool layered,GlDrawAttachments&);
    std::uint32_t gl_effective_sample_coverage(unsigned samples)const{
        const auto bits=[](unsigned n){return n>=32?UINT32_MAX:(std::uint32_t{1}<<n)-1;};
        const auto all=bits(samples);
        auto mask=all;
        if(state_.enabled.contains(0x80a0)){
            const auto selected=static_cast<unsigned>(std::round(state_.sample_coverage*static_cast<float>(samples)));
            mask=state_.sample_coverage_invert?bits(selected)^all:bits(selected);
        }
        if(state_.enabled.contains(gl_sample_mask))mask&=state_.sample_mask;
        return (mask&all)==all?UINT32_MAX:mask&all;
    }
    void gl_center_multisample(MTLRenderPassDescriptor* pass,unsigned samples)const{
        std::array<MTLSamplePosition,32> positions;
        positions.fill({0.5F,0.5F});
        [pass setSamplePositions:positions.data() count:samples];
    }
    id<MTLTexture> gl_window_render_texture(id<MTLTexture> resolved)const{
        if(window_samples_==1)return resolved;
        if(resolved==color_)return window_ms_color_;
        if(resolved==front_)return window_ms_front_;
        if(resolved==depth_)return window_ms_depth_;
        return resolved;
    }
    void gl_window_resolve_attachment(MTLRenderPassAttachmentDescriptor* attachment)const{
        if(window_samples_==1)return;
        const auto texture=attachment.texture;
        if(!texture)return;
        if(texture==window_ms_color_)attachment.resolveTexture=color_;
        else if(texture==window_ms_front_)attachment.resolveTexture=front_;
        else if(texture==window_ms_depth_){
            attachment.resolveTexture=depth_;
            if([attachment isKindOfClass:[MTLRenderPassDepthAttachmentDescriptor class]])
                static_cast<MTLRenderPassDepthAttachmentDescriptor*>(attachment).depthResolveFilter=MTLMultisampleDepthResolveFilterSample0;
            else
                static_cast<MTLRenderPassStencilAttachmentDescriptor*>(attachment).stencilResolveFilter=MTLMultisampleStencilResolveFilterSample0;
        }else return;
        attachment.storeAction=MTLStoreActionStoreAndMultisampleResolve;
    }
    static GlAttachmentRoots gl_attachment_roots(const GlDrawAttachments&);
    void gl_snapshot_feedback(GlDrawTexture&,const GlAttachmentRoots&,std::vector<GlTextureSnapshot>&);
    bool gl_prepare_draw_texture(GlDrawTexture&,const GlslSampler&,unsigned unit,
                                 const GlAttachmentRoots&,std::vector<GlTextureSnapshot>&);
    bool gl_prepare_stage_textures(std::span<const GlBoundStage>,std::span<GlDrawTexture>,
                                   const GlAttachmentRoots&,std::vector<GlTextureSnapshot>&);
    bool gl_prepare_stage_buffers(std::span<const GlBoundStage>,std::span<GlStageBuffers>);
    bool gl_prepare_stage_images(std::span<const GlBoundStage>,std::span<GlStageBuffers>);
    void gl_mark_stage_image_writes(std::span<const GlStageBuffers>);
    std::uint64_t gl_image_binding(GlOperation,std::span<const std::uint64_t>,
                                   std::span<const std::uint8_t>,std::span<std::uint8_t>);
    void gl_mark_stage_buffer_writes(std::span<const GlStageBuffers>);
    void gl_bind_stage_resources(GlProgramStage&,id<MTLFunction>,id<MTLArgumentEncoder> __strong&,const GlStageBuffers&,
                                 std::span<const GlDrawTexture>,id<MTLRenderCommandEncoder>,id<MTLComputeCommandEncoder>,bool=true);
    bool gl_feedback_draw(const GlBoundStage&,const GlFeedbackDrawPlan&,unsigned,const GlVertexCaptureInputs&,
                          const GlStageBuffers&,std::span<const GlDrawTexture>,bool&);
    std::optional<GlFeedbackTargets> gl_feedback_targets(const GlslTransformFeedbackLayout&,std::uint64_t);
    void gl_feedback_written(const GlFeedbackTargets&);
    void gl_bind_capture_vertices(id<MTLComputeCommandEncoder>,const GlVertexCaptureInputs&);
    std::optional<GlTessellatedPatches> gl_tessellate_draw(const GlBoundStage&,const GlBoundStage&,
        const GlslTessellationLayout&,GlTessellationNative&,
        const GlVertexCaptureInputs&,std::span<const std::uint32_t>,unsigned,const GlStageBuffers&,
        const GlStageBuffers*,std::span<const GlDrawTexture>,bool&);
    GlTessellationReplay gl_tessellation_replay(const GlBoundStage&,GlTessellationEvaluation&,
        const GlTessellatedPatches&,const GlStageBuffers&,std::span<const GlDrawTexture>,bool,bool);
    void gl_framebuffer_texture(std::span<const std::uint64_t>);
    std::uint64_t gl_framebuffer_control(GlOperation,std::span<const std::uint64_t>,
                                       std::span<const std::uint8_t>,std::span<std::uint8_t>);
    void gl_invalidate_framebuffer(GlFramebuffer*,std::span<const std::uint64_t>,
                                   std::span<const std::uint8_t>);
    unsigned gl_framebuffer_limit(unsigned)const;
    bool gl_refresh_attachment(GlAttachment&);
    void gl_attachment_written(const GlAttachment&);
    unsigned gl_framebuffer_status(bool read=false);
    unsigned gl_framebuffer_status(unsigned framebuffer,bool read);
    void gl_clear_framebuffer(unsigned framebuffer,unsigned mask,unsigned first_color,unsigned last_color,
                              unsigned type,const std::array<std::uint32_t,4>& color,double depth,unsigned stencil);
    void gl_clear_surface(MTLRenderPassAttachmentDescriptor*,unsigned buffer,unsigned type,unsigned color_mask,
                          const std::array<std::uint32_t,4>& color,double depth,unsigned stencil,MTLScissorRect,
                          const std::shared_ptr<GpuMemoryReservation>& lease,unsigned layers=1,unsigned stencil_mask=255,
                          std::span<const MTLScissorRect> more={});
    bool gl_read_pixels(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    // framebuffer 物件（metal_gl_program.inc）：擴充清單、renderbuffer 儲存、附件查詢、blit 與樣本數。
    std::string gl_extensions()const;
    unsigned gl_max_samples()const;
    unsigned gl_raster_samples(unsigned requested)const;
    bool gl_supports_format_samples(const GlRenderbufferFormat&,unsigned count)const;
    unsigned gl_format_samples(const GlRenderbufferFormat&,unsigned requested)const;
    unsigned gl_get_internalformat(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    unsigned gl_framebuffer_samples(bool read);
    GlRenderbuffer* gl_create_renderbuffer(unsigned);
    GlRenderbuffer* gl_renderbuffer_for(unsigned,unsigned);
    void gl_renderbuffer_storage(std::span<const std::uint64_t>);
    std::optional<unsigned> gl_attachment_parameter(std::span<const std::uint64_t>);
    void gl_blit(std::span<const std::uint64_t>);
    // 讀回貼圖區域：共享貼圖直接 getBytes，私有貼圖（深度模板、多重取樣解析後）先以 blit 複製到共享緩衝。
    std::vector<std::uint8_t> gl_texture_bytes(id<MTLTexture>,unsigned level,MTLRegion,NSUInteger row_bytes,MTLBlitOption option=MTLBlitOptionNone);
    std::array<std::vector<Matrix>,3> matrices_{{{identity()},{identity()},{identity()}}};
    std::vector<Matrix> color_matrices_{identity()};
    std::array<std::vector<Matrix>,gl_texture_unit_count-1> extra_texture_matrices_;
    bool window_space_vertices_{};
    const Matrix& texture_matrix(unsigned unit)const{
        static const auto initial=identity();
        if(!unit)return matrices_[2].back();
        const auto& stack=extra_texture_matrices_[unit-1];
        return stack.empty()?initial:stack.back();
    }
    std::vector<Matrix>& matrix_stack(){
        if(state_.matrix_mode==gl_color_matrix_mode)return color_matrices_;
        if(state_.matrix_mode!=0x1702 || !gl_.active_texture)return matrices_[state_.matrix_mode-0x1700];
        auto& stack=extra_texture_matrices_[gl_.active_texture-1];
        if(stack.empty())stack.push_back(identity());
        return stack;
    }
    Vec& current_texcoord(unsigned unit){return unit?state_.texture_units[unit].coord:state_.texcoord;}
    Vec& raster_texcoord(unsigned unit){return unit?state_.texture_units[unit].raster_coord:state_.raster_texcoord;}
    Vec transformed_texcoord(unsigned unit,const Vec& position){
        if(window_space_vertices_)return raster_texcoord(unit);
        auto coord=current_texcoord(unit);
        const auto& texture=state_.texture_units[unit];
        if(texture.texgen_mask)apply_texgen(position,coord,texture);
        return transform(texture_matrix(unit),coord);
    }
    bool gl_fixed_target_enabled(unsigned unit,unsigned target)const{
        if(target==0x806f)return state_.volume_units[unit].enabled;
        if(!unit)return state_.enabled.contains(target);
        return (state_.texture_units[unit].target_mask & (target==0xde0?1U:2U))!=0;
    }
    bool gl_has_fixed_texture(unsigned unit)const{
        return gl_fixed_target_enabled(unit,0xde0) || gl_fixed_target_enabled(unit,0xde1) || gl_fixed_target_enabled(unit,0x806f);
    }
    GlFixedTextureBinding gl_fixed_texture_binding(unsigned unit,bool sprite,bool incomplete_fallback);
    void gl_set_fixed_texture_cap(unsigned cap,bool enable){
        const auto unit=gl_.active_texture;
        auto& texture=state_.texture_units[unit];
        if(cap==0x806f)state_.volume_units[unit].enabled=enable;
        else if(cap>=0xc60 && cap<=0xc63){
            const auto mask=1U<<(cap-0xc60);
            texture.texgen_mask=enable?texture.texgen_mask|mask:texture.texgen_mask&~mask;
        }else if(unit){
            const auto mask=cap==0xde0?1U:2U;
            texture.target_mask=enable?texture.target_mask|mask:texture.target_mask&~mask;
        }else if(enable)state_.enabled.insert(cap);
        else state_.enabled.erase(cap);
    }
    std::map<unsigned,int> pixel_{{0xcf5,4},{0xd05,4},{0x806b,0},{0x806c,0},{0x806d,0},{0x806e,0}};
    struct PrimitiveRestartState {std::uint32_t core_index{},nv_index{};bool nv_enabled{};};
    PrimitiveRestartState primitive_restart_;
    struct ClientAttributeSnapshot {
        std::map<unsigned,int> pixels;
        std::optional<PrimitiveRestartState> restart;
    };
    std::vector<ClientAttributeSnapshot> client_attribute_stack_;
    std::uint64_t primitive_restart_token(unsigned type)const{
        if(type>=0x1401 && state_.enabled.contains(gl_primitive_restart_fixed)){
            if(type==0x1401)return UINT64_C(0x100);
            if(type==0x1403)return UINT64_C(0x10000);
            if(type==0x1405)return UINT64_C(0x100000000);
        }
        // type 0 是 ArrayElement，type 1 是 DrawArrays；只有 NV 擴充影響後者。
        if(type!=1 && state_.enabled.contains(gl_primitive_restart))return std::uint64_t{primitive_restart_.core_index}+1;
        return primitive_restart_.nv_enabled?std::uint64_t{primitive_restart_.nv_index}+1:0;
    }
    struct AttributeSnapshot {
        unsigned mask{};State state;unsigned active{};std::array<unsigned,gl_texture_unit_count> units{};
        unsigned polygon_mode{};std::array<GlCurrentVertexAttribute,16> current_attributes{};
        std::map<unsigned,GlTextureParameters> texture_parameters;
        std::array<GlTextureParameters,gl_texture_targets.size()> default_texture_parameters;
    };
    std::vector<AttributeSnapshot> attributes_;
    // glPushAttrib／glPopAttrib 與 wglCopyContext 共用：依屬性位元擷取目前狀態，或把快照中的位元群組套回目前狀態。
    AttributeSnapshot capture_attributes(unsigned mask){
        AttributeSnapshot snapshot;snapshot.mask=mask;snapshot.state=state_;
        snapshot.polygon_mode=gl_.polygon_mode;snapshot.current_attributes=gl_.attribute_values;
        if(mask&0x40000){
            snapshot.active=gl_.active_texture;snapshot.units=gl_.texture_units;snapshot.units[snapshot.active]=state_.binding;
            for(unsigned i=0;i<gl_texture_targets.size();++i){
                const auto target=gl_texture_targets[i];
                snapshot.default_texture_parameters[i]=*gl_default_texture(target);
                for(unsigned unit=0;unit<gl_texture_unit_count;++unit){
                    const auto id=*gl_texture_binding(target,unit);
                    if(id)if(const auto t=textures_.find(id);t!=textures_.end())snapshot.texture_parameters[id]=t->second;
                }
            }
        }
        return snapshot;
    }
    void restore_attributes(const AttributeSnapshot& snapshot){
        const auto mask=snapshot.mask;const auto& s=snapshot.state;

        if((mask&0xfffffU)==0xfffffU)state_=s;
        if(mask&0x20000000U){
            state_.sample_coverage=s.sample_coverage;
            state_.sample_coverage_invert=s.sample_coverage_invert;
            state_.sample_mask=s.sample_mask;
            state_.min_sample_shading=s.min_sample_shading;
            for(unsigned cap:{0x809dU,0x809eU,0x809fU,0x80a0U,gl_sample_mask,gl_sample_shading}){
                state_.enabled.erase(cap);
                if(s.enabled.contains(cap))state_.enabled.insert(cap);
            }
        }
        if(mask&0x1000)state_.clip_control=s.clip_control; // GL_TRANSFORM_BIT
        if(mask&(0x40U|0x2000U))state_.clamp_vertex=s.clamp_vertex;
        if(mask&(0x4000U|0x2000U)){
            state_.clamp_fragment=s.clamp_fragment;
            state_.clamp_read=s.clamp_read;
        }
        if(mask&0x10000){state_.grid1=s.grid1;state_.grid2=s.grid2;for(unsigned cap=0xd80;cap<=0xdb8;++cap)if(cap==0xd80 || gl_map_components(cap)){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}}
        if(mask&1)gl_.attribute_values=snapshot.current_attributes;
        if(mask&1){state_.secondary_color=s.secondary_color;state_.fog_coord=s.fog_coord;state_.raster_secondary_color=s.raster_secondary_color;}
        if(mask&0x80){state_.enabled.erase(0x8458);if(s.enabled.contains(0x8458))state_.enabled.insert(0x8458);}
        if(mask&2){
            state_.point_size=s.point_size;
            state_.point=s.point;
            for(unsigned cap:{0xb10U,0x8861U}){
                state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);
            }
            for(unsigned i=0;i<state_.environments.size();++i)
                state_.environments[i].point_coord_replace=s.environments[i].point_coord_replace;
        }
        if(mask&0x8000)state_.hints=s.hints;
        if(mask&0x4000)state_.index_mask=s.index_mask;
        if(mask&0x4000)state_.clear_index=s.clear_index;if(mask&0x20000)state_.list_base=s.list_base;
        if(mask&1){state_.current_index=s.current_index;state_.edge_flag=s.edge_flag;state_.raster_valid=s.raster_valid;state_.raster_position=s.raster_position;state_.raster_color=s.raster_color;state_.raster_texcoord=s.raster_texcoord;state_.raster_index=s.raster_index;state_.raster_distance=s.raster_distance;}
        if(mask&0x40){state_.shade_model=s.shade_model;state_.provoking_vertex=s.provoking_vertex;
            state_.enabled.erase(0x8643);if(s.enabled.contains(0x8643))state_.enabled.insert(0x8643);
            state_.light_model_ambient=s.light_model_ambient;state_.light_model_local=s.light_model_local;state_.light_model_two_side=s.light_model_two_side;state_.light_model_color_control=s.light_model_color_control;state_.color_material_face=s.color_material_face;state_.color_material_mode=s.color_material_mode;}
        if(mask&0x4000){state_.draw_buffers=s.draw_buffers;state_.blend_color=s.blend_color;}
        else if(mask&0x2000)for(unsigned i=0;i<state_.draw_buffers.size();++i)state_.draw_buffers[i].blend_enabled=s.draw_buffers[i].blend_enabled;
        if(mask&0x20){
            state_.read_buffer=s.read_buffer;state_.transfer=s.transfer;
            for(unsigned cap:{gl_histogram,gl_minmax,gl_color_table,gl_color_table+1,gl_color_table+2,
                              gl_convolution_1d,gl_convolution_2d,gl_separable_2d}){
                state_.enabled.erase(cap);
                if(s.enabled.contains(cap))state_.enabled.insert(cap);
            }
        }
        if(mask&0x200)state_.accum_clear=s.accum_clear;
        if(mask&0x4000){state_.logic_op=s.logic_op;for(const unsigned cap:{0xbf1U,0xbf2U}){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}}
        if(mask&8){state_.polygon_offset=s.polygon_offset;for(const unsigned cap:{0x8037U,0x2a01U,0x2a02U}){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}gl_.polygon_mode=snapshot.polygon_mode;state_.cull_face=s.cull_face;state_.front_face=s.front_face;state_.enabled.erase(0xb44);if(s.enabled.contains(0xb44))state_.enabled.insert(0xb44);}

        if(mask&0x40000){
            gl_.active_texture=snapshot.active;gl_.texture_units=snapshot.units;state_.binding=s.binding;
            state_.volume_units=s.volume_units;
            state_.multisample_units=s.multisample_units;
            for(unsigned i=0;i<state_.environments.size();++i){
                state_.environments[i].mode=s.environments[i].mode;
                state_.environments[i].color=s.environments[i].color;
                auto& unit=state_.texture_units[i];
                const auto& prior=s.texture_units[i];
                unit.binding_1d=prior.binding_1d;unit.binding_cube=prior.binding_cube;unit.binding_buffer=prior.binding_buffer;unit.target_mask=prior.target_mask;
                unit.array_bindings=prior.array_bindings;
                unit.texgen=prior.texgen;unit.texgen_mask=prior.texgen_mask;
            }
            for(const unsigned cap:{0xde0U,0xde1U,gl_shared_texture_palette}){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}
            // 還原參數與綁定，不回退 Push 之後更新的貼圖影像與資源。
            const auto restore_texture=[](Texture& texture,const GlTextureParameters& parameters){
                static_cast<GlTextureParameters&>(texture)=parameters;
                texture.swizzle_view=nil;
            };
            for(unsigned i=0;i<gl_texture_targets.size();++i)
                restore_texture(*gl_default_texture(gl_texture_targets[i]),snapshot.default_texture_parameters[i]);
            for(const auto& [id,p]:snapshot.texture_parameters)
                if(const auto found=textures_.find(id);found!=textures_.end())restore_texture(found->second,p);
        }
        for(unsigned i=0;i<state_.volume_units.size();++i){
            if(mask&0x2000){
                state_.volume_units[i].enabled=s.volume_units[i].enabled;
                state_.texture_units[i].target_mask=s.texture_units[i].target_mask;
                state_.texture_units[i].texgen_mask=s.texture_units[i].texgen_mask;
            }
            if(mask&1){
                state_.texture_units[i].coord=s.texture_units[i].coord;
                state_.texture_units[i].raster_coord=s.texture_units[i].raster_coord;
            }
        }
        if(mask&1){state_.color=s.color;state_.texcoord=s.texcoord;state_.normal=s.normal;}if(mask&0x40){state_.lights=s.lights;state_.materials=s.materials;for(unsigned cap:{0xb50U,0xb57U,0x4000U,0x4001U,0x4002U,0x4003U,0x4004U,0x4005U,0x4006U,0x4007U}){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}}if(mask&0x80){state_.fog=s.fog;state_.enabled.erase(0xb60);if(s.enabled.contains(0xb60))state_.enabled.insert(0xb60);}if(mask&0x100){state_.depth_clear=s.depth_clear;state_.depth_func=s.depth_func;state_.depth_write=s.depth_write;state_.enabled.erase(0xb71);if(s.enabled.contains(0xb71))state_.enabled.insert(0xb71);}if(mask&0x400){
            state_.stencil=s.stencil;
            for(const auto cap:{0xb90U,0x8910U}){
                state_.enabled.erase(cap);
                if(s.enabled.contains(cap))state_.enabled.insert(cap);
            }
        }
        for(unsigned i=0;i<state_.viewports.size();++i){
            auto& viewport=state_.viewports[i];
            if(mask&0x800){viewport.box=s.viewports[i].box;viewport.depth=s.viewports[i].depth;}
            if(mask&0x80000)viewport.scissor=s.viewports[i].scissor;
            if(mask&(0x2000|0x80000))viewport.scissor_enabled=s.viewports[i].scissor_enabled;
        }
        if(mask&0x1000){state_.matrix_mode=s.matrix_mode;
            for(const auto cap:{0xba1U,gl_rescale_normal}){
                state_.enabled.erase(cap);
                if(s.enabled.contains(cap))state_.enabled.insert(cap);
            }
            state_.clip_planes=s.clip_planes;for(unsigned cap=0x3000;cap<0x3000+max_clip_planes;++cap){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}}if(mask&0x2000)state_.enabled=s.enabled;if(mask&0x4000){state_.alpha_func=s.alpha_func;state_.alpha_ref=s.alpha_ref;state_.enabled.erase(0xbc0);if(s.enabled.contains(0xbc0))state_.enabled.insert(0xbc0);state_.clear=s.clear;state_.window_draw_buffers=s.window_draw_buffers;}if(mask&4){state_.line_width=s.line_width;state_.line_stipple_factor=s.line_stipple_factor;state_.line_stipple_pattern=s.line_stipple_pattern;state_.enabled.erase(0xb24);if(s.enabled.contains(0xb24))state_.enabled.insert(0xb24);}
        if(mask&0x10)state_.polygon_stipple=s.polygon_stipple;if(mask&8){state_.enabled.erase(0xb42);if(s.enabled.contains(0xb42))state_.enabled.insert(0xb42);}if(mask&0x20)state_.pixel_zoom=s.pixel_zoom;
    }
    GlSharedNames<GlDisplayList> lists_;
    GlSharedCounter next_list_{1},next_texture_{1};
    unsigned compiling_{},compile_mode_{},recursion_{},error_{},primitive_{};
    std::unique_ptr<OpenGlDebugState> debug_;
    OpenGlResetState reset_;
    bool begun_{},replaying_{};std::vector<Vertex> vertices_;
    std::vector<Material> gl_legacy_back_materials_;
    // 以實際交換間隔做效能對照，不修改客體設定或內插呈現的同步契約。
    static int presentation_interval(int requested){
        static const bool unsynced=[]{
            const auto* value=std::getenv("X64ARM_METAL_VSYNC");
            return value && std::string_view(value)=="0";
        }();
        return unsynced?0:requested;
    }
    std::uint32_t width_{},height_{};int interval_{presentation_interval(1)};
    // 已取得與已上屏（presentedHandler）的 drawable 數：差值達 maximumDrawableCount-1 時，下一次 nextDrawable 要等垂直同步釋出。
    std::atomic<std::uint64_t> drawables_acquired_{};std::shared_ptr<std::atomic<std::uint64_t>> drawables_presented_=std::make_shared<std::atomic<std::uint64_t>>(0);
    std::uint64_t drawable_limit_{2};
    std::shared_ptr<macos_detail::GuiTiming> timing_=macos_detail::gui_timing();
    std::uint64_t timing_surface_=timing_?timing_->surface():0,timing_frame_{};
    macos_detail::MetalFrameTiming trace_frame(id<MTLCommandBuffer> command,double request){
        pace_gpu_present();
        if(!timing_)return {};
        macos_detail::MetalFrameTiming record{timing_,timing_surface_,++timing_frame_,width_,height_,request,CACurrentMediaTime()};
        record.submit(command);return record;
    }
    std::uint64_t draws_{},submissions_{},list_bytes_{};unsigned pending_{};
    GlOperation active_operation_{};
    void error(unsigned e){if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-error] operation=%u error=0x%x\n",static_cast<unsigned>(active_operation_),e);if(!error_)error_=e;if(debug_ && debug_->enabled && !debug_->native_error)debug_->native_error=e;}
    std::uint64_t gl_debug_label(std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    // 連續繪製沿用的 render encoder 與其附件鍵；任何其他編碼、提交前都先結束。
    id<MTLRenderCommandEncoder> open_render_;std::vector<std::uintptr_t> open_render_key_;std::vector<const GraphicsResource*> open_render_uavs_;std::uint64_t coalesced_draws_{},render_encoders_{};
    // 目前 render encoder 已設定的固定功能狀態（見 graphics_draw）；未設定的項目為空／-1，換 encoder 時整份重設。
    struct RenderShadow {
        id<MTLRenderPipelineState> pipeline;id<MTLDepthStencilState> depth;std::int64_t stencil{-1};std::optional<std::array<float,4>> blend;
        std::optional<std::vector<std::array<float,6>>> viewports;int cull{-1},winding{-1},fill{-1},clip{-1};std::optional<std::array<float,3>> bias;
        std::optional<std::array<NSUInteger,4>> scissor;std::array<std::uint64_t,2> visibility{UINT64_MAX,UINT64_MAX};
    } render_shadow_;
    // 目前 render encoder 各階段（0 頂點、1 片段）各 Metal 索引最後綁定的來源（見 graphics_bind 與頂點緩衝）：來源相同就略過解析 view、
    // 保留資源與重送。記錄的物件已加入本批次 graphics_pending_，encoder 結束前不會釋放，指標相同即同一物件。項目的 generation
    // 不等於 bind_generation_ 即無效，open_render_ 結束或換新時遞增編號；其他途徑寫入同一索引時將項目作廢。只用於沿用中的
    // open_render_，其他 render encoder（不合併的繪製、幾何擷取）照常設定。X64ARM_METAL_BIND_SHADOW=0 關閉。
    struct BindEntry {
        std::uint64_t generation{};const void* source{};const void* buffer{};const void* texture{};const void* backing{};std::uint64_t offset{};
        std::array<std::uint32_t,11> view{};
        bool operator==(const BindEntry&)const=default;
        // 同一個緩衝、只有位移不同。
        bool moved(const BindEntry& next)const noexcept {return buffer && buffer==next.buffer && backing==next.backing && source==next.source && !texture && !next.texture;}
    };
    struct BindShadow {std::array<BindEntry,31> buffers;std::array<BindEntry,128> textures;std::array<BindEntry,16> samplers;};
    std::array<BindShadow,2> bind_shadow_;std::uint64_t bind_generation_{1},binds_skipped_{},binds_set_{};
    BindEntry bind_key(const GraphicsResource*,std::uint64_t,const GraphicsView*,bool)const;
    // 資源最小 LOD 在一個階段的套用方式（見 metal_resource_min_lod.inc）：各取樣器槽的下限，或改由貼圖檢視套用。
    struct StageMinLod {std::array<float,16> samplers{};bool shift_views{};};
    bool resource_min_lod_used_{};
    StageMinLod stage_min_lod(const GraphicsStage&)const;
    std::shared_ptr<GraphicsSampler> min_lod_sampler(const std::shared_ptr<GraphicsSampler>&,float);
    // 目前 encoder 已用 useResource 宣告過的描述元表項目（直接定位，衝突時重新宣告）；stages：VS 讀、VS 寫、PS 讀、PS 寫各一位元。
    struct UsedResource {std::uint64_t generation{};const void* resource{};const void* backing{};std::uint8_t stages{};};
    std::array<UsedResource,512> used_resources_;std::uint64_t uses_skipped_{};
    // 開啟中的 encoder 由哪些附件建立（見 graphics_draw_reuse），end_open_render 時失效。
    struct OpenTarget {
        const void* resource{};const void* texture{};std::array<std::uint32_t,11> view{};
        static std::array<std::uint32_t,11> fields(const GraphicsView&);
        bool matches(const GraphicsView&)const;
    };
    struct OpenTargets {
        bool valid{};std::array<OpenTarget,8> colors;OpenTarget depth;const void* visibility{};const void* visibility_buffer{};
        unsigned width{},height{},layers{},array_length{};MetalFastPipelineKey key; // key：附件格式與取樣數固定，其餘每次填入
    } open_targets_;
    bool draw_reuse_{};std::uint64_t reused_draws_{},binds_moved_{};
    void remember_open_targets(const GraphicsDraw&,const MetalPipelineSpec&,const MetalPassSpec&,unsigned width,unsigned height,unsigned layers);
    bool graphics_draw_reuse(const GraphicsDraw&,MetalStallScope&,std::uint64_t timing_start);
    void encode_draw_state(id<MTLRenderCommandEncoder>,const GraphicsDraw&,id<MTLRenderPipelineState>,id<MTLDepthStencilState>,unsigned width,unsigned height,bool reused);
    void encode_draw_vertices(id<MTLRenderCommandEncoder>,const GraphicsDraw&,const std::array<int,32>& slots,std::span<const std::array<std::uint32_t,3>> shifted);
    void encode_draw_call(id<MTLRenderCommandEncoder>,const GraphicsDraw&,MTLPrimitiveType);
    void finish_draw_timing(const std::array<std::uint64_t,6>& marks);
    // 每次繪製分段時間累計（準備、管線、encoder、狀態、綁定、繪製呼叫；見 graphics_draw 的診斷）。
    std::array<std::uint64_t,6> draw_time_ns_{};std::uint64_t draw_time_count_{};
    struct GpuTimes {std::atomic<std::uint64_t> busy_ns{},missing{};};
    std::shared_ptr<GpuTimes> gpu_times_=std::make_shared<GpuTimes>();
    // 診斷：記錄每次結束沿用中 render encoder 的原因（統計字串輸出），找出切斷合併的來源。
    std::map<std::string,std::uint64_t> encoder_breaks_;
    // 診斷：記入 main_gpu_writes_（擋下細分併入側邊緩衝）的工作原因。
    std::map<std::string,std::uint64_t> gpu_write_reasons_;
    // 診斷：graphics_write_buffer 走到上傳路徑的次數，鍵＝(bind<<1)|整塊。
    std::map<std::uint32_t,std::uint64_t> upload_kinds_;
    MetalUploadBatch uploads_;
    MetalCopyBatch copies_;
    MetalCopyBatch::Access copy_access(const MetalResource& resource,const GraphicsView& view,std::uint64_t first,std::uint64_t last,const std::array<std::uint32_t,6>& box,bool write)const;
    bool copy_joinable(const MetalResource& a,const MetalResource& b);
    std::uint64_t bc_direct_copies_{},bc_staged_copies_{},bc_direct_bytes_{};
    void end_open_render(const char* why=nullptr){
        uploads_.end();copies_.end();
        if(open_render_){pass_ended_=true;++encoder_breaks_[why?why:"other"];if(auto* trace=metal_pass_trace())std::fprintf(trace,"E why=%s draws=%llu records=%llu\n",why?why:"other",static_cast<unsigned long long>(coalesced_draws_),static_cast<unsigned long long>(indirect_records_));metal_chain_update(open_render_);[open_render_ endEncoding];open_render_=nil;open_targets_.valid=false;open_render_key_.clear();open_render_uavs_.clear();++bind_generation_;}
        if(open_compute_){metal_chain_update(open_compute_);[open_compute_ endEncoding];open_compute_=nil;}
        if(!deferred_timestamps_.empty())encode_deferred_timestamps();
    }
    // 繪製 pass 進行中要求的時間戳：延到該 pass 結束時才取樣（見 timestamp_into）。
    std::vector<std::shared_ptr<GraphicsTimestampFuture>> deferred_timestamps_;
    std::uint64_t indirect_records_{}; // 診斷：累計的間接繪製參數筆數（pass 追蹤列出，相鄰兩行相減即該 pass 的筆數）
    void encode_deferred_timestamps();
    // 連續 dispatch 共用的 compute encoder（序列 dispatch：每個 dispatch 等前一個完成才開始，等同 D3D12 dispatch 間的 UAV 屏障）；
    // 任何其他編碼或提交經 end_open_render 結束它。X64ARM_METAL_COMPUTE_COALESCE=0 每次 dispatch 各建 encoder。
    id<MTLComputeCommandEncoder> open_compute_;std::uint64_t compute_encoders_{},coalesced_dispatches_{};
    // blit encoder；非同步 GPU 剖析時在起訖取樣（與 compute 同樣 2 個取樣點），讓複製與上傳也計入各標籤的 GPU 時間。
    id<MTLBlitCommandEncoder> blit_encoder(){
        if(const auto base=profile_reserve(true)){
            auto descriptor=[MTLBlitPassDescriptor blitPassDescriptor];auto attachment=descriptor.sampleBufferAttachments[0];
            attachment.sampleBuffer=profile_buffer_;attachment.startOfEncoderSampleIndex=*base;attachment.endOfEncoderSampleIndex=*base+1;
            return [commands_ blitCommandEncoderWithDescriptor:descriptor];
        }
        return [commands_ blitCommandEncoder];
    }
    // 共用運算 encoder 以 Concurrent 派送：dispatch 之間的順序改由 compute_order 依呼叫端語義補 memoryBarrier。
    // D3D11 等依序語義每個 dispatch 前補屏障（等同 Serial）；D3D12 只在應用程式的 barrier 之後補，其間的 dispatch 可在 GPU 上重疊
    // （UE5 Lumen 等大量小型運算 pass 不必逐一排空）。X64ARM_METAL_CONCURRENT_COMPUTE=0 恢復 Serial。
    static bool metal_concurrent_compute() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_CONCURRENT_COMPUTE");return !text || std::string_view(text)!="0";}();return value;}
    bool compute_dirty_{},compute_barrier_pending_{};std::uint64_t compute_barriers_{},compute_overlaps_{};
    id<MTLComputeCommandEncoder> compute_encoder(){
        static const bool coalesce=[] {const auto* text=std::getenv("X64ARM_METAL_COMPUTE_COALESCE");return !text || std::string_view(text)!="0";}();
        if(open_compute_ && coalesce){++coalesced_dispatches_;return open_compute_;}
        begin_commands(true,"dispatch");
        const auto base=profile_reserve(true);
        if(base || metal_concurrent_compute()){
            auto descriptor=[MTLComputePassDescriptor computePassDescriptor];descriptor.dispatchType=metal_concurrent_compute()?MTLDispatchTypeConcurrent:MTLDispatchTypeSerial;
            if(base){auto attachment=descriptor.sampleBufferAttachments[0];attachment.sampleBuffer=profile_buffer_;attachment.startOfEncoderSampleIndex=*base;attachment.endOfEncoderSampleIndex=*base+1;}
            open_compute_=[commands_ computeCommandEncoderWithDescriptor:descriptor];
        }else open_compute_=[commands_ computeCommandEncoder];
        if(!open_compute_)throw std::runtime_error("Metal command encoder 建立失敗");if(auto* trace=metal_pass_trace())std::fprintf(trace,"C\n");
        // 新 encoder 的第一個 dispatch 由 encoder 之間的資源追蹤／fence 排序，不需屏障。
        compute_dirty_=false;compute_barrier_pending_=false;
        metal_chain_wait(open_compute_);++compute_encoders_;return open_compute_;
    }
    // 在同一個 Concurrent encoder 內排序：前面已有 dispatch 時，下列任一成立就補記憶體屏障——呼叫端要求依序（stage 為空或
    // !explicit_uav_order）、之後收到過應用程式的 barrier，或本次以 SRV、CBV、已解析的 SRV／CBV 描述元表項目或間接參數
    // 讀取自上次屏障以來任何 dispatch 以 UAV 寫入的資源（D3D12 這時本應有轉換 barrier，保守處理漏下的程式）。
    // UAV 對 UAV 不補：D3D12 規範明定應用程式確定存取順序無關時可不下 UAV barrier，UE5 RDG 的 UAV overlap 即以此讓
    // 連續 dispatch 重疊（SILENT HILL f 改 Concurrent 約 +17%，對 UAV 也補屏障則回到 Serial 的幀率）。無界描述元表不追蹤。
    std::vector<const GraphicsResource*> compute_written_;
    // D3D11 規定 dispatch 依序看見先前的寫入，但沒有共用資源的 dispatch 先後無法觀察；實機驅動只在讀寫相衝突時才等待。
    // 仁王每幀約 550 個 1×1×1 的小型模擬 dispatch，遊戲已排成「同一階段先對全部物件做完」，逐一排空每幀多花約 4 ms GPU。
    // 依著色器實際宣告的槽位比對：讀取自上次屏障以來寫過的資源，或寫入自上次屏障以來讀過／寫過的資源，才補屏障。
    // 無法逐項確認的情形（描述元表、placed／分塊資源可能共用記憶體）一律補。X64ARM_METAL_DISPATCH_OVERLAP=0 恢復逐一依序。
    static bool metal_dispatch_overlap() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_DISPATCH_OVERLAP");return !text || std::string_view(text)!="0";}();return value;}
    static std::uint64_t next_compute_epoch() noexcept {static std::atomic<std::uint64_t> value{0};return value.fetch_add(1,std::memory_order_relaxed)+1;}
    std::uint64_t compute_epoch_{};
    // 有相衝突（須先補屏障）時傳回 true；record 為 true 時改為登記本次的讀寫。
    bool compute_conflict(const GraphicsStage& stage,const GraphicsResource* extra,bool record);
    void compute_order(id<MTLComputeCommandEncoder> encoder,const GraphicsStage* stage,const GraphicsResource* extra=nullptr){
        if(!metal_concurrent_compute()){compute_dirty_=true;return;}
        const bool implicit=stage && !stage->explicit_uav_order && metal_dispatch_overlap();
        if(implicit){
            // 同一個 encoder 內前面有未登記讀寫的 dispatch（其他呼叫端或 D3D12 語義）時 compute_epoch_ 為 0，先補屏障再開始登記。
            const bool barrier=compute_dirty_ && (!compute_epoch_ || compute_barrier_pending_ || compute_conflict(*stage,extra,false));
            if(barrier){[encoder memoryBarrierWithScope:MTLBarrierScopeBuffers|MTLBarrierScopeTextures];++compute_barriers_;}
            else if(compute_dirty_)++compute_overlaps_;
            if(barrier || !compute_dirty_ || !compute_epoch_)compute_epoch_=next_compute_epoch();
            // 無法逐項登記者（描述元表）留下待補屏障，下一個 dispatch 一律先排空。
            compute_barrier_pending_=compute_conflict(*stage,extra,true);compute_written_.clear();compute_dirty_=true;return;
        }
        // 先前以依序語義重疊編入的 dispatch 沒有列在 compute_written_：改用其他語義前先排空。
        if(compute_epoch_){compute_barrier_pending_=true;compute_epoch_=0;}
        if(compute_dirty_){
            bool barrier=!stage || !stage->explicit_uav_order || compute_barrier_pending_ || compute_written_.size()>64;
            if(!barrier){
                const auto written=[&](const GraphicsResource* r){return r && std::find(compute_written_.begin(),compute_written_.end(),r)!=compute_written_.end();};
                barrier=written(extra);
                for(const auto& v:stage->resources)if(!barrier && written(v.resource.get()))barrier=true;
                for(const auto& c:stage->constants)if(!barrier && written(c.get()))barrier=true;
                for(const auto& t:stage->tables)if(t.type==6 || t.type==8 || t.type==10)for(const auto& v:t.views)if(!barrier && written(v.resource.get()))barrier=true;
            }
            if(barrier){[encoder memoryBarrierWithScope:MTLBarrierScopeBuffers|MTLBarrierScopeTextures];++compute_barriers_;compute_written_.clear();}
            else ++compute_overlaps_;
        }else compute_written_.clear();
        compute_barrier_pending_=!stage;compute_dirty_=true; // 呼叫端沒有提供讀寫清單時，下一個 dispatch 一律先排空。
        if(stage){
            for(const auto& v:stage->unordered)if(v.resource)compute_written_.push_back(v.resource.get());
            for(const auto& t:stage->tables)if(t.type==7 || t.type==9)for(const auto& v:t.views)if(v.resource)compute_written_.push_back(v.resource.get());
        }
    }
    void ensure_commands(bool gpu_work){if(!commands_){
            // 診斷：X64ARM_METAL_LABELS 時保留每個 encoder 的執行狀態，GPU 錯誤訊息可指出是哪個 encoder（標籤含著色器內容雜湊）。
            static const bool encoder_status=std::getenv("X64ARM_METAL_LABELS")!=nullptr;
            if(encoder_status){auto descriptor=[MTLCommandBufferDescriptor new];descriptor.errorOptions=MTLCommandBufferErrorOptionEncoderExecutionStatus;commands_=[queue_ commandBufferWithDescriptor:descriptor];}
            else commands_=[queue_ commandBuffer];
            commands_gpu_work_=false;if(metal_timeline())commands_begin_=CACurrentMediaTime();
            // 分塊對映更新在另一個（Metal 4）佇列完成：之後建立的命令緩衝先等它的事件值。
            if(commands_ && sparse_wait_>sparse_waited_){[commands_ encodeWaitForEvent:sparse_event_ value:sparse_wait_];sparse_waited_=sparse_wait_;}
            // 獨立通道的上傳同理：呼叫端要求排在其後的命令緩衝先等通道的事件值。
            if(commands_ && upload_wait_>upload_waited_){[commands_ encodeWaitForEvent:upload_lane_->event() value:upload_wait_];upload_waited_=upload_wait_;}}
        if(!commands_)throw std::runtime_error("Metal command buffer 建立失敗");commands_gpu_work_|=gpu_work;}
    // encoder 串接 fence（見 metal_command_encoder.hpp）；D3D12 第一次提交時建立，其他呼叫端於第一次使用描述元表時建立；nil 表示未啟用。
    id<MTLFence> encoder_chain_fence_,geometry_chain_fence_;
    // 目前執行緒的 encoder 串接 fence。頂點階段另走一條 fence 的作法（X64ARM_METAL_STAGE_CHAIN=1，或 X64ARM_METAL_ALTERNATE=stages:<幀數> 同輪對照）
    // 讓下一個 pass 的頂點階段與前一個 pass 的片段階段重疊；預設不建立，行為與單一 fence 相同。
    void adopt_encoder_chain(){
        static const bool overlap=[] {const auto* value=std::getenv("X64ARM_METAL_STAGE_CHAIN");return value && std::string_view(value)=="1";}();
        static const bool enabled=overlap || MetalAlternate::instance().has("stages");
        metal_encoder_chain=encoder_chain_fence_;
        if(!enabled || !encoder_chain_fence_)return;
        if(!geometry_chain_fence_)geometry_chain_fence_=[device_ newFence];
        metal_geometry_chain=geometry_chain_fence_;metal_geometry_overlap=MetalAlternate::instance().on("stages",overlap);
    }
    // 批次提交對齊 render pass（X64ARM_METAL_BATCH_PASS=0 關閉）：累計命令數到上限時若 render encoder 還開著，不在 pass 中間提交，
    // 改在 pass 自然結束（begin_commands）時補提交。否則一個大 pass 每 128 個命令就被切開，每段都要重新載入／寫回整張附件。
    // 33 號遠征隊 720p：每幀 render encoder 141 → 121、提交 23.6 → 9.4，GPU 忙碌約少 9%，CPU 等 GPU 約少 2 ms。
    // X64ARM_METAL_BATCH=1024 的大批次不同：雙人成行提交太晚，CPU 每幀多等 GPU 5 ms（36 對 45 fps）。
    static bool batch_pass_aligned(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_BATCH_PASS");return !text || std::string_view(text)!="0";}();return value;}
    bool flushing_{},pass_ended_{}; // pass_ended_：上次提交之後有 render pass 結束（併入附件的清除直接結束 pass，不經 begin_commands）。
    // GPU 快沒有工作時，在 pass 邊界提早提交，不等累計到批次上限：一幀開頭的陰影等 pass 繪製多、編碼久，
    // 湊滿才送會讓 GPU 空等。在途批次還夠時照舊湊批，提交次數不會增加。
    // 只用於在途名額寬裕的後端（D3D12），名額只有 3 的不做，避免小批次占滿名額。
    // X64ARM_METAL_IDLE_COMMIT=<最少命令數>（預設 16），0 關閉。
    std::uint32_t idle_commit_=[]{const auto* text=std::getenv("X64ARM_METAL_IDLE_COMMIT");return text?static_cast<std::uint32_t>(std::strtoul(text,nullptr,10)):16U;}();
    // 除了最後一批以外都已完成＝GPU 做完手上這批就沒事做。只讀完成旗標，不等待。
    bool gpu_running_dry()const{return flights_.size()<2 || (flights_[flights_.size()-2].done && flights_[flights_.size()-2].done->load(std::memory_order_acquire));}
    // 診斷 X64ARM_METAL_LIVE_TUNE=<檔案>：內容「在途上限 提早提交門檻 [常數切片方式]」，執行中每 64 次提交重讀一次，用於同一輪、同一畫面的開關對照。
    void live_tune(){
        static const char* const path=std::getenv("X64ARM_METAL_LIVE_TUNE");
        if(!path || (submissions_&63U))return;
        if(auto* file=std::fopen(path,"r")){unsigned limit=0,idle=0,constants=3;if(std::fscanf(file,"%u %u %u",&limit,&idle,&constants)>=2 && limit<=32){
            metal_constant_modes().store(constants,std::memory_order_relaxed);
            // 上限 0＝回到自動調整（只在原本是固定值時重設，避免每次重讀都從頭開始）。
            if(limit){flight_limit_=limit;flight_fixed_=true;}else if(flight_fixed_){flight_limit_=flight_base;flight_fixed_=false;flight_window_=flight_waited_=flight_starved_=flight_calm_=0;}
            idle_commit_=idle;}std::fclose(file);}
    }
    // 單一 pass 命令太多時仍要提交，否則 GPU 要等到 pass 結束才開工（大部分繪製都在同一個 pass 的程式，完全對齊時反而較慢）。
    // 但 GPU 手上還有排隊的工作時，提早送出不會讓它更早開工，切開只換來整組附件寫回再載回；這時等到 GPU 快做完、或命令數到
    // 上限的 8 倍才切。X64ARM_METAL_BATCH_PASS_LIMIT=<命令數>；X64ARM_METAL_BATCH_PASS_SPLIT=1 恢復到上限就切。
    static std::uint32_t batch_pass_limit(){static const std::uint32_t value=[] {const auto* text=std::getenv("X64ARM_METAL_BATCH_PASS_LIMIT");return text?static_cast<std::uint32_t>(std::strtoul(text,nullptr,10)):1024U;}();return value;}
    static bool batch_pass_keep(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_BATCH_PASS_SPLIT");return !text || std::string_view(text)!="1";}();return MetalAlternate::instance().on("split",value);}
    void batch_commit(){
        if(pending_<metal_batch_limit())return;
        if(open_render_ && batch_pass_aligned() && (pending_<batch_pass_limit() || (pending_<batch_pass_limit()*8U && !gpu_running_dry() && batch_pass_keep())))return;
        flush(false,"batch_128");
    }
    // 側邊命令緩衝：細分因子的 compute 編在這裡，並在主命令緩衝之前提交，開啟中的 render encoder 不必為它結束
    //（TBDR 上每結束一次 pass 就要存回再載入附件；《古墓奇兵：崛起》地熱谷每幀約 40 次）。只有主命令緩衝到目前為止
    // 沒有編入繪製以外的 GPU 寫入（main_gpu_writes_==0）時才可用：側邊緩衝整個排在主緩衝之前執行，不能讀主緩衝的輸出。
    // main_gpu_writes_：目標不明的 GPU 工作（一律擋下側邊緩衝）；main_uav_writes_：運算、UAV 繪製、串流輸出、UAV 清除（擋下讀取 UAV／串流輸出綁定緩衝的細分）。
    // 上傳與緩衝複製改在資源上蓋 gpu_write_mark，只擋讀到該資源的細分。tess_main_ 依序記錄退回主緩衝的原因：沒有開啟中的 pass、目標不明的寫入、
    // 讀到本緩衝寫過的資源、VS／HS 讀貼圖或緩衝 SRV、其他（D3D12 串接、剖析或傾印）。
    // 幾何展開的 VS 擷取另放一個命令緩衝（排在 side_commands_ 之前提交）：擷取的 render encoder 與展開的 compute encoder
    // 各自跨繪製沿用，連續多次幾何繪製只產生一個擷取 pass 與一個 compute pass（展開讀擷取結果，由緩衝的危害追蹤排序）。
    // 其他工作要用 side_commands_ 或要提交之前，先以 end_side_encoders 結束兩者。
    id<MTLCommandBuffer> side_capture_commands_=nil;id<MTLRenderCommandEncoder> side_capture_=nil;id<MTLComputeCommandEncoder> side_compute_=nil;
    void end_side_encoders(){
        if(side_capture_){metal_chain_update(side_capture_);[side_capture_ endEncoding];side_capture_=nil;}
        if(side_compute_){metal_chain_update(side_compute_);[side_compute_ endEncoding];side_compute_=nil;}
    }
    id<MTLCommandBuffer> side_buffer(__strong id<MTLCommandBuffer>& buffer){
        if(!buffer){buffer=[queue_ commandBuffer];if(buffer && sparse_wait_)[buffer encodeWaitForEvent:sparse_event_ value:sparse_wait_];
            // 側邊緩衝排在主命令緩衝之前提交，須自行等上傳通道。
            if(buffer && upload_wait_ && upload_lane_->completed()<upload_wait_)[buffer encodeWaitForEvent:upload_lane_->event() value:upload_wait_];}
        if(!buffer)throw std::runtime_error("Metal command buffer 建立失敗");
        return buffer;
    }
    // 獨立上傳通道（見 metal_upload_lane.inc）：第一次使用時建立，此後只讀。upload_wait_／upload_waited_ 只在編碼執行緒存取。
    std::once_flag upload_lane_once_;std::unique_ptr<MetalUploadLane> upload_lane_;std::atomic<MetalUploadLane*> upload_lane_ready_{};
    std::uint64_t upload_wait_{},upload_waited_{},upload_orders_{};
    MetalUploadLane* upload_lane()const noexcept {return upload_lane_ready_.load(std::memory_order_acquire);}
    void upload_order(std::uint64_t value){
        const auto* lane=upload_lane();if(!lane || value<=upload_wait_ || lane->completed()>=value)return;
        // 已編入的工作不需要等；切開命令緩衝，讓等待只擋之後的工作。
        if(commands_)flush(false,"upload_order");
        upload_wait_=value;++upload_orders_;
    }
    id<MTLCommandBuffer> side_commands_=nil;std::uint64_t main_gpu_writes_=0,main_uav_writes_=0,main_texture_writes_=0,side_computes_=0;std::array<std::uint64_t,5> tess_main_{};
    std::uint64_t geometry_refused_at_{}; // 最近一次幾何展開因主緩衝內的寫入而不能放側邊時的主命令緩衝序號＋1（見 graphics_geometry）。
    void note_gpu_buffer_write(MetalResource& resource){resource.gpu_write_mark=submissions_+1;}
    // 緩衝的 GPU 複製寫入：範圍不明時以整塊計。
    void note_gpu_buffer_copy(MetalResource& resource,std::uint64_t begin=0,std::uint64_t end=UINT64_MAX){
        resource.gpu_written=true;note_gpu_buffer_write(resource);resource.note_write(begin,end,submissions_+1,submissions_-flights_.size());}
    // CPU 要直接讀緩衝的 [begin,end)：只等到最後一個重疊且尚未完成的寫入所在的提交，其後的工作繼續在途。
    void wait_buffer_writes(MetalResource& resource,std::uint64_t begin,std::uint64_t end,const char* why){
        if(auto* lane=upload_lane())lane->wait(&resource,true);
        const auto mark=resource.write_mark(begin,end);if(!mark)return;
        reap();if(mark==submissions_+1)flush(false,why);
        while(!flights_.empty() && submissions_-flights_.size()<mark)retire_front(true);
    }
    // 繪製目標、深度、清除與獨立貼圖的目的都用同一個標記。共用記憶體或無法確定目的時仍保守阻擋。
    // 緩衝（OpenGL 的 SSBO、image 與回饋輸出）沒有範圍資訊，以整塊計。
    void note_gpu_write(const std::shared_ptr<GraphicsResource>& resource){
        if(!resource)return;auto& r=metal_resource(resource);note_gpu_buffer_write(r);
        if(r.buffer && !r.texture)r.note_write(0,UINT64_MAX,submissions_+1,submissions_-flights_.size());}
    bool written_in_main(const std::shared_ptr<GraphicsResource>& resource){
        if(!resource)return false;auto& r=metal_resource(resource);
        return r.gpu_write_mark==submissions_+1 || (main_uav_writes_ && (r.desc.bind&0x90U) && !r.gpu_read_only);}
    // 只核對緩衝的 [begin,end)：上傳與複製都記有範圍；UAV／串流輸出目標沒有，沿用整塊判斷。
    bool range_written_in_main(const std::shared_ptr<GraphicsResource>& resource,std::uint64_t begin,std::uint64_t end){
        if(!resource)return false;auto& r=metal_resource(resource);
        return (r.desc.bind&0x90U)?written_in_main(resource):r.write_mark(begin,end)==submissions_+1;}
    // 著色器實際宣告的輸入是否在主緩衝內被 GPU 寫過：回傳 0（沒有）或原因（1 常數緩衝、2 貼圖／緩衝、3 UAV 或描述元表，後者不逐項核對）。
    // 只看宣告的綁定：D3D12 的根簽章常把整組資源開放給所有階段，階段綁了卻沒宣告的資源（例如只有 PS 取樣的場景深度）不算輸入。
    unsigned stage_inputs_written(const GraphicsStage& stage,const GraphicsShader& shader){
        for(const auto& b:shader.bindings){
            if(b.type==2 || (b.type>=14 && b.type<=16))continue;
            if(b.type>=4)return 3;
            if(b.type==0){if(b.slot<stage.constants.size() && written_in_main(stage.constants[b.slot]))return 1;}
            else if(b.slot<stage.resources.size() && written_in_main(stage.resources[b.slot].resource))return 2;
        }
        return 0;
    }
    static bool tessellation_coalesce() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_TESSELLATION_COALESCE");return !text || std::string_view(text)!="0";}();return value;}
    // trace：只在 X64ARM_METAL_PASS_TRACE 正在記錄的幀生效，其餘時間維持正常的提交方式與速度。
    static bool metal_encoder_commit() noexcept {static const int value=[] {const auto* text=std::getenv("X64ARM_METAL_ENCODER_COMMIT");return !text?0:std::string_view(text)=="1"?1:std::string_view(text)=="trace"?2:0;}();
        return value==1 || (value==2 && metal_pass_trace());}
    // 已知單一貼圖目的的寫入只需阻止讀取該貼圖的幾何展開與細分提早執行。
    // 有別名的 heap、稀疏或共用資源仍沿用整批保護。標記在可能的分批提交之後才記入。
    void begin_texture_write(const char* why,MetalResource& destination){
        static const bool track=[] {const auto* text=std::getenv("X64ARM_METAL_TRACK_TEXTURE_WRITES");return !text || std::string_view(text)!="0";}();
        const bool unique=track && destination.texture && !destination.placement && !destination.sparse &&
                          !(destination.desc.misc&(0x2U|0x100U|0x800U));
        begin_commands(true,why,unique);
        note_gpu_buffer_write(destination);
    }
    void begin_commands(bool gpu_work=true,const char* why=nullptr,bool known_texture_write=false){
        // 細分 compute 排到主命令緩衝之前的前提是它讀的緩衝沒有在主緩衝內被 GPU 寫過：
        // 只寫附件、貼圖或自用暫存緩衝的工作不必記；上傳與緩衝複製在資源上蓋標記；運算／UAV／串流輸出記入 main_uav_writes_；其餘（未標原因）一律視為目標不明。
        static constexpr const char* texture_only[]{"clear","tessellation","timestamp","present","resolve","mips","temporal-upscale","copy_bc_cast","copy_depth_cast",
            "copy_buffer_texture","copy_texture_buffer","copy","upload","blit"};
        static constexpr const char* uav_writes[]{"dispatch","clear_unordered_buffer","clear_unordered_texture","stream_output","geometry"};
        static constexpr const char* texture_writes[]{"mips","resolve","temporal-upscale","copy_bc_cast","copy_depth_cast"};
        const auto listed=[&](const auto& names){return why && std::any_of(std::begin(names),std::end(names),[&](const char* name){return !std::strcmp(why,name);});};
        if(known_texture_write || (why && !std::strncmp(why,"draw_",5))){}
        else if(listed(uav_writes))++main_uav_writes_;
        else if(listed(texture_writes))++main_texture_writes_;
        // 只開命令緩衝、不編入 GPU 工作的呼叫（跨裝置交接的事件訊號與等待）不算寫入：原本每幀兩次記成目標不明，
        // 之後整個命令緩衝的細分都不能排到側邊緩衝（Fire Strike 每幀約 19 次因此結束 render pass）。交接來的資源另蓋寫入標記。
        else if(gpu_work && !listed(texture_only)){++main_gpu_writes_;++gpu_write_reasons_[why?why:"none"];}
        end_open_render(why);const bool had_render=pass_ended_;
        // GPU 剖析：每個 encoder 各用一個命令緩衝並等它完成，命令緩衝不重疊，時間才能歸屬到 encoder 標籤（FPS 不可比較）。
        if(metal_gpu_profile() && !metal_gpu_profile_async() && commands_ && !flushing_ && !hang_labels_.empty())flush(true,"gpu_profile");
        // 診斷：X64ARM_METAL_ENCODER_COMMIT=1 每個繪圖 pass 結束就提交（不等待），搭配 X64ARM_METAL_PASS_TRACE／TIMELINE 由命令緩衝起訖時間
        // 取得逐 pass 的 GPU 時間；不使用 GPU 計數器取樣。
        else if(had_render && commands_ && !flushing_ && metal_encoder_commit())flush(false,"encoder_commit");
        else if(had_render && !flushing_ && batch_pass_aligned()){
            if(pending_>=metal_batch_limit())flush(false,"batch_pass");
            else if(idle_commit_ && flight_limit_>=8 && pending_>=(MetalAlternate::instance().on("idle",false)?48U:idle_commit_) && gpu_running_dry())flush(false,"batch_idle");
        }
        // 追蹤中的清除只讓不會碰到該資源的工作先編碼（draw 路徑另外核對附件）；未列出的工作一律先補做全部清除。
        static constexpr const char* unrelated[]{"dispatch","clear","clear_unordered_buffer","clear_unordered_texture","timestamp","copy","copy_bc","copy_bc_cast",
            "copy_depth_cast","copy_buffer_texture","copy_texture_buffer","upload","resolve","mips"};
        materialize_clears(why,!(why && (!std::strncmp(why,"draw_",5) || listed(unrelated))));ensure_commands(gpu_work);adopt_encoder_chain();}
    // 延後的 render target 清除（見 graphics_clear）：下一個 render pass 附加同一目標且尺寸相同時改用該附件的 load action，
    // 其他任何編碼、提交或 CPU 等待之前都先補編碼成獨立清除 pass。目標以 MetalRenderTarget 的 view 物件比對。
    // tracked：呼叫端（D3D12）保證改作其他用途前以 graphics_clear_barrier 通知。其間不相關的 pass、dispatch、複製不逼出這筆清除；
    // 程式會在複製與 dispatch 前後一次清除整組 G-buffer，原本每個目標各開一個清除 pass 寫回、再全部載回來繪製。
    struct PendingClear {std::shared_ptr<GraphicsResource> resource;id<MTLTexture> texture;unsigned plane{},width{},height{};bool volume{};std::array<float,4> values{};std::uint32_t flags{};
        bool tracked{};std::uint32_t level{},slice{};bool implicit{};
        bool overlaps(const GraphicsView& view)const{
            return view.resource==resource && view.level==level && slice>=view.slice && (!view.slices || slice-view.slice<view.slices);}};
    std::vector<PendingClear> pending_clears_;std::uint64_t clears_folded_{},clears_encoded_{},target_loads_{},target_loads_skipped_{}; // 附件載入數與因內容作廢而省下的次數
    void encode_clear(id<MTLTexture> texture,unsigned slice,bool volume,const std::array<float,4>& values,std::uint32_t flags);
    // pass 追蹤的清除事件：K 登記、k 補編碼成獨立 pass（why 為逼出它的編碼）、f 併入繪圖 pass。
    void trace_clear(const char* event,const PendingClear& clear,const char* why=""){
        if(auto* trace=metal_pass_trace())std::fprintf(trace,"%s %llx/%u plane=%u size=%ux%u flags=%u %s\n",event,
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>((__bridge void*)clear.texture)%0x1000000U),
            static_cast<unsigned>(clear.texture.pixelFormat),clear.plane,clear.width,clear.height,clear.flags,why);
    }
    void materialize_clears(const char* why="sync",bool all=true){
        if(pending_clears_.empty() || (!all && !clears_due()))return;
        std::vector<PendingClear> list;
        if(all)list=std::exchange(pending_clears_,{});
        else{
            const auto kept=std::stable_partition(pending_clears_.begin(),pending_clears_.end(),[](const PendingClear& clear){return clear.tracked;});
            list.assign(std::make_move_iterator(kept),std::make_move_iterator(pending_clears_.end()));pending_clears_.erase(kept,pending_clears_.end());
        }
        for(const auto& clear:list){trace_clear("k",clear,why?why:"other");
            encode_clear(clear.texture,clear.plane,clear.volume,clear.values,clear.flags);note_gpu_write(clear.resource);graphics_pending_.push_back(clear.resource);++clears_encoded_;}
    }
    // 追蹤中的清除改為須在下一個工作前生效（空值＝全部）。
    void settle_clears(const GraphicsResource* resource=nullptr){for(auto& clear:pending_clears_)if(!resource || clear.resource.get()==resource)clear.tracked=false;}
    // D3D11 綁定可在清除前就已設定，延遲內容也可重播。以本次命令的快照檢查所有有效階段，
    // 不讀可能還在非同步編譯的 shader 反射資料。同一資源不同 view 也保守地先完成清除。
    template<class Stages> void settle_shader_clears(const Stages& stages,std::size_t count){
        bool touched=false;
        for(auto& clear:pending_clears_){
            if(!clear.implicit || !clear.tracked)continue;
            const auto matches=[&](const GraphicsView& view){return view.resource==clear.resource;};
            for(std::size_t index=0;index<count;++index){
                const GraphicsStage& stage=stages[index];if(!stage.shader)continue;
                if(!stage.tables.empty() || std::any_of(stage.resources.begin(),stage.resources.end(),matches) ||
                   std::any_of(stage.unordered.begin(),stage.unordered.end(),matches)){
                    clear.tracked=false;touched=true;break;
                }
            }
        }
        // 即使下一次繪製或運算沿用已開啟的 encoder，也必須先讓著色器看得見這筆清除。
        if(touched)materialize_clears("shader",false);
    }
    bool clears_due()const{return std::any_of(pending_clears_.begin(),pending_clears_.end(),[](const PendingClear& clear){return !clear.tracked;});}
    std::size_t flight_limit()const{return MetalAlternate::instance().on("flights",false)?std::size_t{24}:flight_limit_;}
    // 在途名額限制的是還沒做完的工作量。只為圍欄或查詢提交的緩衝幾乎沒有內容，若同樣占名額，一串空提交就會讓編碼執行緒停下來
    // 等前面的大緩衝做完，之後 GPU 一口氣消化空提交、反過來等編碼。命令少於 8 筆的不計入，總數仍以名額的 3 倍為上限。
    // 明確指定 X64ARM_METAL_IN_FLIGHT 時照指定的數量。X64ARM_METAL_LIGHT_FLIGHTS=0 恢復每個緩衝都計入（同引擎對照）。
    static constexpr std::uint64_t light_flight_commands=8;
    bool flights_full()const{
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_LIGHT_FLIGHTS");return !value || std::string_view(value)!="0";}();
        const auto limit=flight_limit();
        if(flight_explicit_ || !MetalAlternate::instance().on("light",enabled))return flights_.size()>=limit;
        // 名額多是為了讓一幀內的多次提交不必停下來等 GPU，不是多排幾幀：已有兩個完整的幀在排隊時，超過 3 個就等，
        // 每幀只提交一兩次的程式操作延遲不會變長。
        if(!flight_fixed_ && queued_frames_>=2 && heavy_flights_>=flight_base)return true;
        return heavy_flights_>=limit || flights_.size()>=limit*3;
    }
    // 名額太少時，繪製多的程式每幾次提交就停下來等 GPU，GPU 做完手上的又反過來等編碼，兩邊輪流空等；名額太多則只是排得更深，
    // GPU 已經飽和的程式不會更快，暫存記憶體反而變大。每 48 次提交看一次：等過名額、GPU 也曾在提交前做完全部工作，兩者都占
    // 八分之一以上才加一個名額；連續八個區間都在等名額而 GPU 從未空下來，就收回一個。
    // X64ARM_METAL_FLIGHT_TUNING=0 固定為基本名額（同引擎對照）。
    void tune_flights(bool waited,bool starved){
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_FLIGHT_TUNING");return !value || std::string_view(value)!="0";}();
        if(!enabled || flight_fixed_ || flight_explicit_)return;
        flight_waited_+=waited;flight_starved_+=starved;
        if(++flight_window_<48)return;
        const bool waits=flight_waited_*8>=flight_window_;
        if(waits && flight_starved_*8>=flight_window_){flight_calm_=0;if(flight_limit_<flight_most)++flight_limit_;}
        else if(!waits || flight_starved_)flight_calm_=0;
        else if(flight_limit_>flight_base && ++flight_calm_>=8){flight_calm_=0;--flight_limit_;}
        flight_window_=flight_waited_=flight_starved_=0;
    }
    void pop_flight(){if(!flights_.front().light)--heavy_flights_;if(flights_.front().frame)--queued_frames_;flights_.pop_front();}
    void retire_front(bool wait){
        MetalStallScope timing("metal_flight_wait",0,UINT32_MAX,submissions_);
        auto command=flights_.front().command;
        if(wait && command.status<MTLCommandBufferStatusCompleted){
            const auto begin=std::chrono::steady_clock::now();
            // 診斷：X64ARM_METAL_LABELS 時定期回報等不到完成的命令緩衝（Committed＝排隊中、Scheduled＝GPU 執行中）與在途清單。
            static const bool watch_hang=std::getenv("X64ARM_METAL_LABELS")!=nullptr;
            if(watch_hang){
                auto next_report=begin+std::chrono::seconds(15);
                while(command.status<MTLCommandBufferStatusCompleted){
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    if(std::chrono::steady_clock::now()<next_report)continue;
                    if(next_report==begin+std::chrono::seconds(15) && !flights_.front().labels.empty()){
                        // 只列第一次：卡住的著色器就在最前面批次的這份清單裡。
                        std::string names;for(const auto& flight:flights_){names+=" || "+std::string(flight.command.label?flight.command.label.UTF8String:"?")+":"+std::to_string(static_cast<int>(flight.command.status));for(const auto& label:flight.labels)names+=" | "+hang_describe(label);}
                        std::fprintf(stderr,"[metal-hang-labels] count=%zu%s\n",flights_.front().labels.size(),names.c_str());
                    }
                    next_report+=std::chrono::seconds(30);
                    std::string report;for(const auto& flight:flights_)report+=" "+std::to_string(static_cast<int>(flight.command.status))+":"+(flight.command.label?flight.command.label.UTF8String:"?");
                    std::fprintf(stderr,"[metal-hang] waited=%llds flights=%zu%s open=%s\n",static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-begin).count()),flights_.size(),report.c_str(),commands_?"yes":"no");std::fflush(stderr);
                }
            }
            [command waitUntilCompleted];++wait_count_;
            wait_ns_+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
        }
        if(command.status==MTLCommandBufferStatusError && reset_.strategy()==gl_lose_context_on_reset){
            reset_.reporter().publish(metal_gl_reset_cause(command.error));
            if(reset_.lost()){
                pop_flight();
                reset_.abort_guest_call_if_lost();
                return;
            }
        }
        if(command.status==MTLCommandBufferStatusError && metal_innocent_victim(command)){pop_flight();return;}
        if(command.status==MTLCommandBufferStatusError){
            std::string detail;
            // 真正出錯的 encoder 不一定在最前面的命令緩衝；掃過所有在途批次，故障者排在最前面。
            std::string faulted;
            for(const auto& flight:flights_){
                [flight.command waitUntilCompleted];
                if(flight.command.status!=MTLCommandBufferStatusError)continue;
                detail+=" {"+std::string(flight.command.label?flight.command.label.UTF8String:"?")+" code="+std::to_string(static_cast<long>(flight.command.error.code))+"}";
                if(!flight.labels.empty()){
                    std::string names;for(const auto& label:flight.labels)names+=" | "+hang_describe(label);
                    std::fprintf(stderr,"[metal-fault-labels] %s count=%zu%s\n",flight.command.label?flight.command.label.UTF8String:"?",flight.labels.size(),names.c_str());
                }
                if(NSArray* encoders=flight.command.error.userInfo[MTLCommandBufferEncoderInfoErrorKey])for(id<MTLCommandBufferEncoderInfo> info in encoders){
                    if(info.errorState==MTLCommandEncoderErrorStateFaulted)faulted+=" [faulted "+std::string(info.label?info.label.UTF8String:"?")+"]";
                    else if(info.errorState==MTLCommandEncoderErrorStatePending)faulted+=" [pending "+std::string(info.label?info.label.UTF8String:"?")+"]";
                }
            }
            throw std::runtime_error("Metal GPU command failed："+std::string(command.error.localizedDescription.UTF8String)+faulted+detail);
        }
        timing.next("metal_flight_release");
        pop_flight();
        if((++retired_batches_&15U)==0){
            timing.next("metal_pool_retire");
            discard_pool_->retire_batch_group();constant_ring_.retire_batch_group();
            geometry_shared_pool_->retire_batch_group();
            geometry_private_pool_->retire_batch_group();
        }
    }
    void reap(){while(!flights_.empty() && flights_.front().command.status>=MTLCommandBufferStatusCompleted)retire_front(false);
        if(auto* lane=upload_lane())lane->reap();}
    void flush(bool wait,const char* why="flush",bool presenting=false){
        reset_.abort_guest_call_if_lost();
        if(reset_.lost())return;
        struct Flushing {bool& flag;bool previous;~Flushing(){flag=previous;}} flushing_scope{flushing_,std::exchange(flushing_,true)};
        // 在 pass 邊界分批提交時，仍在追蹤的清除留給之後附加同一目標的 pass。
        const bool batching=why && (!std::strcmp(why,"batch_pass") || !std::strcmp(why,"batch_idle"));
        MetalStallScope timing("metal_end_render",0,UINT32_MAX,submissions_);
        end_open_render(why);
        timing.next("metal_clear");
        materialize_clears(why,!batching);end_open_render(why);pass_ended_=false;
        timing.next("metal_reap");
        live_tune();reap();
        reset_.abort_guest_call_if_lost();
        if(reset_.lost())return;
        if(commands_){
            timing.next("metal_limit");
            // 幾乎空的提交不代表編碼跟不上，不計入調整。
            const bool counted=pending_>=light_flight_commands;
            const bool starved=flights_.empty() || (flights_.back().done && flights_.back().done->load(std::memory_order_acquire));
            bool waited=false;
            while(!flights_.empty() && flights_full()){waited=true;retire_front(true);}
            if(counted)tune_flights(waited,starved);
            timing.next("metal_prepare");
            // 在 commit 之前配置追蹤節點；資源／額度保留至 GPU 完成，避免非同步重用。
            flights_.emplace_back();auto& flight=flights_.back();flight.command=commands_;flight.light=pending_<light_flight_commands;if(!flight.light)++heavy_flights_;flight.frame=why && !std::strcmp(why,"handoff");if(flight.frame)++queued_frames_;flight.labels=std::move(hang_labels_);hang_labels_.clear();
            flight.leases=std::move(pending_leases_);flight.objects=std::move(graphics_pending_);flight.textures=std::move(retired_textures_);retired_textures_.clear();
            // 完成旗標供 D3D11 事件查詢輪詢；回呼只寫旗標，不觸碰後端狀態。
            flight.done=commands_done_?std::move(commands_done_):std::make_shared<std::atomic<bool>>(false);commands_done_=nullptr;auto done=flight.done;
            flight.relays=commands_relays_?std::move(commands_relays_):std::make_shared<MetalFenceRelays>();commands_relays_=nullptr;auto relays=flight.relays;
            // GPU 忙碌時間累計供診斷（CPU／GPU 瓶頸判斷）；只讀命令緩衝時間戳，不觸碰後端狀態。
            auto gpu_times=gpu_times_;
            const bool profile_async=metal_gpu_profile_async();
            const std::string profile_key=metal_gpu_profile() && !profile_async?metal_gpu_profile_key(flight.labels):std::string{};
            std::uint64_t profile_vertices=0;for(const auto& label:flight.labels)profile_vertices+=label.vertices;
            id<MTLCounterSampleBuffer> profile_samples=hang_samples_;hang_samples_=nil;
            // 非同步剖析：標籤在 CPU 端先切成各 encoder 的鍵，回呼只解析時間戳。
            struct SegmentKey {std::string key;unsigned base{};bool compute{};std::uint64_t vertices{};};
            // 完成回呼只在有取樣時間戳時才讀取分段及標籤。一般提交省去兩份配置。
            std::shared_ptr<std::vector<SegmentKey>> segment_keys;
            std::shared_ptr<std::vector<std::pair<int,std::string>>> label_names;
            id<MTLCounterSampleBuffer> segment_samples=nil;unsigned segment_used=0;id<MTLDevice> profile_device=device_;
            if(profile_async && profile_buffer_ && !profile_segments_.empty()){
                segment_keys=std::make_shared<std::vector<SegmentKey>>();
                segment_keys->reserve(profile_segments_.size());
                label_names=std::make_shared<std::vector<std::pair<int,std::string>>>();
                label_names->reserve(flight.labels.size());
                for(std::size_t i=0;i<profile_segments_.size();++i){
                    const auto& segment=profile_segments_[i];
                    const auto first=std::min(segment.label,flight.labels.size());
                    const auto last=i+1<profile_segments_.size()?std::min(profile_segments_[i+1].label,flight.labels.size()):flight.labels.size();
                    const std::vector<HangLabel> part(flight.labels.begin()+static_cast<std::ptrdiff_t>(first),flight.labels.begin()+static_cast<std::ptrdiff_t>(last));
                    std::uint64_t vertices=0;for(const auto& label:part)vertices+=label.vertices;
                    segment_keys->push_back({metal_gpu_profile_key(part),segment.base,segment.compute,vertices});
                }
                segment_samples=profile_buffer_;segment_used=profile_used_;
                for(std::size_t i=0,segment=0;i<flight.labels.size();++i){
                    while(segment<profile_segments_.size() && profile_segments_[segment].label<=i)++segment;
                    label_names->push_back({static_cast<int>(segment)-1,flight.labels[i].name});
                }
            }
            profile_buffer_=nil;profile_used_=0;profile_segments_.clear();
            // 時間線診斷（X64ARM_METAL_TIMELINE=<檔案>）：每個命令緩衝的開始編碼、提交、GPU 起訖（同為宿主秒）與提交原因、累計 encoder／繪製數，
            // 用來找 GPU 閒置時在等哪一段 CPU 編碼。
            std::FILE* const timeline=metal_timeline();const double timeline_begin=commands_begin_,timeline_commit=timeline?CACurrentMediaTime():0;
            const char* const timeline_why=why;const auto timeline_encoders=render_encoders_+compute_encoders_;const auto timeline_draws=draws_;const auto timeline_seq=submissions_;
            // pass 追蹤記下命令緩衝邊界（S <序號>）：與時間線的 GPU 起訖對照，可不經 GPU 取樣就以回歸估計各類 pass 的時間。
            if(auto* trace=metal_pass_trace())std::fprintf(trace,"S %llu\n",static_cast<unsigned long long>(timeline_seq));
            // 一般遊玩不讓完成回呼持有剖析用字串、取樣緩衝、標籤與裝置。
            if(segment_samples || !profile_key.empty())[commands_ addCompletedHandler:^(id<MTLCommandBuffer> buffer){
                const auto start=buffer.GPUStartTime,end=buffer.GPUEndTime;
                const bool timed=buffer.status==MTLCommandBufferStatusCompleted && valid_gpu_interval(start,end);
                if(segment_samples && segment_used && timed){
                    // 時間戳單位依裝置而定：以 sampleTimestamps 與 CACurrentMediaTime 兩次取樣換算成秒（首次只建立基準）。
                    static std::mutex calibration_mutex;static double base_media=0,seconds_per_tick=0;static MTLTimestamp base_gpu=0;
                    double scale=0;
                    {const std::lock_guard lock(calibration_mutex);
                        MTLTimestamp cpu=0,gpu=0;const double media=CACurrentMediaTime();
                        if(!base_gpu || (media-base_media>2 && seconds_per_tick<=0)){
                            [profile_device sampleTimestamps:&cpu gpuTimestamp:&gpu];
                            if(!base_gpu){base_gpu=gpu;base_media=media;}else if(gpu>base_gpu)seconds_per_tick=(media-base_media)/static_cast<double>(gpu-base_gpu);
                        }
                        scale=seconds_per_tick;}
                    NSData* resolved=[segment_samples resolveCounterRange:NSMakeRange(0,segment_used)];
                    if(scale>0 && resolved && resolved.length>=segment_used*sizeof(MTLCounterResultTimestamp)){
                        const auto* stamps=static_cast<const MTLCounterResultTimestamp*>(resolved.bytes);
                        const auto valid=[&](unsigned i){return stamps[i].timestamp!=MTLCounterErrorValue && stamps[i].timestamp!=0;};
                        double sampled=0;
                        // 診斷：GPU 時間超過 X64ARM_METAL_GPU_PROFILE_LONG_MS（預設 10）的命令緩衝，逐 encoder 記錄相對起訖（前 40 個），找出緩衝內的空檔與重負載 encoder。
                        static const double long_seconds=[] {const auto* text=std::getenv("X64ARM_METAL_GPU_PROFILE_LONG_MS");return (text?std::strtod(text,nullptr):10.0)/1000.0;}();
                        static std::atomic<unsigned> long_dumps{0};
                        std::FILE* long_file=nullptr;std::uint64_t long_origin=0;
                        // X64ARM_METAL_GPU_PROFILE_LONG_TRIGGER=<檔案>：該檔案出現後才開始記錄（避開讀取階段的大量上傳）。
                        static const char* const long_trigger=std::getenv("X64ARM_METAL_GPU_PROFILE_LONG_TRIGGER");
                        if(end-start>=long_seconds && (!long_trigger || access(long_trigger,F_OK)==0) && long_dumps.fetch_add(1)<40){
                            long_file=std::fopen((std::string(metal_gpu_profile_path())+".long").c_str(),"a");
                            for(const auto& segment:*segment_keys)for(unsigned i=0;i<(segment.compute?2U:4U);++i)if(valid(segment.base+i) && (!long_origin || stamps[segment.base+i].timestamp<long_origin))long_origin=stamps[segment.base+i].timestamp;
                            std::uint64_t long_last=0;for(const auto& segment:*segment_keys)for(unsigned i=0;i<(segment.compute?2U:4U);++i)if(valid(segment.base+i))long_last=std::max<std::uint64_t>(long_last,stamps[segment.base+i].timestamp);
                            // 以完成時的新取樣換算宿主時間：第一個 encoder 開始前、最後一個 encoder 結束後各有多少命令緩衝時間。
                            MTLTimestamp cpu_now=0,gpu_now=0;[profile_device sampleTimestamps:&cpu_now gpuTimestamp:&gpu_now];const double host_now=CACurrentMediaTime();
                            const auto host=[&](std::uint64_t tick){return host_now-static_cast<double>(static_cast<std::int64_t>(gpu_now-tick))*scale;};
                            if(long_file)std::fprintf(long_file,"=== cb %.3f ms segments %zu head %.3f ms tail %.3f ms\n",1000*(end-start),segment_keys->size(),1000*(host(long_origin)-start),1000*(end-host(long_last)));
                        }
                        for(const auto& segment:*segment_keys){
                            const auto b=segment.base;std::uint64_t first=~std::uint64_t{0},last=0,vertex_ticks=0,fragment_ticks=0;
                            const unsigned count=segment.compute?2U:4U;
                            for(unsigned i=0;i<count;++i)if(valid(b+i)){first=std::min<std::uint64_t>(first,stamps[b+i].timestamp);last=std::max<std::uint64_t>(last,stamps[b+i].timestamp);}
                            if(!segment.compute){
                                if(valid(b) && valid(b+1) && stamps[b+1].timestamp>stamps[b].timestamp)vertex_ticks=stamps[b+1].timestamp-stamps[b].timestamp;
                                if(valid(b+2) && valid(b+3) && stamps[b+3].timestamp>stamps[b+2].timestamp)fragment_ticks=stamps[b+3].timestamp-stamps[b+2].timestamp;
                            }
                            const double seconds=last>first?static_cast<double>(last-first)*scale:0;sampled+=seconds;
                            if(long_file && last>=first && first>=long_origin)std::fprintf(long_file,"%9.3f %9.3f %8.3f %s\n",1000*static_cast<double>(first-long_origin)*scale,1000*static_cast<double>(last-long_origin)*scale,1000*seconds,segment.key.c_str());
                            metal_gpu_profile_add(segment.key.empty()?std::string("?"):segment.key,seconds,segment.vertices,vertex_ticks,fragment_ticks);
                        }
                        if(long_file){for(const auto& [segment,name]:*label_names)std::fprintf(long_file,"  L %3d %s\n",segment,name.c_str());std::fclose(long_file);}
                        metal_gpu_profile_add("= command-buffer",end-start,0,0,0);
                        metal_gpu_profile_add("= unsampled",std::max(0.0,(end-start)-sampled),0,0,0);
                    }
                }
                if(!profile_key.empty() && timed){
                    std::uint64_t vertex_ticks=0,fragment_ticks=0;
                    if(profile_samples){NSData* resolved=[profile_samples resolveCounterRange:NSMakeRange(0,4)];
                        if(resolved && resolved.length>=4*sizeof(MTLCounterResultTimestamp)){const auto* stamps=static_cast<const MTLCounterResultTimestamp*>(resolved.bytes);
                            if(stamps[0].timestamp!=MTLCounterErrorValue && stamps[1].timestamp>stamps[0].timestamp)vertex_ticks=stamps[1].timestamp-stamps[0].timestamp;
                            if(stamps[2].timestamp!=MTLCounterErrorValue && stamps[3].timestamp>stamps[2].timestamp)fragment_ticks=stamps[3].timestamp-stamps[2].timestamp;}}
                    metal_gpu_profile_add(profile_key,end-start,profile_vertices,vertex_ticks,fragment_ticks);
                }
            }];
            const auto reset_reporter=reset_.reporter();
            const bool track_interval=commands_gpu_work_ && need_gpu_interval();
            auto* const alternate=MetalAlternate::instance().active()?&MetalAlternate::instance():nullptr;const auto alternate_block=alternate?alternate->submitted(presenting):0;
            [commands_ addCompletedHandler:^(id<MTLCommandBuffer> buffer){
                const auto status=buffer.status;
                if(reset_reporter && status==MTLCommandBufferStatusError)
                    reset_reporter.publish(metal_gl_reset_cause(buffer.error));
                const auto start=buffer.GPUStartTime,end=buffer.GPUEndTime;
                const bool timed=status==MTLCommandBufferStatusCompleted && valid_gpu_interval(start,end);
                if(timeline)metal_trace_line(timeline,"%llu %.6f %.6f %.6f %.6f %llu %llu %s\n",static_cast<unsigned long long>(timeline_seq),timeline_begin,timeline_commit,start,end,
                    static_cast<unsigned long long>(timeline_encoders),static_cast<unsigned long long>(timeline_draws),timeline_why?timeline_why:"-");
                if(timed){gpu_times->busy_ns.fetch_add(static_cast<std::uint64_t>((end-start)*1e9),std::memory_order_relaxed);metal_stall_note("gpu_command_buffer",static_cast<std::uint64_t>((end-start)*1e6));}
                else gpu_times->missing.fetch_add(1,std::memory_order_relaxed);
                if(alternate && timed)alternate->completed(alternate_block,start,end,presenting);
                done->store(true,std::memory_order_release);done->notify_all();relays->fire();
                if(track_interval)finish_gpu_interval(timed,start,end);
            }];
            static const bool label_commands=std::getenv("X64ARM_METAL_LABELS")!=nullptr;
            if(label_commands)commands_.label=[NSString stringWithFormat:@"%s#%llu",why,static_cast<unsigned long long>(submissions_)];
            // GPU 卡住防護監看每個命令緩衝；診斷模式（X64ARM_METAL_LABELS）卡住時附上該批次的繪圖標籤。
            std::function<std::string()> describe_hang;
            if(!flight.labels.empty())describe_hang=[labels=std::make_shared<const std::vector<HangLabel>>(flight.labels)]{std::string text;for(const auto& label:*labels)text+=" | "+hang_describe(label);return text;};
            timing.next("metal_side");
            end_side_encoders();
            for(auto* side:{&side_capture_commands_,&side_commands_}){
                if(!*side)continue;
                if(reset_reporter)[*side addCompletedHandler:^(id<MTLCommandBuffer> buffer){
                    if(buffer.status==MTLCommandBufferStatusError)reset_reporter.publish(metal_gl_reset_cause(buffer.error));
                }];
                watch_gpu_commands(*side);[*side commit];*side=nil;
            }
            main_gpu_writes_=0;main_uav_writes_=0;main_texture_writes_=0;
            // 分塊對映更新要排在這批工作之後：命令緩衝結尾送出事件值，Metal 4 佇列等到它才更新對映。
            if(sparse_signal_){[commands_ encodeSignalEvent:sparse_event_ value:sparse_signal_];sparse_signal_=0;}
            if(auto* trace=metal_timestamp_trace())std::fprintf(trace,"[ts] commit sub=%llu why=%s\n",static_cast<unsigned long long>(submissions_),why?why:"");
            // 接收與呈現若在同一批，直接在最後一筆 GPU 工作後發出歸還通知。
            // 沒有已建立的事件或批次提前結束時，仍由 graphics_handoff 個別送出。
            const auto* received=std::exchange(pending_handoff_,nullptr);
            if(presenting && received && handoff_event_ && handoff_value_!=UINT64_MAX && present_handoff_enabled()){
                const auto value=++handoff_value_;
                [commands_ encodeSignalEvent:handoff_event_ value:value];
                flight.return_signal=received;
            }
            timing.next("metal_tracking");
            watch_gpu_commands(commands_,std::move(describe_hang));
            timing.next("metal_commit");
            [commands_ commit];
            timing.next("metal_post_commit");
            commands_=nil;pending_leases_.clear();graphics_pending_.clear();pending_=0;++submissions_;
            flight_peak_=std::max(flight_peak_,flights_.size());
        }
        // 沒有開啟中的命令時，退役紋理隨最後一個在途批次釋放（同一佇列依序完成）；沒有在途批次即可直接釋放。
        timing.next("metal_textures");
        if(!retired_textures_.empty()){
            if(flights_.empty())retired_textures_.clear();
            else{auto& last=flights_.back().textures;for(auto& texture:retired_textures_)last.push_back(std::move(texture));retired_textures_.clear();}
        }
        if(wait){
            timing.next("metal_drain");
            while(!flights_.empty())retire_front(true);
            // 明確同步已完成全部 GPU 使用；釋放暫存額度，非同步批次仍共用上傳 chunk。
            upload_chunk_.reset();upload_chunk_used_=0;
        }
        reset_.abort_guest_call_if_lost();
    }
    void wait_resource(const std::shared_ptr<GraphicsResource>& resource){
        if(auto* lane=upload_lane())lane->wait(resource.get(),false);
        if(!pending_clears_.empty()){
            for(auto& clear:pending_clears_)if(!clear.implicit || clear.resource==resource)clear.tracked=false;
            materialize_clears("wait_resource",false);
        }
        const auto uses=[&](const auto& objects){return metal_batch_uses(objects,resource);};
        if(uses(graphics_pending_))flush(false,"wait_resource");else reap();
        std::size_t through=0;for(std::size_t n=0;n<flights_.size();++n)if(uses(flights_[n].objects))through=n+1;
        if(through)++resource_wait_count_;
        // 同一 queue 保證先後；只等待最後使用此資源的批次，保留後續無關工作。
        while(through--)retire_front(true);
    }
    bool graphics_upload_buffer(const std::shared_ptr<GraphicsResource>&,std::span<const std::uint8_t>,std::uint32_t);
    // 小型常數緩衝的共用區塊（見 metal_constant_slices.inc）。
    MetalConstantRing constant_ring_;
    bool next_constant_chunk();bool write_constant_slice(const std::shared_ptr<GraphicsResource>&,std::span<const std::uint8_t>,std::uint32_t);
    void fill_constant_slice(MetalResource&,std::span<const std::uint8_t>,std::uint32_t);
public:
    static bool constant_slice_allowed(const MetalResource&);
    std::shared_ptr<MetalConstantChunk> lend_constant_chunk();
    void close_constant_chunk(std::shared_ptr<MetalConstantChunk>);
    bool adopt_constant_slice(GraphicsResource&,const std::shared_ptr<MetalConstantChunk>&,std::uint32_t at);
    bool write_resident_constant(GraphicsResource&,std::span<const std::uint8_t>,std::uint32_t first,std::uint32_t count,bool in_place);
private:
    void settle_constant_slice(const std::shared_ptr<GraphicsResource>&);
    // 上傳暫存塊：小型緩衝上傳依序切分同一個共享緩衝當 blit 來源（原本每次上傳都新建 staging 緩衝，含核心配置與清零）。
    // 暫存塊隨使用它的命令列入 graphics_pending_，保留到 GPU 完成；用完就換新的，不回收重用。
    std::shared_ptr<GraphicsResource> upload_chunk_;std::uint32_t upload_chunk_used_{};
    bool graphics_replace_buffer(const std::shared_ptr<GraphicsResource>&,std::span<const std::uint8_t>);
    bool graphics_replace_texture(const std::shared_ptr<GraphicsResource>&);
    void write_texture_unwaited(const GraphicsView&,std::span<const std::uint8_t>,std::uint32_t,std::uint32_t);
    std::uint64_t texture_discard_renames_{};
    void graphics_write_buffer(const std::shared_ptr<GraphicsResource>&,std::span<const std::uint8_t>,std::uint32_t);
    // Windows 的 flip model 交換鏈接管視窗後，GDI 內容不再顯示。GDI raster 以子 view 疊在同一個 NSView 上，
    // 會蓋住本 context 替換的 view 圖層：呈現時隱藏，卸離時恢復。
    // 圖層掛接／卸除在服務或呈現執行緒上進行，這些執行緒不會回到 AppKit run loop：隱含交易沒有人提交時，
    // 視窗伺服器看不到新的圖層樹，視窗停在原本的底色（仁王整個視窗全白，引擎內的呈現表面正常）。
    // 原本只有 raster_overlays 在隱藏 GDI 疊層時順帶提交，從未有 GDI 表面的視窗就不會提交。X64ARM_METAL_ATTACH_FLUSH=0 關閉對照。
    // 診斷（X64ARM_TRACE_METAL_PRESENT=1）：掛接／卸除與每 120 次呈現輸出執行緒、路徑、圖層與 drawable 的對應。
    static bool present_trace(){static const bool enabled=[] {const auto* value=std::getenv("X64ARM_TRACE_METAL_PRESENT");return value && std::string_view(value)=="1";}();return enabled;}
    void present_note(const char* what,id drawable=nil){
        if(!present_trace())return;
        std::fprintf(stderr,"[metal_present] %s self=%p main=%d view=%p layer=%p view_layer=%p window=%ld interval=%d swaps=%llu drawable=%p drawable_layer=%p contents=%p size=%ux%u users=%zu\n",what,static_cast<void*>(this),
            static_cast<int>(pthread_main_np()),(__bridge void*)view_,(__bridge void*)layer_,view_?(__bridge void*)view_.layer:nullptr,view_?static_cast<long>(view_.window.windowNumber):-1L,interval_,
            static_cast<unsigned long long>(present_trace_count_),(__bridge void*)drawable,drawable?(__bridge void*)[(id<CAMetalDrawable>)drawable layer]:nullptr,layer_?(__bridge void*)layer_.contents:nullptr,width_,height_,[&]{const auto it=metal_view_users.find((__bridge void*)view_);return it==metal_view_users.end()?std::size_t{}:static_cast<std::size_t>(it->second.count);}());
    }
    std::uint64_t present_trace_count_{};
    // 更換檢視的圖層後立即提交：掛接、卸除與重新繫結可能在沒有 run loop 的執行緒（D3D11 命令執行緒）進行，隱含交易不會自行提交，
    // 視窗會一直顯示更換前的圖層。《仁王》先後掛兩個繪圖內容、後者卸除時檢視回到原圖層，之後由命令執行緒繫結回來的圖層
    // 從未提交，視窗整片白色（引擎內的畫面正確）。
    static void layer_tree_commit(){[CATransaction flush];}
    void raster_overlays(bool hidden){
        if(!view_)return;bool changed=false;
        for(NSView* sub in view_.subviews)if([sub.identifier isEqualToString:@"x64arm-raster-presentation"] && sub.hidden!=hidden){sub.hidden=hidden;changed=true;}
        if(changed)[CATransaction flush];
    }
    void detach(){if(!view_)return;present_note("detach");auto it=metal_view_users.find((__bridge void*)view_);if(it!=metal_view_users.end()){
        raster_overlays(false);
        auto& layers=it->second.layers;std::erase(layers,static_cast<CALayer*>(layer_));
        // 還有其他繪圖內容使用這個檢視：直接交給最後掛接者的圖層，不經過原圖層（否則到對方下次呈現前視窗是空白的）。
        if(view_.layer==layer_)view_.layer=layers.empty()?it->second.original:layers.back();
        if(--it->second.count==0){view_.layer=it->second.original;view_.wantsLayer=it->second.wanted;if([view_ respondsToSelector:NSSelectorFromString(@"setOpenGLManaged:")])[view_ setValue:@NO forKey:@"openGLManaged"];metal_view_users.erase(it);[view_ setNeedsDisplay:YES];}
        layer_tree_commit();}
        view_=nil;layer_=nil;
    }
    Matrix& matrix(){return matrix_stack().back();}
    static MTLSamplerAddressMode address_mode(unsigned value){
        switch(value){case 0x2901:return MTLSamplerAddressModeRepeat;case 0x8370:return MTLSamplerAddressModeMirrorRepeat;
        case 0x812d:return MTLSamplerAddressModeClampToBorderColor;case 0x8743:return MTLSamplerAddressModeMirrorClampToEdge;
        default:return MTLSamplerAddressModeClampToEdge;}
    }
    MTLSamplerDescriptor* gl_sampler_descriptor(const GlSamplerParameters& state,id<MTLTexture> image,bool one_d=false){
        auto sampler=[MTLSamplerDescriptor new];
        sampler.minFilter=state.min==0x2600 || state.min==0x2700 || state.min==0x2702?MTLSamplerMinMagFilterNearest:MTLSamplerMinMagFilterLinear;
        sampler.magFilter=state.mag==0x2600?MTLSamplerMinMagFilterNearest:MTLSamplerMinMagFilterLinear;
        sampler.mipFilter=state.min<=0x2601?MTLSamplerMipFilterNotMipmapped:state.min<=0x2701?MTLSamplerMipFilterNearest:MTLSamplerMipFilterLinear;
        sampler.sAddressMode=address_mode(state.s);
        sampler.tAddressMode=one_d?MTLSamplerAddressModeClampToEdge:address_mode(state.t);
        sampler.rAddressMode=address_mode(state.r);
        sampler.lodMaxClamp=static_cast<float>(image.mipmapLevelCount-1);
        gl_sampler_detail(sampler,state);
        return sampler;
    }
    // GL 1.1 因子加上 EXT_blend_color 的 CONSTANT_COLOR／ONE_MINUS_CONSTANT_COLOR／CONSTANT_ALPHA／ONE_MINUS_CONSTANT_ALPHA。
    static bool factor(unsigned x){return x<=1 || (x>=0x300 && x<=0x308) || (x>=0x8001 && x<=0x8004) || gl_second_blend_factor(x);}
    static MTLBlendFactor blend(unsigned x){switch(x){case 0:return MTLBlendFactorZero;case 1:return MTLBlendFactorOne;case 0x300:return MTLBlendFactorSourceColor;case 0x301:return MTLBlendFactorOneMinusSourceColor;case 0x302:return MTLBlendFactorSourceAlpha;case 0x303:return MTLBlendFactorOneMinusSourceAlpha;case 0x304:return MTLBlendFactorDestinationAlpha;case 0x305:return MTLBlendFactorOneMinusDestinationAlpha;case 0x306:return MTLBlendFactorDestinationColor;case 0x307:return MTLBlendFactorOneMinusDestinationColor;case 0x8001:return MTLBlendFactorBlendColor;case 0x8002:return MTLBlendFactorOneMinusBlendColor;case 0x8003:return MTLBlendFactorBlendAlpha;case 0x8004:return MTLBlendFactorOneMinusBlendAlpha;
        case 0x8589:return MTLBlendFactorSource1Alpha;
        case 0x88f9:return MTLBlendFactorSource1Color;
        case 0x88fa:return MTLBlendFactorOneMinusSource1Color;
        case 0x88fb:return MTLBlendFactorOneMinusSource1Alpha;
        default:return MTLBlendFactorSourceAlphaSaturated;}}
    unsigned gl_draw_buffer(unsigned index)const{
        if(!gl_.draw_framebuffer)return index<state_.window_draw_buffers.size()?state_.window_draw_buffers[index]:0;
        const auto& buffers=gl_.framebuffers.at(gl_.draw_framebuffer)->draw_buffers;
        return index<buffers.size()?buffers[index]:0;
    }
    bool gl_any_draw_buffer_format(bool (*matches)(MTLPixelFormat))const{
        if(!gl_.draw_framebuffer)return false;
        const auto& fb=*gl_.framebuffers.at(gl_.draw_framebuffer);
        return std::any_of(fb.draw_buffers.begin(),fb.draw_buffers.end(),[&](unsigned slot){
            const auto found=fb.attachments.find(slot);
            return found!=fb.attachments.end() && found->second.texture.native &&
                matches(found->second.texture.native.pixelFormat);
        });
    }
    bool gl_draw_color_clamp(unsigned mode)const{
        return mode==1 || (mode==gl_fixed_only && !gl_any_draw_buffer_format([](MTLPixelFormat format){
            return gl_float_color(format) || gl_integer_color(format)!=nullptr;
        }));
    }
    bool gl_vertex_clamp_enabled()const{
        return gl_draw_color_clamp(state_.clamp_vertex);
    }
    bool gl_fragment_query_clamp()const{
        return gl_draw_color_clamp(state_.clamp_fragment);
    }
    bool gl_dual_source_draw_conflict()const{
        if(!gl_.draw_framebuffer)return false;
        const auto& buffers=gl_.framebuffers.at(gl_.draw_framebuffer)->draw_buffers;
        return buffers.size()>gl_dual_source_draw_buffer_count &&
            std::any_of(buffers.begin()+gl_dual_source_draw_buffer_count,buffers.end(),[](unsigned slot){return slot!=0;}) &&
            std::any_of(state_.draw_buffers.begin(),state_.draw_buffers.end(),gl_uses_second_blend_source);
    }
    static std::optional<MTLBlendOperation> blend_equation(unsigned mode){
        switch(mode){
        case 0x8006:return MTLBlendOperationAdd;
        case 0x8007:return MTLBlendOperationMin;
        case 0x8008:return MTLBlendOperationMax;
        case 0x800a:return MTLBlendOperationSubtract;
        case 0x800b:return MTLBlendOperationReverseSubtract;
        default:return std::nullopt;
        }
    }
    static void gl_color_state_key(MetalPipelineKey& key,const GlDrawBufferState& buffer,bool blending,unsigned mask){
        key<<static_cast<char>(mask|(blending?16U:0U));
        if(blending){
            key.raw(buffer.factors.data(),buffer.factors.size()*sizeof(unsigned));
            key.raw(buffer.equations.data(),buffer.equations.size()*sizeof(unsigned));
        }
    }
    static void gl_apply_color_state(MTLRenderPipelineColorAttachmentDescriptor* attachment,
                                     const GlDrawBufferState& buffer,bool blending,unsigned mask){
        attachment.writeMask=gl_color_write_mask(mask);
        attachment.blendingEnabled=blending;
        if(!blending)return;
        attachment.sourceRGBBlendFactor=blend(buffer.factors[0]);
        attachment.destinationRGBBlendFactor=blend(buffer.factors[1]);
        attachment.sourceAlphaBlendFactor=blend(buffer.factors[2]);
        attachment.destinationAlphaBlendFactor=blend(buffer.factors[3]);
        attachment.rgbBlendOperation=*blend_equation(buffer.equations[0]);
        attachment.alphaBlendOperation=*blend_equation(buffer.equations[1]);
    }
    id<MTLFunction> gl_specialize_fixed_shader(NSString* name,bool multitexture,bool flat,bool clamp_vertex,
                                               bool clamp_fragment,bool clamp_output,bool sample_mask,
                                               std::optional<unsigned> color_outputs={},unsigned color_fetch=0){
        auto constants=[MTLFunctionConstantValues new];
        const std::array flags{multitexture,flat,clamp_vertex,clamp_fragment,clamp_output,sample_mask};
        for(unsigned index=0;index<flags.size();++index)
            [constants setConstantValue:&flags[index] type:MTLDataTypeBool atIndex:index];
        if(color_outputs)for(unsigned slot=0;slot<gl_draw_buffer_count;++slot){
            const bool write=(*color_outputs&(1U<<slot))!=0,fetch=(color_fetch&(1U<<slot))!=0;
            [constants setConstantValue:&write type:MTLDataTypeBool atIndex:6+slot];
            [constants setConstantValue:&fetch type:MTLDataTypeBool atIndex:14+slot];
        }
        NSError* failure=nil;
        auto shader=[library_ newFunctionWithName:name constantValues:constants error:&failure];
        if(!shader)throw std::runtime_error(std::string("Metal GL shader: ")+(failure.localizedDescription.UTF8String ?: "固定著色器入口不存在"));
        return shader;
    }
    id<MTLRenderPipelineState> pipeline(bool clear,bool color_write=true,bool fixed=false,MTLPixelFormat color_format=MTLPixelFormatBGRA8Unorm,MTLPixelFormat depth_format=MTLPixelFormatDepth32Float_Stencil8,unsigned samples=1,bool point_fragment=false,bool multitexture=false,bool sample_mask=false){
        // 邏輯運算與 GL_RETURN 取代混色。
        const bool logic=logic_active(clear,fixed);
        const auto& buffer=state_.draw_buffers[0];
        const bool blending=!clear && !logic && pixel_draw_.kind!=4 && buffer.blend_enabled &&
            !gl_integer_color(color_format) && !gl_uses_second_blend_source(buffer);
        const auto mask=color_write && pixel_draw_.kind!=3?buffer.color_mask:0U;
        const bool flat_shading=!clear && !fixed && !pixel_draw_.kind && state_.shade_model==0x1d00;
        const bool fixed_point=!gl_float_color(color_format) && !gl_integer_color(color_format);
        const bool clamp_vertex=fixed || (!window_space_vertices_ && gl_vertex_clamp_enabled());
        const bool clamp_fragment=!clear && (fixed || gl_clamps_color(state_.clamp_fragment,fixed_point));
        const bool clamp_output=clamp_fragment || (blending && fixed_point);
        const bool multisample=!clear && !fixed_targets_set_ && samples>1 && state_.enabled.contains(0x809d);
        const bool alpha_to_coverage=multisample && state_.enabled.contains(0x809e);
        const bool alpha_to_one=multisample && state_.enabled.contains(0x809f);
        MetalPipelineKey fields;
        fields<<'f'<<logic<<fixed<<pixel_draw_.kind<<color_format<<depth_format<<samples<<point_fragment<<multitexture<<flat_shading;
        fields<<clamp_vertex<<clamp_fragment<<clamp_output<<alpha_to_coverage<<alpha_to_one<<sample_mask;
        gl_color_state_key(fields,buffer,blending,mask);
        const auto& key=fields.str();
        if(const auto found=gl_pipelines_.get(key))return *found;
        const auto function=[&](NSString* name){
            return gl_specialize_fixed_shader(name,multitexture,flat_shading,clamp_vertex,clamp_fragment,clamp_output,sample_mask);
        };
        auto desc=[MTLRenderPipelineDescriptor new];
        desc.vertexFunction=function(fixed?@"fixed_vertex_main":@"vertex_main");
        desc.fragmentFunction=function(point_fragment?(logic?@"fragment_point_logic":@"fragment_point"):
            pixel_draw_.kind==1?(logic?@"fragment_pixels_logic":@"fragment_pixels"):
            pixel_draw_.kind==2?(logic?@"fragment_pixels_depth_logic":@"fragment_pixels_depth"):
            pixel_draw_.kind==3?@"fragment_pixels_stencil":pixel_draw_.kind==4?@"fragment_accum_return":
            logic?@"fragment_main_logic":@"fragment_main");
        desc.colorAttachments[0].pixelFormat=color_format;desc.depthAttachmentPixelFormat=depth_format;
        desc.stencilAttachmentPixelFormat=depth_format==MTLPixelFormatDepth32Float_Stencil8?depth_format:MTLPixelFormatInvalid;
        desc.sampleCount=samples;
        desc.alphaToCoverageEnabled=alpha_to_coverage;
        desc.alphaToOneEnabled=alpha_to_one;
        if(point_fragment){
            desc.inputPrimitiveTopology=MTLPrimitiveTopologyClassPoint;
        }
        gl_apply_color_state(desc.colorAttachments[0],buffer,blending,mask);
        NSError* e=nil;auto p=[device_ newRenderPipelineStateWithDescriptor:desc error:&e];if(!p)throw std::runtime_error(std::string("Metal GL pipeline: ")+e.localizedDescription.UTF8String);gl_pipelines_.put(key,p);return p;
    }
#include "metal_gl_viewports.inc"
    MTLScissorRect scissor(bool enabled,unsigned width=0,unsigned height=0){
        const auto clip_width=width?width:width_,clip_height=height?height:height_;
        return gl_metal_scissor(state_.viewports[0],enabled,clip_width,clip_height,false);
    }
    void gl_bind_fixed_vertex_state(id<MTLRenderCommandEncoder> encoder,bool clearing,unsigned clip_control,
                                    bool point,bool sprite,bool smooth){
        const auto m=clearing?identity():multiply(matrices_[1].back(),matrices_[0].back());
        [encoder setVertexBytes:m.data() length:sizeof(m) atIndex:1];
        [encoder setVertexBytes:matrices_[0].back().data() length:sizeof(Matrix) atIndex:2];
        const auto normal=fixed_normal_matrix(matrices_[0].back(),state_.enabled.contains(gl_rescale_normal));
        [encoder setVertexBytes:normal.data() length:sizeof(normal) atIndex:3];
        const unsigned flags=(state_.fog.source==0x8451?1U:0U)|(!clearing && state_.enabled.contains(0x8458)?2U:0U)|(clip_control<<2);
        const Vec lighting_flags{!clearing && state_.enabled.contains(0xb50)?1.F:0.F,state_.enabled.contains(0xba1)?1.F:0.F,static_cast<float>(active_lights()),static_cast<float>(flags)};
        const auto lights=fixed_lights();
        [encoder setVertexBytes:lights.data() length:sizeof(lights) atIndex:4];
        [encoder setVertexBytes:lighting_flags.data() length:sizeof(lighting_flags) atIndex:5];
        const auto& params=state_.point;
        const unsigned point_flags=(point?1U:0U)|(sprite?2U:0U)|(smooth?4U:0U);
        const std::array<Vec,2> point_state{{{state_.point_size,params.minimum,params.maximum,0},
            {params.attenuation[0],params.attenuation[1],params.attenuation[2],static_cast<float>(point_flags)}}};
        [encoder setVertexBytes:point_state.data() length:sizeof(point_state) atIndex:6];
        const auto clip_planes=clip_uniform(clearing);
        [encoder setVertexBytes:clip_planes.data() length:sizeof(clip_planes) atIndex:7];
    }
    GlFixedFragmentTextures gl_fixed_fragment_textures(bool use_base,bool use_extra,bool sprite){
        static_cast<void>(gl_volume_fallback());
        GlFixedFragmentTextures textures;
        if(use_base)textures.base=gl_fixed_texture_binding(0,sprite,true);
        if(use_extra)for(unsigned unit=1;unit<gl_fixed_texture_units;++unit){
            auto& stage=textures.extra[unit-1];
            stage=gl_fixed_texture_binding(unit,sprite,false);
            textures.multitexture|=stage.image!=nil;
            textures.point_replace_extra|=stage.stage.state[3]!=0;
        }
        return textures;
    }
    void gl_bind_fixed_fragment_state(id<MTLRenderCommandEncoder> enc,const GlFixedFragmentTextures& textures,
                                      const GlFixedFragmentState& options){
        const auto& environment=state_.environments[0];
        const auto& base_texture=textures.base;
        const auto& extra_textures=textures.extra;
        const auto& fallback_volume=volume_fallback_;
        const bool use_volume=base_texture.stage.state[0]==3;
        pending_leases_.push_back(fallback_volume.lease);
        if(base_texture.lease)pending_leases_.push_back(base_texture.lease);
        const bool point_replace=options.point_sprite && environment.point_coord_replace;
        const auto& fog=state_.fog;
        float fog_mode=!options.clearing && state_.enabled.contains(0xb60)?static_cast<float>(fog.mode):0.F;
        if(options.programmable_vertex || (!options.fixed_graphics && fog.source==0x8451))fog_mode=-fog_mode;
        const std::array<Vec,2> fog_uniform{{fog.color,{fog.density,fog.start,fog.end,fog_mode}}};
        [enc setFragmentBytes:fog_uniform.data() length:sizeof(fog_uniform) atIndex:1];
        auto stipple_state=stipple_uniform(options.primitive,options.clearing);
        if(options.programmable_vertex){
            stipple_state[0]&=~2U;
            if(gl_.draw_framebuffer)stipple_state[0]|=4U;
            stipple_state[1]=options.height;
        }
        [enc setFragmentBytes:stipple_state.data() length:sizeof(stipple_state) atIndex:3];
        if(pixel_draw_.kind){[enc setFragmentTexture:pixel_draw_.image atIndex:1];[enc setFragmentBytes:pixel_draw_.params.data() length:sizeof(pixel_draw_.params) atIndex:4];}
        if(options.logic){const std::uint32_t code=state_.logic_op-0x1500;[enc setFragmentBytes:&code length:sizeof(code) atIndex:5];}
        if(options.sample_coverage!=UINT32_MAX)[enc setFragmentBytes:&options.sample_coverage length:sizeof(options.sample_coverage) atIndex:7];
        const auto default_image=textures_.at(UINT32_MAX).native;
        const auto default_sampler=cached_sampler_state([MTLSamplerDescriptor new]);
        unsigned enabled=base_texture.image?(use_volume?4U:1U):0U;
        [enc setFragmentTexture:!use_volume && base_texture.image?base_texture.image:default_image atIndex:0];
        [enc setFragmentTexture:use_volume?base_texture.image:fallback_volume.native atIndex:2];
        [enc setFragmentSamplerState:base_texture.sampler?base_texture.sampler:default_sampler atIndex:0];
        if(options.direct_texture){
            auto image=metal_shader_texture(fixed_texture_);
            if(image){
                enabled=1;
                [enc setFragmentTexture:image atIndex:0];
                graphics_pending_.push_back(fixed_texture_.resource);
                if(fixed_sampler_){
                    [enc setFragmentSamplerState:dynamic_cast<MetalSampler&>(*fixed_sampler_).sampler atIndex:0];
                    graphics_pending_.push_back(fixed_sampler_);
                }
            }
        }
        if(textures.multitexture){
            std::array<id<MTLTexture>,gl_fixed_texture_units-1> images,volumes;
            std::array<id<MTLSamplerState>,gl_fixed_texture_units-1> samplers;
            std::array<GlFixedTextureStage,gl_fixed_texture_units-1> stages;
            for(unsigned i=0;i<extra_textures.size();++i){
                const auto& texture=extra_textures[i];
                const auto kind=texture.stage.state[0];
                images[i]=kind==1?texture.image:default_image;
                volumes[i]=kind==3?texture.image:fallback_volume.native;
                samplers[i]=texture.sampler?texture.sampler:default_sampler;
                stages[i]=texture.stage;
                if(texture.lease)pending_leases_.push_back(texture.lease);
            }
            [enc setFragmentTextures:images.data() withRange:NSMakeRange(3,images.size())];
            [enc setFragmentTextures:volumes.data() withRange:NSMakeRange(10,volumes.size())];
            [enc setFragmentSamplerStates:samplers.data() withRange:NSMakeRange(1,samplers.size())];
            [enc setFragmentBytes:stages.data() length:sizeof(stages) atIndex:6];
        }
        auto color_op=state_.texture_color_op,alpha_op=state_.texture_alpha_op;
        if(environment.mode){
            const auto alpha=base_texture.stage.state[2]&2U;
            color_op=environment.mode==0x1e01?2:environment.mode==0x2101?5:environment.mode==0xbe2?6:environment.mode==0x104?7:4;
            alpha_op=environment.mode==0x2101?3:environment.mode==0x1e01?(alpha?2:3):4;
        }
        const unsigned point_mode=(point_replace?1U:0U)|(((state_.point.sprite_origin==0x8ca1)!=(options.programmable_vertex && gl_.draw_framebuffer))?2U:0U)|(options.point_smooth?4U:0U);
        const bool alpha_test=options.programmable_vertex?options.alpha_test:!options.clearing && state_.enabled.contains(0xbc0);
        const std::array<Vec,2> fragment_state{{environment.color,{alpha_test?static_cast<float>(state_.alpha_func):0.F,state_.alpha_ref,
            static_cast<float>(point_mode),static_cast<float>(state_.point.sprite_r_mode)}}};
        [enc setFragmentBytes:fragment_state.data() length:sizeof(fragment_state) atIndex:2];
        if(options.programmable_vertex){
            const unsigned flags=(state_.enabled.contains(0x8643)?1U:0U)|(state_.enabled.contains(0x8458)?2U:0U)|(options.alpha_to_one?4U:0U);
            const std::array mixed{flags,std::bit_cast<unsigned>(options.alpha_scale),options.output_clamp_mask,0U};
            [enc setFragmentBytes:mixed.data() length:sizeof(mixed) atIndex:8];
        }
        if(!options.clearing && !environment.mode && state_.texture_combine_enabled)enabled|=2U;
        const std::array<unsigned,4> texture_mode{enabled,color_op,alpha_op,environment.mode?0U:state_.texture_arguments};[enc setFragmentBytes:texture_mode.data() length:sizeof(texture_mode) atIndex:0];
    }
    void draw(std::span<const Vertex> vertices,MTLPrimitiveType primitive,bool clearing=false,unsigned clear_mask=0,const FixedGraphicsDraw* fixed=nullptr){
        id<MTLTexture> render_color=fixed_targets_set_?[&]{auto view=fixed_color_;view.level=0;view.levels=view.resource->desc.levels;view.slice=0;view.slices=view.resource->desc.layers;return metal_shader_texture(view);}():
            gl_window_render_texture(gl_front_color_buffer(state_.window_draw_buffers[0])?front_:color_);
        id<MTLTexture> render_depth=fixed_targets_set_?(fixed_depth_.resource?metal_resource(fixed_depth_.resource).texture:nil):gl_window_render_texture(depth_);
        const unsigned target_width=fixed_targets_set_?std::max(1U,fixed_color_.resource->desc.width>>fixed_color_.level):width_;
        const unsigned target_height=fixed_targets_set_?std::max(1U,fixed_color_.resource->desc.height>>fixed_color_.level):height_;
        if((fixed?fixed->vertices.empty():vertices.empty()) || (!clearing && primitive==MTLPrimitiveTypeTriangle && state_.enabled.contains(0xb44) && state_.cull_face==0x408))return;const auto clip=scissor(state_.viewports[0].scissor_enabled,target_width,target_height);if(!clip.width || !clip.height)return;
        if(!clearing && (state_.viewports[0].box[2]==0. || state_.viewports[0].box[3]==0.))return;
        GlVisibilitySlot visibility;
        if(!clearing){
            if(fixed_visibility_)visibility={fixed_visibility_,fixed_visibility_offset_};
            else if(!fixed && pixel_draw_.kind!=4)visibility=gl_visibility_slot();
        }
        const auto& environment=state_.environments[0];
        const bool point=!clearing && !fixed && primitive==MTLPrimitiveTypePoint;
        const bool sprite=point && state_.enabled.contains(0x8861);
        const bool smooth=point && !sprite && state_.enabled.contains(0xb10);
        const bool point_replace=sprite && environment.point_coord_replace;
        const bool direct_texture=!clearing && fixed_targets_set_ && fixed_texture_.resource &&
            gl_fixed_target_enabled(0,0xde1) && !gl_fixed_target_enabled(0,0x806f);
        // 固定頂點仍可繪到視窗或離屏預設表面，此時第一層紋理由目前 GL 狀態提供。
        // 明確綁定繪圖目標的批次使用自己的紋理，不能意外沿用舊的 GL 綁定。
        const auto textures=gl_fixed_fragment_textures(!clearing && (!fixed || !fixed_targets_set_) && !direct_texture,
            !clearing && !fixed && pixel_draw_.kind<3,sprite);
        const auto samples=static_cast<unsigned>(render_color.sampleCount);
        const bool window_multisample=!fixed_targets_set_ && samples>1;
        const auto sample_coverage=!clearing && window_multisample && state_.enabled.contains(0x809d) && pixel_draw_.kind!=4?
            gl_effective_sample_coverage(samples):UINT32_MAX;
        auto p=pipeline(clearing,(fixed_targets_set_ || state_.window_draw_buffers[0]) && (!clearing || (clear_mask&0x4000)),fixed!=nullptr,render_color.pixelFormat,render_depth?render_depth.pixelFormat:MTLPixelFormatInvalid,samples,smooth || point_replace || textures.point_replace_extra,textures.multitexture,sample_coverage!=UINT32_MAX);
        const auto vertex_bytes=fixed?fixed->vertices.size_bytes():vertices.size_bytes();const void* vertex_data=fixed?static_cast<const void*>(fixed->vertices.data()):vertices.data();
        auto lease=reserve_gpu_memory(vertex_bytes+(fixed?fixed->indices.size_bytes():0));auto buffer=[device_ newBufferWithBytes:vertex_data length:vertex_bytes options:MTLResourceStorageModeShared];if(!buffer)throw std::bad_alloc{};
        id<MTLBuffer> indices=nil;if(fixed && !fixed->indices.empty()){indices=[device_ newBufferWithBytes:fixed->indices.data() length:fixed->indices.size_bytes() options:MTLResourceStorageModeShared];if(!indices)throw std::bad_alloc{};}
        auto depth=[MTLDepthStencilDescriptor new];depth.depthCompareFunction=clearing?MTLCompareFunctionAlways:state_.enabled.contains(0xb71)?static_cast<MTLCompareFunction>(state_.depth_func-0x200):MTLCompareFunctionAlways;depth.depthWriteEnabled=clearing?((clear_mask&0x100) && state_.depth_write):(state_.enabled.contains(0xb71) && state_.depth_write);
        const bool polygons=!pixel_draw_.kind && (primitive==MTLPrimitiveTypeTriangle || primitive==MTLPrimitiveTypeTriangleStrip);
        gl_stencil(depth,polygons,clearing,clear_mask);if(pixel_draw_.kind==3 || pixel_draw_.kind==4)pixel_depth_stencil_state(depth);auto ds=cached_depth_state(depth);if(!ds)throw std::bad_alloc{};
        begin_commands(true,"lease");pending_leases_.push_back(std::move(lease));
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.colorAttachments[0].texture=render_color;pass.colorAttachments[0].loadAction=MTLLoadActionLoad;pass.colorAttachments[0].storeAction=MTLStoreActionStore;pass.depthAttachment.texture=render_depth;pass.depthAttachment.loadAction=MTLLoadActionLoad;pass.depthAttachment.storeAction=MTLStoreActionStore;pass.stencilAttachment.texture=render_depth.pixelFormat==MTLPixelFormatDepth32Float_Stencil8?render_depth:nil;pass.stencilAttachment.loadAction=MTLLoadActionLoad;pass.stencilAttachment.storeAction=MTLStoreActionStore;
        if(!fixed_targets_set_){
            gl_window_resolve_attachment(pass.colorAttachments[0]);
            gl_window_resolve_attachment(pass.depthAttachment);
            gl_window_resolve_attachment(pass.stencilAttachment);
            if(window_multisample && !clearing && !state_.enabled.contains(0x809d) && device_.programmableSamplePositionsSupported)
                gl_center_multisample(pass,samples);
        }
        if(fixed_targets_set_){pass.colorAttachments[0].level=fixed_color_.level;pass.colorAttachments[0].slice=fixed_color_.slice;graphics_pending_.push_back(fixed_color_.resource);if(fixed_depth_.resource){pass.depthAttachment.level=pass.stencilAttachment.level=fixed_depth_.level;pass.depthAttachment.slice=pass.stencilAttachment.slice=fixed_depth_.slice;graphics_pending_.push_back(fixed_depth_.resource);}}
        if(visibility.buffer){pass.visibilityResultBuffer=metal_resource(visibility.buffer).buffer;graphics_pending_.push_back(visibility.buffer);}
        auto enc=[commands_ renderCommandEncoderWithDescriptor:pass];MetalEncoderScope enc_scope{enc};[enc setRenderPipelineState:p];[enc setDepthStencilState:ds];gl_stencil_references(enc,polygons,clearing);[enc setScissorRect:clip];
        {const auto k=gl_float_color(render_color.pixelFormat)?state_.blend_color:clamp_rgba(state_.blend_color);
            [enc setBlendColorRed:k[0] green:k[1] blue:k[2] alpha:k[3]];}
        if(visibility.buffer)[enc setVisibilityResultMode:visibility.mode offset:visibility.offset];
        [enc setViewport:clearing?MTLViewport{0,0,static_cast<double>(target_width),static_cast<double>(target_height),0,1}:
            gl_metal_viewport(state_.viewports[0],target_height,false)];
        const unsigned clip_control=!clearing && !fixed && !pixel_draw_.kind?state_.clip_control:0U;
        [enc setCullMode:state_.enabled.contains(0xb44)&&!clearing?(state_.cull_face==0x404?MTLCullModeFront:MTLCullModeBack):MTLCullModeNone];
        const bool ccw=(state_.front_face==0x901)!=bool(clip_control&gl_clip_upper_origin);
        [enc setFrontFacingWinding:ccw?MTLWindingCounterClockwise:MTLWindingClockwise];
        if(!clearing && primitive==MTLPrimitiveTypeTriangle && state_.enabled.contains(0x8037))[enc setDepthBias:state_.polygon_offset[1] slopeScale:state_.polygon_offset[0] clamp:0];
        if(fixed){[enc setVertexBuffer:buffer offset:0 atIndex:0];[enc setVertexBytes:fixed->transforms.data() length:sizeof(fixed->transforms) atIndex:1];[enc setVertexBytes:fixed->viewport_size.data() length:sizeof(fixed->viewport_size) atIndex:2];}
        else {
            [enc setVertexBuffer:buffer offset:0 atIndex:0];
            gl_bind_fixed_vertex_state(enc,clearing,clip_control,point,sprite,smooth);
        }
        gl_bind_fixed_fragment_state(enc,textures,{.primitive=primitive,.height=target_height,.sample_coverage=sample_coverage,
            .clearing=clearing,.fixed_graphics=fixed!=nullptr,.direct_texture=direct_texture,.point_sprite=sprite,
            .point_smooth=smooth,.logic=logic_active(clearing,fixed!=nullptr)});
        if(indices)[enc drawIndexedPrimitives:primitive indexCount:fixed->indices.size() indexType:MTLIndexTypeUInt32 indexBuffer:indices indexBufferOffset:0];
        else [enc drawPrimitives:primitive vertexStart:0 vertexCount:fixed?fixed->vertices.size():vertices.size()];enc_scope.end();++draws_;if(++pending_>=128)flush(false);
    }
    void gl_clear_fixed_vertices(){vertices_.clear();gl_legacy_back_materials_.clear();}
    void end_primitive(){
        if(gl_immediate_vertices_){
            auto batch=std::exchange(gl_immediate_vertices_,std::nullopt);
            if(batch->count && !gl_conditional_discard_)
                gl_draw(GlOperation::DrawArrays,std::array<std::uint64_t,3>{primitive_,0,batch->count},
                        {},&batch->generic,{},{},&batch->conventional);
            return;
        }
        if(gl_conditional_discard_){gl_clear_fixed_vertices();return;}
        // 選取／回饋模式不繪製，改在 CPU 端裁切並產生命中或回饋記號。
        if(state_.render_mode!=0x1c00){feedback_primitive();return;}
        if(!window_space_vertices_ && gl_fixed_vertex_program()){
            if(!vertices_.empty())
                gl_draw(GlOperation::DrawArrays,std::array<std::uint64_t,3>{primitive_,0,vertices_.size()},
                        {},nullptr,vertices_,gl_legacy_back_materials_);
            gl_clear_fixed_vertices();
            return;
        }
        const auto type=primitive_==0?MTLPrimitiveTypePoint:primitive_<=3?MTLPrimitiveTypeLine:MTLPrimitiveTypeTriangle;
        const bool flat=state_.shade_model==0x1d00,last=state_.provoking_vertex==gl_last_vertex_convention;
        const bool line=type==MTLPrimitiveTypeLine;
        std::vector<Vertex> expanded;
        expanded.reserve(vertices_.size());
        gl_visit_primitives(primitive_,0,static_cast<unsigned>(vertices_.size()),last,
            [&](std::span<const unsigned> corners,unsigned provoking){
                // 點畫計數先從原線段的起點累計，再隨頂點一起重排。
                gl_emit_raster_vertices(corners,provoking,flat && !line,[&](unsigned i){expanded.push_back(vertices_[i]);});
            });
        if(line && state_.enabled.contains(0xb24))line_stipple_counters(expanded,primitive_==1);
        if(line && flat && last)
            for(std::size_t i=0;i<expanded.size();i+=2)std::swap(expanded[i],expanded[i+1]);
        draw(expanded,type);gl_clear_fixed_vertices();
    }
    static unsigned unit(unsigned type){switch(type){case 0x1400:case 0x1401:return 1;case 0x1402:case 0x1403:return 2;case 0x1404:case 0x1405:case 0x1406:return 4;case 0x140a:return 8;default:throw std::invalid_argument("GL scalar type");}}
    static double number(std::span<const std::uint8_t> b,std::size_t at,unsigned type){const auto size=unit(type);if(at>b.size() || size>b.size()-at)throw std::invalid_argument("GL scalar bounds");std::uint64_t n=0;std::memcpy(&n,b.data()+at,size);switch(type){case 0x1400:return static_cast<std::int8_t>(n);case 0x1401:return static_cast<std::uint8_t>(n);case 0x1402:return static_cast<std::int16_t>(n);case 0x1403:return static_cast<std::uint16_t>(n);case 0x1404:return static_cast<std::int32_t>(n);case 0x1405:return static_cast<std::uint32_t>(n);case 0x1406:return std::bit_cast<float>(static_cast<std::uint32_t>(n));default:return std::bit_cast<double>(n);}}
    void vertex(Vec position,const GlCurrentVertexAttribute* attribute_zero=nullptr){
        if(!begun_){error(0x502);return;}if(gl_conditional_discard_)return;
        if(gl_immediate_programmable_){gl_capture_immediate_vertex(position,attribute_zero);return;}
        if(vertices_.size()>=1048576)throw std::bad_alloc{};
        const auto tex=transformed_texcoord(0,position);
        const auto& material=state_.materials[0];
        auto secondary_fog=state_.secondary_color;secondary_fog[3]=state_.fog_coord;
        const bool mixed=!window_space_vertices_ && gl_fixed_vertex_program();
        vertices_.push_back({position,state_.color,tex,state_.normal,material.ambient,material.diffuse,
                             material.specular,material.emission,material.shininess,secondary_fog});
        if(mixed)try{gl_legacy_back_materials_.push_back(state_.materials[1]);}
        catch(...){vertices_.pop_back();throw;}
        for(unsigned unit=1;unit<gl_fixed_texture_units;++unit)
            if(mixed || window_space_vertices_ || gl_has_fixed_texture(unit))
                vertices_.back().extra_texcoords[unit-1]=transformed_texcoord(unit,position);
    }
    void gl_current_vertex_attribute(unsigned index,const GlCurrentVertexAttribute& value){
        if(index){gl_.attribute_values[index]=value;return;}
        Vec position;
        for(unsigned i=0;i<position.size();++i)position[i]=static_cast<float>(value.value(i));
        vertex(position,&value);
    }
    unsigned active_lights() const{
        unsigned mask=0;for(unsigned i=0;i<8;++i)if(state_.enabled.contains(0x4000+i))mask|=1U<<i;
        return mask;
    }
    std::array<Light,9> fixed_lights() const{
        std::array<Light,9> lights{};std::copy(state_.lights.begin(),state_.lights.end(),lights.begin());
        // 第 9 項傳入光照模型的全域環境光、區域觀察者及分離鏡面色。
        lights[8].ambient=state_.light_model_ambient;
        lights[8].spot={state_.light_model_local?1.F:0.F,state_.light_model_two_side?1.F:0.F,state_.light_model_color_control==0x81fa?1.F:0.F,0};
        return lights;
    }
    // glColorMaterial 指定的面與參數追蹤目前色彩；被追蹤的參數不受 glMaterial 改寫。
    bool color_tracked(unsigned face,unsigned parameter)const{
        if(!state_.enabled.contains(0xb57) || (state_.color_material_face!=0x408 && state_.color_material_face!=0x404+face))return false;
        const auto mode=state_.color_material_mode;return mode==parameter || (mode==0x1602 && (parameter==0x1200 || parameter==0x1201));
    }
    void track_color(){if(!state_.enabled.contains(0xb57))return;const auto& color=state_.color;
        for(unsigned face=0;face<2;++face){auto& material=state_.materials[face];
            if(color_tracked(face,0x1200))material.ambient=color;if(color_tracked(face,0x1201))material.diffuse=color;
            if(color_tracked(face,0x1202))material.specular=color;if(color_tracked(face,0x1600))material.emission=color;}}
    // GL 1.1 §2.12：物件座標經模型視圖、投影變換後做剪裁測試，再以視埠與深度範圍換算；顏色與紋理座標取目前值。
    void raster_position(Vec object){
        const auto eye=transform(matrices_[0].back(),object);const auto clip=transform(matrices_[1].back(),eye);const auto w=clip[3];
        const auto near=state_.clip_control&gl_clip_zero_depth?0.F:-w;
        state_.raster_valid=w>0 && std::abs(clip[0])<=w && std::abs(clip[1])<=w && clip[2]>=near && clip[2]<=w;
        // 光柵位置也依已啟用的使用者剪裁面（眼座標）判斷是否有效。
        for(unsigned i=0;i<8 && state_.raster_valid;++i)if(state_.enabled.contains(0x3000+i)){const auto& p=state_.clip_planes[i];if(p[0]*eye[0]+p[1]*eye[1]+p[2]*eye[2]+p[3]*eye[3]<0)state_.raster_valid=false;}
        if(!state_.raster_valid)return;
        const auto window=window_coordinates({clip[0],clip[1],clip[2],w});
        std::copy(window.begin(),window.end(),state_.raster_position.begin());
        const double scale=eye[3]!=0?1.0/eye[3]:1.0;
        state_.raster_distance=state_.fog.source==0x8451?state_.fog_coord:std::hypot(eye[0]*scale,eye[1]*scale,eye[2]*scale);
        state_.raster_secondary_color={0,0,0,1};
        const bool clamp=gl_vertex_clamp_enabled();
        if(state_.enabled.contains(0xb50)){
            const auto& m=state_.materials[0];
            state_.raster_color=light_vertex(state_.normal,m.ambient,m.diffuse,m.specular,m.emission,m.shininess[0],
                eye,fixed_normal_matrix(matrices_[0].back(),state_.enabled.contains(gl_rescale_normal)),
                fixed_lights(),state_.enabled.contains(0xba1),active_lights(),clamp,
                &state_.raster_secondary_color);
        }else{
            state_.raster_color=clamp?clamp_rgba(state_.color):state_.color;
            state_.raster_secondary_color=clamp?clamp_rgba(state_.secondary_color):state_.secondary_color;
        }
        state_.raster_index=state_.current_index;
        for(unsigned unit=0;unit<gl_fixed_texture_units;++unit)raster_texcoord(unit)=transformed_texcoord(unit,object);
        if(state_.render_mode==0x1c02)raster_feedback(0);
    }
    void window_raster_position(const std::array<double,4>& window,bool mesa){
        const auto& range=state_.viewports[0].depth;
        // 核心與 ARB 的 z 先限制到 [0,1] 再映射至目前的深度範圍。MESA 直接保留輸入的 z 與 w。
        const auto depth=mesa?window[2]:std::lerp(range[0],range[1],std::clamp(window[2],0.,1.));
        state_.raster_position={static_cast<float>(window[0]),static_cast<float>(window[1]),static_cast<float>(depth),
                                static_cast<float>(mesa?window[3]:1.)};
        state_.raster_valid=true;
        state_.raster_distance=state_.fog.source==0x8451?state_.fog_coord:0;
        state_.raster_color=state_.color;state_.raster_secondary_color=state_.secondary_color;
        if(!mesa && gl_vertex_clamp_enabled()){
            state_.raster_color=clamp_rgba(state_.raster_color);
            state_.raster_secondary_color=clamp_rgba(state_.raster_secondary_color);
        }
        state_.raster_index=state_.current_index;
        for(unsigned unit=0;unit<gl_fixed_texture_units;++unit)raster_texcoord(unit)=current_texcoord(unit);
        raster_feedback(0);
    }
    // GL 1.1 §3.6.4 glBitmap：位元 1 的位置產生片段（光柵色彩與紋理座標，照常經過 alpha／模板／深度測試與混色），左下角為光柵位置減 xorig／yorig 取整；
    // 光柵位置無效時不繪製也不前進，之後依 xmove／ymove 前進。資料依目前解包設定讀取；顯示清單內的記錄已在編譯時解包（a[7] 為 canonical 標記）。
    static constexpr std::uint64_t canonical_bitmap=0x43414e4f4e424d50ULL;
    std::vector<std::uint8_t> bitmap_bits(std::span<const std::uint64_t> a,std::span<const std::uint8_t> data,unsigned width,unsigned height){
        const bool canonical=a.size()>7 && a[7]==canonical_bitmap;
        const auto value=[&](unsigned name){const auto it=pixel_.find(name);return it==pixel_.end()?0:it->second;};
        const unsigned lsb=canonical?0U:static_cast<unsigned>(value(0xcf1)),row=canonical?width:(value(0xcf2)>0?static_cast<unsigned>(value(0xcf2)):width);
        const std::size_t skip_rows=canonical?0U:static_cast<std::size_t>(std::max(0,value(0xcf3))),skip_pixels=canonical?0U:static_cast<std::size_t>(std::max(0,value(0xcf4)));
        const std::size_t align=canonical?1U:static_cast<std::size_t>(std::max(1,value(0xcf5)));const std::size_t stride=((row+7)/8+align-1)/align*align;
        std::vector<std::uint8_t> bits(static_cast<std::size_t>(width)*height);
        for(std::size_t y=0;y<height;++y)for(std::size_t x=0;x<width;++x){
            const auto bit=skip_pixels+x;const auto at=(skip_rows+y)*stride+bit/8;if(at>=data.size())throw std::invalid_argument("bitmap bounds");
            bits[y*width+x]=static_cast<std::uint8_t>((data[at]>>(lsb?bit%8:7-bit%8))&1U);
        }
        return bits;
    }
    // 顯示清單記錄 glBitmap 時改存緊密排列（MSB 先、每列位元組對齊）的位元，回放不受之後的解包設定影響。
    std::pair<std::vector<std::uint64_t>,std::vector<std::uint8_t>> bitmap_record(std::span<const std::uint64_t> a,std::span<const std::uint8_t> data){
        std::vector<std::uint64_t> args(std::max<std::size_t>(a.size(),8));std::copy(a.begin(),a.end(),args.begin());
        const auto width=static_cast<std::int32_t>(static_cast<unsigned>(a[0])),height=static_cast<std::int32_t>(static_cast<unsigned>(a[1]));
        if(width<=0 || height<=0 || data.empty())return {{a.begin(),a.end()},{data.begin(),data.end()}};
        const auto bits=bitmap_bits(a,data,static_cast<unsigned>(width),static_cast<unsigned>(height));const auto stride=(static_cast<std::size_t>(width)+7)/8;
        std::vector<std::uint8_t> packed(stride*static_cast<std::size_t>(height));
        for(std::size_t y=0;y<static_cast<std::size_t>(height);++y)for(std::size_t x=0;x<static_cast<std::size_t>(width);++x)if(bits[y*static_cast<std::size_t>(width)+x])packed[y*stride+x/8]|=static_cast<std::uint8_t>(0x80U>>(x%8));
        args[7]=canonical_bitmap;return {std::move(args),std::move(packed)};
    }
    void gl_bitmap(std::span<const std::uint64_t> a,std::span<const std::uint8_t> data){
        const auto width=static_cast<std::int32_t>(static_cast<unsigned>(a[0])),height=static_cast<std::int32_t>(static_cast<unsigned>(a[1]));
        const auto f=[&](unsigned i){return std::bit_cast<float>(static_cast<unsigned>(a[i]));};
        if(width<0 || height<0){error(0x501);return;}if(begun_){error(0x502);return;}
        if(state_.render_mode==0x1c00 && gl_framebuffer_status()!=0x8cd5){error(0x506);return;}
        if(!state_.raster_valid)return;
        if(state_.render_mode!=0x1c00)raster_feedback(0x0704);
        else if(width && height && !data.empty()){
            const auto bits=bitmap_bits(a,data,static_cast<unsigned>(width),static_cast<unsigned>(height));
            const auto fragment=gl_current_graphics_stage(gl_fragment_shader);
            const auto samples=gl_.draw_framebuffer?gl_.framebuffers.at(gl_.draw_framebuffer)->samples:window_samples_;
            const bool multisample=state_.enabled.contains(0x809d) && samples>1;
            const double x=state_.raster_position[0]-f(2),y=state_.raster_position[1]-f(3);
            const double x0=multisample?x:std::floor(x),y0=multisample?y:std::floor(y);
            // 位元圖片段只受光柵位置是否有效影響，不經視埠與使用者剪裁面裁切（metal_pixel_transfer.inc 的 window_space）。
            window_space([&](const auto& clip){
                for(std::size_t y=0;y<static_cast<std::size_t>(height);++y)for(std::size_t x=0;x<static_cast<std::size_t>(width);++x){
                    if(!bits[y*static_cast<std::size_t>(width)+x])continue;const double px=x0+static_cast<double>(x),py=y0+static_cast<double>(y);
                    const auto a0=clip(px,py),a1=clip(px+1,py),a2=clip(px+1,py+1),a3=clip(px,py+1);vertex(a0);vertex(a1);vertex(a2);vertex(a0);vertex(a2);vertex(a3);
                }
            },fragment.stage?&fragment:nullptr);
        }
        state_.raster_position[0]+=f(4);state_.raster_position[1]+=f(5);
    }
    static Vec gl_fixed_array_value(const Array& array,unsigned index,unsigned vertex){
        Vec value{0,0,0,1};
        const auto size=static_cast<unsigned>(array.size),width=unit(array.type);
        for(unsigned c=0;c<size;++c){
            auto n=number(array.bytes,(static_cast<std::size_t>(vertex)*size+c)*width,array.type);
            if((index==1 || index==2) && array.type!=0x1406 && array.type!=0x140a){
                const auto bits=width*8;const bool sign=(array.type&1)==0;
                n=std::max(-1.,n/(sign?std::pow(2.,bits-1)-1:std::pow(2.,bits)-1));
            }else if(index==gl_secondary_color_array)n=gl_legacy_normalized_attribute(array.type,n);
            value[c]=static_cast<float>(n);
        }
        return value;
    }
    Vec gl_current_conventional_value(unsigned index){
        switch(index){
        case 0:return {0,0,0,1};
        case 1:return state_.normal;
        case 2:return state_.color;
        case gl_fog_coord_array:return {state_.fog_coord,0,0,1};
        case gl_secondary_color_array:return state_.secondary_color;
        default:return current_texcoord(gl_array_texture_unit(index));
        }
    }
    void array_vertex(unsigned i,const FixedArrays& arrays){
        constexpr auto sequence=[]{
            auto indices=gl_fixed_draw_arrays;
            std::rotate(indices.begin(),indices.begin()+1,indices.end());
            return indices;
        }();
        for(unsigned index:sequence){
            const auto& a=arrays[index];if(!a.enabled)continue;
            const auto value=gl_fixed_array_value(a,index,i);
            switch(index){
            case 0:vertex(value);break;
            case 1:state_.normal=value;break;
            case 2:state_.color=value;track_color();break;
            case 3:state_.texcoord=value;break;
            case gl_fog_coord_array:state_.fog_coord=value[0];break;
            case gl_secondary_color_array:state_.secondary_color=value;break;
            default:current_texcoord(gl_array_texture_unit(index))=value;break;
            }
        }
    }
    std::pair<std::size_t,std::size_t> pixel_layout(unsigned width,unsigned components,bool pack){const auto base=pack?0xd00U:0xcf0U;const auto align=static_cast<unsigned>(pixel_[base+5]);const auto row=pixel_[base+2]?static_cast<unsigned>(pixel_[base+2]):width;const auto stride=(static_cast<std::size_t>(row)*components+align-1)/align*align;return {stride,static_cast<std::size_t>(pixel_[base+3])*stride+static_cast<std::size_t>(pixel_[base+4])*components};}
    unsigned query(GlOperation op,unsigned pname,std::span<std::uint8_t> out){
        if(pname==0x9111 && op==GlOperation::GetInteger64v){
            constexpr std::int64_t timeout=INT64_MAX;
            std::memcpy(out.data(),&timeout,sizeof(timeout));
            return 1;
        }
        if(pname==0x8e28){
            const auto ticks=graphics_gpu_clock().value_or(0);
            if(op==GlOperation::GetInteger64v){
                const auto value=std::min<std::uint64_t>(ticks,INT64_MAX);
                std::memcpy(out.data(),&value,sizeof(value));
            }else if(op==GlOperation::GetDoublev){
                const auto value=static_cast<double>(ticks);std::memcpy(out.data(),&value,sizeof(value));
            }else if(op==GlOperation::GetFloatv){
                const auto value=static_cast<float>(ticks);std::memcpy(out.data(),&value,sizeof(value));
            }else if(op==GlOperation::GetBooleanv)out[0]=ticks!=0;
            else{
                const auto value=static_cast<std::int32_t>(std::min<std::uint64_t>(ticks,INT32_MAX));
                std::memcpy(out.data(),&value,sizeof(value));
            }
            return 1;
        }
        std::vector<double> values;const auto vector=[&](const auto& v){for(auto x:v)values.push_back(x);};
        std::array<unsigned,4> draw_buffer_values{};
        if(const auto components=gl_draw_buffer_values(state_.draw_buffers[0],pname,draw_buffer_values))
            values.assign(draw_buffer_values.begin(),draw_buffer_values.begin()+components);
        else if(pname==gl_patch_vertices)values={static_cast<double>(gl_.patch.vertices)};
        else if(pname==gl_patch_default_inner_level)vector(gl_.patch.defaults.inner);
        else if(pname==gl_patch_default_outer_level)vector(gl_.patch.defaults.outer);
        else if(pname==gl_max_patch_vertices)values={gl_patch_vertex_limit};
        else if(pname==gl_max_tess_gen_level)values={gl_tessellation_generation_limit};
        else if(pname==0x8a2b || pname==0x8a2d)values={gl_stage_uniform_blocks};
        else if(pname==0x8a2c || pname==0x8a32 || pname==0x8ddf)values={0};
        else if(pname==0x8a2e)values={gl_stage_uniform_blocks*2};
        else if(pname==0x8a2f)values={gl_uniform_binding_count};
        else if(pname==0x8a30)values={gl_uniform_block_limit};
        else if(pname==0x8a34)values={gl_uniform_offset_alignment};
        else if(pname==0x90d6 || pname==0x90da)values={gl_stage_storage_blocks};
        else if(pname>=0x90d7 && pname<=0x90d9)values={0.};
        else if(pname==0x90db)values={gl_stage_storage_blocks};
        else if(pname==0x90dc)values={gl_stage_storage_blocks*2};
        else if(pname==0x90dd)values={gl_storage_binding_count};
        else if(pname==0x90de)values={gl_storage_block_limit};
        else if(pname==0x90df)values={gl_storage_offset_alignment};
        else if(pname==0x8f38)values={gl_image_unit_count};
        else if(pname==0x8f39)values={gl_stage_storage_blocks*2+gl_stage_image_units*2+gl_draw_buffer_count};
        else if(pname==0x90ca || pname==0x90ce || pname==0x91bd)values={gl_stage_image_units};
        else if(pname==0x90cf)values={gl_stage_image_units*2};
        else if(pname>=0x90cb && pname<=0x90cd)values={0.};
        else if(pname==0x906d)values={static_cast<double>(gl_raster_samples(16))};
        else if(pname==0x90eb)values={static_cast<double>(gl_compute_max_invocations())};
        else if(pname==0x91bb)values={gl_stage_uniform_blocks};
        else if(pname==0x91bc)values={gl_texture_unit_count};
        else if(pname==0x8264 || pname==0x92cc || pname==0x92d0)values={gl_stage_atomic_counter_buffers};
        else if(pname==0x8265 || pname==0x92d2 || pname==0x92d6)values={gl_stage_atomic_counters};
        else if((pname>=0x92cd && pname<=0x92cf) || (pname>=0x92d3 && pname<=0x92d5))values={0.};
        else if(pname==0x92d1)values={gl_stage_atomic_counter_buffers*2};
        else if(pname==0x92d7)values={gl_stage_atomic_counters*2};
        else if(pname==0x92d8)values={gl_atomic_counter_buffer_limit};
        else if(pname==0x92dc)values={gl_atomic_counter_binding_count};
        else if(pname==0x8de7)values={gl_subroutine_function_limit};
        else if(pname==0x8de8)values={gl_subroutine_location_limit};
        else if(pname==gl_feedback_active)values={gl_.feedback().active?1.:0.};
        else if(pname==gl_feedback_paused)values={gl_.feedback().paused?1.:0.};
        else if(pname==gl_feedback_object_binding)values={static_cast<double>(gl_.feedback_name)};
        else if(pname==gl_feedback_binding){const auto buffer=gl_buffer(gl_feedback_buffer);values={buffer?static_cast<double>(buffer->name):0.};}
        else if(pname==0x8c80 || pname==0x8c8a)values={gl_feedback_buffer_components};
        else if(pname==0x8c8b || pname==0x8e70)values={gl_feedback_buffer_count};
        else if(pname==0x8e71)values={1};
        else if(pname==0x8262)values={static_cast<double>(device_.maxThreadgroupMemoryLength)};
        else if(pname==0x8263)values={1024.};
        else if(pname==0x8266)values={1024+gl_stage_uniform_blocks*gl_uniform_block_limit/4};
        else if(pname==0x8b49 || pname==0x8b4a)values={1024};
        else if(pname==0x8a31 || pname==0x8a33)values={1024+gl_stage_uniform_blocks*gl_uniform_block_limit/4};
        else if(pname==0x84ff)values={16};
        else if(pname==0x80e8 || pname==0x80e9)values={1048576};
        else if(pname==gl_max_viewports)values={static_cast<double>(gl_viewport_count())};
        else if(pname==gl_viewport_subpixel_bits)values={4};
        else if(pname==gl_viewport_bounds_range)values={gl_viewport_min_origin,gl_viewport_max_origin};
        else if(pname==gl_layer_provoking_vertex || pname==gl_viewport_provoking_vertex)values={0x8260};
        else if(pname==gl_scissor_test)values={state_.viewports[0].scissor_enabled?1.:0.};
        else if(pname==gl_sampler_binding)values={static_cast<double>(gl_bound_sampler(gl_.active_texture))};
        else if(pname==0x8b4d || pname==0x8872 || pname==0x8b4c)values={gl_texture_unit_count};
        else if(const auto hint=gl_hint_index(pname);hint<state_.hints.size())values={static_cast<double>(state_.hints[hint])};
        else if(pname==0x86a2)values={static_cast<double>(gl_compressed_formats.size())};
        else if(pname==0x86a3)values.assign(gl_compressed_formats.begin(),gl_compressed_formats.end());
        else if(pname==0x88ed || pname==0x88ef){const auto buffer=gl_buffer(pname==0x88ed?0x88eb:0x88ec);values={buffer?static_cast<double>(buffer->name):0.};}
        else if(pname==0x8df8)values={gl_shader_binary_format_spir_v};
        else if(pname==0x8df9 || pname==0x8dfa)values={1};
        else if(pname==0x87fe)values={1};
        else if(pname==0x87ff)values={gl_program_binary_format};
        else if(pname==gl_num_spir_v_extensions)values={0};
        else if(pname==0x826e)values={gl_max_uniform_locations};
        else if(pname==0x8869 || pname==0x82da)values={gl_vertex_slots};
        else if(pname==0x82d9)values={gl_max_vertex_relative_offset};
        else if(pname==0x82e5)values={gl_max_vertex_stride};else if(pname==0x8cdf || pname==0x8824)values={gl_draw_buffer_count};
        else if(pname==0x88fc)values={gl_dual_source_draw_buffer_count};
        else if(pname==gl_primitive_restart_nv)values={static_cast<double>(primitive_restart_.nv_enabled)};
        else if(pname==gl_primitive_restart_index)values={static_cast<double>(primitive_restart_.core_index)};
        else if(pname==gl_primitive_restart_index_nv)values={static_cast<double>(primitive_restart_.nv_index)};
        else if(pname==gl_primitive_restart_for_patches_supported)values={0};
        else if(pname==0x9111)values={static_cast<double>(INT64_MAX)};
        else if(pname==0xc01 || (pname>=0x8825 && pname<0x8825+gl_draw_buffer_count))
            values={static_cast<double>(gl_draw_buffer(pname==0xc01?0:pname-0x8825))};
        else if(pname==0x8b8d)values={static_cast<double>(gl_.program)};
        else if(pname==0x825a)values={static_cast<double>(gl_.pipeline)};
        else if(pname==0x8894 || pname==0x8895 || pname==0x8f36 || pname==0x8f37 || pname==0x8a28 || pname==gl_texture_buffer){const auto buffer=gl_buffer(pname==0x8894?0x8892:pname==0x8895?0x8893:pname==0x8a28?0x8a11:pname);values={static_cast<double>(buffer?buffer->name:0)};}
        else if(pname==gl_shader_storage_buffer_binding){
            const auto buffer=gl_buffer(gl_shader_storage_buffer);values={static_cast<double>(buffer?buffer->name:0)};
        }
        else if(pname==gl_atomic_counter_buffer_binding){
            const auto buffer=gl_buffer(gl_atomic_counter_buffer);values={static_cast<double>(buffer?buffer->name:0)};
        }
        else if(pname==gl_dispatch_indirect_buffer_binding){
            const auto buffer=gl_buffer(gl_dispatch_indirect_buffer);values={static_cast<double>(buffer?buffer->name:0)};
        }
        else if(pname==0x8c2b)values={gl_texture_buffer_limit};
        else if(pname==0x919f)values={static_cast<double>(gl_texture_buffer_alignment())};
        else if(pname==gl_draw_indirect_buffer_binding || pname==gl_parameter_buffer_binding){
            const auto buffer=gl_buffer(pname==gl_draw_indirect_buffer_binding?gl_draw_indirect_buffer:gl_parameter_buffer);
            values={buffer?static_cast<double>(buffer->name):0.};
        }
        else if(pname==0x85b5)values={static_cast<double>(gl_.vertex_array)};
        else if(pname==0x84e0)values={static_cast<double>(gl_texture0+gl_.active_texture)};
        else if(pname==0x84e2 || pname==0x8871)values={gl_fixed_texture_units};
        else if(pname==0x821b)values={1};else if(pname==0x821c)values={1};else if(pname==0x821d){std::istringstream list(gl_extensions());std::string name;double count=0;while(list>>name)++count;values={count};}
        // framebuffer 物件、樣本數與混色常數。
        else if(pname==0x8d57)values={static_cast<double>(gl_max_samples())};else if(pname==0x84e8)values={16384};else if(pname==0x8ca7)values={static_cast<double>(gl_.renderbuffer)};
        else if(pname>=gl_rb_max_color_samples_amd && pname<=gl_rb_max_depth_samples_amd)values={static_cast<double>(gl_max_samples())};
        else if(pname==gl_rb_mode_count_nv || pname==gl_rb_modes_nv || pname==gl_rb_mode_count_amd || pname==gl_rb_modes_amd){
            const bool count=pname==gl_rb_mode_count_nv || pname==gl_rb_mode_count_amd;
            const unsigned mode_width=pname==gl_rb_modes_amd?3U:2U;
            unsigned supported=0;
            for(unsigned samples:gl_renderbuffer_sample_counts){
                if(![device_ supportsTextureSampleCount:samples])continue;
                ++supported;
                if(!count)values.insert(values.end(),mode_width,static_cast<double>(samples));
            }
            if(count)values={static_cast<double>(supported)};
        }
        else if(pname==0x8ca6)values={static_cast<double>(gl_.draw_framebuffer)};else if(pname==0x8caa)values={static_cast<double>(gl_.read_framebuffer)};
        else if(pname>=gl_max_framebuffer_width && pname<=gl_max_framebuffer_samples)
            values={static_cast<double>(gl_framebuffer_limit(pname))};
        else if(pname==0x80a9 || pname==0x80a8){const auto samples=gl_framebuffer_samples(false);values={pname==0x80a8?(samples>1?1.:0.):static_cast<double>(samples>1?samples:0)};}
        else if(pname==0x80aa)values={state_.sample_coverage};
        else if(pname==0x80ab)values={state_.sample_coverage_invert?1.:0.};
        else if(pname==gl_max_sample_mask_words)values={1};
        else if(pname==gl_min_sample_shading_value)values={state_.min_sample_shading};
        else if(pname==gl_rgba_float_mode)values={gl_any_draw_buffer_format(gl_float_color)?1.:0.};
        else if(pname==gl_clamp_vertex_color)values={static_cast<double>(state_.clamp_vertex)};
        else if(pname==gl_clamp_fragment_color)values={static_cast<double>(state_.clamp_fragment)};
        else if(pname==gl_clamp_read_color)values={static_cast<double>(state_.clamp_read)};
        else if(const auto target=gl_texture_binding_target(pname))
            values={static_cast<double>(*gl_texture_binding(target,gl_.active_texture))};
        else if(pname==0x88ff)values={gl_texture_array_layers};
        else if(pname>=0x910e && pname<=0x9110)values={static_cast<double>(gl_max_samples())};
        else if(pname==0x8005)vector(state_.blend_color);
        else if(pname>=0xba6 && pname<=0xba7)vector(matrices_[pname-0xba6].back());
        else if(pname==0xba8)vector(texture_matrix(gl_.active_texture));
        else if(pname>=0x84e3 && pname<=0x84e4)vector(gl_transpose_matrix(matrices_[pname-0x84e3].back()));
        else if(pname==0x84e5)vector(gl_transpose_matrix(texture_matrix(gl_.active_texture)));
        else if(pname==gl_color_matrix)vector(color_matrices_.back());
        else if(pname==gl_transpose_color_matrix)vector(gl_transpose_matrix(color_matrices_.back()));
        else if(pname==0xba2)vector(state_.viewports[0].box);else if(pname==0xc10)vector(state_.viewports[0].scissor);else if(pname==0xb00)vector(state_.color);else if(pname==0xb03)vector(current_texcoord(gl_.active_texture));else if(pname==0xc22)vector(state_.clear);
        else if(pname==0xc02)values={static_cast<double>(gl_.read_framebuffer?
            gl_.framebuffers.at(gl_.read_framebuffer)->read_buffer:state_.read_buffer)};else if(pname==0xc32)values={1};else if(pname==0xb54)values={static_cast<double>(state_.shade_model)};
        else if(pname==gl_provoking_vertex)values={static_cast<double>(state_.provoking_vertex)};
        else if(pname==gl_quads_follow_provoking_vertex)values={1};
        else if(pname==0xba0)values={static_cast<double>(state_.matrix_mode)};
        else if(pname==0x851c)values={16384};
        else if(pname==0x806f || pname==0xde0 || pname==0xde1)values={gl_fixed_target_enabled(gl_.active_texture,pname)?1.:0.};
        else if(pname>=0xc60 && pname<=0xc63)values={(state_.texture_units[gl_.active_texture].texgen_mask>>(pname-0xc60))&1U?1.:0.};
        else if(pname==0x8073)values={max_volume_size};
        else if(pname>=0x806b && pname<=0x806e)values={pixel_.contains(pname)?static_cast<double>(pixel_.at(pname)):0.};
        else if(pname==0xb45)values={static_cast<double>(state_.cull_face)};else if(pname==0xb46)values={static_cast<double>(state_.front_face)};else if(pname==0xb70)vector(state_.viewports[0].depth);
        else if(pname==0xb21)values={state_.line_width};else if(pname==0x846e || pname==0xb22)values={1,1};else if(pname==0xb23)values={0};
        else if(pname==0xb11)values={state_.point_size};else if(pname==0x846d || pname==0xb12)values={1,64};else if(pname==0xb13)values={1};
        else if(pname==0x8126)values={state_.point.minimum};else if(pname==0x8127)values={state_.point.maximum};else if(pname==0x8128)values={state_.point.fade_threshold};
        else if(pname==0x8129)vector(state_.point.attenuation);else if(pname==0x8ca0)values={static_cast<double>(state_.point.sprite_origin)};
        else if(pname==0x8863)values={static_cast<double>(state_.point.sprite_r_mode)};
        // 本後端的像素格式為 RGBA；索引遮罩仍須完整保存、查詢與還原，且不影響 RGBA 寫入。
        else if(pname==0xc21)values={static_cast<double>(state_.index_mask)};
        else if(pname==0x8642 || pname==0x8643)values={state_.enabled.contains(pname)?1.:0.};
        else if(pname==0x8038 || pname==0x2a00)values={state_.polygon_offset[pname==0x8038?0:1]};
        else if(const auto transfer=pixel_transfer_query(pname))values.assign(transfer->begin(),transfer->end());
        else if(const auto accumulated=accumulation_query(pname))values.assign(accumulated->begin(),accumulated->end());
        else if(pname==0xd16)values={state_.pixel_zoom[0]};else if(pname==0xd17)values={state_.pixel_zoom[1]};else if(pname==0xc40)values={static_cast<double>(state_.render_mode)};
        else if(pname==0xb72)values={state_.depth_write?1.:0.};else if(pname==0xb73)values={state_.depth_clear};else if(pname==0xb74)values={static_cast<double>(state_.depth_func)};
        else if(const auto stencil=gl_stencil_value(pname))values={*stencil};
        else if(pname==0xbc1)values={static_cast<double>(state_.alpha_func)};else if(pname==0xbc2)values={state_.alpha_ref};
        else if(pname==0xd33)values={16384};else if(pname==0xd50 || pname==0xd51 || pname==0xd52 || pname==0xd53)values={8};else if(pname==0xd56)values={32};
        else if(pname>=0xba3 && pname<=0xba4)values={static_cast<double>(matrices_[pname-0xba3].size())};
        else if(pname==0xba5)values={static_cast<double>(gl_.active_texture?std::max<std::size_t>(1,extra_texture_matrices_[gl_.active_texture-1].size()):matrices_[2].size())};
        else if(pname==gl_color_matrix_depth)values={static_cast<double>(color_matrices_.size())};
        else if(pname==gl_max_color_matrix_depth)values={gl_color_matrix_stack_limit};
        else if(pname==0xd36)values={32};else if(pname==0xd38 || pname==0xd39)values={2};else if(pname==0xd3a)values={16384,16384};
        else if(pixel_.contains(pname))values={static_cast<double>(pixel_[pname])};
        else if(toggle_cap(pname))values={state_.enabled.contains(pname)?1.:0.};
        else if(pname==0xd30)values={static_cast<double>(gl_max_eval_order)};else if(pname==0xb25)values={static_cast<double>(state_.line_stipple_pattern)};else if(pname==0xb26)values={static_cast<double>(state_.line_stipple_factor)};else if(pname==0xd32)values={static_cast<double>(max_clip_planes)};
        else if(pname==0xd37)values={static_cast<double>(max_name_stack_depth)};else if(pname==0xd70)values={static_cast<double>(select_.names.size())};
        else if(pname==0xdf1)values={static_cast<double>(feedback_.size)};else if(pname==0xdf2)values={static_cast<double>(feedback_.type)};else if(pname==0xdf4)values={static_cast<double>(select_.size)};
        else if(pname==0xdd0)values={state_.grid1[1],state_.grid1[2]};else if(pname==0xdd1)values={state_.grid1[0]};
        else if(pname==0xdd2)values={state_.grid2[1],state_.grid2[2],state_.grid2[4],state_.grid2[5]};else if(pname==0xdd3)values={state_.grid2[0],state_.grid2[3]};
        else if(pname==0xb02){values={state_.normal[0],state_.normal[1],state_.normal[2]};}
        else if(pname==0xd31)values={8};else if(pname==0xb53)vector(state_.light_model_ambient);
        else if(pname==0xb51)values={state_.light_model_local?1.:0.};else if(pname==0xb52)values={state_.light_model_two_side?1.:0.};else if(pname==0x81f8)values={static_cast<double>(state_.light_model_color_control)};
        else if(pname==0xb55)values={static_cast<double>(state_.color_material_face)};else if(pname==0xb56)values={static_cast<double>(state_.color_material_mode)};
        else if(pname==0xb01)values={state_.current_index};else if(pname==0xb43)values={state_.edge_flag?1.:0.};else if(pname==0xc20)values={state_.clear_index};else if(pname==0xb32)values={static_cast<double>(state_.list_base)};
        else if(pname==gl_clip_origin)values={state_.clip_control&gl_clip_upper_origin?double{gl_clip_upper_left}:double{gl_clip_lower_left}};
        else if(pname==gl_clip_depth_mode)values={state_.clip_control&gl_clip_zero_depth?double{gl_clip_zero_to_one}:double{gl_clip_negative_one_to_one}};
        else if(pname==0xb07)vector(state_.raster_position);else if(pname==0xb08)values={state_.raster_valid?1.:0.};else if(pname==0xb09)values={state_.raster_distance};
        else if(pname==0xb04)vector(state_.raster_color);else if(pname==0xb05)values={state_.raster_index};else if(pname==0xb06)vector(raster_texcoord(gl_.active_texture));
        else if(pname==0x8459)vector(state_.secondary_color);else if(pname==0x845f)vector(state_.raster_secondary_color);
        else if(pname==0x8450)values={static_cast<double>(state_.fog.source)};else if(pname==0x8453)values={state_.fog_coord};
        else if(pname==0xb66)vector(state_.fog.color);
        else if(pname==0xb61)values={state_.fog.index};else if(pname==0xb62)values={state_.fog.density};
        else if(pname==0xb63)values={state_.fog.start};else if(pname==0xb64)values={state_.fog.end};
        else if(pname==0xb65)values={static_cast<double>(state_.fog.mode)};
        else {error(0x500);return 0;}
        if((pname==0xc22 || pname==0x8005 || pname==0xb66 || pname==0xbc2) && gl_fragment_query_clamp())
            for(auto& value:values)value=std::clamp(value,0.,1.);
        const bool wide=op==GlOperation::GetInteger64v;
        const unsigned size=op==GlOperation::GetDoublev || wide?8:op==GlOperation::GetBooleanv?1:4;
        if(values.size()*size>out.size())throw std::invalid_argument("GL query bounds");
        for(std::size_t i=0;i<values.size();++i){
            const auto n=values[i];
            std::uint64_t value=0;
            if(op==GlOperation::GetDoublev)value=std::bit_cast<std::uint64_t>(n);
            else if(op==GlOperation::GetFloatv)value=std::bit_cast<std::uint32_t>(static_cast<float>(n));
            else if(op==GlOperation::GetBooleanv)value=n!=0;
            else if(pname==0xc21)value=state_.index_mask;
            else if(pname==gl_primitive_restart_index)value=primitive_restart_.core_index;
            else if(pname==gl_primitive_restart_index_nv)value=primitive_restart_.nv_index;
            else {
                const bool normalized=pname==0xb00 || pname==0xc22 || pname==0x8005 || pname==0xb80 || pname==0xb66 || pname==0xb53 ||
                    pname==0xb02 || pname==0xbc2 || pname==0xb04 || pname==0x8459 || pname==0x845f;
                const auto maximum=wide?static_cast<long double>(INT64_MAX):static_cast<long double>(INT32_MAX);
                const auto scaled=static_cast<long double>(n)*(normalized?maximum:1);
                const auto safe=std::isfinite(scaled)?std::clamp(std::round(scaled),-maximum-1,maximum):0;
                // Apple ARM64 的 long double 等同 double；INT64_MAX 轉型會四捨五入到 2^63。
                const auto integer=wide && safe>=static_cast<long double>(INT64_MAX)?INT64_MAX:static_cast<std::int64_t>(safe);
                value=static_cast<std::uint64_t>(integer);
            }
            std::memcpy(out.data()+i*size,&value,size);
        }
        return 1;
    }
public:
    MetalGl(void* view,unsigned w,unsigned h,unsigned window_samples=1):window_samples_(window_samples){@autoreleasepool{
        if(const char* value=std::getenv("X64ARM_METAL_IN_FLIGHT")){char* end=nullptr;const auto count=std::strtoul(value,&end,10);if(!*value || *end || count<1 || count>32)throw std::invalid_argument("X64ARM_METAL_IN_FLIGHT 必須為 1–32");flight_limit_=count;flight_explicit_=true;}
        device_=MTLCreateSystemDefaultDevice();if(!device_)throw std::runtime_error("無可用 Metal GPU");queue_=[device_ newCommandQueue];NSError* e=nil;library_=fixed_metal_library(device_,&e);if(!library_ || !queue_)throw std::runtime_error(std::string("Metal GL shader: ")+(e?e.localizedDescription.UTF8String:"queue unavailable"));
        if(window_samples_!=1 && (window_samples_>8 || !(metal_opengl_window_sample_mask()&(1U<<window_samples_))))
            throw std::invalid_argument("Metal GPU 不支援所選視窗取樣率");
        auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:1 height:1 mipmapped:NO];d.storageMode=MTLStorageModeShared;d.usage=MTLTextureUsageShaderRead;Texture black;black.lease=reserve_gpu_memory(4);black.native=[device_ newTextureWithDescriptor:d];if(!black.native)throw std::bad_alloc{};const std::array<std::uint8_t,4> pixel{0,0,0,255};[black.native replaceRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0 withBytes:pixel.data() bytesPerRow:4];textures_[UINT32_MAX]=std::move(black);
        pipeline(false);pipeline(true,false);
        drawable(view,w,h);
    }}
    ~MetalGl()override{for(auto queue:shader_queues_)if(queue)dispatch_sync(queue,^{});dispatch_group_wait(shader_settling_,DISPATCH_TIME_FOREVER);end_open_render();end_side_encoders();if(reset_.lost()){side_capture_commands_=nil;side_commands_=nil;commands_=nil;}if(side_capture_commands_){[side_capture_commands_ commit];side_capture_commands_=nil;}if(side_commands_){[side_commands_ commit];side_commands_=nil;}if(commands_){if(commands_gpu_work_)track_gpu_commands(commands_);[commands_ commit];[commands_ waitUntilCompleted];}for(const auto& flight:flights_)[flight.command waitUntilCompleted];finish_immediate_present();gl_bind_program(0);while(!gl_.pipelines.empty())gl_delete_program_pipeline(gl_.pipelines.begin()->first);if(std::getenv("X64ARM_METAL_IMMUTABLE_STATE_CACHE"))std::fprintf(stderr,"[metal-state-cache] enabled=%u depth_hits=%llu depth_builds=%llu sampler_hits=%llu sampler_builds=%llu waits=%llu resource_waits=%llu wait_ns=%llu\n",immutable_state_cache_enabled()?1U:0U,static_cast<unsigned long long>(depth_state_hits_),static_cast<unsigned long long>(depth_state_builds_),static_cast<unsigned long long>(sampler_state_hits_),static_cast<unsigned long long>(sampler_state_builds_),static_cast<unsigned long long>(wait_count_),static_cast<unsigned long long>(resource_wait_count_),static_cast<unsigned long long>(wait_ns_));if(std::getenv("X64ARM_METAL_CONSTANT_UPLOAD_SNAPSHOT"))std::fprintf(stderr,"[metal-constant-upload] enabled=%u skips=%llu saved_bytes=%llu\n",MetalResource::constant_snapshot_enabled()?1U:0U,static_cast<unsigned long long>(constant_upload_skips_),static_cast<unsigned long long>(constant_upload_saved_bytes_));if(std::getenv("X64ARM_METAL_STREAM_OUTPUT_GPU"))std::fprintf(stderr,"[metal-stream-output] draws=%llu bytes=%llu\n",static_cast<unsigned long long>(stream_gpu_draws_),static_cast<unsigned long long>(stream_gpu_bytes_));detach();}
    void bind()override{if(view_ && view_.layer!=layer_){present_note("bind_steal");view_.layer=layer_;layer_tree_commit();}}
    void drawable(void* raw,unsigned w,unsigned h)override{@autoreleasepool{
        if(reset_.lost())return;
        if(!w || !h || w>16384 || h>16384 || std::uint64_t{w}*h>64*1024*1024)throw std::bad_alloc{};
        if(w!=width_ || h!=height_){
            flush(true);if(reset_.lost())return;finish_immediate_present();
            const auto bytes_per_pixel=16U*(window_samples_>1?window_samples_+1:1U);
            auto lease=reserve_gpu_memory(static_cast<std::size_t>(w)*h*bytes_per_pixel);
            auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
            d.storageMode=MTLStorageModeShared;d.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
            auto color=[device_ newTextureWithDescriptor:d];auto front=[device_ newTextureWithDescriptor:d];
            d.pixelFormat=MTLPixelFormatDepth32Float_Stencil8;d.storageMode=MTLStorageModePrivate;d.usage=MTLTextureUsageRenderTarget;
            auto depth=[device_ newTextureWithDescriptor:d];
            if(!color || !front || !depth)throw std::bad_alloc{};
            id<MTLTexture> ms_color=nil,ms_front=nil,ms_depth=nil;
            if(window_samples_>1){
                d.textureType=MTLTextureType2DMultisample;d.sampleCount=window_samples_;
                d.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead|MTLTextureUsagePixelFormatView;
                ms_depth=[device_ newTextureWithDescriptor:d];
                d.pixelFormat=MTLPixelFormatBGRA8Unorm;
                ms_color=[device_ newTextureWithDescriptor:d];ms_front=[device_ newTextureWithDescriptor:d];
                if(!ms_color || !ms_front || !ms_depth)throw std::bad_alloc{};
            }
            if(!width_)for(auto& viewport:state_.viewports){
                viewport.box={0,0,static_cast<double>(w),static_cast<double>(h)};
                viewport.scissor={0,0,static_cast<int>(w),static_cast<int>(h)};
            }
            width_=w;height_=h;surface_=std::move(lease);color_=color;front_=front;depth_=depth;
            window_ms_color_=ms_color;window_ms_front_=ms_front;window_ms_depth_=ms_depth;
            window_swapped_=false;
            accum_=nil;accum_lease_.reset();present_scaler_reset(w,h);
            begin_commands();
            auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
            auto back=pass.colorAttachments[0];
            back.texture=gl_window_render_texture(color_);back.loadAction=MTLLoadActionClear;back.storeAction=MTLStoreActionStore;
            pass.depthAttachment.texture=pass.stencilAttachment.texture=gl_window_render_texture(depth_);
            pass.depthAttachment.loadAction=pass.stencilAttachment.loadAction=MTLLoadActionClear;
            pass.depthAttachment.storeAction=pass.stencilAttachment.storeAction=MTLStoreActionStore;
            pass.depthAttachment.clearDepth=1;pass.stencilAttachment.clearStencil=0;
            if(window_samples_>1){
                auto front_plane=pass.colorAttachments[1];
                front_plane.texture=window_ms_front_;front_plane.loadAction=MTLLoadActionClear;
                gl_window_resolve_attachment(front_plane);
                gl_window_resolve_attachment(back);
                gl_window_resolve_attachment(pass.depthAttachment);
                gl_window_resolve_attachment(pass.stencilAttachment);
            }
            MetalEncoderScope scope{[commands_ renderCommandEncoderWithDescriptor:pass]};
        }
        auto view=(__bridge NSView*)raw;if(view!=view_){finish_immediate_present();immediate_unavailable_=false;detach();if(view){view_=view;auto& use=metal_view_users[raw];if(!use.count){use.original=view.layer;use.wanted=view.wantsLayer;}++use.count;view.wantsLayer=YES;layer_=[CAMetalLayer layer];layer_.device=device_;layer_.pixelFormat=MTLPixelFormatBGRA8Unorm;layer_.framebufferOnly=NO;drawable_limit_=layer_.maximumDrawableCount>1?layer_.maximumDrawableCount-1:1;metal_hud_register(layer_);view.layer=layer_;use.layers.push_back(layer_);if([view respondsToSelector:NSSelectorFromString(@"setOpenGLManaged:")])[view setValue:@YES forKey:@"openGLManaged"];layer_tree_commit();present_note("attach");if(present_trace() && use.count>1){void* frames[40];backtrace_symbols_fd(frames,backtrace(frames,40),2);}}}
        if(layer_){layer_.drawableSize=CGSizeMake(w*present_scale_,h*present_scale_);layer_.displaySyncEnabled=interval_!=0 || interpolation_active_.load(std::memory_order_relaxed);}bind();
    }}
    bool graphics_present_ready()const noexcept override{
        // 畫面內插生效時由呈現執行緒送出兩張畫面；繪製端只在兩組快照都被占用時於 prepare 等待（背壓），這裡不另外擋。
        if(layer_ && (present_queue_active_.load(std::memory_order_acquire) || interpolation_active_.load(std::memory_order_acquire)))return true;
        const auto pending=drawables_acquired_.load(std::memory_order_relaxed)-drawables_presented_->load(std::memory_order_acquire);
        return !layer_ || !interval_ || pending<drawable_limit_;
    }
    // D3D11／D3D12 每次 Present 都會設定同步間隔：只有間隔改變時才收掉呈現執行緒。原本間隔為 1 時每幀都銷毀並重建排隊呈現器
    //（等前一幀上屏、重配快照貼圖、重開執行緒），垂直同步佇列形同無效。
    bool swap_interval(std::int32_t n)override{
        if(n<0 || n>1)return false;
        const auto effective=presentation_interval(n);
        if(effective!=interval_)finish_immediate_present();
        interval_=effective;
        if(layer_)layer_.displaySyncEnabled=interval_!=0 || interpolation_active_.load(std::memory_order_relaxed);
        return true;
    }
    bool swap()override{@autoreleasepool{if(reset_.lost())return false;if(present_trace() && present_trace_count_++%120==0)present_note("swap");const auto request=timing_ && layer_?CACurrentMediaTime():0;metal_pass_trace_present();bind();if(layer_)raster_overlays(true);begin_commands();
        id<MTLTexture> presented=color_;
        // 畫面內插：D3D9 與 OpenGL 直接呼叫 swap，沒有經過交換鏈呈現；在這裡把完成的畫面交給內插器（條件與交換鏈路徑相同）。
        if(!interpolation_fed_){
            interpolated_=nil;
            if(metal_frame_interpolation_wanted() && !external_upscaler_ && layer_){
                if(!interpolation_tried_){
                    interpolation_tried_=true;interpolation_=metal_frame_interpolation_create(device_,width_,height_,presented.pixelFormat);
                    if(interpolation_){finish_immediate_present();interpolation_active_.store(true,std::memory_order_release);layer_.displaySyncEnabled=YES;}
                }
                interpolation_drop_=interpolation_skip();
                if(interpolation_ && !interpolation_drop_)interpolated_=interpolation_->encode(commands_,presented);
            }
        }
        interpolation_fed_=false;
        if(window_samples_>1){
            std::swap(window_ms_color_,window_ms_front_);
            std::swap(color_,front_);
            window_swapped_=true;
        }else{
            auto front_copy=[commands_ blitCommandEncoder];MetalEncoderScope front_copy_scope{front_copy};
            [front_copy copyFromTexture:presented sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                sourceSize:MTLSizeMake(width_,height_,1) toTexture:front_ destinationSlice:0 destinationLevel:0
                destinationOrigin:MTLOriginMake(0,0,0)];
        }
        if(layer_ && !interval_ && immediate_present_enabled() && !immediate_unavailable_ && (present_scale_==1 || upscaled_immediate_present()) && !interpolation_active_.load(std::memory_order_relaxed)){
            // 2 倍放大顯示也走立即呈現：先以 MetalFX 放大到 present_upscaled_，再複製到呈現用紋理（尺寸為放大後的大小）。
            // 原本放大模式由繪製執行緒自己取 drawable，畫面被壓在螢幕更新率、讀檔也受拖累（電馭叛客讀檔 72 對 19～29 秒）。X64ARM_METAL_UPSCALE_IMMEDIATE=0 關閉。
            if(!immediate_presenter_)try{immediate_presenter_=std::make_unique<MetalImmediatePresenter>(device_,layer_,width_*present_scale_,height_*present_scale_);}catch(const std::bad_alloc&){immediate_unavailable_=true;}
            if(immediate_presenter_){
                if(present_trace() && present_trace_count_%120==1)present_note("immediate");
                const auto index=immediate_presenter_->prepare();
                id<MTLTexture> shown=presented;unsigned shown_width=width_,shown_height=height_;
                if(present_scale_>1){
                    if(@available(macOS 13.0,*)){
                        id<MTLFXSpatialScaler> scaler=present_scaler_;scaler.colorTexture=presented;scaler.outputTexture=present_upscaled_;
                        scaler.inputContentWidth=width_;scaler.inputContentHeight=height_;[scaler encodeToCommandBuffer:commands_];
                        shown=present_upscaled_;shown_width=width_*present_scale_;shown_height=height_*present_scale_;
                    }
                }
                auto encoder=[commands_ blitCommandEncoder];MetalEncoderScope scope{encoder};
                [encoder copyFromTexture:shown sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                          sourceSize:MTLSizeMake(shown_width,shown_height,1) toTexture:immediate_presenter_->texture(index)
                    destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
                scope.end();auto ready=commands_;const auto timing=trace_frame(ready,request);flush(false,"flush",true);immediate_presenter_->publish(index,ready,timing);return true;
            }
        }
        // 垂直同步的呈現同樣交給呈現執行緒排隊送出：DXGI 的 Present(SyncInterval=1) 是把畫面排進佇列後返回，佇列滿了才等；
        // 繪製執行緒自己等 drawable 時，一幀沒趕上就整個更新週期無法運算（《暗影》1080p 4 核約 7% 的幀掉到 33 ms）。
        // X64ARM_METAL_VSYNC_QUEUE=0 恢復由繪製執行緒直接取 drawable。
        static const bool vsync_queue=[] {const auto* value=std::getenv("X64ARM_METAL_VSYNC_QUEUE");return !value || std::string_view(value)!="0";}();
        const bool interpolating=interpolation_active_.load(std::memory_order_relaxed);
        if(layer_ && (interpolating || (interval_ && vsync_queue))){
            // 畫面內插：把生成畫面與真實畫面（必要時先經 2 倍放大）複製到呈現執行緒的快照後就返回，由它依序各占一個更新週期送出。
            const unsigned shown_width=width_*present_scale_,shown_height=height_*present_scale_;
            if(!interpolation_presenter_ || interpolation_presenter_->width()!=shown_width || interpolation_presenter_->height()!=shown_height){
                interpolation_presenter_.reset();
                interpolation_presenter_=std::make_unique<MetalInterpolationPresenter>(device_,layer_,shown_width,shown_height,presented.pixelFormat);present_queue_active_.store(true,std::memory_order_release);
            }
            if(present_trace() && present_trace_count_%120==1)present_note("queue");
            if(interpolating && std::exchange(interpolation_drop_,false)){interpolated_=nil;flush(false,"flush",true);return true;}
            auto generated=interpolated_;interpolated_=nil;
            const auto index=interpolation_presenter_->prepare();
            begin_commands();
            const auto stage=[&](id<MTLTexture> source,id<MTLTexture> scaled,id<MTLTexture> target){
                id<MTLTexture> shown=source;
                if(present_scale_>1){
                    if(@available(macOS 13.0,*)){
                        id<MTLFXSpatialScaler> scaler=present_scaler_;scaler.colorTexture=source;scaler.outputTexture=scaled;
                        scaler.inputContentWidth=width_;scaler.inputContentHeight=height_;[scaler encodeToCommandBuffer:commands_];shown=scaled;
                    }
                }
                auto enc=[commands_ blitCommandEncoder];MetalEncoderScope enc_scope{enc};
                [enc copyFromTexture:shown sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(shown_width,shown_height,1)
                           toTexture:target destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
                enc_scope.end();
            };
            if(generated)stage(generated,present_upscaled_generated_,interpolation_presenter_->generated(index));
            stage(presented,present_upscaled_,interpolation_presenter_->real(index));
            auto ready=commands_;const auto timing=trace_frame(ready,request);flush(false,"flush",true);
            interpolation_presenter_->publish(index,ready,timing,generated!=nil);
            if(generated)++interpolated_frames_;else if(interpolating)++interpolation_missed_;
            return true;
        }
        if(layer_){
            const auto now=CACurrentMediaTime();
            if(present_last_>0){const auto delta=now-present_last_;present_interval_=present_interval_>0?present_interval_*0.8+delta*0.2:delta;}
            present_last_=now;
            begin_commands();
            const auto show=[&](id<MTLTexture> source,id<MTLTexture> scaled,bool real,CFTimeInterval delay)->bool{
                auto drawable=[layer_ nextDrawable];if(!drawable){present_note("direct_no_drawable");return false;}
                if(present_trace() && present_trace_count_%120==1)present_note("direct",drawable);
                drawables_acquired_.fetch_add(1,std::memory_order_relaxed);
                {auto presented=drawables_presented_;[drawable addPresentedHandler:^(id<MTLDrawable>){presented->fetch_add(1,std::memory_order_release);}];}
                id<MTLTexture> shown=source;unsigned shown_width=width_,shown_height=height_;
                if(present_scale_>1){
                    if(@available(macOS 13.0,*)){
                        id<MTLFXSpatialScaler> scaler=present_scaler_;scaler.colorTexture=source;scaler.outputTexture=scaled;
                        scaler.inputContentWidth=width_;scaler.inputContentHeight=height_;[scaler encodeToCommandBuffer:commands_];
                        shown=scaled;shown_width=width_*present_scale_;shown_height=height_*present_scale_;
                    }
                }
                auto enc=[commands_ blitCommandEncoder];MetalEncoderScope enc_scope{enc};[enc copyFromTexture:shown sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(shown_width,shown_height,1) toTexture:drawable.texture destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];enc_scope.end();
                if(real)trace_frame(commands_,request).present(drawable);
                else if(timing_){
                    // 生成畫面不屬於客體提交，另記「generated」事件（frame 為其後真實畫面的序號）；presentedTime 為 0 表示未上屏。
                    auto recorder=timing_;const auto generated_surface=timing_surface_,generated_frame=timing_frame_+1;const auto generated_width=width_,generated_height=height_;
                    [drawable addPresentedHandler:^(id<MTLDrawable> displayed){recorder->frame("generated",generated_surface,generated_frame,generated_width,generated_height,0,0,displayed.presentedTime);}];
                }
                if(delay>0)[commands_ presentDrawable:drawable afterMinimumDuration:delay];else [commands_ presentDrawable:drawable];
                return true;
            };
            if(!show(presented,present_upscaled_,true,0.0))return false;
        }flush(false,"flush",true);return true;}}
    OpenGlRendererInfo info()const override{return {"MacWin",std::string(device_.name.UTF8String)+" (Metal)","1.1 MacWin Metal subset",true};}
    std::string string(unsigned name)override{const auto i=info();switch(name){case 0x1f00:return i.vendor;case 0x1f01:return i.renderer;case 0x1f02:return i.version;case 0x1f03:return gl_extensions();case 0x8b8c:return "4.60 MacWin GLSL compiler";default:error(0x500);return {};}}
    std::string statistics()const override{std::string reasons;for(const auto& [name,count]:gpu_write_reasons_)reasons+=name+":"+std::to_string(count)+",";
        std::string uploads;for(const auto& [key,count]:upload_kinds_)uploads+="b"+std::to_string(key>>1)+((key&1)?"full:":"part:")+std::to_string(count)+",";
        uploads+=" metal_copy_encoders="+std::to_string(copies_.encoders)+" metal_copy_joined="+std::to_string(copies_.joined);
        uploads+=" metal_upload_encoders="+std::to_string(uploads_.encoders)+" metal_upload_joined="+std::to_string(uploads_.joined);
        if(const auto* lane=upload_lane())uploads+=" metal_upload_lane_batches="+std::to_string(lane->submitted())+" metal_upload_lane_copies="+std::to_string(lane->copies())+" metal_upload_lane_orders="+std::to_string(upload_orders_);
        uploads+=" metal_input_plan_hits="+std::to_string(input_plan_hits_)+" metal_input_plan_misses="+std::to_string(input_plan_misses_)+" metal_input_plan_fallbacks="+std::to_string(input_plan_fallbacks_);
        uploads+=" metal_reduction_shaders="+std::to_string(reduction_shaders_)+" metal_reduction_uses="+std::to_string(reduction_uses_)+" metal_target_loads="+std::to_string(target_loads_)+"/"+std::to_string(target_loads_skipped_);
        uploads+=constant_ring_.statistics();
        uploads+=" metal_bc_direct="+std::to_string(bc_direct_copies_)+" metal_bc_staged="+std::to_string(bc_staged_copies_)+" metal_bc_direct_bytes="+std::to_string(bc_direct_bytes_);
        // 裝置已配置的 GPU 記憶體（含堆積、緩衝、貼圖）與引擎各暫存池目前留存的位元組。
        const auto pooled=[](const std::shared_ptr<MetalBufferPool>& pool){const std::lock_guard lock(pool->mutex);return std::to_string(pool->bytes);};
        return "opengl_metal_allocated_bytes="+std::to_string(device_.currentAllocatedSize)+" opengl_metal_pool_bytes="+pooled(discard_pool_)+"/"+pooled(geometry_private_pool_)+"/"+pooled(geometry_shared_pool_)+
            (MetalResourceCensus::instance()?MetalResourceCensus::instance()->text():std::string{})+" opengl_metal_interpolated="+std::to_string(interpolated_frames_.load())+"/"+std::to_string(interpolation_missed_.load())+" opengl_metal_tile_mappings="+std::to_string(tile_mappings_joined_)+"/"+std::to_string(tile_mappings_)+" opengl_metal_upload_kinds="+uploads+" opengl_metal_gpu_write_reasons="+reasons+" opengl_metal_tess_side="+std::to_string(side_computes_)+" opengl_metal_tess_main="+std::to_string(tess_main_[0])+"/"+std::to_string(tess_main_[1])+"/"+std::to_string(tess_main_[2])+"/"+std::to_string(tess_main_[3])+"/"+std::to_string(tess_main_[4])+" opengl_backend=metal opengl_metal_draws="+std::to_string(draws_)+" opengl_metal_submissions="+std::to_string(submissions_)+" opengl_metal_inflight="+std::to_string(flights_.size())+" opengl_metal_inflight_limit="+std::to_string(flight_limit_)+" opengl_metal_inflight_peak="+std::to_string(flight_peak_)+" opengl_metal_render_encoders="+std::to_string(render_encoders_)+" opengl_metal_encoder_breaks="+[&]{std::string text;for(const auto& [why,count]:encoder_breaks_)text+=why+":"+std::to_string(count)+",";return text.empty()?std::string("none"):text;}()+" opengl_metal_coalesced_draws="+std::to_string(coalesced_draws_)+" opengl_metal_reused_draws="+std::to_string(reused_draws_)+" opengl_metal_binds_moved="+std::to_string(binds_moved_)+" opengl_metal_uses_skipped="+std::to_string(uses_skipped_)+" metal_compute_encoders="+std::to_string(compute_encoders_)+" metal_coalesced_dispatches="+std::to_string(coalesced_dispatches_)+" metal_binds_skipped="+std::to_string(binds_skipped_)+" metal_binds_set="+std::to_string(binds_set_)+" metal_clears_folded="+std::to_string(clears_folded_)+" metal_clears_encoded="+std::to_string(clears_encoded_)+" metal_draw_timed="+std::to_string(draw_time_count_)+" metal_draw_ns="+[&]{std::string text;for(const auto value:draw_time_ns_)text+=std::to_string(value)+",";return text;}()+" opengl_metal_gpu_busy_ns="+std::to_string(gpu_times_->busy_ns.load(std::memory_order_relaxed))+" opengl_metal_gpu_missing="+std::to_string(gpu_times_->missing.load(std::memory_order_relaxed))+" opengl_metal_flight_limit="+std::to_string(flight_limit_)+" opengl_metal_waits="+std::to_string(wait_count_)+" opengl_metal_wait_ns="+std::to_string(wait_ns_)+" glsl_compiles="+std::to_string(gl_.compiles)+" glsl_links="+std::to_string(gl_.links)+" glsl_compile_ns="+std::to_string(gl_.compile_ns)+" glsl_link_ns="+std::to_string(gl_.link_ns)+" opengl_metal_resource_waits="+std::to_string(resource_wait_count_)+" gl_native_bc_uploads="+std::to_string(gl_native_bc_uploads_)+" gl_decoded_bc_uploads="+std::to_string(gl_decoded_bc_uploads_)+" gl_texture_buffer_direct="+std::to_string(gl_texture_buffer_direct_)+" gl_texture_buffer_expanded="+std::to_string(gl_texture_buffer_expanded_)+" gl_native_indirect_arrays="+std::to_string(gl_native_indirect_draws_[0])+" gl_native_indirect_elements="+std::to_string(gl_native_indirect_draws_[1])+" gl_buffer_uploads="+std::to_string(gl_.buffer_uploads)+" gl_buffer_upload_bytes="+std::to_string(gl_.buffer_upload_bytes)+" gl_direct_vertex_bindings="+std::to_string(gl_.direct_vertex_bindings)+" gl_direct_index_draws="+std::to_string(gl_.direct_index_draws)+" gl_converted_vertices="+std::to_string(gl_.converted_vertices)+" gl_uniform_buffer_bindings="+std::to_string(gl_.uniform_buffer_bindings)+" gl_uniform_buffer_fallbacks="+std::to_string(gl_.uniform_buffer_fallbacks)+cache_statistics()+discard_pool_->statistics()+" metal_discard_in_place="+std::to_string(discard_in_place_)+" metal_discard_staged="+std::to_string(discard_staged_)+" metal_discard_stage_hits="+std::to_string(discard_stage_hits_.load(std::memory_order_relaxed))+" metal_discard_stage_misses="+std::to_string(discard_stage_misses_.load(std::memory_order_relaxed))+" metal_discard_alias="+std::to_string(discard_alias_.load(std::memory_order_relaxed))+" metal_stream_output_gpu_draws="+std::to_string(stream_gpu_draws_)+" metal_stream_output_gpu_bytes="+std::to_string(stream_gpu_bytes_)+" metal_geometry_mesh_draws="+std::to_string(geometry_mesh_draws_)+" metal_indirect_count_masks="+std::to_string(indirect_count_masks_)+" metal_indirect_count_batches="+std::to_string(indirect_count_batches_)+"\n";}
    void array(unsigned index,int size,unsigned type,std::span<const std::uint8_t> bytes,bool enabled)override{if(index>=arrays_.size() || size<1 || size>4)throw std::invalid_argument("GL array");auto& a=arrays_[index];a.size=size;a.type=type;a.enabled=enabled;a.bytes.assign(bytes.begin(),bytes.end());}
    std::string capture(const std::filesystem::path& path)override{@autoreleasepool{flush(true);if(reset_.lost())return {};std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width_)*height_*4);id<MTLTexture> captured=window_swapped_?front_:color_;[captured getBytes:pixels.data() bytesPerRow:width_*4 fromRegion:MTLRegionMake2D(0,0,width_,height_) mipmapLevel:0];auto bitmap=[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:width_ pixelsHigh:height_ bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:width_*4 bitsPerPixel:32];if(!bitmap)throw std::bad_alloc{};for(std::size_t i=0;i<pixels.size();i+=4){std::swap(pixels[i],pixels[i+2]);}std::memcpy(bitmap.bitmapData,pixels.data(),pixels.size());if(!path.parent_path().empty())std::filesystem::create_directories(path.parent_path());if(![[bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[NSString stringWithUTF8String:path.c_str()] atomically:YES])throw std::runtime_error("Metal PNG capture failed");return "opengl_capture="+path.string()+" backend=metal\n";}}
    bool programmable()const noexcept override{return true;}
    OpenGlResetState* reset_state()noexcept override{return &reset_;}
    OpenGlDebugState* debug_state()noexcept override{return debug_.get();}
    void init_debug_state(bool enabled)override{
        debug_=std::make_unique<OpenGlDebugState>();
        debug_->context_flag=debug_->enabled=enabled;
    }
    bool copy_state(NativeOpenGlContext& other,std::uint32_t mask)override{
        // wglCopyContext：以來源的 glPushAttrib 快照套用到這個 context，與 glPopAttrib 共用還原規則。
        auto* source=dynamic_cast<MetalGl*>(&other);if(!source)return false;if(source==this)return true;
        restore_attributes(source->capture_attributes(mask));return true;
    }
    OpenGlShareResult share_objects(NativeOpenGlContext& other)override{
        auto* source=dynamic_cast<MetalGl*>(&other);if(!source || source->device_!=device_)return OpenGlShareResult::Unsupported;
        if(reset_.strategy()!=source->reset_.strategy() || reset_.lost() || source->reset_.lost())return OpenGlShareResult::Unsupported;
        if(textures_.same_group(source->textures_))return OpenGlShareResult::Shared;
        if(!textures_.unused() || !lists_.unused() || !gl_.shaders.unused() || !gl_.programs.unused() || !gl_.buffers.unused() || !gl_.renderbuffers.unused() || !gl_.samplers.unused() || !gl_syncs_.unused() || compiling_)return OpenGlShareResult::Busy;
        // 共用物件改由同一個 command queue 提交，跨 context 的上傳與取樣維持提交順序。
        flush(true);source->flush(false);
        if(reset_.lost() || source->reset_.lost())return OpenGlShareResult::Unsupported;
        reset_.join(source->reset_);
        queue_=source->queue_;
        textures_.join(source->textures_);lists_.join(source->lists_);gl_.shaders.join(source->gl_.shaders);gl_.programs.join(source->gl_.programs);gl_.buffers.join(source->gl_.buffers);gl_.renderbuffers.join(source->gl_.renderbuffers);
        gl_syncs_.join(source->gl_syncs_);
        gl_.samplers.join(source->gl_.samplers);gl_.next_sampler.join(source->gl_.next_sampler);
        next_list_.join(source->next_list_);next_texture_.join(source->next_texture_);gl_.next_object.join(source->gl_.next_object);gl_.next_buffer.join(source->gl_.next_buffer);gl_.next_renderbuffer.join(source->gl_.next_renderbuffer);
        return OpenGlShareResult::Shared;
    }
    std::shared_ptr<OpenGlBuffer> buffer_object(std::uint32_t name)override{
        const auto it=gl_.buffers.find(name);
        if(it==gl_.buffers.end())return nullptr;
        gl_wait_storage_write(it->second);
        return it->second;
    }
    std::shared_ptr<OpenGlBuffer> bound_buffer(std::uint32_t target)override{
        const auto buffer=gl_buffer(target);
        gl_wait_storage_write(buffer);
        return buffer;
    }
    bool fixed_vertex_supported()const noexcept override{return true;}
    void graphics_fixed_targets(const GraphicsView& color,const GraphicsView& depth)override{if(!color.resource || !metal_resource(color.resource).texture)throw std::invalid_argument("固定管線需要色彩繪製表面");fixed_color_=color;fixed_depth_=depth;fixed_targets_set_=true;}
    bool graphics_fixed_sampler(const std::shared_ptr<GraphicsSampler>& sampler)override{fixed_sampler_=sampler;return true;}
    bool graphics_fixed_texture(const GraphicsView& view)override{if(view.resource && (view.resource->desc.dimension!=3 || view.resource->desc.layers!=1 || view.resource->desc.samples!=1))return false;fixed_texture_=view;return true;}
    void graphics_fixed_stencil(const std::array<std::uint32_t,12>& state)override{fixed_stencil_=state;}
    void graphics_fixed_visibility(const std::shared_ptr<GraphicsResource>& resource,std::uint32_t offset)override{if(resource && (!metal_resource(resource).buffer || offset%8 || std::uint64_t{offset}+8>resource->desc.width))throw std::invalid_argument("固定管線可見度槽無效");fixed_visibility_=resource;fixed_visibility_offset_=offset;}
    void graphics_fixed_draw(const FixedGraphicsDraw& input)override{@autoreleasepool{
        if(input.topology<1 || input.topology>6 || input.viewport_size[0]<=0 || input.viewport_size[1]<=0)throw std::invalid_argument("固定管線圖元／viewport 不合法");
        for(auto index:input.indices)if(index>=input.vertices.size())throw std::invalid_argument("固定管線索引越界");
        auto fixed=input;std::vector<std::uint32_t> fan;
        const auto count=input.indices.empty()?input.vertices.size():input.indices.size();
        if(input.topology==6){if(count<3)return;fan.reserve((count-2)*3);const auto index=[&](std::size_t n){return input.indices.empty()?static_cast<std::uint32_t>(n):input.indices[n];};for(std::size_t n=2;n<count;++n){fan.push_back(index(0));fan.push_back(index(n-1));fan.push_back(index(n));}fixed.indices=fan;}
        const std::array types{MTLPrimitiveTypePoint,MTLPrimitiveTypeLine,MTLPrimitiveTypeLineStrip,MTLPrimitiveTypeTriangle,MTLPrimitiveTypeTriangleStrip,MTLPrimitiveTypeTriangle};
        draw({},types[input.topology-1],false,0,&fixed);
    }}
    std::shared_ptr<GraphicsResource> graphics_resource(const GraphicsResourceDesc&)override;
    std::shared_ptr<GraphicsHeap> graphics_heap(std::uint64_t,bool)override;
    std::shared_ptr<GraphicsResource> graphics_resource_placed(const GraphicsResourceDesc&,const std::shared_ptr<GraphicsHeap>&,std::uint64_t)override;
    bool graphics_tiled_supported()override;
    bool graphics_typed_uav_load_supported()override;
    bool graphics_rasterizer_ordered_supported()override;
    bool graphics_stencil_ref_supported()override;
    MeshSupport graphics_mesh_support()const noexcept override;
    bool graphics_atomic64_supported()override;
    std::shared_ptr<GraphicsResource> graphics_resource_reserved(const GraphicsResourceDesc&,std::uint64_t)override;
    GraphicsTiling graphics_resource_tiling(const std::shared_ptr<GraphicsResource>&)override;
    void graphics_update_tile_mappings(const std::shared_ptr<GraphicsResource>&,const std::shared_ptr<GraphicsHeap>&,std::vector<GraphicsTileMapping>)override;
    void graphics_tile_alias_copy(const std::shared_ptr<GraphicsResource>&,std::uint32_t,const std::shared_ptr<GraphicsResource>&,std::uint32_t)override;
    // 分塊對映更新：Metal 4 佇列（id<MTL4CommandQueue>，macOS 26 才有，以 id 保存）與排序用事件。
    // sparse_signal_：下一次提交的命令緩衝結尾要送出的值；sparse_wait_：之後的命令緩衝要等的值（sparse_waited_ 為已編碼的最大值）。
    id sparse_queue_;id<MTLSharedEvent> sparse_event_;std::uint64_t sparse_value_{},sparse_signal_{},sparse_wait_{},sparse_waited_{};
    std::uint64_t tile_mappings_{},tile_mappings_joined_{}; // 分塊對映次數與沿用上一次佇列順序的次數
    GraphicsResourceAllocation graphics_resource_allocation(const GraphicsResourceDesc&)override;
    std::shared_ptr<GraphicsResource> graphics_buffer_alias(std::shared_ptr<void>,std::span<std::uint8_t>)override;
    bool graphics_tile_pages_supported(std::uint64_t)override;
    std::shared_ptr<GraphicsResource> graphics_tile_buffer(std::shared_ptr<void>,std::span<std::uint8_t>,std::uint32_t)override;
    void graphics_tile_buffer_replaced(const std::shared_ptr<GraphicsResource>&,const std::shared_ptr<GraphicsResource>&)override;
    void graphics_submission_depth(std::uint32_t depth)override{if(!flight_explicit_){flight_limit_=std::clamp<std::size_t>(depth,1,16);flight_fixed_=true;}}
    GraphicsView graphics_drawable(bool depth)override{
        auto resource=std::make_shared<MetalResource>();resource->texture=depth?depth_:color_;resource->lease=surface_;
        auto& desc=resource->desc;desc.dimension=3;desc.width=width_;desc.height=height_;desc.format=depth?20:87;desc.bind=depth?0x40:0x28;
        return GraphicsView{resource,desc.format};
    }
    bool graphics_samples_supported(std::uint32_t,std::uint32_t)override;
    bool graphics_vertex_format_supported(std::uint32_t)override;
    std::shared_ptr<GraphicsShader> graphics_shader(std::uint32_t,std::span<const std::uint8_t>)override;
    std::shared_ptr<GraphicsShader> graphics_legacy_shader_variant(std::uint32_t,std::span<const std::uint8_t>,std::uint32_t)override;
    std::shared_ptr<GraphicsShader> graphics_shader_static_samplers(std::uint32_t,std::span<const std::uint8_t>,std::span<const GraphicsStaticSampler>)override;
    std::uint64_t graphics_shader_prefetch(std::uint32_t,std::span<const std::uint8_t>,const std::shared_ptr<SharedWake>&,bool library)override;
    std::shared_ptr<GraphicsShader> graphics_shader_shared(std::uint32_t,std::span<const std::uint8_t>,std::shared_ptr<MetalPendingLibrary>* library=nullptr);
    std::vector<std::shared_ptr<GraphicsShader>> graphics_shaders_prepared(std::span<const GraphicsShaderRequest>)override;
    std::array<std::uint64_t,16> recent_shader_jobs_{};std::size_t recent_shader_job_{}; // 最近 16 份背景轉譯的時間，由 shader_jobs_mutex_ 保護
    dispatch_group_t shader_settling_=dispatch_group_create(); // 票號還在等原生程式庫的工作：解構前要全部結束
    bool graphics_shader_ticket_ready(std::uint64_t)override;
    void graphics_warm_step(GraphicsPipelineWarm*)override;
    std::shared_ptr<GraphicsShader> graphics_shader_private(std::uint32_t,std::span<const std::uint8_t>)override;
    std::shared_ptr<GraphicsShader> graphics_compute_source(const GraphicsModernShader&)override;
    std::shared_ptr<GraphicsSampler> graphics_sampler(std::span<const std::uint8_t>)override;
    bool graphics_timestamp_supported()const override;
    GraphicsTimestamp graphics_timestamp()override;
    std::optional<std::uint64_t> graphics_gpu_clock()override;
    std::shared_ptr<const GraphicsTimestampFuture> graphics_timestamp_future()override;
    void timestamp_into(const std::shared_ptr<GraphicsTimestampFuture>&);void timestamp_encode(const std::shared_ptr<GraphicsTimestampFuture>&);
    bool initialize_unpublished(const GraphicsView&,std::span<const std::uint8_t>,std::uint32_t,std::uint32_t);
    void graphics_write(const GraphicsView&,std::span<const std::uint8_t>,std::uint32_t,std::uint32_t)override;
    void graphics_write_discard(const GraphicsView&,std::span<const std::uint8_t>,std::uint32_t,std::uint32_t)override;
    void graphics_write_no_overwrite(const GraphicsView&,std::span<const std::uint8_t>,std::uint32_t,std::uint32_t)override;
    void graphics_write_unused(const GraphicsView&,std::span<const std::uint8_t>)override;
    std::uint8_t* graphics_shared_bytes(const std::shared_ptr<GraphicsResource>&)override;
    void graphics_write_scattered(std::span<const std::uint32_t>,std::span<const GraphicsScatter>)override;
    void graphics_write_region(const GraphicsView&,std::span<const std::uint8_t>,std::uint32_t,std::uint32_t,std::array<std::uint32_t,6>)override;
    std::vector<std::uint8_t> graphics_read(const GraphicsView&)override;
    bool graphics_descriptor(const GraphicsView&,std::uint32_t,std::array<std::uint64_t,2>&,std::shared_ptr<void>&)override;
    bool graphics_sampler_descriptor(const std::shared_ptr<GraphicsSampler>&,std::uint64_t&,std::shared_ptr<void>&)override;
    std::uint32_t graphics_sampler_flags(const std::shared_ptr<GraphicsSampler>& object)override{const auto* sampler=dynamic_cast<const MetalSampler*>(object.get());return sampler?sampler->reduction_flags:0U;}
    void metal_make_resident(MetalResource*,id<MTLResource>);
    id metal_residency_set();
    void metal_make_heap_resident(MetalHeap&,id<MTLHeap>);
    void metal_commit_residency();
    id residency_set_;bool residency_dirty_{};id<MTLTexture> null_texture_;
    std::shared_ptr<GraphicsSampler> null_sampler_; // 取樣器堆積鏡像的空項目
    std::vector<std::uint8_t> graphics_read_completed(const GraphicsView&)override;
    std::vector<std::uint8_t> read_texture(const GraphicsView&,const MetalResource&);
    // DISCARD 整份寫入的預先暫存（見 metal_discard_stage）：discard_stage 可由任何執行緒呼叫，graphics_adopt_discard 只在編碼執行緒。
    id<MTLBuffer> discard_stage(std::size_t length);
    void graphics_adopt_discard(const GraphicsView&,id<MTLBuffer>);
    bool graphics_adopt_alias(const GraphicsView&,const std::shared_ptr<GraphicsResource>&,std::shared_ptr<void>)override;
    void graphics_copy(const GraphicsView&,const GraphicsView&,std::array<std::uint32_t,3>,std::array<std::uint32_t,6>)override;
    bool graphics_copy_buffer_texture(const GraphicsView&,const GraphicsView&,std::uint64_t,std::uint32_t,std::uint32_t,std::array<std::uint32_t,6>,bool)override;
    void graphics_resolve(const GraphicsView&,const GraphicsView&,std::uint32_t)override;
    bool graphics_temporal_upscale_supported()override;
    void graphics_temporal_upscale(const GraphicsTemporalUpscale&)override;
    void graphics_temporal_upscale_release(std::uint64_t)override;
    void graphics_clear(const GraphicsView&,std::array<float,4>,std::uint32_t)override;
    void graphics_clear_rects(const GraphicsView&,std::array<float,4>,std::uint32_t,std::span<const std::array<std::int32_t,4>>)override;
    bool graphics_clear_unordered(const GraphicsView&,std::array<std::uint32_t,4>,bool)override;
    void graphics_draw(const GraphicsDraw&)override;
    void graphics_dispatch(const GraphicsStage&,std::array<std::uint32_t,3>)override;
    void graphics_dispatch_indirect(const GraphicsStage&,const std::shared_ptr<GraphicsResource>&,std::uint32_t)override;
    bool graphics_indirect_count_masks(std::span<const GraphicsIndirectCountMask>,const std::shared_ptr<GraphicsResource>&)override;
    void metal_predicate_pipelines();
    bool graphics_predicate(const std::shared_ptr<GraphicsResource>&,std::uint32_t,bool,const std::shared_ptr<GraphicsResource>&)override;
    bool graphics_predicated_write(const GraphicsPredicatedWrite&,const std::shared_ptr<GraphicsResource>&)override;
    bool graphics_predicated_clear_unordered(const GraphicsView& view,std::array<std::uint32_t,4> values,bool floating,const std::shared_ptr<GraphicsResource>& predicate)override {
        GraphicsPredicatedWrite write;return metal_predicated_clear(view,values,floating,write) && graphics_predicated_write(write,predicate);
    }
    bool graphics_resolve_occlusion(std::span<const GraphicsOcclusionQuery>,const std::shared_ptr<GraphicsResource>&,std::uint64_t,bool)override;
    void graphics_handoff(NativeGraphics&,const GraphicsView&)override;
    void graphics_mips(const GraphicsView&)override;
    void graphics_resource_min_lod(const std::shared_ptr<GraphicsResource>&,float)override;
    void graphics_present(const GraphicsView&)override;
    void graphics_capture(const GraphicsDraw&);
    void graphics_trace_dispatch(const GraphicsStage&,std::array<std::uint32_t,3>,const std::shared_ptr<GraphicsResource>&,std::uint32_t);
    void graphics_trace_upload(const char*,const GraphicsView&,std::span<const std::uint8_t>);
    void graphics_trace_copy(const GraphicsView&,const GraphicsView&);
    void graphics_trace_clear(const GraphicsView&,const std::array<std::uint32_t,4>&,bool);
    void graphics_trace_dispatch_pre(const GraphicsStage&);
    void graphics_capture_present(const GraphicsView&);
    void graphics_export_frame(const GraphicsView&,void*,std::size_t,std::uint32_t,std::shared_ptr<void>)override;
    void graphics_flush(bool wait)override{flush(wait);}
    void graphics_wait_resource(const std::shared_ptr<GraphicsResource>& resource)override{wait_resource(resource);}
    bool graphics_upload_accepts(const GraphicsUpload& upload)override{return MetalUploadLane::accepts(upload);}
    std::shared_ptr<const std::atomic<bool>> graphics_upload(std::span<const GraphicsUpload> uploads)override{
        std::call_once(upload_lane_once_,[&]{upload_lane_=std::make_unique<MetalUploadLane>(device_);upload_lane_ready_.store(upload_lane_.get(),std::memory_order_release);});
        return upload_lane_->submit(uploads,reset_.reporter());
    }
    void graphics_upload_order()override{upload_order(upload_pending());}
    std::uint64_t upload_pending()const{const auto* lane=upload_lane();if(!lane)return 0;const auto value=lane->submitted();return lane->completed()>=value?0:value;}
    // 目的緩衝的內容已由 GPU 改寫：CPU 端保留的常數快照失效。寫入由通道的批次紀錄承接，不列入主命令緩衝的寫入標記。
    void uploads_landed(std::span<const std::shared_ptr<GraphicsResource>> buffers){
        for(const auto& item:buffers){auto& buffer=metal_resource(item);buffer.gpu_written=true;buffer.constant_bytes_valid=false;}}
    void upload_order_through(std::uint64_t value){upload_order(value);}
    // D3D12 UAV barrier：開著的 render encoder 有像素 UAV 時結束，讓 barrier 之後的 draw 在新 pass 看見寫入（同 pass 內 draw 間不保證順序）。
    // 運算 encoder 預設依序派送，不需處理。
    void graphics_uav_barrier()override{compute_barrier_pending_=true;if(open_render_ && !open_render_uavs_.empty())end_open_render("uav_barrier");}
    void graphics_transition_barrier()override{compute_barrier_pending_=true;}
    // fence 要在第一個工作之前就存在：若等到第一個使用描述元表的繪製才建立，它之前的 pass 沒有更新過 fence，那次讀取就沒有排序。
    void graphics_order_encoders()override{
        if(encoder_chain_fence_)return;
        encoder_chain_fence_=[device_ newFence];if(!encoder_chain_fence_)throw std::bad_alloc{};adopt_encoder_chain();
    }
    void graphics_clear_barrier(const std::shared_ptr<GraphicsResource>& resource)override{settle_clears(resource.get());}
    // 有待提交工作就提交；回傳最新 flight 的完成旗標（同一 queue 依序完成，涵蓋先前所有提交）。
    // 不為 fence 建立空命令緩衝：那會占用 flight 名額，上限一到 flush 就同步等待，與原本等 GPU 閒置無異。
    // 查詢 End 不再逐次 commit：回傳目前 command buffer 的完成旗標，等 Present／GetData 或 flight 額度才提交。
    // 命令執行緒的中繼 fence：語義同 graphics_fence／graphics_fence_pending，只是旗標由呼叫端先建立。
    void fence_relay(std::shared_ptr<std::atomic<bool>> relay,bool flush_first){
        if(flush_first && commands_)flush(false);else reap();
        if(commands_){
            // 診斷：X64ARM_TRACE_FENCE_RELAY=1 時記錄掛到尚未提交批次的完成旗標（之後要有人 flush 才會觸發）。
            if(static const bool trace=std::getenv("X64ARM_TRACE_FENCE_RELAY")!=nullptr;trace){static std::atomic<unsigned> lines{};
                if(lines.fetch_add(1,std::memory_order_relaxed)<200)std::fprintf(stderr,"[fence_relay] 掛到未提交批次 context=%p flush_first=%d\n",static_cast<void*>(this),flush_first?1:0);}
            if(!commands_relays_)commands_relays_=std::make_shared<MetalFenceRelays>();commands_relays_->attach(std::move(relay));return;}
        if(flights_.empty() || !flights_.back().relays){relay->store(true,std::memory_order_release);return;}
        flights_.back().relays->attach(std::move(relay));
    }
    std::shared_ptr<const std::atomic<bool>> graphics_fence_pending()override{
        reap();
        if(commands_){if(!commands_done_)commands_done_=std::make_shared<std::atomic<bool>>(false);return commands_done_;}
        if(flights_.empty())return std::make_shared<std::atomic<bool>>(true);
        return flights_.back().done;
    }
    std::shared_ptr<const std::atomic<bool>> graphics_fence()override{@autoreleasepool{
        static const bool trace=std::getenv("X64ARM_TRACE_GRAPHICS_STATE")!=nullptr;
        const auto begin=trace?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
        const bool pending=bool(commands_);
        if(commands_)flush(false);else reap();
        if(trace){static std::uint64_t calls=0,pending_calls=0,ns=0;++calls;pending_calls+=pending;ns+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
            if(calls%500==1)std::fprintf(stderr,"[metal_fence] calls=%llu pending=%llu avg_us=%llu inflight=%zu\n",static_cast<unsigned long long>(calls),static_cast<unsigned long long>(pending_calls),static_cast<unsigned long long>(ns/calls/1000),flights_.size());}
        if(flights_.empty())return std::make_shared<std::atomic<bool>>(true);
        return flights_.back().done;
    }}
    void graphics_bind(id<MTLRenderCommandEncoder>,id<MTLComputeCommandEncoder>,const GraphicsStage&,bool,bool mesh=false,const std::array<unsigned,3>* shift=nullptr);
    // graphics_bind 的 mesh 分支改綁 object 階段（D3D12 amplification shader）。
    bool bind_object_{};
    void metal_commit_sparse_buffer(struct MetalResource&);
    std::shared_ptr<const MetalGeometryMesh> graphics_geometry_mesh(const GraphicsDraw&);
    MetalGeometryDraw graphics_geometry(const GraphicsDraw&,MTLVertexDescriptor*,const std::array<int,32>&,const std::vector<std::array<std::uint32_t,3>>&,const std::string&);
    bool graphics_stream_output(const GraphicsDraw&,const MetalShader&,id<MTLBuffer>,unsigned,unsigned,unsigned);
    std::shared_ptr<GraphicsShader> graphics_translate_shader(std::uint32_t,std::span<const std::uint8_t>,GLSLCrossDependencyData*);
    MetalTessellationDraw graphics_tessellation(const GraphicsDraw&,const std::string&);
    MetalTessellationDraw graphics_modern_tessellation(const GraphicsDraw&);
    MetalTessellationDraw graphics_legacy_tessellation(const GraphicsDraw&,const std::string&);
    std::shared_ptr<MetalTessellationPipeline> graphics_modern_tessellation_pipeline(const GraphicsDraw&);
    MetalTessellationDraw graphics_modern_tessellation_indirect(const GraphicsDraw&,const std::shared_ptr<MetalTessellationPipeline>&);
    bool graphics_modern_tessellation_indirect_ready(const GraphicsDraw&);
    id<MTLComputePipelineState> tessellation_indirect_args_;
    std::shared_ptr<MetalPooledBuffer> graphics_scratch_buffer(std::uint64_t bytes,bool shared);
    OpenGlClientWait client_wait_sync(std::uint64_t,std::uint32_t,std::uint64_t,std::shared_ptr<SharedWake>);
    std::uint64_t execute(GlOperation op,std::span<const std::uint64_t> a,std::span<const std::uint8_t> data,std::span<std::uint8_t> output)override;
};
#include "metal_gl_vertex_buffers.inc"
#include "metal_gl_storage_buffers.inc"
#include "metal_gl_feedback_objects.inc"
#include "metal_gl_uniform_blocks.inc"
#include "metal_gl_vertex_array.inc"
#include "metal_gl_compression.inc"
#include "metal_gl_query.inc"
#include "metal_gl_sync.inc"
#include "metal_gl_program.inc"
#include "metal_gl_multisample_texture.inc"
#include "metal_gl_clear.inc"
#include "metal_gl_framebuffer_control.inc"
#include "metal_gl_texture_environment.inc"
#include "metal_gl_stencil.inc"
#include "metal_shader_cache.inc"
#include "metal_geometry.inc"
#include "metal_indirect_count.inc"
#include "metal_loop_compaction.inc"
#include "metal_programmable.inc"
#include "metal_evaluators.inc"
#include "metal_texgen.inc"
#include "metal_clip.inc"
#include "metal_pixel_transfer.inc"
#include "metal_gl_pixel_statistics.inc"
#include "metal_gl_color_table.inc"
#include "metal_gl_convolution.inc"
#include "metal_gl_buffer_clear.inc"
#include "metal_gl_texture_buffer.inc"
#include "metal_accumulation.inc"
#include "metal_gl_texture_palette.inc"
#include "metal_get_tex_image.inc"
#include "metal_gl_volume_texture.inc"
#include "metal_gl_cube_texture.inc"
#include "metal_gl_texture_storage.inc"
#include "metal_gl_texture_view.inc"
#include "metal_gl_texture_subimage.inc"
#include "metal_gl_images.inc"
#include "metal_gl_image_transfer.inc"
#include "metal_gl_texture_barrier.inc"
#include "metal_gl_internalformat.inc"
#include "metal_gl_debug_label.inc"
#include "metal_gl_texture_state.inc"
#include "metal_gl_sampler_objects.inc"
#include "metal_gl_fixed_texture.inc"
#include "metal_stipple.inc"
#include "metal_select.inc"
#include "metal_timestamp.inc"
#include "metal_graphics_capture.inc"
std::uint64_t MetalGl::execute(GlOperation op,std::span<const std::uint64_t> a,std::span<const std::uint8_t> data,std::span<std::uint8_t> output){@autoreleasepool{
    if(op==GlOperation::RetireBufferMappings)return vertex_buffers_execute(op,a,data,output).value_or(0);
    if(reset_.lost()){
        reset_.abort_guest_call_if_lost();
        return 0;
    }
    if(op==GlOperation::ConditionalRenderDiscarded)return gl_conditional_discard_ && (!compiling_ || replaying_);
    if(op==GlOperation::ValidateInstancedDraw){
        if(compiling_ && !replaying_)return 0;
        if(a.empty())return 1;
        const auto& vao=gl_.vao();
        return gl_.vertex_array && std::ranges::none_of(vao.attributes,[&](const auto& attribute){
            return attribute.enabled && !vao.bindings[attribute.binding].buffer;
        });
    }
    if(op==GlOperation::PrimitiveRestartToken)return primitive_restart_token(static_cast<unsigned>(a[0]));
    if(op==GlOperation::PrepareArrayElement){
        active_operation_=op;
        return gl_prepare_array_element(static_cast<unsigned>(a[0]),output);
    }
    if(op==GlOperation::ApplyArrayElementAttributes){
        gl_apply_array_element_attributes(data);
        return 0;
    }
    if(op==GlOperation::GetDrawVertexInput){
        const bool patches=a[1]!=0;
        // Patch 繪製使用泛用頂點輸入，且此後端的 GL_PRIMITIVE_RESTART_FOR_PATCHES_SUPPORTED 為 GL_FALSE。
        const auto mode=patches || gl_programmable_draw_bound()?gl_draw_generic_vertex_input:0;
        auto conventional=mode?gl_draw_conventional_array_mask():0U;
        if(gl_.vao().attributes[0].enabled)conventional&=~1U;
        return mode|(std::uint64_t{conventional}<<gl_draw_conventional_input_shift)|
            (patches?0:primitive_restart_token(static_cast<unsigned>(a[0])));
    }
    if(compiling_ && !replaying_){
        const bool define=op==GlOperation::TexImage2D || op==GlOperation::TexImage3D;
        const bool sub=op==GlOperation::TexSubImage2D || op==GlOperation::TexSubImage3D;
        if(define || sub){
            const bool volume=op==GlOperation::TexImage3D || op==GlOperation::TexSubImage3D;
            const unsigned dimensions=volume?3U:a[0]==0xde0 || a[0]==0x8063?1U:2U;
            // 舊入口也用共用影像命令擷取 UNPACK，回放時才套用當時的索引傳輸狀態。
            if(define){
                const std::array<std::uint64_t,13> image{gl_texture_bound,0,a[0],dimensions,a[1],a[2],
                    a[3],a[4],volume?a[5]:1U,a[volume?6:5],a[volume?7:6],a[volume?8:7],0};
                return execute(GlOperation::TextureImage,image,data,output);
            }
            const std::array<std::uint64_t,14> region{gl_texture_bound,0,a[0],dimensions,a[1],a[2],a[3],
                volume?a[4]:0U,a[volume?5:4],a[volume?6:5],volume?a[7]:1U,a[volume?8:6],a[volume?9:7],0};
            return execute(GlOperation::TextureSubImage,region,data,output);
        }
    }
    active_operation_=op;
    const bool current_attribute=op==GlOperation::VertexAttribL4 || op==GlOperation::VertexAttribPacked || op==GlOperation::VertexAttrib1f || op==GlOperation::VertexAttrib2f || op==GlOperation::VertexAttrib3f || op==GlOperation::VertexAttrib4f ||
        op==GlOperation::VertexAttribI4 || op==GlOperation::FogCoorddv || op==GlOperation::SecondaryColor3dv || op==GlOperation::MultiTexCoord4dv;
    // 索引、邊旗標與 glCallLists 可出現在 glBegin／glEnd 之間；其他新增操作不可。
    const bool evaluated_vertex=op==GlOperation::EvalCoord1d || op==GlOperation::EvalCoord2d || op==GlOperation::EvalPoint1 || op==GlOperation::EvalPoint2;
    const bool begin_allowed=current_attribute || evaluated_vertex || op==GlOperation::Indexd || op==GlOperation::EdgeFlag || op==GlOperation::CallLists || op==GlOperation::PrimitiveRestart;
    if(begun_ && op>=GlOperation::CreateShader && !begin_allowed){
        error(0x502);
        return op==GlOperation::GetFragDataLocation || op==GlOperation::GetFragDataIndex ||
               gl_resource_scalar_query(op)?UINT32_MAX:0;
    }
    if(op>=GlOperation::FenceSync && op<=GlOperation::GetSynciv && op!=GlOperation::WaitSync)
        return gl_sync(op,a,output);
    // 索引和 NV 開關屬於用戶端狀態，編譯顯示清單時立即生效。
    if(op==GlOperation::PrimitiveRestartIndex){
        (a.size()>1 && a[1]?primitive_restart_.nv_index:primitive_restart_.core_index)=static_cast<std::uint32_t>(a[0]);
        return 0;
    }
    if(op==GlOperation::PrimitiveRestartClientState){primitive_restart_.nv_enabled=a[0]!=0;return 0;}
    const bool draw_command=op==GlOperation::DrawArrays || op==GlOperation::DrawElements;
    const bool draw_instanced=op==GlOperation::DrawArraysInstanced || op==GlOperation::DrawElementsInstanced;
    if(draw_instanced && compiling_ && !replaying_){error(0x502);return 0;}
    if(draw_command){
        if(begun_){error(0x502);return 0;}
        if(compiling_ && !replaying_){
            capture_gl_draw(op,a,data);
            if(compile_mode_==0x1300)return 0;
        }
    }
    const bool compressed_upload=op==GlOperation::CompressedTexImage || op==GlOperation::CompressedTexSubImage;
    if(compressed_upload && (a[12]&2))return gl_compressed_command(op,a,data);
    const bool define_image=op==GlOperation::TextureImage,sub_image=op==GlOperation::TextureSubImage;
    if(define_image && (a[12]&gl_image_probe))return gl_define_texture_image(a,data);
    if(sub_image && (a[13]&gl_subimage_probe))return gl_texture_sub_image(a,data);
    const bool buffer_selection=op==GlOperation::DrawBuffer || op==GlOperation::ReadBuffer || op==GlOperation::DrawBuffers;
    if(begun_ && buffer_selection){error(0x502);return 0;}
    const bool compiled_playback=compiling_ && !replaying_ && !draw_command && op!=GlOperation::BlitFramebuffer;
    if(compiled_playback && op==GlOperation::DispatchComputeIndirect){error(0x502);return 0;}
    const bool list_buffer_selection=compiled_playback && buffer_selection && a[0]==gl_framebuffer_bound;
    if(gl_conditional_discard_ && !compiled_playback && gl_conditional_render_command(op))return 0;
    if(op==GlOperation::WriteUniform){
        if(a[6]&gl_uniform_probe)return gl_write_uniform(a,{});
    }else if(!list_buffer_selection){
        if(const auto result=programmable_execute(op,a,data,output))return *result;
    }
    const auto u=[&](unsigned i){return static_cast<unsigned>(a[i]);};const auto n=[&](unsigned i){return static_cast<std::int32_t>(u(i));};const auto f=[&](unsigned i){return std::bit_cast<float>(u(i));};const auto d=[&](unsigned i){return std::bit_cast<double>(a[i]);};
    const auto vector=[&](unsigned count,bool wide=false){Vec value{0,0,0,1};for(unsigned i=0;i<count;++i)value[i]=static_cast<float>(number(data,i*(wide?8:4),wide?0x140a:0x1406));return value;};
    if(op==GlOperation::GetError){if(begun_){error(0x502);return 0;}const auto e=error_;error_=0;return e;}
    if(op==GlOperation::DebugObjectLabel){
        if(begun_){error(0x502);return 0;}
        return gl_debug_label(a,data,output);
    }
    if(op==GlOperation::GetInternalformat){
        if(begun_){error(0x502);return 0;}
        return gl_get_internalformat(a,output);
    }
    if(op==GlOperation::ClearTextureImage && u(11)){
        // 探查無狀態副作用。純編譯清單時只擷取來源值，物件與區域在回放時驗證。
        if(begun_){error(0x502);return 0;}
        if(compiling_ && !replaying_ && compile_mode_==0x1300)return 1;
        return gl_clear_texture_image(op,a,data);
    }
    if(op==GlOperation::GetInteger64v)return query(op,u(0),output);
    if(op==GlOperation::GetViewportState){
        if(begun_){error(0x502);return 0;}
        return gl_get_viewport_state(a,output);
    }
    if(op==GlOperation::TextureStorage){
        gl_immutable_texture_storage(a);
        return 0;
    }
    if(op==GlOperation::TextureView){
        if(begun_)error(0x502);
        else gl_texture_view(a);
        return 0;
    }
    if(op==GlOperation::TextureMultisampleStorage && !(u(0)&gl_ms_named) && gl_is_multisample_proxy(u(2))){
        gl_multisample_storage(a);
        return 0;
    }
    if(op==GlOperation::GetMultisamplefv){
        if(u(0)!=gl_sample_position){error(0x500);return 0;}
        const auto samples=gl_framebuffer_samples(false);
        if(samples<=1 || u(1)>=samples){error(u(2));return 0;}
        std::array<MTLSamplePosition,32> positions;
        [device_ getDefaultSamplePositions:positions.data() count:samples];
        const auto& position=positions[u(1)];
        // FBO 的翻轉頂點管線已將 GL 像素列映射到同號 Metal 貼圖列。視窗 drawable 仍須反轉 Y。
        const std::array<float,2> result{position.x,gl_.draw_framebuffer?position.y:1.0F-position.y};
        std::memcpy(output.data(),result.data(),sizeof(result));
        return 1;
    }
    if(!begun_ && (op==GlOperation::GenSamplers || op==GlOperation::DeleteSamplers ||
       op==GlOperation::IsSampler || op==GlOperation::BindSamplers))
        return gl_sampler_objects(op,a,data,output);
    if(op==GlOperation::GetDrawBufferStatei || op==GlOperation::IsEnabledi){
        const auto pname=u(0),index=u(1);
        if(op==GlOperation::IsEnabledi && pname==gl_scissor_test){
            if(begun_){error(0x502);return 0;}
            if(index>=gl_viewport_count()){error(0x501);return 0;}
            return state_.viewports[index].scissor_enabled;
        }
        if(op==GlOperation::IsEnabledi && pname!=0xbe2){error(0x500);return 0;}
        const auto target=gl_texture_binding_target(pname);
        if((target || pname==gl_sampler_binding) && u(2)==0x501){
            if(index>=gl_texture_unit_count){error(0x501);return 0;}
            const auto name=target?*gl_texture_binding(target,index):gl_bound_sampler(index);
            if(output.size()<sizeof(name))throw std::invalid_argument("indexed texture binding bounds");
            std::memcpy(output.data(),&name,sizeof(name));
            return 1;
        }
        if(pname==gl_sample_mask_value){
            if(index){error(0x501);return 0;}
            std::memcpy(output.data(),&state_.sample_mask,sizeof(state_.sample_mask));
            return 1;
        }
        std::array<unsigned,4> values{};
        const auto& buffer=state_.draw_buffers[index<gl_draw_buffer_count?index:0];
        const auto count=gl_draw_buffer_values(buffer,pname,values);
        if(!count){error(0x500);return 0;}
        if(index>=gl_draw_buffer_count){error(u(2));return 0;}
        if(op==GlOperation::IsEnabledi)return values[0];
        std::memcpy(output.data(),values.data(),count*sizeof(values[0]));
        return count;
    }
    constexpr std::array image_unpack_keys{0xcf0U,0xcf1U,0xcf2U,0xcf3U,0xcf4U,0xcf5U,0x806dU,0x806eU};
    const bool color_table_upload=op==GlOperation::ColorTable || op==GlOperation::ColorSubTable;
    const bool palette_upload=op==GlOperation::TexturePalette || op==GlOperation::TexturePaletteSubTable;
    const bool convolution_upload=op==GlOperation::ConvolutionFilter;
    const unsigned image_arguments=define_image?13U:sub_image?14U:color_table_upload?6U:palette_upload?5U:convolution_upload?7U:0U;
    const bool capture_unpack=color_table_upload || palette_upload || convolution_upload || (image_arguments && !(a[image_arguments-1]&1U));
    if(op==GlOperation::GetConvolutionParameter || op==GlOperation::GetConvolutionFilter || op==GlOperation::ConvolutionExtent){
        if(begun_){error(0x502);return 0;}
        return convolution_command(op,a,data,output);
    }
    if(op==GlOperation::GetColorTable || op==GlOperation::GetColorTableParameter ||
       (op==GlOperation::ColorTable && gl_proxy_color_table_target(u(0)))){
        if(begun_){error(0x502);return 0;}
        return color_table_command(op,a,data,output);
    }
    if(op==GlOperation::GetTexturePalette || op==GlOperation::GetTexturePaletteParameter ||
       (op==GlOperation::TexturePalette && gl_palette_proxy(u(0)))){
        if(begun_){error(0x502);return 0;}
        return gl_palette_command(op,a,data,output);
    }
    if(op==GlOperation::GetHistogram || op==GlOperation::GetMinmax || op==GlOperation::GetHistogramParameter ||
       op==GlOperation::GetMinmaxParameter || (op==GlOperation::Histogram && u(0)==gl_proxy_histogram)){
        if(begun_){error(0x502);return 0;}
        return pixel_statistics(op,a,output);
    }
    const bool proxy_image=(define_image && gl_texture_image_proxy(u(2))) ||
        (op==GlOperation::CompressedTexImage && gl_texture_image_proxy(u(0)));
    if(compiling_ && !replaying_ && !draw_command && !proxy_image && op!=GlOperation::GetMapdv && op!=GlOperation::GetTexGendv && op!=GlOperation::GetClipPlane && op!=GlOperation::TextureReadback && op!=GlOperation::GetPolygonStipple && op!=GlOperation::GetPixelMap && op!=GlOperation::RenderMode && op!=GlOperation::SelectBuffer && op!=GlOperation::FeedbackBuffer && op!=GlOperation::IsTexture && op!=GlOperation::GetTexLevelParameteriv && op!=GlOperation::GetTexLevelParameterfv && !(op==GlOperation::TexImage2D && (u(0)==0x8064 || u(0)==0x8063 || u(0)==gl_proxy_cube)) && !(op==GlOperation::TexImage3D && u(0)==0x8070) && op!=GlOperation::EndList && op!=GlOperation::NewList && op!=GlOperation::GenLists && op!=GlOperation::DeleteLists && op!=GlOperation::GenTextures && op!=GlOperation::DeleteTextures && op!=GlOperation::GetIntegerv && op!=GlOperation::GetFloatv && op!=GlOperation::GetDoublev && op!=GlOperation::GetBooleanv && op!=GlOperation::IsEnabled && op!=GlOperation::GetTexEnviv && op!=GlOperation::GetTexEnvfv && op!=GlOperation::GetTexParameteriv && op!=GlOperation::GetTexParameterfv && op!=GlOperation::QueryTextureParameter && op!=GlOperation::ReadPixels && op!=GlOperation::PixelStorei && op!=GlOperation::PushClientAttrib && op!=GlOperation::PopClientAttrib && op!=GlOperation::IsList && op!=GlOperation::GetLightfv && op!=GlOperation::GetMaterialfv){
        if(op==GlOperation::CopyTexImage2D){error(0x502);return 0;}
        const auto bytes=sizeof(Command)+a.size_bytes()+data.size()+
            (capture_unpack?image_unpack_keys.size()*sizeof(a[0]):0U);
        if(list_bytes_+bytes>32*1024*1024)throw std::bad_alloc{};
        auto& list=lists_[compiling_].commands;
        if(op==GlOperation::Bitmap){auto [args,bits]=bitmap_record(a,data);list.push_back({op,std::move(args),std::move(bits)});}
        else if(op==GlOperation::DrawPixels){auto [args,pixels]=pixels_record(a,data);list.push_back({op,std::move(args),std::move(pixels)});}else list.push_back({op,{a.begin(),a.end()},{data.begin(),data.end()}});
        if(capture_unpack){
            auto& command=list.back();
            for(const auto pname:image_unpack_keys){
                const auto entry=pixel_.find(pname);
                command.args.push_back(entry!=pixel_.end()?static_cast<unsigned>(entry->second):(pname==0xcf5?4U:0U));
            }
        }
        list_bytes_+=bytes;if(compile_mode_==0x1300)return 0;
    }
    if(gl_conditional_discard_ && compiled_playback && gl_conditional_render_command(op))return 0;
    const bool attribute=op==GlOperation::Materialf || op==GlOperation::Materialfv || op==GlOperation::Color3f || op==GlOperation::Color4f || op==GlOperation::Color4fv || op==GlOperation::Color4dv || op==GlOperation::TexCoord2f || op==GlOperation::TexCoord2fv || op==GlOperation::TexCoord4fv || op==GlOperation::TexCoord4dv || op==GlOperation::Normal3f || op==GlOperation::Normal3fv || op==GlOperation::Normal3dv;
    const bool position=evaluated_vertex || op==GlOperation::Vertex2f || op==GlOperation::Vertex2i || op==GlOperation::Vertex3f || op==GlOperation::Vertex3fv || op==GlOperation::Vertex4fv || op==GlOperation::Vertex4dv;
    if(begun_ && !current_attribute && !attribute && !position && op!=GlOperation::End && op!=GlOperation::PrimitiveRestart && op!=GlOperation::CallList && op!=GlOperation::CallLists && op!=GlOperation::Indexd && op!=GlOperation::EdgeFlag){error(0x502);return 0;}
    try {switch(op){
    case GlOperation::Map1d:case GlOperation::Map2d:case GlOperation::MapGrid1d:case GlOperation::MapGrid2d:case GlOperation::EvalCoord1d:case GlOperation::EvalCoord2d:
    case GlOperation::EvalMesh1:case GlOperation::EvalMesh2:case GlOperation::EvalPoint1:case GlOperation::EvalPoint2:case GlOperation::GetMapdv:return evaluator(op,a,data,output);
    case GlOperation::TexGendv:case GlOperation::GetTexGendv:return texgen(op,a,data,output);
    case GlOperation::ClipPlane:case GlOperation::GetClipPlane:return clip_plane(op,a,data,output);
    case GlOperation::TextureReadback:return gl_texture_readback(a,output);
    case GlOperation::ClearTextureImage:case GlOperation::InvalidateTextureImage:return gl_clear_texture_image(op,a,data);
    case GlOperation::CopyImageSubData:gl_copy_image_data(a);return 0;
    case GlOperation::WriteUniform:return gl_write_uniform(a,data);
    case GlOperation::ClipControl:{
        const auto origin=u(0),depth=u(1);
        if((origin!=gl_clip_lower_left && origin!=gl_clip_upper_left) ||
           (depth!=gl_clip_negative_one_to_one && depth!=gl_clip_zero_to_one)){error(0x500);return 0;}
        state_.clip_control=(origin==gl_clip_upper_left?gl_clip_upper_origin:0U)|
                            (depth==gl_clip_zero_to_one?gl_clip_zero_depth:0U);
        return 0;
    }
    case GlOperation::CompressedTexImage:case GlOperation::CompressedTexSubImage:
        return gl_compressed_command(op,a,data);
    case GlOperation::SampleCoverage:
        state_.sample_coverage=std::isnan(f(0))?0.F:std::clamp(f(0),0.F,1.F);
        state_.sample_coverage_invert=(u(1)&255U)!=0;
        break;
    case GlOperation::MinSampleShading:
        state_.min_sample_shading=std::isnan(f(0))?0.F:std::clamp(f(0),0.F,1.F);
        break;
    case GlOperation::TextureBarrier:
        // 附件以 Store 結束，後續同一佇列的讀取由 Metal 資源相依性排序。
        end_open_render("texture_barrier");
        materialize_clears();
        break;
    case GlOperation::ClampColor:{
        const auto mode=u(1);
        if(mode>1 && mode!=gl_fixed_only){error(0x500);break;}
        switch(u(0)){
        case gl_clamp_vertex_color:state_.clamp_vertex=mode;break;
        case gl_clamp_fragment_color:state_.clamp_fragment=mode;break;
        case gl_clamp_read_color:state_.clamp_read=mode;break;
        default:error(0x500);break;
        }
        break;
    }
    case GlOperation::SampleMaski:
        if(u(0))error(0x501);
        else state_.sample_mask=u(1);
        break;
    case GlOperation::LineStipple:case GlOperation::PolygonStipple:case GlOperation::GetPolygonStipple:return stipple(op,a,data,output);
    case GlOperation::PixelTransfer:case GlOperation::PixelMap:case GlOperation::GetPixelMap:return pixel_transfer(op,a,data,output);
    case GlOperation::Histogram:case GlOperation::Minmax:
    case GlOperation::ResetHistogram:case GlOperation::ResetMinmax:return pixel_statistics(op,a,output);
    case GlOperation::CopyColorTable:case GlOperation::CopyColorSubTable:case GlOperation::SetColorTableParameter:
        return color_table_command(op,a,data,output);
    case GlOperation::CopyConvolutionFilter:case GlOperation::SetConvolutionParameter:
        return convolution_command(op,a,data,output);
    case GlOperation::DrawPixels:draw_pixels(a,data);break;
    case GlOperation::Accum:case GlOperation::ClearAccum:case GlOperation::LogicOp:return accumulation(op,a);
    case GlOperation::CopyPixels:copy_pixels(a);break;
    case GlOperation::Begin:
        if(u(0)>9)error(0x500);
        else if(gl_dual_source_draw_conflict())error(0x502);
        else {
            gl_immediate_programmable_=state_.render_mode==0x1c00 && gl_current_graphics_stage(gl_vertex_shader).stage;
            begun_=true;primitive_=u(0);gl_clear_fixed_vertices();
        }
        break;
    case GlOperation::End:
        if(!begun_)error(0x502);
        else {begun_=false;gl_immediate_programmable_=false;end_primitive();}
        break;
    case GlOperation::PrimitiveRestart:
        if(!begun_)error(0x502);
        else if(gl_immediate_vertices_ || !vertices_.empty()){end_primitive();gl_clear_fixed_vertices();}
        break;
    case GlOperation::Vertex2f:vertex({f(0),f(1),0,1});break;case GlOperation::Vertex2i:vertex({static_cast<float>(n(0)),static_cast<float>(n(1)),0,1});break;
    case GlOperation::Vertex3f:vertex({f(0),f(1),f(2),1});break;case GlOperation::Vertex3fv:vertex(vector(3));break;case GlOperation::Vertex4fv:vertex(vector(4));break;case GlOperation::Vertex4dv:vertex(vector(4,true));break;
    case GlOperation::VertexAttrib1f:case GlOperation::VertexAttrib2f:case GlOperation::VertexAttrib3f:case GlOperation::VertexAttrib4f:{
        const auto index=u(0);
        if(index>=gl_.attribute_values.size()){error(0x501);break;}
        const auto count=op==GlOperation::VertexAttrib1f?1U:op==GlOperation::VertexAttrib2f?2U:op==GlOperation::VertexAttrib3f?3U:4U;
        Vec value{0,0,0,1};
        for(unsigned i=0;i<count;++i)value[i]=f(i+1);
        gl_current_vertex_attribute(index,{std::bit_cast<std::array<std::uint32_t,4>>(value),0x1406});
        break;
    }
    case GlOperation::VertexAttribL4:case GlOperation::VertexAttribPacked:{
        const auto index=u(0);
        if(index>=gl_.attribute_values.size()){error(0x501);break;}
        GlCurrentVertexAttribute value;
        if(op==GlOperation::VertexAttribL4){
            value.type=0x140a;
            for(unsigned i=0;i<4;++i)value.doubles[i]=d(i+1);
        }else{
            const auto type=u(1),count=u(3);
            if(!gl_vertex_packed(type)){error(0x500);break;}
            Vec packed_value{0,0,0,1};
            for(unsigned i=0;i<count;++i)packed_value[i]=static_cast<float>(
                type==0x8c3b?(i<3?unpack_rg11b10(u(4),i):1.):gl_packed_vertex_component(u(4),type,i,u(2)!=0));
            value.words=std::bit_cast<std::array<std::uint32_t,4>>(packed_value);
        }
        gl_current_vertex_attribute(index,value);
        break;
    }
    case GlOperation::VertexAttribI4:{
        const auto index=u(0),type=u(1);
        if(index>=gl_.attribute_values.size()){error(0x501);break;}
        if(type!=0x1404 && type!=0x1405){error(0x500);break;}
        const GlCurrentVertexAttribute value{{u(2),u(3),u(4),u(5)},type};
        gl_current_vertex_attribute(index,value);
        break;
    }
    case GlOperation::Color3f:state_.color={f(0),f(1),f(2),1};break;case GlOperation::Color4f:state_.color={f(0),f(1),f(2),f(3)};break;case GlOperation::Color4fv:state_.color=vector(4);break;case GlOperation::Color4dv:state_.color=vector(4,true);break;
    case GlOperation::FogCoorddv:state_.fog_coord=vector(1,true)[0];break;
    case GlOperation::SecondaryColor3dv:state_.secondary_color=vector(3,true);break;
    case GlOperation::TexCoord2f:state_.texcoord={f(0),f(1),0,1};break;case GlOperation::TexCoord2fv:state_.texcoord=vector(2);break;case GlOperation::TexCoord4fv:state_.texcoord=vector(4);break;case GlOperation::TexCoord4dv:state_.texcoord=vector(4,true);break;
    case GlOperation::Normal3f:state_.normal={f(0),f(1),f(2),0};break;case GlOperation::Normal3fv:state_.normal=vector(3);break;case GlOperation::Normal3dv:state_.normal=vector(3,true);break;
    case GlOperation::ClearColor:for(unsigned i=0;i<4;++i)state_.clear[i]=f(i);break;
    case GlOperation::DepthRange:{
        const std::array<GlViewportValues,1> records{{{d(0),d(1),0,0}}};
        gl_set_viewport_records(gl_depth_range,state_.viewports,records);
        break;
    }
    case GlOperation::ClearDepth:state_.depth_clear=std::clamp(d(0),0.,1.);break;
    case GlOperation::Clear:{if(u(0)&~0x4700U){error(0x501);break;}if(!u(0) || state_.render_mode!=0x1c00 || state_.enabled.contains(gl_rasterizer_discard))break;
        if(!fixed_targets_set_){
            if((u(0)&0x200) && !gl_.draw_framebuffer)accum_compute(0,0,state_.accum_clear);
            if(u(0)&0x4500U)gl_clear_framebuffer(gl_.draw_framebuffer,u(0),0,gl_draw_buffer_count,0x1406,
                std::bit_cast<std::array<std::uint32_t,4>>(state_.clear),state_.depth_clear,state_.stencil.clear);
            break;
        }
        // GL_ACCUM_BUFFER_BIT 只受剪裁測試影響，以累積緩衝運算清除；其餘位元走一般清除。
        if(u(0)&0x200)accum_compute(0,0,state_.accum_clear);if(!(u(0)&0x4500U))break;const auto z=static_cast<float>(state_.depth_clear*2-1);const std::array<Vertex,3> v{{{{-1,-1,z,1},state_.clear,{0,0,0,1}},{{3,-1,z,1},state_.clear,{0,0,0,1}},{{-1,3,z,1},state_.clear,{0,0,0,1}}}};draw(v,MTLPrimitiveTypeTriangle,true,u(0)&0x4500U);break;}
    case GlOperation::ClearFramebufferAttachment:{
        if(state_.render_mode!=0x1c00 || state_.enabled.contains(gl_rasterizer_discard))break;
        const auto framebuffer=u(0)?u(1):gl_.draw_framebuffer;
        if(framebuffer){
            const auto found=gl_.framebuffers.find(framebuffer);
            if(found==gl_.framebuffers.end() || !found->second->bound){error(0x502);break;}
        }
        std::array<std::uint32_t,4> values{};
        std::memcpy(values.data(),data.data(),data.size());
        const auto mask=u(2)==0x1800?0x4000U:u(2)==0x1801?0x100U:u(2)==0x1802?0x400U:0x500U;
        gl_clear_framebuffer(framebuffer,mask,u(3),u(3)+1,u(4),values,std::bit_cast<float>(values[0]),
                             values[u(2)==0x84f9?1:0]);
        break;
    }
    case GlOperation::CullFace:if(u(0)!=0x404 && u(0)!=0x405 && u(0)!=0x408)error(0x500);else state_.cull_face=u(0);break;
    case GlOperation::FrontFace:if(u(0)!=0x900 && u(0)!=0x901)error(0x500);else state_.front_face=u(0);break;
    case GlOperation::Enable:case GlOperation::Disable:{
        const auto cap=u(0);const bool enable=op==GlOperation::Enable;
        if(cap==0xbe2){for(auto& buffer:state_.draw_buffers)buffer.blend_enabled=enable;break;}
        if(cap==gl_scissor_test){for(auto& viewport:state_.viewports)viewport.scissor_enabled=enable;break;}
        if(cap==0xde0 || cap==0xde1 || cap==0x806f || (cap>=0xc60 && cap<=0xc63)){gl_set_fixed_texture_cap(cap,enable);break;}
        if(!toggle_cap(cap)){error(0x500);break;}
        if(enable){state_.enabled.insert(cap);if(cap==0xb57)track_color();}
        else state_.enabled.erase(cap);
        break;}
    case GlOperation::Enablei:case GlOperation::Disablei:
        if(u(0)==gl_scissor_test){
            if(u(1)>=gl_viewport_count())error(0x501);
            else state_.viewports[u(1)].scissor_enabled=op==GlOperation::Enablei;
        }else if(u(0)!=0xbe2)error(0x500);
        else if(u(1)>=gl_draw_buffer_count)error(u(2));
        else state_.draw_buffers[u(1)].blend_enabled=op==GlOperation::Enablei;
        break;
    case GlOperation::IsEnabled:{
        const auto cap=u(0);
        if(cap==gl_primitive_restart_nv)return primitive_restart_.nv_enabled;
        if(cap==0xbe2)return state_.draw_buffers[0].blend_enabled;
        if(cap==gl_scissor_test)return state_.viewports[0].scissor_enabled;
        if(cap==0xde0 || cap==0xde1 || cap==0x806f)return gl_fixed_target_enabled(gl_.active_texture,cap);
        if(cap>=0xc60 && cap<=0xc63)return (state_.texture_units[gl_.active_texture].texgen_mask>>(cap-0xc60))&1U;
        if(!toggle_cap(cap)){error(0x500);return 0;}
        return state_.enabled.contains(cap);}
    case GlOperation::MultiTexCoord4dv:
        if(u(0)<gl_texture0 || u(0)-gl_texture0>=gl_fixed_texture_units){error(0x500);break;}
        current_texcoord(u(0)-gl_texture0)=vector(4,true);break;
    case GlOperation::BlendColor:
        for(unsigned i=0;i<4;++i)state_.blend_color[i]=std::isnan(f(i))?0.F:f(i);
        break;
    case GlOperation::BlendFunc:case GlOperation::BlendFuncSeparate:case GlOperation::BlendFuncSeparatei:{
        const bool indexed=op==GlOperation::BlendFuncSeparatei,legacy=op==GlOperation::BlendFunc;
        if(indexed && u(0)>=gl_draw_buffer_count){error(u(5));break;}
        const std::array<unsigned,4> factors{u(indexed),u(indexed+1),u(legacy?0:indexed+2),u(legacy?1:indexed+3)};
        if(!std::all_of(factors.begin(),factors.end(),factor)){error(0x500);break;}
        if(indexed)state_.draw_buffers[u(0)].factors=factors;
        else for(auto& buffer:state_.draw_buffers)buffer.factors=factors;
        break;
    }
    case GlOperation::BlendEquationSeparate:case GlOperation::BlendEquationSeparatei:{
        const bool indexed=op==GlOperation::BlendEquationSeparatei;
        if(indexed && u(0)>=gl_draw_buffer_count){error(u(3));break;}
        const std::array<unsigned,2> equations{u(indexed),u(indexed+1)};
        if(!blend_equation(equations[0]) || !blend_equation(equations[1])){error(0x500);break;}
        if(indexed)state_.draw_buffers[u(0)].equations=equations;
        else for(auto& buffer:state_.draw_buffers)buffer.equations=equations;
        break;
    }
    case GlOperation::StencilFunc:case GlOperation::StencilMask:case GlOperation::StencilOp:
    case GlOperation::StencilFuncSeparate:case GlOperation::StencilMaskSeparate:case GlOperation::StencilOpSeparate:
    case GlOperation::StencilFuncSeparateAti:case GlOperation::ActiveStencilFaceExt:gl_stencil_command(op,a);break;
    case GlOperation::ClearStencil:state_.stencil.clear=u(0)&255U;break;
    case GlOperation::AlphaFunc:if(u(0)<0x200 || u(0)>0x207)error(0x500);else {state_.alpha_func=u(0);state_.alpha_ref=std::clamp(f(1),0.F,1.F);}break;
    case GlOperation::DepthFunc:if(u(0)<0x200 || u(0)>0x207)error(0x500);else state_.depth_func=u(0);break;
    case GlOperation::DepthMask:state_.depth_write=u(0)!=0;break;
    case GlOperation::ColorMask:case GlOperation::ColorMaski:{
        const bool indexed=op==GlOperation::ColorMaski;
        if(indexed && u(0)>=gl_draw_buffer_count){error(u(5));break;}
        unsigned mask=0;
        for(unsigned i=0;i<4;++i)if(u(i+indexed)&255U)mask|=1U<<i;
        if(indexed)state_.draw_buffers[u(0)].color_mask=mask;
        else for(auto& buffer:state_.draw_buffers)buffer.color_mask=mask;
        break;
    }
    case GlOperation::LineWidth:if(!(f(0)>0))error(0x501);else state_.line_width=f(0);break;
    case GlOperation::PointSize:if(!(f(0)>0))error(0x501);else state_.point_size=f(0);break;
    case GlOperation::PointParameterfv:{
        const auto pname=u(0);auto& point=state_.point;const auto value=vector(pname==0x8129?3U:1U);
        switch(pname){
        case 0x8126:case 0x8127:case 0x8128:
            if(value[0]<0){error(0x501);break;}
            if(pname==0x8126)point.minimum=value[0];else if(pname==0x8127)point.maximum=value[0];else point.fade_threshold=value[0];
            break;
        case 0x8129:point.attenuation={value[0],value[1],value[2]};break;
        case 0x8ca0:
            if(value[0]==0x8ca1 || value[0]==0x8ca2)point.sprite_origin=static_cast<unsigned>(value[0]);else error(0x500);
            break;
        case 0x8863:
            if(value[0]==0 || value[0]==0x2000 || value[0]==0x2002)point.sprite_r_mode=static_cast<unsigned>(value[0]);else error(0x501);
            break;
        default:error(0x500);break;
        }
        break;
    }
    case GlOperation::IndexMask:state_.index_mask=u(0);break;
    case GlOperation::PixelZoom:state_.pixel_zoom={f(0),f(1)};break;
    case GlOperation::RenderMode:case GlOperation::SelectBuffer:case GlOperation::FeedbackBuffer:case GlOperation::InitNames:case GlOperation::LoadName:
    case GlOperation::PushName:case GlOperation::PopName:case GlOperation::PassThrough:return select_feedback(op,a,output);
    case GlOperation::ShadeModel:
        if(u(0)==0x1d00 || u(0)==0x1d01)state_.shade_model=u(0);else error(0x500);
        break;
    case GlOperation::ProvokingVertex:
        if(u(0)==gl_first_vertex_convention || u(0)==gl_last_vertex_convention)state_.provoking_vertex=u(0);
        else error(0x500);
        break;
    case GlOperation::Hint:{
        const auto hint=gl_hint_index(u(0));
        const auto mode=u(1);
        if(hint>=state_.hints.size() || mode<0x1100 || mode>0x1102)error(0x500);
        else state_.hints[hint]=mode;
        break;
    }
    case GlOperation::Lightfv:{
        if(u(0)<0x4000 || u(0)>0x4007){error(0x500);break;}auto& light=state_.lights[u(0)-0x4000];
        switch(u(1)){
        case 0x1200:light.ambient=vector(4);break;case 0x1201:light.diffuse=vector(4);break;case 0x1202:light.specular=vector(4);break;
        case 0x1203:light.position=transform(matrices_[0].back(),vector(4));break;
        case 0x1204:{auto direction=vector(3);direction[3]=0;light.direction=transform(matrices_[0].back(),direction);break;}
        case 0x1205:{const auto value=vector(1)[0];if(value<0 || value>128)error(0x501);else light.spot[0]=value;break;}
        case 0x1206:{const auto value=vector(1)[0];if(value!=180 && (value<0 || value>90))error(0x501);else {light.spot[2]=value;light.spot[1]=value==180?-1:std::cos(value*0.017453292519943295F);}break;}
        case 0x1207:case 0x1208:case 0x1209:{const auto value=vector(1)[0];if(value<0)error(0x501);else light.attenuation[u(1)-0x1207]=value;break;}
        default:error(0x500);break;}break;
    }
    case GlOperation::Materialf:case GlOperation::Materialfv:{
        if(u(0)!=0x404 && u(0)!=0x405 && u(0)!=0x408){error(0x500);break;}
        if(op==GlOperation::Materialf && u(1)!=0x1601){error(0x500);break;}
        const unsigned name=u(1);if(name!=0x1200 && name!=0x1201 && name!=0x1202 && name!=0x1600 && name!=0x1601 && name!=0x1602 && name!=0x1603){error(0x500);break;}
        const auto value=op==GlOperation::Materialf?Vec{f(2),0,0,0}:vector(name==0x1601?1:name==0x1603?3:4);
        if(name==0x1601 && (value[0]<0 || value[0]>128)){error(0x501);break;}
        for(unsigned face=0;face<2;++face){if(u(0)!=0x408 && u(0)!=0x404+face)continue;auto& material=state_.materials[face];
            const auto set=[&](unsigned parameter,Vec& target){if(!color_tracked(face,parameter))target=value;};
            switch(name){case 0x1200:set(0x1200,material.ambient);break;case 0x1201:set(0x1201,material.diffuse);break;case 0x1202:set(0x1202,material.specular);break;
            case 0x1600:set(0x1600,material.emission);break;case 0x1601:material.shininess=value;break;case 0x1602:set(0x1200,material.ambient);set(0x1201,material.diffuse);break;case 0x1603:material.indexes=value;break;}
        }break;
    }
    case GlOperation::Fogf:case GlOperation::Fogi:case GlOperation::Fogfv:{
        if(u(0)==0xb66){if(op!=GlOperation::Fogfv){error(0x500);break;}state_.fog.color=vector(4);break;}
        const float value=op==GlOperation::Fogfv?vector(1)[0]:op==GlOperation::Fogi?static_cast<float>(n(1)):f(1);
        switch(u(0)){
        case 0xb61:state_.fog.index=value;break;
        case 0xb62:if(value<0)error(0x501);else state_.fog.density=value;break;
        case 0xb63:state_.fog.start=value;break;case 0xb64:state_.fog.end=value;break;
        case 0xb65:if(value!=0x800 && value!=0x801 && value!=0x2601)error(0x500);else state_.fog.mode=static_cast<unsigned>(value);break;
        case 0x8450:if(value!=0x8451 && value!=0x8452)error(0x500);else state_.fog.source=static_cast<unsigned>(value);break;
        default:error(0x500);break;}break;
    }
    case GlOperation::Viewport:case GlOperation::Scissor:{
        const std::array<GlViewportValues,1> records{{{static_cast<double>(n(0)),static_cast<double>(n(1)),
                                                      static_cast<double>(n(2)),static_cast<double>(n(3))}}};
        gl_set_viewport_records(op==GlOperation::Viewport?gl_viewport:gl_scissor_box,state_.viewports,records);
        break;
    }
    case GlOperation::SetViewportState:return gl_set_viewport_state(a,data);
    case GlOperation::MatrixMode:if((u(0)<0x1700 || u(0)>0x1702) && u(0)!=gl_color_matrix_mode)error(0x500);else state_.matrix_mode=u(0);break;
    case GlOperation::LoadIdentity:matrix()=identity();break;
    case GlOperation::LoadMatrixf:case GlOperation::MultMatrixf:{if(data.size()!=64)throw std::invalid_argument("matrix bounds");Matrix m;std::memcpy(m.data(),data.data(),64);matrix()=op==GlOperation::LoadMatrixf?m:multiply(matrix(),m);break;}
    case GlOperation::PushMatrix:{
        auto& stack=matrix_stack();
        const auto limit=state_.matrix_mode==0x1700?32U:state_.matrix_mode==gl_color_matrix_mode?gl_color_matrix_stack_limit:2U;
        if(stack.size()>=limit)error(0x503);else stack.push_back(stack.back());
        break;
    }
    case GlOperation::PopMatrix:{auto& stack=matrix_stack();if(stack.size()==1)error(0x504);else stack.pop_back();break;}
    case GlOperation::Translatef:{auto m=identity();m[12]=f(0);m[13]=f(1);m[14]=f(2);matrix()=multiply(matrix(),m);break;}
    case GlOperation::Scalef:{auto m=identity();m[0]=f(0);m[5]=f(1);m[10]=f(2);matrix()=multiply(matrix(),m);break;}
    case GlOperation::Rotatef:{const auto length=std::sqrt(f(1)*f(1)+f(2)*f(2)+f(3)*f(3));if(length==0)break;const float x=f(1)/length,y=f(2)/length,z=f(3)/length,t=f(0)*0.017453292519943295F,c=std::cos(t),s=std::sin(t),q=1-c;Matrix m{x*x*q+c,y*x*q+z*s,x*z*q-y*s,0,x*y*q-z*s,y*y*q+c,y*z*q+x*s,0,x*z*q+y*s,y*z*q-x*s,z*z*q+c,0,0,0,0,1};matrix()=multiply(matrix(),m);break;}
    case GlOperation::Ortho:case GlOperation::Frustum:case GlOperation::Perspective:{double l,r,b,t,near,far;if(op==GlOperation::Perspective){near=d(2);far=d(3);t=near*std::tan(d(0)*3.141592653589793/360);b=-t;r=t*d(1);l=-r;}else {l=d(0);r=d(1);b=d(2);t=d(3);near=d(4);far=d(5);}if(l==r || b==t || near==far || (op!=GlOperation::Ortho && (near<=0 || far<=0))){error(0x501);break;}Matrix m{};if(op==GlOperation::Ortho){m[0]=static_cast<float>(2/(r-l));m[5]=static_cast<float>(2/(t-b));m[10]=static_cast<float>(-2/(far-near));m[12]=static_cast<float>(-(r+l)/(r-l));m[13]=static_cast<float>(-(t+b)/(t-b));m[14]=static_cast<float>(-(far+near)/(far-near));m[15]=1;}else {m[0]=static_cast<float>(2*near/(r-l));m[5]=static_cast<float>(2*near/(t-b));m[8]=static_cast<float>((r+l)/(r-l));m[9]=static_cast<float>((t+b)/(t-b));m[10]=static_cast<float>(-(far+near)/(far-near));m[11]=-1;m[14]=static_cast<float>(-2*far*near/(far-near));}matrix()=multiply(matrix(),m);break;}
    case GlOperation::ActiveTexture:
        if(u(0)<gl_texture0 || u(0)-gl_texture0>=gl_.texture_units.size()){error(0x500);break;}
        gl_.texture_units[gl_.active_texture]=state_.binding;
        gl_.active_texture=u(0)-gl_texture0;state_.binding=gl_.texture_units[gl_.active_texture];break;
    case GlOperation::BindTexture:gl_bind_texture(gl_.active_texture,u(0),u(1));break;
    case GlOperation::BindTextureBuffer:gl_bind_texture_buffer(a);break;
    case GlOperation::BindTextureUnits:gl_bind_texture_units(a,data);break;
    case GlOperation::TexEnvi:case GlOperation::TexEnvf:case GlOperation::TexEnviv:case GlOperation::TexEnvfv:case GlOperation::GetTexEnviv:case GlOperation::GetTexEnvfv:texture_environment(op,a,data,output);break;
    case GlOperation::TextureCombine:if(u(0)<2 || u(0)>4 || u(1)<2 || u(1)>4)error(0x500);else{state_.texture_color_op=u(0);state_.texture_alpha_op=u(1);state_.texture_arguments=a.size()>2?u(2):(0x80000000U|2U|(1U<<6)|(2U<<12)|(1U<<18));state_.texture_combine_enabled=a.size()>3 && u(3);state_.environments[gl_.active_texture].mode=0;}break;
    case GlOperation::IsTexture:{const auto found=textures_.find(u(0));return u(0)!=0 && u(0)!=UINT32_MAX && found!=textures_.end() && found->second.created;}
    case GlOperation::GenTextures:{
        const bool create=a.size()>2 && u(2);const auto target=create?u(1):0U;
        if(create && std::find(gl_texture_targets.begin(),gl_texture_targets.end(),target)==gl_texture_targets.end()){
            error(0x500);return 0;
        }
        if(n(0)<0 || static_cast<std::size_t>(u(0))*4>output.size()){error(0x501);return 0;}
        if(u(0)>4096-textures_.size())throw std::bad_alloc{};
        for(unsigned i=0;i<u(0);++i){
            while(textures_.contains(next_texture_) && next_texture_!=UINT32_MAX)++next_texture_;
            if(next_texture_==UINT32_MAX)throw std::bad_alloc{};
            const auto name=next_texture_++;auto& texture=textures_[name];texture.created=create;texture.target=target;
            std::memcpy(output.data()+i*4,&name,4);
        }
        return 1;
    }
    case GlOperation::DeleteTextures:{
        if(n(0)<0 || static_cast<std::size_t>(u(0))*4>data.size()){error(0x501);break;}
        static const bool delete_sync=[] {const auto* value=std::getenv("X64ARM_METAL_DELETE_SYNC");return value && std::string_view(value)=="1";}();
        if(delete_sync)flush(true);
        for(unsigned i=0;i<u(0);++i){
            unsigned id;std::memcpy(&id,data.data()+i*4,4);
            if(!id || id==UINT32_MAX)continue;
            if(const auto found=textures_.find(id);found!=textures_.end()){
                for(const auto framebuffer:{gl_.draw_framebuffer,gl_.read_framebuffer})if(framebuffer){
                    auto& attachments=gl_.framebuffers.at(framebuffer)->attachments;
                    std::erase_if(attachments,[&](const auto& entry){return !entry.second.renderbuffer && entry.second.name==id;});
                }
                if(!delete_sync && (found->second.native || found->second.lease))retired_textures_.push_back(std::move(found->second));
                textures_.erase(found);
            }
            for(auto& unit:gl_.texture_units)if(unit==id)unit=0;
            for(auto& unit:gl_.image_bindings)if(unit.name==id)unit={};
            if(state_.binding==id)state_.binding=0;
            for(auto& unit:state_.texture_units){
                if(unit.binding_1d==id)unit.binding_1d=0;
                if(unit.binding_cube==id)unit.binding_cube=0;
                if(unit.binding_buffer==id)unit.binding_buffer=0;
                std::ranges::replace(unit.array_bindings,id,0U);
            }
            for(auto& unit:state_.volume_units)if(unit.binding==id)unit.binding=0;
            for(auto& unit:state_.multisample_units)for(auto& binding:unit)if(binding==id)binding=0;
        }
        if(retired_textures_.size()>=1024)flush(false,"delete_textures");
        break;
    }
    case GlOperation::PolygonOffset:state_.polygon_offset={f(0),f(1)};break;
    case GlOperation::BindSampler:return gl_sampler_objects(op,a,data,output);
    case GlOperation::QueryTextureParameter:return gl_texture_parameter(true,a,data,output);
    case GlOperation::SetTextureParameter:return gl_texture_parameter(false,a,data,output);
    case GlOperation::GetTexParameteriv:case GlOperation::GetTexParameterfv:{
        const std::array<std::uint64_t,5> request{a.size()>4?u(3):0U,a.size()>4?u(4):0U,
            u(0),u(1),op==GlOperation::GetTexParameterfv?gl_texture_float:gl_texture_integer};
        return gl_texture_parameter(true,request,{},output);
    }
    case GlOperation::CopyTexSubImage2D:case GlOperation::CopyTexSubImage3D:{
        const bool volume=op==GlOperation::CopyTexSubImage3D;
        const auto dimensions=volume?3U:u(0)==0xde0?1U:2U;
        const std::array<std::uint64_t,14> command{gl_texture_bound,0,u(0),dimensions,u(1),u(2),u(3),
            volume?u(4):0U,u(volume?7:6),u(volume?8:7),1,u(volume?5:4),u(volume?6:5),gl_subimage_copy};
        return gl_texture_sub_image(command,{});
    }
    case GlOperation::TexParameteri:case GlOperation::TexParameterf:{
        const std::array<std::uint64_t,5> request{gl_texture_bound,0,u(0),u(1),
            op==GlOperation::TexParameterf?gl_texture_float:gl_texture_integer};
        const std::uint32_t value=u(2);
        return gl_texture_parameter(false,request,{reinterpret_cast<const std::uint8_t*>(&value),sizeof(value)},{});
    }
    case GlOperation::GetTexLevelParameteriv:case GlOperation::GetTexLevelParameterfv:texture_level(op,a,output);break;
    case GlOperation::TexSubImage2D:case GlOperation::TexSubImage3D:
        if(gl_is_texture_array(u(0))){
            const bool box=op==GlOperation::TexSubImage3D;
            const std::array<std::uint64_t,14> command{gl_texture_bound,0,u(0),box?3U:2U,u(1),u(2),u(3),box?u(4):0U,
                u(box?5:4),u(box?6:5),box?u(7):1U,u(box?8:6),u(box?9:7),0};
            return gl_texture_sub_image(command,data);
        }
        if(op==GlOperation::TexSubImage3D)gl_volume_texture(op,a,data);
        else gl_texture(a,data,true);
        break;
    case GlOperation::TexImage2D:gl_texture(a,data,false);break;
    case GlOperation::TexImage3D:gl_volume_texture(op,a,data);break;
    case GlOperation::TextureImage:case GlOperation::TextureSubImage:
    case GlOperation::TexturePalette:case GlOperation::TexturePaletteSubTable:
    case GlOperation::ColorTable:case GlOperation::ColorSubTable:case GlOperation::ConvolutionFilter:{
        struct RestoreUnpack{
            std::map<unsigned,int>& current;
            std::optional<std::map<unsigned,int>> saved;
            ~RestoreUnpack(){if(saved)current.swap(*saved);}
        } restore{pixel_,std::nullopt};
        if(a.size()==image_arguments+image_unpack_keys.size()){
            restore.saved=pixel_;
            for(std::size_t i=0;i<image_unpack_keys.size();++i)
                pixel_[image_unpack_keys[i]]=static_cast<int>(a[image_arguments+i]);
        }
        if(color_table_upload)return color_table_command(op,a,data,output);
        if(palette_upload)return gl_palette_command(op,a,data,output);
        if(convolution_upload)return convolution_command(op,a,data,output);
        return define_image?gl_define_texture_image(a,data):gl_texture_sub_image(a,data);
    }
    case GlOperation::TextureMultisampleStorage:gl_multisample_storage(a);break;
    case GlOperation::PixelStorei:if((u(0)<0xcf0 || u(0)>0xcf5) && (u(0)<0xd00 || u(0)>0xd05) && (u(0)<0x806b || u(0)>0x806e))error(0x500);else if(n(1)<0 || ((u(0)&15)==5 && u(1)!=1 && u(1)!=2 && u(1)!=4 && u(1)!=8))error(0x501);else pixel_[u(0)]=(u(0)&15)<=1?(u(1)?1:0):n(1);break;
    case GlOperation::PushClientAttrib:
        if(client_attribute_stack_.size()>=16)error(0x503);
        else client_attribute_stack_.push_back({u(0)&1?pixel_:std::map<unsigned,int>{},u(0)&2?std::optional{primitive_restart_}:std::nullopt});
        break;
    case GlOperation::PopClientAttrib:
        if(client_attribute_stack_.empty())error(0x504);
        else {
            auto& snapshot=client_attribute_stack_.back();
            if(!snapshot.pixels.empty())pixel_=std::move(snapshot.pixels);
            if(snapshot.restart)primitive_restart_=*snapshot.restart;
            client_attribute_stack_.pop_back();
        }
        break;
    case GlOperation::PushAttrib:{
        constexpr auto supported=0x200fffffU;
        if(u(0)!=UINT32_MAX && (u(0)&~supported))error(0x501);
        else if(attributes_.size()>=16)error(0x503);
        else attributes_.push_back(capture_attributes(u(0)&supported));
        break;
    }
    case GlOperation::PopAttrib:if(attributes_.empty())error(0x504);else {const auto snapshot=std::move(attributes_.back());attributes_.pop_back();restore_attributes(snapshot);}break;
    case GlOperation::NewList:if(compiling_ || !u(0) || (u(1)!=0x1300 && u(1)!=0x1301))error(0x502);else {if(!lists_.contains(u(0)) && lists_.size()>=65536)throw std::bad_alloc{};auto& list=lists_[u(0)].commands;for(const auto& c:list)list_bytes_-=c.size();list.clear();compiling_=u(0);compile_mode_=u(1);}break;
    case GlOperation::EndList:if(!compiling_)error(0x502);else compiling_=0;break;
    case GlOperation::GenLists:if(n(0)<0)error(0x501);else if(u(0)){
        if(u(0)>65536 || lists_.size()+u(0)>65536)throw std::bad_alloc{};
        std::uint64_t candidate=next_list_;for(auto it=lists_.lower_bound(next_list_);it!=lists_.end() && it->first<candidate+u(0);++it)candidate=std::uint64_t{it->first}+1;
        if(candidate+u(0)>UINT32_MAX)throw std::bad_alloc{};const auto first=static_cast<unsigned>(candidate);next_list_=first;for(unsigned i=0;i<u(0);++i)lists_.try_emplace(next_list_++);return first;}break;
    case GlOperation::DeleteLists:if(n(1)<0)error(0x501);else for(auto it=lists_.lower_bound(u(0));it!=lists_.end() && std::uint64_t{it->first}<std::uint64_t{u(0)}+u(1);){for(const auto& c:it->second.commands)list_bytes_-=c.size();it=lists_.erase(it);}break;
    case GlOperation::CallList:if(recursion_>=64)error(0x503);else if(const auto it=lists_.find(u(0));it!=lists_.end()){
        const bool saved=replaying_;replaying_=true;++recursion_;
        try{for(const auto& c:it->second.commands){
            if(!c.draw)execute(c.op,c.args,c.data,{});
            else if(begun_)error(0x502);
            else if(!gl_conditional_discard_){
                if(c.draw->attributes && (c.args[0]==gl_patches || gl_programmable_draw_bound()))
                    gl_draw(c.op,c.args,c.data,&*c.draw->attributes,{},{},&c.draw->fixed);
                else fixed_gl_draw(c.op,c.args,c.data,c.draw->fixed);
            }
        }}catch(...){--recursion_;replaying_=saved;throw;}
        --recursion_;replaying_=saved;
        }break;
    case GlOperation::DrawArrays:case GlOperation::DrawElements:
    case GlOperation::DrawArraysInstanced:case GlOperation::DrawElementsInstanced:fixed_gl_draw(op,a,data,arrays_);break;
    case GlOperation::DispatchCompute:case GlOperation::DispatchComputeIndirect:
        gl_dispatch_compute(op,a);return 0;
    case GlOperation::BeginQuery:case GlOperation::EndQuery:case GlOperation::BeginQueryIndexed:
    case GlOperation::EndQueryIndexed:case GlOperation::QueryCounter:
    case GlOperation::BeginConditionalRender:case GlOperation::EndConditionalRender:
        return gl_query(op,a,data,output);
    case GlOperation::GetIntegerv:case GlOperation::GetFloatv:case GlOperation::GetDoublev:case GlOperation::GetBooleanv:
        return query(op,u(0),output);
    case GlOperation::ReadPixels:{
        // 保留先前的 GL 錯誤，同時讓呼叫端識別本次讀取是否可提交至客體記憶體。
        struct RestoreReadError{
            unsigned& slot;
            unsigned previous;
            ~RestoreReadError(){if(previous)slot=previous;}
        } restore{error_,std::exchange(error_,0U)};
        const auto filter=gl_convolution_color_format(u(4)) && u(4)!=0x1900?active_convolution(2):-1;
        const bool written=u(4)==gl_depth_stencil_format?read_packed_depth_stencil(a,output):
            filter>=0?convolved_read_pixels(a,output,filter):
            gl_.read_framebuffer?gl_read_pixels(a,output):read_pixels(a,output);
        return error_ || !written?0:output.size();
    }
    case GlOperation::DrawBuffer:case GlOperation::ReadBuffer:case GlOperation::DrawBuffers:
        return gl_framebuffer_control(op,a,data,output);
    case GlOperation::WaitSync:return gl_sync(op,a,output);
    case GlOperation::Flush:flush(false);break;case GlOperation::Finish:flush(true);break;
    case GlOperation::RasterPos4dv:raster_position(vector(4,true));break;
    case GlOperation::WindowPos4dv:{
        std::array<double,4> window{};
        for(unsigned i=0;i<window.size();++i)window[i]=number(data,i*sizeof(double),0x140a);
        window_raster_position(window,u(0)!=0);
        break;
    }
    case GlOperation::Bitmap:gl_bitmap(a,data);break;
    case GlOperation::Indexd:state_.current_index=d(0);break;
    case GlOperation::EdgeFlag:state_.edge_flag=u(0)!=0;break;
    case GlOperation::ClearIndex:state_.clear_index=f(0);break;
    case GlOperation::IsList:return u(0)!=0 && lists_.contains(u(0));
    case GlOperation::ListBase:state_.list_base=u(0);break;
    case GlOperation::CallLists:{
        // 名稱在執行時才加上目前清單基底；展開出的 glCallList 不另行編入清單。
        const bool saved=replaying_;replaying_=true;
        try{for(std::size_t at=0;at+4<=data.size();at+=4){std::uint32_t offset=0;std::memcpy(&offset,data.data()+at,4);const std::array<std::uint64_t,1> list{std::uint64_t{state_.list_base+offset}};execute(GlOperation::CallList,list,{},{});}}
        catch(...){replaying_=saved;throw;}replaying_=saved;break;}
    case GlOperation::LightModelfv:{
        const auto name=u(0);if(name!=0xb51 && name!=0xb52 && name!=0xb53 && name!=0x81f8){error(0x500);break;}const auto value=vector(name==0xb53?4:1);
        if(name==0xb53)state_.light_model_ambient=value;else if(name==0xb51)state_.light_model_local=value[0]!=0;else if(name==0xb52)state_.light_model_two_side=value[0]!=0;
        else if(value[0]!=0x81f9 && value[0]!=0x81fa)error(0x500);else state_.light_model_color_control=static_cast<unsigned>(value[0]);break;}
    case GlOperation::GetLightfv:case GlOperation::GetMaterialfv:{
        Vec value{};unsigned count=4;
        if(op==GlOperation::GetLightfv){if(u(0)<0x4000 || u(0)>0x4007){error(0x500);break;}const auto& light=state_.lights[u(0)-0x4000];
            switch(u(1)){case 0x1200:value=light.ambient;break;case 0x1201:value=light.diffuse;break;case 0x1202:value=light.specular;break;case 0x1203:value=light.position;break;
            case 0x1204:value=light.direction;count=3;break;case 0x1205:value[0]=light.spot[0];count=1;break;case 0x1206:value[0]=light.spot[2];count=1;break;
            case 0x1207:case 0x1208:case 0x1209:value[0]=light.attenuation[u(1)-0x1207];count=1;break;default:count=0;break;}}
        else {if(u(0)!=0x404 && u(0)!=0x405){error(0x500);break;}const auto& material=state_.materials[u(0)-0x404];
            switch(u(1)){case 0x1200:value=material.ambient;break;case 0x1201:value=material.diffuse;break;case 0x1202:value=material.specular;break;case 0x1600:value=material.emission;break;
            case 0x1601:value=material.shininess;count=1;break;case 0x1603:value=material.indexes;count=3;break;default:count=0;break;}}
        if(!count){error(0x500);break;}if(output.size()<count*4U)throw std::invalid_argument("light query bounds");std::memcpy(output.data(),value.data(),count*4U);break;}
    case GlOperation::ColorMaterial:
        if((u(0)!=0x404 && u(0)!=0x405 && u(0)!=0x408) || (u(1)!=0x1200 && u(1)!=0x1201 && u(1)!=0x1202 && u(1)!=0x1600 && u(1)!=0x1602))error(0x500);
        else {state_.color_material_face=u(0);state_.color_material_mode=u(1);track_color();}break;
    case GlOperation::CopyTexImage2D:{
        const auto dimensions=u(0)==0xde0?1U:2U;
        const std::array<std::uint64_t,13> command{gl_texture_bound,0,u(0),dimensions,
            u(1),u(2),u(5),u(6),1,u(7),u(3),u(4),gl_image_copy};
        return gl_define_texture_image(command,{});
    }
    case GlOperation::PrioritizeTextures:
        // 名稱 0 或尚未建立的貼圖依規格略過；優先權限制在 [0,1]。
        for(std::size_t at=0;at+8<=data.size();at+=8){std::uint32_t name=0;float priority=0;std::memcpy(&name,data.data()+at,4);std::memcpy(&priority,data.data()+at+4,4);
            const auto found=textures_.find(name);if(name && found!=textures_.end() && found->second.created)found->second.priority=std::clamp(priority,0.F,1.F);}break;
    case GlOperation::TexParameterfv:{
        const std::array<std::uint64_t,5> request{gl_texture_bound,0,u(0),u(1),gl_texture_float};
        return gl_texture_parameter(false,request,data,{});
    }
    default:error(0x502);break;
    }}catch(const std::invalid_argument&){error(0x501);}
    if(op==GlOperation::Color3f || op==GlOperation::Color4f || op==GlOperation::Color4fv || op==GlOperation::Color4dv)track_color();
    return 0;
}}
void metal_uploads_landed(NativeOpenGlContext& native,std::span<const std::shared_ptr<GraphicsResource>> buffers){if(auto* gl=dynamic_cast<MetalGl*>(&native))gl->uploads_landed(buffers);}
std::uint64_t metal_upload_pending(NativeOpenGlContext& native){auto* gl=dynamic_cast<MetalGl*>(&native);return gl?gl->upload_pending():0;}
void metal_upload_order(NativeOpenGlContext& native,std::uint64_t value){if(auto* gl=dynamic_cast<MetalGl*>(&native))gl->upload_order_through(value);}
void metal_fence_relay(NativeOpenGlContext& native,std::shared_ptr<std::atomic<bool>> relay,bool flush){
    if(auto* gl=dynamic_cast<MetalGl*>(&native)){gl->fence_relay(std::move(relay),flush);return;}
    native.graphics_flush(true);relay->store(true,std::memory_order_release);
}
// 命令執行緒依序處理到時間戳時才編入當下的命令緩衝；其他後端同步取樣後直接完成。
void metal_timestamp_relay(NativeOpenGlContext& native,const std::shared_ptr<GraphicsTimestampFuture>& future){
    if(auto* gl=dynamic_cast<MetalGl*>(&native)){gl->timestamp_into(future);return;}
    future->value=native.graphics_timestamp();future->done.store(true,std::memory_order_release);
}
}
bool graphics_temporal_upscale_available(){
    if(@available(macOS 13.0,*))return true;
    return false;
}
// 輸出解析度與帶抖動的動態向量由系統版本決定。
bool graphics_temporal_upscale_motion_options(){
    if(@available(macOS 27.0,*))return true;
    return false;
}
// MTLCreateSystemDefaultDevice 每個程序第一次呼叫約 50 ms；只為裝置列舉取名稱時改讀 IOKit。
// 單一 IOAccelerator 的 model 與 Metal 預設裝置的 name 相同（Apple Silicon 實測一致）；
// 多個加速器（預設裝置可能是其中任一個）或讀不到字串時回空，由呼叫端建立 Metal 裝置取得原值。
std::optional<std::pair<std::string,std::string>> metal_opengl_identity(){
    io_iterator_t iterator=IO_OBJECT_NULL;
    if(IOServiceGetMatchingServices(MACH_PORT_NULL,IOServiceMatching("IOAccelerator"),&iterator)!=KERN_SUCCESS)return std::nullopt;
    unsigned count=0;std::optional<std::string> model;
    while(const auto service=IOIteratorNext(iterator)){
        ++count;
        if(const auto value=IORegistryEntryCreateCFProperty(service,CFSTR("model"),kCFAllocatorDefault,0)){
            std::array<char,256> text{};
            if(CFGetTypeID(value)==CFStringGetTypeID() && CFStringGetCString(static_cast<CFStringRef>(value),text.data(),text.size(),kCFStringEncodingUTF8) && text[0])model=text.data();
            CFRelease(value);
        }
        IOObjectRelease(service);
    }
    IOObjectRelease(iterator);
    if(count!=1 || !model)return std::nullopt;
    return std::pair<std::string,std::string>{*model+" (Metal)","MacWin"};
}
OpenGlClientWait wait_opengl_sync(NativeOpenGlContext& native,std::uint64_t name,std::uint32_t flags,
                                 std::uint64_t timeout,std::shared_ptr<SharedWake> wake){
    if(auto* gl=dynamic_cast<MetalGl*>(&native))return gl->client_wait_sync(name,flags,timeout,std::move(wake));
    return {};
}
std::optional<AdapterClockCalibration> adapter_clock_calibration(){@autoreleasepool{
    return calibrate_metal_clock(MTLCreateSystemDefaultDevice());
}}
std::optional<std::uint32_t> adapter_multisample_mask(std::uint32_t format){@autoreleasepool{
    const auto device=MTLCreateSystemDefaultDevice();
    if(!device)return std::nullopt;
    std::uint32_t mask=0;
    for(unsigned samples=2;samples<=16;++samples)
        if(metal_samples_supported(device,format,samples))mask|=1U<<samples;
    return mask;
}}
#include "metal_kmt_queue.inc"
std::shared_ptr<NativeOpenGlContext> make_metal_opengl(void* view,std::uint32_t w,std::uint32_t h){return std::make_shared<MetalGl>(view,w,h);}
std::shared_ptr<NativeOpenGlContext> make_metal_opengl(void* view,std::uint32_t w,std::uint32_t h,unsigned window_samples){
    return std::make_shared<MetalGl>(view,w,h,window_samples);
}
static MetalGl* metal_initial_upload_context(NativeOpenGlContext& context){
    // 追蹤需保持命令的原始時序。
    if(metal_stencil_trace())return nullptr;
    auto* worker=dynamic_cast<MetalCommandThread*>(&context);
    return dynamic_cast<MetalGl*>(worker?&worker->inner():&context);
}
bool try_graphics_initial_upload(NativeOpenGlContext& context,const GraphicsView& view,
                                 std::span<const std::uint8_t> bytes,std::uint32_t row,std::uint32_t image){
    auto* metal=metal_initial_upload_context(context);
    return metal && metal->initialize_unpublished(view,bytes,row,image);
}
bool try_graphics_split_initial_upload(NativeOpenGlContext& context,const GraphicsView& view,const GuestMemory& memory,
                                      GuestAddress address,std::size_t size,std::uint32_t row){
    static const bool enabled=[] {const auto* text=std::getenv("X64ARM_D3D11_SPLIT_UPLOAD");return !text || std::string_view(text)!="0";}();
    if(!enabled || !metal_initial_upload_context(context))return false;
    return metal_initialize_split(view,memory,address,size,row);
}
std::uint32_t metal_opengl_window_sample_mask()noexcept{
    static const auto mask=[]() -> std::uint32_t {@autoreleasepool{
        const auto device=MTLCreateSystemDefaultDevice();
        // 視窗深度模板以原生 MSAA 同時儲存並解析，需支援模板解析的 GPU。
        if(!device || ![device supportsFamily:MTLGPUFamilyApple5])return 0;
        std::uint32_t result=0;
        for(unsigned count:{2U,4U,8U})if([device supportsTextureSampleCount:count])result|=1U<<count;
        return result;
    }}();
    return mask;
}
bool graphics_alternate(const char* name,bool fallback) noexcept {return MetalAlternate::instance().shared_on(name,fallback);}
std::shared_ptr<NativeOpenGlContext> make_metal_command_thread(std::shared_ptr<NativeOpenGlContext> inner,std::function<void(const std::string&)> on_error){
    return std::make_shared<MetalCommandThread>(std::move(inner),std::move(on_error));}
}
