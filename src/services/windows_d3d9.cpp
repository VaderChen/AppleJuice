#include "ansi_codepage.hpp"
#include "parallel_mapping_lock.hpp"
#include "service_symbol.hpp"
#include <span>
#include <bitset>
#include <unordered_map>
#include <source_location>
#include "x64arm/windows_services.hpp"
#include "x64arm/media_surface.hpp"
#include "graphics_frame_test_control.hpp"
#include "x64arm/d3dx_font_raster.hpp"
#include "x64arm/d3dx_sprite_sort.hpp"
#include "x64arm/gpu_memory.hpp"
#include "x64arm/graphics_index_range.hpp"
#include "d3d9_interfaces.hpp"
#include "d3d_shared_resource.hpp"
#include "guest_float_result.hpp"
#include "windows_display_identity.hpp"
#include "vidpn_ownership.hpp"
#include "d3d9_perf.hpp"
#include "d3dx9_teapot.hpp"
#include "d3dx9_progressive_mesh.hpp"
#include "d3dx9_rtpatch.hpp"
#include "d3dx9_pn_triangle.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/windows_geometry.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <cctype>
#include <cstdlib>
#include <zlib.h>
#include "d3dx9_xfile.hpp"
#include "d3dx9_xwriter.hpp"
#include "d3dx9_gutter.hpp"
#include "d3dx9_skin.hpp"
#include "d3dx9_prt_compression.hpp"
#include "d3dx9_prt_engine.hpp"
#include "d3dx9_animation.hpp"
#include "d3dx9_animation_codec.hpp"
#include "x64arm/x87_fp.hpp"
// 著色器常數的宿主路徑每次呼叫都會查，只讀一次。
static bool d3d9_trace_constants() noexcept {static const bool value=std::getenv("X64ARM_TRACE_D3D9_CONSTANTS")!=nullptr;return value;}
static bool d3d9_trace_graphics_errors() noexcept {static const bool value=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;return value;}
extern "C" {
#include "softfloat.h"
}
#include "d3dx9_xdocument.hpp"
#include "d3dx9_xsave.hpp"
#include "d3dx9_pminfo.hpp"
#include "d3dx9_hierarchy_templates.hpp"
#include "d3dx9_constants.hpp"
#include "d3dx9_texture_constants.hpp"
#include "d3dx9_effect.hpp"
#include "d3d9_shader.hpp"
#include "d3d9_validator.hpp"
#include "d3d8_shader_validation.hpp"
#include "service_callback_task.hpp"
#include "d3d9_formats.hpp"
#include "graphics_view_flags.hpp"
#include "guest_d3d9_formats.hpp"
#include "d3d9_fixed_pixel.hpp"
#include "guest_d3d9_formats_code.hpp"
#include "d3d9_constant_state.hpp"
#include "x64arm/pe_loader.hpp"
#include "d3dx_mesh.hpp"
#include "d3dx_atlas.hpp"
#include "d3dx_sh.hpp"
#include "d3dx_sh_project.hpp"
#include "native_progress_job.hpp"
#include "texture_load.hpp"
#include "x64arm/native_font_data.hpp"
#include "x64arm/windows_fonts.hpp"
#include "x64arm/raster_surface.hpp"
#include "hlsl_include.hpp"
#include "d3d9_frame_capture.hpp"
#include "d3d9_state_table.hpp"

namespace x64arm {
void d3d9_formats::initialize(GuestMemory& memory,std::map<std::uint64_t,RuntimeImage>& images,bool x86,std::uint64_t gateway,const std::array<std::uint64_t,4>& imports){
    const auto bytes=x86?std::span<const std::uint8_t>{image_x86}:std::span<const std::uint8_t>{image_x64};
    const auto base=gateway+image_offset;auto parsed=parse_pe_image(bytes,GuestAddress{base},true,memory.limit());
    if(!parsed.imports.empty() || !parsed.delay_imports.empty() || parsed.metadata.image_size>0x10000)
        throw std::logic_error("D3D9 格式常式包含外部相依或超出常駐映像範圍");
    for(const auto& [address,image]:images)if(base<address+image.size && address<base+parsed.metadata.image_size)
        throw std::logic_error("D3D9 格式常式與既有常駐映像重疊");
    auto image=parsed.runtime;image.private_code=true;image.path=u"[guest-d3d9-formats]";image.export_names.clear();image.export_ordinals.clear();
    for(const auto& [name,ordinal]:parsed.runtime.export_names)image.export_names.emplace(name,parsed.runtime.export_ordinals.at(ordinal));
    const auto cell=image.export_names.at("d3d_math_imports");
    image.export_names.erase("d3d_math_imports");
    const unsigned width=x86?4U:8U;
    const auto table_mapping=std::find_if(parsed.mappings.begin(),parsed.mappings.end(),[&](const PeMapping& m){
        return cell>=m.rva && cell-m.rva+width*imports.size()<=m.bytes.size();
    });
    if(table_mapping==parsed.mappings.end())throw std::logic_error("Direct3D 數學函式表超出資料區");
    for(unsigned i=0;i<imports.size();++i){
        if(!imports[i] || (x86 && imports[i]>UINT32_MAX))throw std::logic_error("Direct3D 數學函式入口無效");
        for(unsigned n=0;n<width;++n)table_mapping->bytes[cell-table_mapping->rva+i*width+n]=static_cast<std::uint8_t>(imports[i]>>(8*n));
    }
    for(auto& mapping:parsed.mappings)mapping.permissions=(mapping.permissions&permission(Access::Execute))?read_execute:permission(Access::Read);
    map_pe_image(memory,parsed);images.emplace(base,std::move(image));
}
namespace {
using namespace d3d9_abi;
constexpr std::uint32_t invalid=0x8876086cU, unavailable=0x8876086aU, out_of_memory=0x8007000eU, no_interface=0x80004002U;
struct Failure {std::uint32_t value;std::source_location where=std::source_location::current();};
void require(bool value,std::uint32_t error=invalid,const std::source_location where=std::source_location::current()){if(!value)throw Failure{error,where};}
using Matrix=std::array<float,16>;
using Vector=std::array<float,4>;
Matrix identity(){Matrix value{};value[0]=value[5]=value[10]=value[15]=1;return value;}
Vector transform(Vector value,const Matrix& matrix){Vector output{};for(unsigned c=0;c<4;++c)for(unsigned r=0;r<4;++r)output[c]+=value[r]*matrix[r*4+c];return output;}
std::uint32_t bits(float value){return std::bit_cast<std::uint32_t>(value);}
float real(std::uint32_t value){return std::bit_cast<float>(value);}
Vector color(std::uint32_t value){return {float((value>>16)&255)/255,float((value>>8)&255)/255,float(value&255)/255,float(value>>24)/255};}
std::uint32_t word(std::span<const std::uint8_t> data,std::size_t at){std::uint32_t value{};std::memcpy(&value,data.data()+at,4);return value;}
void put(std::span<std::uint8_t> data,std::size_t at,std::uint32_t value){std::memcpy(data.data()+at,&value,4);}
bool color_format(std::uint32_t value){return d9_color(value);}
bool render_color_format(unsigned value){return d9_render_color(value);}
unsigned depth_format(unsigned value){return d9_depth_format(value);}

#include "dxfile_legacy_vtables.inc"
std::span<const WindowsServiceDescriptor> methods(Kind kind,bool ex=false){if(ex){if(kind==Kind::Factory)return factoryExMethods;if(kind==Kind::Device)return deviceExMethods;if(kind==Kind::SwapChain)return swapChainExMethods;}switch(kind){case Kind::LegacyXFactory:case Kind::LegacyXFile:case Kind::LegacyXEnum:case Kind::LegacyXSave:case Kind::LegacyXData:case Kind::LegacyXReference:return legacy_x_tables[legacy_x_index(kind)];case Kind::PMesh:return progressiveMeshMethods;case Kind::SPMesh:return simplificationMeshMethods;case Kind::PatchMesh:return patchMeshMethods;case Kind::ShaderValidator:return shaderValidatorMethods;case Kind::Query:return queryMethods;case Kind::PRTEngine:return prtEngineMethods;case Kind::RenderToEnvMap:return renderEnvMethods;case Kind::PRTComp:return prtCompMethods;case Kind::AnimSet:return animationSetMethods;case Kind::CompressedSet:return compressedSetMethods;case Kind::AnimController:return animationControllerMethods;case Kind::Skin:return skinMethods;case Kind::Gutter:return gutterMethods;case Kind::XSave:return fileSaveMethods;case Kind::XSaveData:return fileSaveDataMethods;case Kind::XFile:return fileMethods;case Kind::XEnum:return fileEnumMethods;case Kind::XData:return fileDataMethods;case Kind::RenderToSurface:return renderToSurfaceMethods;case Kind::Effect:return effectMethods;case Kind::EffectPool:return effectPoolMethods;case Kind::StateBlock:return stateBlockMethods;case Kind::Sprite:return spriteMethods;case Kind::Line:return lineMethods;case Kind::EffectCompiler:return effectCompilerMethods;case Kind::Font:return fontMethods;case Kind::TextureShader:return textureShaderMethods;case Kind::ConstantTable:return constantTableMethods;case Kind::VertexShader:return vertexShaderMethods;case Kind::PixelShader:return pixelShaderMethods;case Kind::VertexDeclaration:return vertexDeclarationMethods;case Kind::PRT:return prtMethods;case Kind::Mesh:return meshMethods;case Kind::Blob:return blobMethods;case Kind::MatrixStack:return matrixStackMethods;case Kind::Factory:return factoryMethods;case Kind::Device:return deviceMethods;case Kind::Surface:return surfaceMethods;case Kind::Texture:return textureMethods;case Kind::CubeTexture:return cubeTextureMethods;case Kind::VolumeTexture:return volumeTextureMethods;case Kind::Volume:return volumeMethods;case Kind::VertexBuffer:return vertexBufferMethods;case Kind::IndexBuffer:return indexBufferMethods;case Kind::SwapChain:return swapChainMethods;}return {};}
Guid iid(Kind kind){switch(kind){
case Kind::LegacyXFactory:case Kind::LegacyXFile:case Kind::LegacyXEnum:case Kind::LegacyXSave:case Kind::LegacyXData:case Kind::LegacyXReference:return legacy_x_iids[legacy_x_index(kind)];
case Kind::ShaderValidator:return unknown;
case Kind::Query:return {0x60,0x14,0x77,0xd9,0x95,0xa6,0x26,0x4f,0xbb,0xd3,0x27,0xb8,0x40,0xb5,0x41,0xcc};
case Kind::MatrixStack:return {0xa7,0x5b,0x88,0xc7,0x90,0xf9,0xe7,0x4f,0x92,0x2d,0x85,0x15,0xe4,0x77,0xdd,0x85}; // IID_ID3DXMatrixStack
case Kind::AnimSet:return {0x3a,0x8e,0x4e,0xfa,0x86,0x97,0x7d,0x40,0x8b,0x4c,0x59,0x95,0x89,0x37,0x64,0xaf};
case Kind::CompressedSet:return {0x0d,0x48,0xc2,0x6c,0x08,0x38,0x39,0x47,0x9f,0x88,0xde,0x49,0xfa,0xcd,0x8d,0x4c};
case Kind::RenderToEnvMap:return {0x4b,0x1b,0x3f,0x31,0xb0,0xc7,0xa2,0x4f,0x9d,0x9d,0x8d,0x38,0x0b,0x64,0x38,0x5e};case Kind::PRTEngine:return {0x78,0x42,0x3a,0x68,0x5f,0xcd,0x24,0x4d,0x90,0xad,0xc4,0xe1,0xb6,0x85,0x5d,0x53};case Kind::PRTComp:return {0x65,0xd4,0x58,0xa7,0x8d,0xfe,0xad,0x45,0x9c,0xf0,0xd0,0x1e,0x56,0x26,0x6a,0x07};case Kind::AnimController:return {0xec,0x48,0x89,0xac,0x6d,0xf8,0xe2,0x43,0x96,0xde,0x31,0xfc,0x35,0xf9,0x6d,0x9e};case Kind::Skin:return {0x40,0xa5,0xea,0x11,0xa6,0xf9,0x49,0x4d,0xae,0x6a,0xe1,0x92,0x21,0xf7,0x0c,0xc4};case Kind::Gutter:return {0xec,0x01,0x8f,0x83,0x29,0x97,0x27,0x45,0xaa,0xdb,0xdf,0x70,0xad,0xe7,0xfe,0xa9};case Kind::XFile:case Kind::XSave:case Kind::XSaveData:case Kind::XEnum:case Kind::XData:return {static_cast<std::uint8_t>(kind==Kind::XFile?0xf9:kind==Kind::XSave?0xfa:kind==Kind::XSaveData?0xfb:kind==Kind::XEnum?0xfc:0xfd),0x8c,0xf0,0xce,0x4f,0x7b,0x29,0x44,0x96,0x24,0x2a,0x69,0x0a,0x93,0x32,0x01};case Kind::RenderToSurface:return {0x46,0xf3,0x85,0x69,0x3d,0x2c,0xb3,0x43,0xbe,0x8b,0xda,0xae,0x8a,0x03,0xd8,0x94};case Kind::Effect:return {0xb3,0xb4,0xce,0xf6,0x4c,0x4e,0xdd,0x40,0xb8,0x83,0x8d,0x8d,0xe5,0xea,0x0c,0xd5};case Kind::EffectPool:return {0x04,0xab,0x37,0x95,0x50,0x32,0x2e,0x41,0x82,0x13,0xfc,0xd2,0xf8,0x67,0x79,0x33};case Kind::StateBlock:return {0xe5,0x4f,0x7c,0xb0,0x0d,0x31,0xa8,0x4b,0xa2,0x3c,0x4f,0x0f,0x20,0x6f,0x21,0x8b};case Kind::Line:return {0x7f,0xba,0x79,0xd3,0x42,0x90,0xc4,0x4a,0x9f,0x5e,0x58,0x19,0x2a,0x4c,0x6b,0xd8}; // IID_ID3DXLine
case Kind::EffectCompiler:return {0x49,0xa9,0xb8,0x51,0x31,0x1a,0xe6,0x47,0xbe,0xa0,0x4b,0x30,0xdb,0x53,0xf1,0xe0}; // IID_ID3DXEffectCompiler
case Kind::Sprite:return {0x2d,0x76,0x0b,0xba,0x28,0x7d,0xec,0x43,0xb9,0xdc,0x2f,0x84,0x44,0x3b,0x06,0x14};case Kind::Font:return {0x70,0xbb,0x9d,0xd7,0x21,0x5f,0x36,0x4d,0xbb,0xc2,0xff,0x52,0x5c,0x21,0x3c,0xdc};case Kind::Factory:return iidFactory;case Kind::Device:return iidDevice;case Kind::Surface:return iidSurface;case Kind::Texture:return iidTexture;case Kind::CubeTexture:return iidCubeTexture;case Kind::VolumeTexture:return iidVolumeTexture;case Kind::Volume:return iidVolume;case Kind::VertexBuffer:return iidVertexBuffer;case Kind::IndexBuffer:return iidIndexBuffer;case Kind::SwapChain:return iidSwapChain;case Kind::VertexShader:return {0x7e,0x55,0xc5,0xef,0x65,0x62,0x13,0x46,0x8a,0x94,0x43,0x85,0x78,0x89,0xeb,0x36};case Kind::PixelShader:return {0xdc,0xdb,0x3b,0x6d,0x2,0x5b,0x15,0x44,0xb8,0x52,0xce,0x5e,0x8b,0xcc,0xb2,0x89};case Kind::VertexDeclaration:return {0x9c,0xc5,0x13,0xdd,0xfa,0x36,0x98,0x40,0xa8,0xfb,0xc7,0xed,0x39,0xdc,0x85,0x46};case Kind::TextureShader:return {0xf8,0x67,0x3d,0x3e,0x7a,0xaa,0x5d,0x40,0xa8,0x57,0xba,0x01,0xd4,0x75,0x84,0x26};case Kind::PMesh:return {0x9a,0x76,0x75,0x88,0x79,0xd5,0x88,0x40,0xaa,0xeb,0x53,0x4d,0x1a,0xd8,0x4e,0x96};case Kind::SPMesh:return {0xc7,0xa4,0x7e,0x66,0xcd,0xf1,0x86,0x43,0xb5,0x23,0x7c,0x02,0x90,0xb8,0x3c,0xc5};case Kind::PatchMesh:return {0x22,0xcc,0xe6,0x3c,0xf2,0xdb,0xf4,0x44,0x89,0x4d,0xf9,0xc3,0x4a,0x33,0x71,0x39};case Kind::ConstantTable:case Kind::Mesh:case Kind::Blob:case Kind::PRT:return {};}return {};}
bool texture_kind(Kind kind){return kind==Kind::Texture || kind==Kind::CubeTexture || kind==Kind::VolumeTexture;}
bool resource(Kind kind){return kind==Kind::Surface || kind==Kind::Volume || texture_kind(kind) || kind==Kind::VertexBuffer || kind==Kind::IndexBuffer || kind==Kind::VertexShader || kind==Kind::PixelShader || kind==Kind::VertexDeclaration;}
bool resource_interface(Kind kind){return kind==Kind::Surface || texture_kind(kind) || kind==Kind::VertexBuffer || kind==Kind::IndexBuffer;}
constexpr Guid resource_iid{0x5d,0xc0,0xee,0x05,0x7d,0x8f,0x62,0x43,0xb9,0x99,0xd1,0xba,0xf3,0x57,0xc7,0x04};
constexpr Guid base_texture_iid{0x7e,0xa8,0x0c,0x58,0x3c,0x1d,0x54,0x4d,0x99,0x1d,0xb7,0xd3,0xe3,0xc2,0x98,0xce};
bool supports(Kind kind,const Guid& requested,bool ex=false){if(ex && ((kind==Kind::Factory && requested==iidFactoryEx) || (kind==Kind::Device && requested==iidDeviceEx) || (kind==Kind::SwapChain && requested==iidSwapChainEx)))return true;return requested==unknown || requested==iid(kind) || (resource_interface(kind) && requested==resource_iid) || (texture_kind(kind) && requested==base_texture_iid);}
#include "d3d8_interfaces.inc"
struct SpriteItem {std::uint64_t texture{};std::array<Vector,6> positions{};std::array<std::array<float,2>,6> uv{};std::uint32_t color{};bool retained{};};
struct D3DLight {std::uint32_t type{3};Vector diffuse{1,1,1,0},specular{},ambient{};std::array<float,3> position{},direction{0,0,1};float range{},falloff{},attenuation0{},attenuation1{},attenuation2{},theta{},phi{};};
static_assert(sizeof(D3DLight)==104);
// 重設 D3D9 可程式化繪製會填寫的 GraphicsDraw 欄位（VS／PS 兩個階段、前 32 個資源與全部取樣器、頂點槽 0～15 與 31、
// 目標、深度、狀態位元組與繪製參數），其餘欄位 D3D9 從不寫入、維持預設值。放開全部參照，資源不因重用而延長存活。
void reset_d3d9_draw(GraphicsDraw& d){
    for(unsigned s=0;s<2;++s){auto& stage=d.stages.edit(s);stage.shader.reset();for(auto& c:stage.constants)c.reset();stage.constant_offsets.fill(0);
        for(unsigned i=0;i<32;++i)stage.resources.clear(i);for(auto& sampler:stage.samplers)sampler.reset();}
    d.layout.clear();for(unsigned i=0;i<16;++i)d.vertices[i]={};d.vertices[31]={};d.indices.reset();d.index_format=42;d.index_offset=0;d.topology=4;
    for(auto& target:d.targets)target={};d.depth={};d.viewports.clear();d.scissors.clear();d.blend.clear();d.depth_state.clear();d.raster.clear();
    d.blend_factor={1,1,1,1};d.sample_mask=UINT32_MAX;d.stencil_reference=0;d.count=0;d.start=0;d.instances=1;d.start_instance=0;d.base_vertex=0;
    d.alpha_function=0;d.alpha_reference=0;d.indexed=false;d.visibility.reset();d.visibility_offset=0;
}
std::atomic<std::uint64_t> d3d9_profile_frame_draw_ns{}; // 診斷（X64ARM_TRACE_D3D9_DRAW_PROFILE）：本幀繪製服務累計時間。
unsigned texture_slot(unsigned slot){require(slot<16 || (slot>=257 && slot<=260));return slot<16?slot:slot-241;}
struct D3DStream {std::uint64_t buffer{};unsigned offset{},stride{};};
struct QuerySlot {std::shared_ptr<GraphicsResource> buffer;std::uint32_t offset{};};
// 不帶裝置狀態表的物件（頂點宣告等）：Object 的取樣器／階段／變換／render 預設表只有裝置會用，
// 建構一次要建立數十個暫時表與數百筆節點（SetFVF 每次新建內部宣告，三國志 XI 每幀十多次）。
struct LightObject {};
struct PatchMeshState {
    unsigned type{}, degree{}, basis{}, controls{};
    std::array<unsigned,5> displacement{1,1,0,1,0};
    std::vector<unsigned> neighbors;
    bool optimized{};
    std::array<float,4> cached_factors{};
    std::shared_ptr<const rtpatch::Topology> cached_topology;
    std::uint64_t vb_generation{}, ib_generation{};
    float tolerance{};
};
struct Object {
    std::shared_ptr<PatchMeshState> patch;

    Object()=default;
    explicit Object(LightObject):sampler{},stage{},transforms{},render{} {}
    std::shared_ptr<d3d9_validator::Shader> validator;
    std::shared_ptr<D3D9FrameCapture> frame_capture;
    unsigned query_type{};bool query_active{},query_issued{};
    std::shared_ptr<const std::atomic<bool>> query_fence;
    std::shared_ptr<const GraphicsTimestampFuture> query_timestamp,query_begin;
    std::vector<QuerySlot> query_slots;std::vector<std::weak_ptr<Object>> active_queries;
    std::shared_ptr<GraphicsResource> visibility_pool;std::uint32_t visibility_cursor{};
    std::shared_ptr<d3dx_animation::Set> animation_set;
    std::shared_ptr<d3dx_animation::Controller> animation_controller;
    std::shared_ptr<mesh_simplify::ProgressiveMesh> progressive;
    std::shared_ptr<d3dx_skin::Info> skin;
    std::shared_ptr<d3dx_gutter::Map> gutter;
    std::array<std::uint64_t,4> render_targets{};std::uint64_t depth_target{},depth_back{};
    std::shared_ptr<d3d9_xfile::Templates> x_templates;
    std::shared_ptr<d3d9_xfile::Document> x_document;unsigned x_index{};std::string x_save_path;
    std::shared_ptr<d3d9_xfile::PayloadMembers> x_members;
    std::shared_ptr<std::set<std::string>> x_saved_templates;
    std::size_t x_cursor{};
    GraphicsView native_view;unsigned multisample{};bool lockable{};
    std::shared_ptr<GraphicsResource> cached_resource;
    std::vector<std::vector<std::uint8_t>> cached_pixels;
    // CreateVertexBuffer／CreateIndexBuffer 的緩衝（shadow_buffer）：客體映射常駐，只在首次 Lock 寫入整份內容；Unlock 只回寫
    // 鎖定的範圍並遞增 content_generation。下一次繪製依累積的上傳範圍更新 GPU 緩衝：全部是 NOOVERWRITE 時直接寫入原緩衝
    // （客體保證不改寫 GPU 使用中的範圍），DISCARD 或一般鎖改建新緩衝，與驅動的緩衝更名一致。
    std::uint64_t lock_shadow{},content_generation{},cached_generation{};
    // 表面：常駐鎖定緩衝的內容與表面一致（最後一次寫入來自解鎖）；其他途徑寫入表面後清除，下次鎖定再同步。
    bool shadow_synced{};
    std::uint32_t dirty_begin{UINT32_MAX},dirty_end{},upload_begin{UINT32_MAX},upload_end{};
    bool shadow_buffer{},upload_rename{};
    bool texture_pixels_dirty{true};
    std::array<std::uint64_t,8> helper_refs{};
    Kind kind{};std::uint64_t root{},parent{},back{},window{},focus{},mapped{},draws{},frames{},texture{},vertex_buffer{},index_buffer{},chain{},creator{};
    std::uint32_t device_type{1},references{1},width{},height{},depth{1},format{22},pool{2},flags{},lock_flags{},fvf{},priority{},bound{},usage{},stream_offset{},stream_stride{},lock_count{},latency{3};
    bool ex{},implicit{},scene{},auto_depth{},lock_writable{},software_vertex{};
    bool legacy8{}; // d3d8.dll 建立的物件：D3D8 vtable 與 IID（d3d8_interfaces.inc）
    std::shared_ptr<D3D8Device> legacy8_state; // 裝置的 D3D8 著色器／狀態區塊 handle（狀態區塊錄製副本共用）
    // D3D8 SetIndices 的 BaseVertexIndex：屬於索引緩衝狀態，錄製副本與狀態區塊各有一份，隨綁定類別 (4,5) 擷取與套用。
    std::uint32_t legacy8_base_vertex{};
    // CreateAdditionalSwapChain 的交換鏈：native 是綁定目標視窗的呈現內容，present_staging 是其中的暫存貼圖，
    // present_resolve 是多重取樣後緩衝在裝置內容中的解析目標。
    std::shared_ptr<GraphicsResource> present_staging;GraphicsView present_resolve;
    // GetFrontBufferData 第一次呼叫後，每次呈現另存的前緩衝影像（裝置內容中的 BGRA8）。
    GraphicsView front_capture;
    // SetConvolutionMonoKernel 的單色可分離核心：先 convolution_width 個列權重，再接行權重。
    std::vector<float> convolution_kernel;std::uint32_t convolution_width{};
    bool fullscreen{};std::uint32_t windowed_style{},windowed_ex_style{};
    std::optional<std::array<std::uint16_t,768>> gamma_ramp; // 裝置最後一次 SetGammaRamp 的 D3DGAMMARAMP
    std::array<std::int32_t,4> windowed_rect{};std::optional<std::array<std::uint32_t,4>> windowed_insets;
    std::vector<std::uint64_t> swap_buffers;GraphicsView flip_front;
    std::optional<GuiDisplayMode> presentation_mode;
    // 裝置：GDI 對話方塊模式、硬體游標（SetCursorProperties 的圖像與 ShowCursor 狀態）、調色盤、裁切狀態與 N-patch 段數。
    bool dialog_box_mode{},cursor_visible{};std::optional<GuiIcon> cursor_icon;std::map<std::uint32_t,std::vector<std::uint8_t>> palettes;
    std::uint32_t current_palette{0xffff},npatch_segments{};std::array<std::uint32_t,2> clip_status{};
    std::array<std::uint64_t,19> extra_textures{};
    std::array<D3DStream,15> extra_streams{};
    std::array<unsigned,16> stream_frequency=[](){std::array<unsigned,16> v;v.fill(1);return v;}();
    std::array<std::uint64_t,2> shaders{};std::uint64_t vertex_declaration{};
    // SetFVF 建立過的宣告物件（FVF、物件），裝置以一次綁定計數保留，換回同一 FVF 時重用（見 SetFVF）。
    std::vector<std::pair<std::uint32_t,std::uint64_t>> fvf_declarations;
    std::vector<std::uint64_t> subresources;unsigned levels{1},lod{};
    std::map<Guid,std::pair<std::vector<std::uint8_t>,std::uint64_t>> private_data;
    std::shared_ptr<fx9::Runtime> effect;std::shared_ptr<fx9::Pool> effect_pool;
    std::shared_ptr<Object> saved,recording;
    // 可程式化繪製重用的描述（GraphicsDraw 約 62 KB，含 6 個階段的數百個參照）：每次繪製結束只重設 D3D9 會填的欄位。
    std::shared_ptr<GraphicsDraw> draw_reuse;
    // 繪製描述池：填好的描述直接交給後端（graphics_draw_shared），命令執行緒用完放開參照後再重用，不必每次複製整份描述。
    // 呈現時把已放開的描述重設，資源不因留在池內而延長存活。X64ARM_D3D9_DRAW_POOL=0 改回單一描述＋後端複製。
    // draw_pool_clean：該格已在呈現時重設、之後沒再用過（取用時不必再重設一次；描述約 62 KB，重設一次約數微秒）。
    std::vector<std::shared_ptr<GraphicsDraw>> draw_pool;std::size_t draw_pool_cursor{};std::vector<std::uint8_t> draw_pool_clean;
    std::set<std::pair<unsigned,unsigned>> state_mask;
    std::vector<SpriteItem> sprites;Matrix sprite_transform=identity(),sprite_world=identity(),sprite_view=identity();bool sprite_rh{};
    // ID3DXLine：預設實線（圖樣全 1、比例 1）、寬 1、不反鋸齒、非 GL 線段。
    float line_width=1,line_pattern_scale=1;std::uint32_t line_pattern=UINT32_MAX;bool line_antialias{},line_gl{};
    // ID3DXEffectCompiler：保留原始碼、巨集與來源名稱以便依新旗標重新編譯；函式清單取自前置處理後的原始碼。
    std::vector<std::uint8_t> fx_source;std::string fx_source_name;std::vector<std::pair<std::string,std::string>> fx_macros;std::vector<std::string> fx_functions;std::map<std::uint64_t,unsigned> fx_function_handles;std::set<unsigned> fx_literals;
    std::uint64_t font_handle{},font_dc{};std::map<std::string,std::uint64_t> font_textures;std::map<unsigned,std::array<int,4>> font_bounds;
    D3dxFontDrawCache font_draw_cache;
    std::shared_ptr<d3dx_prt::Engine> prt_engine;
    std::shared_ptr<d3dx_prt::Compressed> compressed_prt;
    std::shared_ptr<d3dx9::Constants> constant_table;
    std::shared_ptr<d3dx9::Preshader> texture_shader;
    std::shared_ptr<GraphicsShader> shader;
    std::map<std::string,std::shared_ptr<GraphicsShader>> fixed_shaders;
    // 固定像素管線依精簡狀態鍵快取（d3d9_fixed::pixel_key），命中時不重建 HLSL；頂點著色器的輸出語意在第一次使用時掃描並保存。
    std::map<std::vector<std::uint32_t>,std::shared_ptr<GraphicsShader>> fixed_pixel_shaders;
    std::vector<std::array<std::uint32_t,2>> legacy_outputs;bool legacy_outputs_ready{};
    D3D9ConstantState constants;
    // 裝置：每組（階段×暫存器集）上次繪製的常數內容與其 GPU 緩衝；內容相同就沿用，不必每次繪製新建並上傳。
    std::array<std::array<std::shared_ptr<GraphicsResource>,3>,2> constant_resources{};std::array<std::array<std::vector<std::uint8_t>,3>,2> constant_values{};std::array<std::array<std::vector<std::uint8_t>,3>,2> constant_scratch{};std::array<std::pair<std::vector<std::uint8_t>,std::shared_ptr<GraphicsSampler>>,20> sampler_cache{};
    // 固定頂點／像素管線的常數緩衝：內容與上次繪製相同就沿用（[0] 頂點、[1] 像素）。
    std::array<std::shared_ptr<GraphicsResource>,2> fixed_constant_resources{};std::array<std::vector<std::uint8_t>,2> fixed_constant_values{};
    std::shared_ptr<GpuMemoryReservation> storage;
    std::shared_ptr<NativeOpenGlContext> native;
    std::vector<std::uint8_t> presentation,pixels;
    std::vector<std::array<std::uint32_t,5>> attributes;
    std::array<std::uint32_t,6> viewport{};
    std::array<std::int32_t,4> scissor{};
    std::array<float,17> material{1,1,1,1,1,1,1,1};
    std::map<unsigned,D3DLight> lights;std::map<unsigned,bool> light_enabled;
    D3D9StateTable<640> sampler=[](){D3D9StateTable<640> result;for(unsigned slot=0;slot<20;++slot)for(auto [key,value]:std::map<unsigned,unsigned>{{1,1},{2,1},{3,1},{4,0},{5,1},{6,1},{7,0},{8,0},{9,0},{10,1},{11,0},{12,0},{13,256}})result[slot*32+key]=value;return result;}();
    std::map<std::uint32_t,std::uint32_t> stage=d3d9_fixed::default_stage_states();
    std::map<std::uint32_t,Matrix> transforms{{2,identity()},{3,identity()},{256,identity()}};
    D3D9StateTable<256> render{{16,1},{34,0},{35,0},{36,0},{37,0x3f800000},{38,0x3f800000},{140,0},{154,0x3f800000},{155,0x3f800000},{156,0},{157,0},{158,0x3f800000},{159,0},{160,0},{163,0},{165,0},{166,0x42800000},{170,0},{172,3},{173,1},{175,0},{178,0x3f800000},{179,0x3f800000},{180,0},{181,0},{182,0x3f800000},{183,0},{184,0},{190,15},{191,15},{192,15},{193,0xffffffff},{195,0},{198,0},{199,0},{200,0},{201,0},{202,0},{203,0},{204,0},{205,0},{48,0},{60,0xffffffff},{128,0},{129,0},{130,0},{131,0},{132,0},{133,0},{134,0},{135,0},{136,1},{152,0},{176,0},{7,0},{8,3},{9,2},{14,1},{15,0},{24,0},{25,8},{26,0},{19,2},{20,1},{22,3},{23,4},{27,0},{28,0},{29,0},{52,0},{53,1},{54,1},{55,1},{56,8},{57,0},{58,0xffffffff},{59,0xffffffff},{185,0},{186,1},{187,1},{188,1},{189,8},{137,1},{139,0},{141,1},{142,1},{143,0},{145,1},{146,2},{147,0},{148,0},{151,0},{167,0},{168,15},{171,1},{174,0},{194,0},{206,0},{207,2},{208,1},{209,1},{161,1},{162,0xffffffff}};
};
Object& fullscreen_fields(Object& device){return device;} // 見 graphics_fullscreen_window.inc
// 共用 D3D9 → D3D11 sampler 描述，固定與可程式化管線使用相同 LOD 契約。
// shadow：取樣陰影深度紋理（D16／D24X8／D24S8）時改為比較取樣器，比較函式 LESS_EQUAL（驅動硬體陰影貼圖的行為）。
std::vector<std::uint8_t> sampler_desc(const Object& device,unsigned slot,unsigned lod,unsigned levels,bool shadow=false){
    const auto state=[&](unsigned key){return device.sampler.at(slot*32+key);};std::vector<std::uint8_t> data(52);
    put(data,0,(state(6)>=2?0x10U:0U)|(state(5)>=2?4U:0U)|(state(7)==2?1U:0U)|((state(6)==3 || state(5)==3)?0x40U:0U)|(shadow?0x80U:0U));
    put(data,4,state(1));put(data,8,state(2));put(data,12,state(3));put(data,16,state(8));put(data,20,state(10));put(data,24,shadow?4U:1U);
    // D3DSAMP_BORDERCOLOR 是 D3DCOLOR（ARGB）；D3DTADDRESS_BORDER（4）與 MIRRORONCE（5）的編號與後端取樣器描述相同。
    const auto border=state(4);for(unsigned c=0;c<4;++c)put(data,28+c*4,bits(static_cast<float>((border>>(c==3?24:16-8*c))&255U)/255.F));
    const auto first=std::min(levels-1,std::max(lod,state(9)))-lod;put(data,44,bits(static_cast<float>(first)));
    put(data,48,bits(static_cast<float>(state(7)?levels-lod-1:first)));return data;
}
unsigned srgb_view_format(unsigned format,bool srgb){if(!srgb)return format;switch(format){case 28:return 29;case 87:return 91;case 88:return 93;case 71:return 72;case 74:return 75;case 77:return 78;default:return format;}}
std::uint64_t call(Object& device,GlOperation op,std::initializer_list<std::uint64_t> args={},std::span<const std::uint8_t> input={},std::span<std::uint8_t> output={}){
    return device.native->execute(op,std::span(args.begin(),args.size()),input,output);
}
#include "d3d9_lighting.hpp"
void toggle(Object& device,std::uint32_t capability,bool enabled){call(device,enabled?GlOperation::Enable:GlOperation::Disable,{capability});}
void check_gpu(Object& device){require(!call(device,GlOperation::GetError),unavailable);}
void caps(GuestMemory& memory,std::uint64_t address){
    // SM3 共用 bytecode→Metal、16 組頂點串流、像素與頂點紋理階段。
    std::array<std::uint32_t,76> values{};
    values[0]=1;values[3]=0x20000000;values[5]=0x80000001U;values[7]=0x90400;values[8]=0x220970|0x80|0x4000;values[9]=0x1000000|0x6000000;
    values[15]=0x14805;values[16]=values[17]=0x07000700;values[19]=0x17;values[22]=values[23]=16384;values[25]=2048;values[26]=16384;values[27]=16;values[28]=bits(1.e10F);values[35]=1;values[36]=15;values[37]=values[38]=1;
    values[10]=255;values[11]=values[12]=0x7ff|0x2000;values[14]=8;values[34]=0x1ff;
    values[39]=0x18;values[40]=8;values[42]=4;values[43]=255;values[44]=bits(1);values[45]=349525;values[46]=1048575;values[47]=16;values[48]=256;values[58]=1;values[60]=4;
    values[49]=0xfffe0300U;values[50]=256;values[51]=0xffff0300U;values[52]=bits(8);values[53]=0x41;values[62]=1;values[63]=24;values[64]=32;values[65]=4;
    values[66]=0x1f;values[67]=24;values[68]=32;values[69]=4;values[70]=512;values[71]=0x03000300;values[72]=65535;values[73]=65535;values[74]=512;values[75]=512;
    // 已有實際路徑的能力：Alpha test 支援全部 8 種比較（D3DPCMPCAPS_*，與 ZCmpCaps 相同）；線段沿用三角形管線的貼圖、深度測試、
    // 混色與 alpha test（D3DLINECAPS_TEXTURE／ZTEST／BLEND／ALPHACMP）；StretchRect 支援點與線性縮放濾波；
    // Caps3 的 ALPHA_FULLSCREEN_FLIP_OR_DISCARD、COPY_TO_VIDMEM、COPY_TO_SYSTEMMEM。原本為 0，DXUT 式列舉的遊戲（三國志 XI）判定 HAL 不可用。
    values[13]=0xff;values[21]=0x0f;values[61]=0x03000300;values[4]=0x320;
    // Caps 的 D3DCAPS_READ_SCANLINE（GetRasterStatus 有實作）、彩色硬體游標（SetCursorProperties）；DevCaps 補上實際硬體驅動
    // 普遍回報的記憶體／DrawPrimitives2／PUREDEVICE 等旗標（含原有的 HWTRANSFORMANDLIGHT、HWRASTERIZATION、DRAWPRIMTLVERTEX）；
    // 防護帶、固定管線的 8 個使用者剪裁面，以及 CreateVertexDeclaration 接受的全部 DECLTYPE（D3DDTCAPS_UBYTE4～FLOAT16_4）。
    values[2]=0x20000;values[6]=1;values[7]=0x1bbef0;
    // 取樣器的 mip 點／線性過濾已實作（GL 縮小過濾對應 Metal mipFilter）：TextureFilterCaps／CubeTextureFilterCaps 補上 MIPFPOINT、MIPFLINEAR。
    values[16]=values[17]=0x07030700;
    // 固定像素管線（d3d9_fixed_pixel.hpp）：8 個混合階段與同時取樣的紋理、PREMODULATE 以外的全部 D3DTOP（含 bump 環境貼圖、
    // DOTPRODUCT3、MULTIPLYADD、LERP）；D3DTA_TEMP（TSSARGTEMP）、D3DTSS_CONSTANT（PERSTAGECONSTANT），以及 ZWRITEENABLE 的深度寫入遮罩（MASKZ）。
    values[36]=0x03feffffU;values[37]=values[38]=8;values[8]|=0x2U|0x400U|0x8000U;
    // 頂點霧（固定頂點管線與頂點著色器的 oFog）：RasterCaps 的 D3DPRASTERCAPS_FOGVERTEX。表格霧在「頂點著色器＋FOGTABLEMODE」仍缺逐像素深度，暫不回報 FOGTABLE。
    values[9]|=0x80U;
    values[29]=values[30]=bits(-1.e8F);values[31]=values[32]=bits(1.e8F);values[41]=8;values[59]=0x3ff;
    memory.write(GuestAddress{address},std::span(reinterpret_cast<const std::uint8_t*>(values.data()),sizeof(values)));
}
}
struct D3DXAtlasOperation {
    std::shared_ptr<d3dx_atlas::SignalSample> sample;
    std::uint64_t signal_callback{},signal_context{},sample_buffer{};
    std::optional<std::uint32_t> callback_result;
    WindowsServiceDescriptor service{};std::uint64_t id{},thread{},stack{},callback{},context{};
    std::shared_ptr<Object> mesh;
    std::vector<std::uint8_t> vertices,attributes,declaration;
    unsigned stride{},flags{},texture_index{};
    std::shared_ptr<d3dx_atlas::Result> output;
    std::unique_ptr<NativeProgressJob> worker;
};
struct D3DXMeshStreamOperation {
    WindowsServiceDescriptor service{};
    std::uint64_t thread{},stack{},buffer{};
    std::vector<std::uint8_t> bytes;
    std::size_t offset{};
    unsigned requested{},hr{};
    bool returned{},eof{};
};
struct D3DXHierarchyOperation {
    struct Frame {const d3d9_xfile::Frame* source{};unsigned parent{UINT32_MAX};std::uint64_t address{},last_child{},last_mesh{};};
    WindowsServiceDescriptor service{};std::uint64_t id{},thread{},stack{},pending_output{},last_root{};
    std::shared_ptr<d3d9_xfile::Document> pm_document;std::map<std::size_t,unsigned> pm_nodes;
    std::shared_ptr<d3d9_xfile::Hierarchy> source;std::vector<Frame> frames;std::vector<std::pair<unsigned,unsigned>> meshes;
    std::vector<std::uint64_t> temporaries,owned,containers;std::vector<GuestCallback> cleanup,save_callbacks;
    unsigned phase{},index{},callback_result{},failure{};bool awaiting{},returned{};
};
struct D3DXFillOperation {
    WindowsServiceDescriptor service{};std::uint64_t id{},thread{},stack{},temporary{};
    unsigned subresource{},index{},batch{};bool returned{};std::vector<std::uint8_t> pixels;
};
struct D3DXPRTCompOperation {
    WindowsServiceDescriptor service{};std::uint64_t id{},thread{},stack{},callback{},context{};
    std::shared_ptr<d3dx_prt::Compressed> output;std::unique_ptr<NativeProgressJob> worker;
};
struct D3DXPRTEngineOperation {
    WindowsServiceDescriptor service{};std::uint64_t id{},thread{},stack{},callback{},context{};
    std::shared_ptr<Object> target,total;std::shared_ptr<std::vector<float>> output;std::unique_ptr<NativeProgressJob> worker;
};
struct D3D9State {std::uint32_t legacy_x_locks{};std::map<std::uint64_t,D3DXMeshStreamOperation> pm_streams;std::map<std::uint64_t,D3DXPRTEngineOperation> prt_engine_operations;std::map<std::uint64_t,D3DXPRTCompOperation> prt_comp_operations;std::map<std::uint64_t,D3DXFillOperation> fill_operations;std::map<std::uint64_t,D3DXHierarchyOperation> hierarchy_operations;std::map<std::uint64_t,D3DXAtlasOperation> atlas_operations;std::uint64_t next_atlas_operation{};std::map<std::uint64_t,std::shared_ptr<Object>> objects;std::map<std::pair<Kind,bool>,std::uint64_t> tables;std::vector<std::string> completed;D3D9Perf perf;
    std::uint64_t texture_cache_fast_hits{},texture_cache_compares{},texture_cache_compare_bytes{},texture_cache_uploads{};
    // 協調者本地呼叫中失去最後引用與綁定的物件，依發生順序在下一次完整 D3D9 呼叫銷毀（子物件先於父物件）。
    std::vector<std::uint64_t> deferred_destroys;
    // D3D8 vtable（依介面種類）與 D3D8 轉換呼叫 D3D9 方法用的合成客體框架（d3d8_methods.inc）。
    std::map<Kind,std::uint64_t> legacy8_tables;std::uint64_t legacy8_frame{};
};
void WindowsServices::discard_d3dx_progress(GuestState& state,GuestMemory& memory,std::uint64_t key){if(d3d9_){if(const auto found=d3d9_->fill_operations.find(key);found!=d3d9_->fill_operations.end() && found->second.temporary)(void)free_heap(memory,found->second.temporary,state);d3d9_->prt_engine_operations.erase(key);d3d9_->prt_comp_operations.erase(key);d3d9_->fill_operations.erase(key);if(const auto it=d3d9_->atlas_operations.find(key);it!=d3d9_->atlas_operations.end()){
        if(it->second.sample_buffer)(void)free_heap(memory,it->second.sample_buffer,state);
        d3d9_->atlas_operations.erase(it);
    }
    if(const auto it=d3d9_->pm_streams.find(key);it!=d3d9_->pm_streams.end()){
        if(it->second.buffer)(void)free_heap(memory,it->second.buffer,state);
        d3d9_->pm_streams.erase(it);
    }
    if(const auto it=d3d9_->hierarchy_operations.find(key);it!=d3d9_->hierarchy_operations.end()){
        // 儲存回呼被客體例外中斷時，依一般 COM 引用規則退還本輪暫持的子節點與父物件。
        if(it->second.service.symbol.starts_with("D3DXSaveMeshHierarchy")){
            for(auto ptr:it->second.owned)while(ptr){
                auto node=d3d9_->objects.at(ptr);
                if(--node->references)break;
                d3d9_->deferred_destroys.push_back(ptr);ptr=node->parent;
            }
        }
        d3d9_->hierarchy_operations.erase(it);
    }
}}
std::optional<std::uint32_t> WindowsServices::resume_d3dx_progress(GuestState& state,GuestMemory& memory,std::uint64_t key,std::uint32_t result){
    if(d3d9_ && d3d9_->prt_engine_operations.contains(key)){auto& operation=d3d9_->prt_engine_operations.at(key);if(operation.thread!=threads_.current)throw HostCallFault("PRT 模擬回呼執行緒不符");operation.worker->reply(result);const auto service=operation.service;return invoke_d3d9(state,memory,service);}
    if(d3d9_ && d3d9_->prt_comp_operations.contains(key)){auto& operation=d3d9_->prt_comp_operations.at(key);if(operation.thread!=threads_.current)throw HostCallFault("PRT 壓縮回呼執行緒不符");operation.worker->reply(result);const auto service=operation.service;return invoke_d3d9(state,memory,service);}
    if(d3d9_ && d3d9_->fill_operations.contains(key)){auto& operation=d3d9_->fill_operations.at(key);if(operation.thread!=threads_.current)throw HostCallFault("D3DX 貼圖回呼執行緒不符");operation.returned=true;const auto service=operation.service;return invoke_d3d9(state,memory,service);}
    if(d3d9_ && d3d9_->pm_streams.contains(key)){
        auto& op=d3d9_->pm_streams.at(key);if(op.thread!=threads_.current)throw HostCallFault("D3DX 串流回呼執行緒不符");
        op.hr=result;op.returned=true;const auto service=op.service;return invoke_d3d9(state,memory,service);
    }
    if(d3d9_ && d3d9_->hierarchy_operations.contains(key)){auto& operation=d3d9_->hierarchy_operations.at(key);if(operation.thread!=threads_.current)throw HostCallFault("D3DX 階層回呼執行緒不符");operation.callback_result=result;operation.returned=true;const auto service=operation.service;return invoke_d3d9(state,memory,service);}
    if(!d3d9_ || !d3d9_->atlas_operations.contains(key))throw HostCallFault("D3DX 進度回呼缺少運算狀態");
    auto& operation=d3d9_->atlas_operations.at(key);if(operation.thread!=threads_.current)throw HostCallFault("D3DX 進度回呼執行緒不符");
    operation.callback_result=result;const auto service=operation.service;return invoke_d3d9(state,memory,service);
}
std::optional<MediaSurface> WindowsServices::media_d3d9_surface(std::uint64_t pointer) const {
    // 只接受單一取樣的 2D 表面；原生資源以 graphics_read／graphics_write 讀寫，CPU 表面直接用 pixels（與 LockRect 相同的列距）。
    if(!d3d9_)return {};const auto found=d3d9_->objects.find(pointer);
    if(found==d3d9_->objects.end() || found->second->kind!=Kind::Surface || found->second->multisample || found->second->depth!=1)return {};
    const auto surface=found->second;std::shared_ptr<Object> owner,texture;
    if(const auto parent=d3d9_->objects.find(surface->parent);parent!=d3d9_->objects.end()){
        owner=parent->second;if(texture_kind(owner->kind)){texture=owner;const auto device=d3d9_->objects.find(owner->parent);owner=device==d3d9_->objects.end()?nullptr:device->second;}}
    if(!owner || owner->kind!=Kind::Device || (surface->native_view.resource && !owner->native))return {};
    // X1R5G5B5 以 B5G5R5A1 排列；16 位元後緩衝的原生資源是 BGRA8，讀寫時與 LockRect 一樣轉成程式要求的 16 位元格式。
    const auto format=surface->format==24?86U:native_format(surface->format);const auto pitch=graphics_format_pitch(format,surface->width,surface->height);
    const bool back16=d9_back16(surface->format) && surface->native_view.resource && surface->native_view.format==87;const std::uint32_t packed=surface->format==23?85U:86U;
    const auto size=std::uint64_t{pitch[0]}*pitch[1];if(!size || size>256U*1024U*1024U)return {};
    MediaSurface result;result.row_pitch=pitch[0];result.height=pitch[1];result.size=static_cast<std::uint32_t>(size);result.format=surface->format;
    result.read=[surface,owner,size,back16,packed]{
        if(surface->native_view.resource){auto bytes=owner->native->graphics_read(surface->native_view);
            if(back16)bytes=texture_image::transform(bytes,87,{surface->width,surface->height,1},{0,0,0,surface->width,surface->height,1},packed,{surface->width,surface->height,1},1);
            bytes.resize(static_cast<std::size_t>(size));return bytes;}
        auto bytes=surface->pixels;bytes.resize(static_cast<std::size_t>(size));return bytes;};
    result.write=[surface,owner,texture,size,row=pitch[0],back16,packed](std::span<const std::uint8_t> bytes){
        if(bytes.size()!=size)throw std::invalid_argument("MF D3D9 表面資料長度不符");
        if(texture)texture->texture_pixels_dirty=true;
        if(surface->native_view.resource && back16){
            auto bgra=texture_image::transform(bytes,packed,{surface->width,surface->height,1},{0,0,0,surface->width,surface->height,1},87,{surface->width,surface->height,1},1);
            if(surface->format!=25)for(std::size_t i=3;i<bgra.size();i+=4)bgra[i]=255;
            const auto wide=graphics_format_pitch(87,surface->width,surface->height);owner->native->graphics_write(surface->native_view,bgra,wide[0],wide[0]*wide[1]);return;}
        if(surface->native_view.resource){owner->native->graphics_write(surface->native_view,bytes,row,static_cast<std::uint32_t>(size));
            if(surface->native_view.resource->desc.misc&2)owner->native->graphics_wait_resource(surface->native_view.resource);
            return;}
        surface->shadow_synced=false;surface->pixels.assign(bytes.begin(),bytes.end());};
    return result;
}
std::string WindowsServices::d3d9_diagnostics()const{
    if(!d3d9_)return {};std::ostringstream out;for(const auto& line:d3d9_->completed)out<<line;
    for(const auto& [address,value]:d3d9_->objects)if(value->kind==Kind::Device)out<<"d3d9_backend=Metal device="<<address<<" draws="<<value->draws<<" frames="<<value->frames<<'\n';
    out<<"d3d9_live_interfaces="<<d3d9_->objects.size()<<'\n';
    out<<"d3d9_texture_cache_fast_hits="<<d3d9_->texture_cache_fast_hits<<" d3d9_texture_cache_compares="<<d3d9_->texture_cache_compares<<" d3d9_texture_cache_compare_bytes="<<d3d9_->texture_cache_compare_bytes<<" d3d9_texture_cache_uploads="<<d3d9_->texture_cache_uploads<<'\n';
    if(d3d9_trace_graphics_errors())for(const auto& [address,value]:d3d9_->objects)out<<"d3d9_live_object="<<address<<" kind="<<static_cast<unsigned>(value->kind)<<" references="<<value->references<<" bound="<<value->bound<<" bytes="<<value->pixels.size()<<'\n';
    return out.str();
}
std::span<const WindowsServiceDescriptor> d3d9_service_descriptors(){
    // Direct3DCreate9On12：覆寫清單指定的 D3D12 裝置只影響 Windows 的 9On12 轉譯層；Metal 後端直接建立同一種 IDirect3D9。DebugSetMute 是零售版執行階段的空操作。
    static const auto table=[](){std::vector<WindowsServiceDescriptor> value{{"d3d9.dll","Direct3DCreate9",1},{"d3d9.dll","Direct3DCreate9Ex",2},{"d3d9.dll","Direct3DCreate9On12",3,0,0,5},{"d3d9.dll","Direct3DShaderValidatorCreate9",0},{"d3d9.dll","DebugSetMute",0}};
        value.push_back({"d3d8.dll","ValidatePixelShader",4,0,0,0x04});
        value.push_back({"d3d8.dll","ValidateVertexShader",5,0,0,0x08});
        // d3d8.dll：Direct3DCreate8、DebugSetMute 與 D3D8 介面中需轉換的方法（"D3D8*"）；其餘 D3D8 方法直接共用 D3D9 入口（d3d8_interfaces.inc）。
        value.push_back({"d3d8.dll","Direct3DCreate8",1});value.push_back({"d3d8.dll","DebugSetMute",0});
        for(auto kind:{Kind::Factory,Kind::Device,Kind::SwapChain,Kind::Surface,Kind::Volume,Kind::Texture,Kind::CubeTexture,Kind::VolumeTexture})
            for(const auto& entry:d3d8_methods(kind))if(entry.symbol.starts_with("D3D8"))value.push_back(entry);
        for(const auto entry:{WindowsServiceDescriptor{"d3d9.dll","D3DPERF_BeginEvent",2},{"d3d9.dll","D3DPERF_EndEvent",0},{"d3d9.dll","D3DPERF_GetStatus",0},{"d3d9.dll","D3DPERF_SetMarker",2},{"d3d9.dll","D3DPERF_SetRegion",2},{"d3d9.dll","D3DPERF_SetOptions",1},{"d3d9.dll","D3DPERF_QueryRepeatFrame",0}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"}){value.push_back({family,"D3DXCreatePRTEngine",5});value.push_back({family,"D3DXConcatenateMeshes",8});value.push_back({family,"D3DXCreateRenderToEnvMap",7});value.push_back({family,"D3DXCreateRenderToSurface",7});value.push_back({family,"D3DXFileCreate",1});value.push_back({family,"D3DXCreateSkinInfo",4});value.push_back({family,"D3DXCreateSkinInfoFVF",4});value.push_back({family,"D3DXCreateTextureGutterHelper",5});}
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXCreateMesh",6},{family,"D3DXCreateMeshFVF",6},{family,"D3DXGetDeclLength",1},{family,"D3DXGetFVFVertexSize",1},{family,"D3DXComputeNormals",2},{family,"D3DXWeldVertices",7},{family,"D3DXComputeTangent",6},{family,"D3DXComputeTangentFrame",2},{family,"D3DXComputeTangentFrameEx",16},{family,"D3DXTessellateNPatches",6}})value.push_back(entry);
        for (auto name : {"D3DXRectPatchSize","D3DXTriPatchSize"}) value.push_back({"d3dx9_43.dll",name,3});
        for (auto name : {"D3DXTessellateRectPatch","D3DXTessellateTriPatch"}) value.push_back({"d3dx9_43.dll",name,5});
        value.push_back({"d3dx9_43.dll","D3DXSimplifyMesh",7,0,0,0x30});
        value.push_back({"d3dx9_43.dll","D3DXGeneratePMesh",7,0,0,0x30});
        value.push_back({"d3dx9_43.dll","D3DXCreateSPMesh",5});
        value.push_back({"d3dx9_43.dll","D3DXCreatePMeshFromStream",7});
        value.push_back({"d3dx9_43.dll","D3DXCreateSkinInfoFromBlendedMesh",4,0,0,0x02});
        value.push_back({"d3dx9_43.dll","D3DXSplitMesh",9,0,0,0xc});
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXCreatePRTCompBuffer",7},{family,"D3DXLoadPRTCompBufferFromFileA",2},{family,"D3DXLoadPRTCompBufferFromFileW",2},{family,"D3DXSavePRTCompBufferToFileA",2},{family,"D3DXSavePRTCompBufferToFileW",2}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXLoadPRTBufferFromFileW",2},{family,"D3DXLoadPRTBufferFromFileA",2},{family,"D3DXCreatePRTBuffer",4},{family,"D3DXCreatePRTBufferTex",5},{family,"D3DXSavePRTBufferToFileW",2},{family,"D3DXSavePRTBufferToFileA",2}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXGetDeclVertexSize",2},{family,"D3DXGenerateOutputDecl",2},{family,"D3DXCreateBuffer",2},{family,"D3DXIntersect",10},{family,"D3DXIntersectSubset",11},{family,"D3DXCreatePolygon",5},{family,"D3DXCreateTeapot",3},{family,"D3DXCreateBox",6},{family,"D3DXCreateSphere",6},{family,"D3DXCreateCylinder",8},{family,"D3DXCreateTorus",7},{family,"D3DXCreateMatrixStack",2},
            {family,"D3DXPreprocessShader",6},{family,"D3DXPreprocessShaderFromFileA",5},{family,"D3DXPreprocessShaderFromFileW",5},{family,"D3DXPreprocessShaderFromResourceA",6},{family,"D3DXPreprocessShaderFromResourceW",6},
            {family,"D3DXDisassembleShader",4},{family,"D3DXGetShaderSamplers",3},
            {family,"D3DXSaveSurfaceToFileA",5},{family,"D3DXSaveSurfaceToFileW",5},{family,"D3DXSaveSurfaceToFileInMemory",5},{family,"D3DXSaveVolumeToFileA",5},{family,"D3DXSaveVolumeToFileW",5},{family,"D3DXSaveVolumeToFileInMemory",5},
            {family,"D3DXCheckTextureRequirements",7},{family,"D3DXCheckCubeTextureRequirements",6},{family,"D3DXCheckVolumeTextureRequirements",8}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXConvertMeshSubsetToSingleStrip",5},{family,"D3DXConvertMeshSubsetToStrips",7}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXAssembleShaderFromFileW",6},{family,"D3DXAssembleShaderFromFileA",6},{family,"D3DXAssembleShader",7}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXCompileShaderFromFileW",9},{family,"D3DXCompileShaderFromFileA",9},{family,"D3DXCompileShader",10}})value.push_back(entry);
        // FromResource／Ex 版本與既有入口共用同一路徑（資源取代記憶體來源；Ex 多 pSkipConstants）。
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXAssembleShaderFromResourceA",7},{family,"D3DXAssembleShaderFromResourceW",7},
            {family,"D3DXCompileShaderFromResourceA",10},{family,"D3DXCompileShaderFromResourceW",10},{family,"D3DXCreateEffectFromResourceA",9},{family,"D3DXCreateEffectFromResourceW",9},
            {family,"D3DXCreateEffectEx",10},{family,"D3DXCreateEffectFromFileExA",9},{family,"D3DXCreateEffectFromFileExW",9},{family,"D3DXCreateEffectFromResourceExA",10},{family,"D3DXCreateEffectFromResourceExW",10},
            {family,"D3DXLoadMeshFromXResource",10},
            {family,"D3DXCreatePatchMesh",7},{family,"D3DXCreateNPatchMesh",2},{family,"D3DXLoadPatchMeshFromXof",7},
            {family,"D3DXCreateTextureShader",2},{family,"D3DXFillTextureTX",2},{family,"D3DXFillCubeTextureTX",2},{family,"D3DXFillVolumeTextureTX",2},
            {family,"D3DXFindShaderComment",4},{family,"D3DXGetShaderConstantTable",2},{family,"D3DXGetShaderConstantTableEx",3},{family,"D3DXGetPixelShaderProfile",1},
            {family,"D3DXGetVertexShaderProfile",1},{family,"D3DXGetDriverLevel",1},{family,"D3DXDeclaratorFromFVF",2},{family,"D3DXFVFFromDeclarator",2}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXGetShaderInputSemantics",3},{family,"D3DXGetShaderOutputSemantics",3},{family,"D3DXGetShaderSize",1},{family,"D3DXGetShaderVersion",1}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXGetImageInfoFromFileW",2},{family,"D3DXGetImageInfoFromFileA",2},{family,"D3DXGetImageInfoFromFileInMemory",3},{family,"D3DXGetImageInfoFromResourceA",3},{family,"D3DXGetImageInfoFromResourceW",3}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{
            WindowsServiceDescriptor{family,"D3DXLoadSurfaceFromMemory",10},{family,"D3DXLoadSurfaceFromSurface",8},
            {family,"D3DXLoadSurfaceFromFileA",8},{family,"D3DXLoadSurfaceFromFileW",8},{family,"D3DXLoadSurfaceFromFileInMemory",9},
            {family,"D3DXLoadSurfaceFromResourceA",9},{family,"D3DXLoadSurfaceFromResourceW",9},
            {family,"D3DXLoadVolumeFromMemory",11},{family,"D3DXLoadVolumeFromVolume",8},
            {family,"D3DXLoadVolumeFromFileA",8},{family,"D3DXLoadVolumeFromFileW",8},{family,"D3DXLoadVolumeFromFileInMemory",9},
            {family,"D3DXLoadVolumeFromResourceA",9},{family,"D3DXLoadVolumeFromResourceW",9}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXValidMesh",3},{family,"D3DXCleanMesh",6}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXFillTexture",3},{family,"D3DXFillCubeTexture",3},{family,"D3DXFillVolumeTexture",3},{family,"D3DXFilterTexture",4},{family,"D3DXSHProjectCubeMap",5}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXComputeNormalMap",6},{family,"D3DXCreateTexture",8},{family,"D3DXCreateTextureFromFileW",3},{family,"D3DXCreateTextureFromFileA",3},{family,"D3DXCreateTextureFromFileExW",14},{family,"D3DXCreateTextureFromFileExA",14},{family,"D3DXCreateTextureFromFileInMemory",4},{family,"D3DXCreateTextureFromFileInMemoryEx",15},{family,"D3DXCreateTextureFromResourceW",4},{family,"D3DXCreateTextureFromResourceA",4},{family,"D3DXCreateTextureFromResourceExW",15},{family,"D3DXCreateTextureFromResourceExA",15}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXCreateCubeTexture",7},{family,"D3DXCreateCubeTextureFromFileW",3},{family,"D3DXCreateCubeTextureFromFileA",3},{family,"D3DXCreateCubeTextureFromFileExW",13},{family,"D3DXCreateCubeTextureFromFileExA",13},{family,"D3DXCreateCubeTextureFromFileInMemory",4},{family,"D3DXCreateCubeTextureFromFileInMemoryEx",14},{family,"D3DXCreateCubeTextureFromResourceW",4},{family,"D3DXCreateCubeTextureFromResourceA",4},{family,"D3DXCreateCubeTextureFromResourceExW",14},{family,"D3DXCreateCubeTextureFromResourceExA",14}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXCreateTextA",8},{family,"D3DXCreateTextW",8}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXCreateSprite",2},{family,"D3DXCreateFontA",12},{family,"D3DXCreateFontW",12},{family,"D3DXCreateFontIndirectA",3},{family,"D3DXCreateFontIndirectW",3}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXCreateEffectPool",1},{family,"D3DXCreateEffect",9},{family,"D3DXCreateEffectFromFileA",8},{family,"D3DXCreateEffectFromFileW",8}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXSaveMeshToXA",7},{family,"D3DXSaveMeshToXW",7},{family,"D3DXSaveTextureToFileA",4},{family,"D3DXSaveTextureToFileW",4},{family,"D3DXSaveTextureToFileInMemory",4}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXUVAtlasCreate",19},{family,"D3DXUVAtlasPartition",17},{family,"D3DXUVAtlasPack",11},{family,"D3DXComputeIMTFromPerVertexSignal",8},{family,"D3DXComputeIMTFromPerTexelSignal",11},{family,"D3DXComputeIMTFromTexture",7},{family,"D3DXComputeIMTFromSignal",10}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXFrameFind",2},{family,"D3DXFrameDestroy",2},{family,"D3DXFrameAppendChild",2},{family,"D3DXFrameRegisterNamedMatrices",2},{family,"D3DXFrameNumNamedMatrices",1},{family,"D3DXFrameCalculateBoundingSphere",3}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXCreateKeyframedAnimationSet",7,2},{family,"D3DXCreateCompressedAnimationSet",7,2},{family,"D3DXCreateAnimationController",5}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXLoadMeshHierarchyFromXA",7},{family,"D3DXLoadMeshHierarchyFromXW",7},{family,"D3DXLoadMeshHierarchyFromXInMemory",8},{family,"D3DXSaveMeshHierarchyToFileA",5},{family,"D3DXSaveMeshHierarchyToFileW",5}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXCreateVolumeTexture",9},{family,"D3DXCreateVolumeTextureFromFileW",3},{family,"D3DXCreateVolumeTextureFromFileA",3},{family,"D3DXCreateVolumeTextureFromFileExW",15},{family,"D3DXCreateVolumeTextureFromFileExA",15},{family,"D3DXCreateVolumeTextureFromFileInMemory",4},{family,"D3DXCreateVolumeTextureFromFileInMemoryEx",16},{family,"D3DXCreateVolumeTextureFromResourceW",4},{family,"D3DXCreateVolumeTextureFromResourceA",4},{family,"D3DXCreateVolumeTextureFromResourceExW",16},{family,"D3DXCreateVolumeTextureFromResourceExA",16}})value.push_back(entry);
        for(auto kind:legacy_x_kinds)for(auto entry:methods(kind))value.push_back(entry);
        for(const auto entry:{WindowsServiceDescriptor{"d3dxof.dll","DirectXFileCreate",1},
            {"d3dxof.dll","DllCanUnloadNow",0},{"d3dxof.dll","DllGetClassObject",3}})value.push_back(entry);
        for(auto kind:{Kind::MatrixStack,Kind::VolumeTexture,Kind::Volume,Kind::PRTEngine,Kind::RenderToEnvMap,Kind::PRTComp,Kind::AnimSet,Kind::CompressedSet,Kind::AnimController,Kind::Skin,Kind::Gutter,Kind::XFile,Kind::XEnum,Kind::XData,Kind::XSave,Kind::XSaveData,Kind::RenderToSurface,Kind::Factory,Kind::Device,Kind::Surface,Kind::Texture,Kind::CubeTexture,Kind::VertexBuffer,Kind::IndexBuffer,Kind::SwapChain,Kind::Mesh,Kind::Blob,Kind::PRT,Kind::VertexShader,Kind::PixelShader,Kind::VertexDeclaration,Kind::ConstantTable,Kind::TextureShader,Kind::Sprite,Kind::Line,Kind::EffectCompiler,Kind::Font,Kind::StateBlock,Kind::Effect,Kind::EffectPool,Kind::Query,Kind::ShaderValidator,Kind::PatchMesh,Kind::SPMesh,Kind::PMesh})for(auto entry:methods(kind))value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})value.push_back({family,"D3DXCreateLine",2});
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"}){value.push_back({family,"D3DXLoadMeshFromXof",8});value.push_back({family,"D3DXLoadSkinMeshFromXof",9});}
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXCreateEffectCompiler",7},{family,"D3DXCreateEffectCompilerFromFileA",6},{family,"D3DXCreateEffectCompilerFromFileW",6},
            {family,"D3DXCreateEffectCompilerFromResourceA",7},{family,"D3DXCreateEffectCompilerFromResourceW",7}})value.push_back(entry);
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})value.push_back({family,"D3DXDisassembleEffect",3});
        for(auto family:{"d3dx9_42.dll","d3dx9_43.dll"})for(auto entry:{WindowsServiceDescriptor{family,"D3DXLoadMeshFromXW",8},{family,"D3DXLoadMeshFromXA",8},{family,"D3DXLoadMeshFromXInMemory",9}})value.push_back(entry);
        for(auto kind:{Kind::Factory,Kind::Device,Kind::SwapChain})for(auto entry:methods(kind,true))value.push_back(entry);return value;}();return table;
}
// 協調者本地 D3D9 服務資格（見 resident_coordinated_service）：所有 D3D9 呼叫本來就只在協調者執行，在其他 worker
// 繼續執行時本地完成不新增並行。只收裝置的純狀態 Set／Get、綁定、Draw、Begin／EndScene 與 Clear：只改 D3D9 物件表與
// 同步 Metal 編碼，不建立物件、不配置 heap、不碰視窗或呈現，也不啟動客體回呼；失去最後綁定的物件延後銷毀。
// 建立／Release／Lock／Present／Reset、D3DX、私有資料與狀態區塊錄製中一律交回完整路徑。只讀物件表，不改狀態。
// 裝置目前的頂點宣告是否由同一個 FVF 建立（SetFVF 建立的宣告物件記下自己的 FVF；CreateVertexDeclaration 建立者為 0）。
// 裝置保留的、由同一 FVF 建立的宣告物件（沒有則 0）。
template<class Objects> std::uint64_t d3d9_cached_fvf(const Objects& objects,const Object& device,std::uint32_t fvf){
    for(const auto& [cached,pointer]:device.fvf_declarations)if(cached==fvf){
        const auto found=objects.find(pointer);
        if(found!=objects.end() && found->second && found->second->kind==Kind::VertexDeclaration && found->second->fvf==fvf)return pointer;
    }
    return 0;
}
template<class Objects> bool d3d9_same_fvf(const Objects& objects,const Object& device,std::uint32_t fvf){
    if(!fvf || device.fvf!=fvf || !device.vertex_declaration)return false;
    const auto found=objects.find(device.vertex_declaration);
    return found!=objects.end() && found->second && found->second->kind==Kind::VertexDeclaration && found->second->fvf==fvf;
}
namespace {
// D3D9 服務描述元的名稱分類（本地資格與重複設定判斷用）：描述元與其名稱字串是靜態的，每執行緒第一次遇到時解析一次並快取。
// 原本每次呼叫都對約 60 個方法名稱線性比對、再逐次解析前綴（Tales of Zestiria 每秒十多萬次 D3D9 呼叫）。
struct D3D9MethodInfo {bool parsed{};bool device{};bool listed{};bool set_fvf{};bool present{};int redundant_kind{};};
const D3D9MethodInfo& d3d9_method_info(const WindowsServiceDescriptor& service,std::span<const std::string_view> methods){
    thread_local std::unordered_map<const char*,D3D9MethodInfo> cache;
    auto& info=cache[service.symbol.data()];
    if(info.parsed)return info;
    info.parsed=true;
    const auto dot=service.symbol.find('.');
    if(dot!=std::string_view::npos){
        const auto prefix=service.symbol.substr(0,dot),method=service.symbol.substr(dot+1);
        info.device=prefix=="Device" || prefix=="DeviceEx";
        if(info.device){
            info.listed=std::find(methods.begin(),methods.end(),method)!=methods.end();
            info.set_fvf=method=="SetFVF";info.present=method=="Present";
            if(method.starts_with("Set")){
                const auto name=method.substr(3);
                info.redundant_kind=name=="RenderState"?1:name=="SamplerState"?2:name=="StreamSourceFreq"?3:name=="StreamSource"?4:name=="Indices"?5:name=="Texture"?6:
                    name=="VertexDeclaration"?7:name=="VertexShader"?8:name=="PixelShader"?9:0;
            }
        }
    }
    return info;
}
// SetSamplerState／SetRenderState 的值檢查：完整分派與前置路徑（d3d9_redundant_state）共用同一份。
bool d3d9_sampler_value_valid(std::uint32_t key,std::uint32_t v){
    if(key==1 || key==2 || key==3)return v>=1 && v<=5;
    if(key==4 || key==12 || key==13 || key==9)return true;
    if(key==7)return v<=2;
    if(key==8)return std::isfinite(std::bit_cast<float>(v));
    if(key==11)return v<=1;
    if(key==10)return v>=1 && v<=16;
    return v>=1 && v<=3;
}
bool d3d9_render_value_valid(std::uint32_t key,std::uint32_t v){
    bool valid=false;
    switch(key){case 7:valid=v<=1;break;case 8:valid=v==3;break;case 9:valid=v==1 || v==2;break;case 14:case 15:case 26:case 27:case 174:case 52:case 185:valid=v<=1;break;case 19:case 20:case 207:case 208:valid=(v>=1 && v<=11) || v==14 || v==15;break;case 22:valid=v>=1 && v<=3;break;case 23:case 25:case 53:case 54:case 55:case 56:case 186:case 187:case 188:case 189:valid=v>=1 && v<=8;break;case 24:valid=v<=255;break;case 28:case 48:valid=v<=1;break;case 128:case 129:case 130:case 131:case 132:case 133:case 134:case 135:case 152:case 176:valid=v==0;break;case 151:valid=v<=3 || v==256;break;case 167:case 29:case 137:case 141:case 142:case 143:valid=v<=1;break;case 60:case 139:case 57:case 58:case 59:valid=true;break;case 145:case 146:case 147:case 148:valid=v<=2;break;case 168:valid=v<=15;break;case 171:case 209:valid=v>=1 && v<=5;break;case 194:case 206:valid=v<=1;break;case 136:valid=v==1;break;
    // MULTISAMPLEANTIALIAS／MULTISAMPLEMASK：依文件只影響多重取樣目標，單取樣目標保存值即正確（可查詢、可由 state block 還原）。
    // 多重取樣目標上關閉反鋸齒或遮蔽樣本尚未接入 Metal 管線（已知限制）。
    case 161:valid=v<=1;break;case 162:valid=true;break;
    // 其餘 D3D9 狀態：浮點參數直接保存；WRAP8～15 與 WRAP0～7 一樣只接受未啟用。POINTSPRITEENABLE 依 D3D9 一律接受並保存（點精靈的貼圖座標替換尚未接入，MaxPointSize 仍回報 1）。
    case 16:case 156:case 157:case 165:case 184:case 163:valid=v<=1;break;case 198:case 199:case 200:case 201:case 202:case 203:case 204:case 205:valid=v==0;break;
    case 34:case 36:case 37:case 38:case 154:case 155:case 158:case 159:case 160:case 166:case 170:case 175:case 178:case 179:case 180:case 181:case 182:case 183:case 193:case 195:valid=true;break;
    case 35:case 140:valid=v<=3;break;case 172:case 173:valid=v>=1 && v<=5 && v!=4;break;case 190:case 191:case 192:valid=v<=15;break;}
    return valid;
}
constexpr std::string_view d3d9_local_methods[]{
        "SetRenderState","GetRenderState","SetSamplerState","GetSamplerState","SetTextureStageState","GetTextureStageState",
        "SetViewport","GetViewport","SetScissorRect","GetScissorRect","SetTransform","GetTransform","MultiplyTransform",
        "SetStreamSourceFreq","GetStreamSourceFreq","SetMaterial","GetMaterial","SetLight","GetLight","LightEnable","GetLightEnable",
        "SetClipPlane","GetClipPlane",
        "SetVertexShaderConstantF","SetVertexShaderConstantI","SetVertexShaderConstantB",
        "SetPixelShaderConstantF","SetPixelShaderConstantI","SetPixelShaderConstantB",
        "GetVertexShaderConstantF","GetVertexShaderConstantI","GetVertexShaderConstantB",
        "GetPixelShaderConstantF","GetPixelShaderConstantI","GetPixelShaderConstantB",
        "SetStreamSource","SetIndices","SetTexture","SetVertexDeclaration","SetVertexShader","SetPixelShader",
        "DrawPrimitive","DrawIndexedPrimitive","DrawPrimitiveUP","DrawIndexedPrimitiveUP","BeginScene","EndScene","Clear",
        // 換綁定時失去最後綁定的舊目標依同一契約延後銷毀。
        "SetRenderTarget","SetDepthStencilSurface",
        // 唯讀查詢：FVF。TestCooperativeLevel 保留完整路徑（應用程式常以它當同步點，延後銷毀在完整呼叫時處理）。
        "GetFVF"};
}
bool WindowsServices::d3d9_local_eligible(const GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) const try {
    if(!d3d9_ || d3d9_->deferred_destroys.size()>=256)return false;
    // D3DPERF 事件標記只維護記錄器的事件層級（每執行緒），不碰裝置或物件：FINAL FANTASY XIII 每幀約 4～5 次，原本每次全停約 0.5～1.4 ms。
    if(service.family=="d3d9.dll")return service.symbol.starts_with("D3DPERF_");
    const auto& info=d3d9_method_info(service,d3d9_local_methods);
    if(info.device && !info.present){
        // 裝置方法（最常見）：查快取的分類，不逐次比對名稱。
        if(!info.listed && !info.set_fvf)return false;
        const WindowsCall arg(state,memory,service);
        const auto found=d3d9_->objects.find(arg(0));
        if(info.set_fvf)return found!=d3d9_->objects.end() && found->second && found->second->kind==Kind::Device && !found->second->recording &&
            (d3d9_same_fvf(d3d9_->objects,*found->second,static_cast<std::uint32_t>(arg(1))) || d3d9_cached_fvf(d3d9_->objects,*found->second,static_cast<std::uint32_t>(arg(1))));
        return found!=d3d9_->objects.end() && found->second && found->second->kind==Kind::Device && !found->second->recording;
    }
    const auto dot=service.symbol.find('.');if(dot==std::string_view::npos)return false;
    const auto prefix=service.symbol.substr(0,dot),method=service.symbol.substr(dot+1);
    // 資源方法：只改宿主端參考計數或常駐映射緩衝的內容，不配置也不立即銷毀（歸零的物件依同一契約延後銷毀）。
    // 緩衝 Lock 只收已有常駐客體映射者（首次 Lock 要配置客體 heap，走完整路徑）。
    if(prefix!="Device" && prefix!="DeviceEx"){
        const bool texture=prefix=="Texture" || prefix=="CubeTexture",surface=prefix=="Surface",buffer=prefix=="VertexBuffer" || prefix=="IndexBuffer";
        // 唯讀描述（GetDesc／GetLevelDesc）與查詢物件的 Issue／GetData（只讀寫完成旗標與時間戳、必要時提交命令）：
        // FINAL FANTASY XIII 每幀約 7 次 Surface.GetDesc、7 次 Query.GetData，原本每次全停約 0.7～1 ms。
        const bool query=prefix=="Query";
        // Release 歸零的查詢依同一契約延後銷毀（與 Surface.Release 相同）；FINAL FANTASY XIII 每幀約 1 次、原本每次全停約 4 ms。
        if(query)return (method=="GetData" || method=="Issue" || method=="AddRef" || method=="Release" || method=="GetDataSize" || method=="GetType") && [&]{
            const WindowsCall arg(state,memory,service);const auto found=d3d9_->objects.find(arg(0));return found!=d3d9_->objects.end() && found->second && found->second->kind==Kind::Query;}();
        if(!(texture && (method=="GetSurfaceLevel" || method=="GetCubeMapSurface" || method=="AddRef" || method=="GetLevelDesc")) &&
           !(surface && (method=="AddRef" || method=="Release" || method=="GetDesc")) &&
           !(buffer && (method=="Lock" || method=="Unlock" || method=="GetDesc")))return false;
        const WindowsCall arg(state,memory,service);const auto found=d3d9_->objects.find(arg(0));
        if(found==d3d9_->objects.end() || !found->second)return false;
        const auto& object=*found->second;
        if(texture)return texture_kind(object.kind);
        if(surface)return object.kind==Kind::Surface;
        if(method=="GetDesc")return object.kind==Kind::VertexBuffer || object.kind==Kind::IndexBuffer;
        return (object.kind==Kind::VertexBuffer || object.kind==Kind::IndexBuffer) && object.shadow_buffer && (method=="Unlock" || object.lock_shadow);
    }
    const auto& methods=d3d9_local_methods;
    // Present：一般的整個後緩衝呈現（沒有來源／目的矩形、覆寫視窗與髒區）只做 Metal 複製與交換，不改視窗模型；可以不經全停執行。
    // 實測（Tales of Zestiria 野外，2026-12-01）：渲染執行緒等 Present 的 12 ms 消失，但改成等上游執行緒送工作，幀率不變（15.9 對 16.4），所以預設關閉。與 D3D11 命令串流的 Present 相同，
    // 測試用的關閉幀數與畫面擷取開啟時照舊走完整路徑。X64ARM_D3D9_LOCAL_PRESENT=1 開啟（對照用）。
    if(method=="Present"){
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D9_LOCAL_PRESENT");return value && std::string_view(value)=="1";}();
        static const bool capturing=std::getenv("X64ARM_D3D9_CAPTURE_DIR")!=nullptr || D3D9FrameCapture::enabled();
        if(!enabled || capturing || prefix!="Device" || graphics_close_frame_limit())return false;
        const WindowsCall arg(state,memory,service);
        const auto found=d3d9_->objects.find(arg(0));
        if(found==d3d9_->objects.end() || !found->second || found->second->kind!=Kind::Device || found->second->recording)return false;
        const auto& device=*found->second;
        if(device.scene || device.device_type==4 || arg(1) || arg(2) || (arg(3) && arg(3)!=device.window) || arg(4) || !device.native)return false;
        if(!gui_.windows.contains(device.window))return false;
        const auto back=d3d9_->objects.find(device.back);
        return back!=d3d9_->objects.end() && back->second && back->second->kind==Kind::Surface && !back->second->mapped;
    }
    const bool same_fvf_candidate=method=="SetFVF";
    if(!same_fvf_candidate && std::find(std::begin(methods),std::end(methods),method)==std::end(methods))return false;
    const WindowsCall arg(state,memory,service);
    const auto found=d3d9_->objects.find(arg(0));
    // SetFVF 只收不必建立宣告物件的呼叫（重設相同 FVF，或換回裝置保留的宣告物件）；第一次用某個 FVF 要配置客體記憶體，走完整路徑。
    if(same_fvf_candidate)return found!=d3d9_->objects.end() && found->second && found->second->kind==Kind::Device && !found->second->recording &&
        (d3d9_same_fvf(d3d9_->objects,*found->second,static_cast<std::uint32_t>(arg(1))) || d3d9_cached_fvf(d3d9_->objects,*found->second,static_cast<std::uint32_t>(arg(1))));
    // 狀態區塊錄製中的 Set* 改寫錄製副本的綁定與遮罩，維持完整路徑。
    return found!=d3d9_->objects.end() && found->second && found->second->kind==Kind::Device && !found->second->recording;
}catch(const MemoryFault&){return false;}catch(const HostCallFault&){return false;}
// 與目前值完全相同的狀態／綁定設定：SetRenderState／SetSamplerState／SetStreamSourceFreq／SetStreamSource／SetIndices／SetTexture／
// SetVertexDeclaration／SetVertexShader／SetPixelShader 直接回 D3D_OK，不進完整分派（數百個方法名稱比對的長鏈、延後銷毀清理與收尾掃描）。
// 儲存的值先前已通過同一組檢查，重設相同的值沒有可觀察的副作用；錄製狀態區塊中的裝置、找不到物件、解除綁定（空指標）與任何不相同的值
// 照舊走完整路徑。FINAL FANTASY XIII 戰鬥每幀約 2.4 萬次、Tales of Zestiria 每幀約 2.6 萬次這類呼叫。invoke_d3d9 開頭與 worker 分派
// （資格判定之前）共用；呼叫端持圖形鎖。X64ARM_D3D9_SETTER_FRONT=0 關閉。
bool WindowsServices::d3d9_redundant_state(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) try {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D9_SETTER_FRONT");return !value || std::string_view(value)!="0";}();
    if(!enabled || !d3d9_)return false;
    const int kind=d3d9_method_info(service,d3d9_local_methods).redundant_kind;
    if(!kind)return false;
    const WindowsCall arg(state,memory,service);
    const auto found=d3d9_->objects.find(arg(0));
    if(found==d3d9_->objects.end() || !found->second || found->second->kind!=Kind::Device || found->second->recording)return false;
    const auto& device=*found->second;bool same=false;
    const auto a1=static_cast<std::uint32_t>(arg(1));
    switch(kind){
    case 1:{const auto it=device.render.find(a1);same=it!=device.render.end() && it->second==static_cast<std::uint32_t>(arg(2));break;}
    case 2:if(a1<16 || (a1>=257 && a1<=260)){const auto key=static_cast<std::uint32_t>(arg(2));if(key<32){const auto it=device.sampler.find(key+texture_slot(a1)*32U);same=it!=device.sampler.end() && it->second==static_cast<std::uint32_t>(arg(3));}}break;
    case 3:same=a1<16 && device.stream_frequency[a1]==static_cast<std::uint32_t>(arg(2));break;
    case 4:if(a1<16 && arg(2)){
        const auto offset=static_cast<std::uint32_t>(arg(3)),stride=static_cast<std::uint32_t>(arg(4));
        if(a1)same=device.extra_streams[a1-1].buffer==arg(2) && device.extra_streams[a1-1].offset==offset && device.extra_streams[a1-1].stride==stride;
        else same=device.vertex_buffer==arg(2) && device.stream_offset==offset && device.stream_stride==stride;
    }break;
    case 5:same=arg(1) && device.index_buffer==arg(1);break;
    case 6:if(arg(2) && (a1<16 || (a1>=257 && a1<=260))){const auto slot=texture_slot(a1);same=(slot?device.extra_textures[slot-1]:device.texture)==arg(2);}break;
    case 7:same=arg(1) && device.vertex_declaration==arg(1) && !device.fvf;break;
    case 8:case 9:same=arg(1) && device.shaders[kind==9?1:0]==arg(1);break;
    default:break;
    }
    if(!same){
        // 換綁定（SetStreamSource／SetIndices／SetTexture 換成另一個有效物件）：與完整路徑相同的檢查與綁定計數；
        // 舊物件會因此歸零銷毀、解除綁定或任何檢查不過時交回完整路徑。Tales of Zestiria 每幀約 5000 次（每次繪製換頂點、索引與貼圖）。
        auto& target=*found->second;
        // 換成另一個有效值或另一個有效物件（SetRenderState／SetSamplerState／SetStreamSourceFreq、SetVertexDeclaration／SetVertexShader／
        // SetPixelShader）：與完整路徑相同的值檢查（d3d9_render_value_valid／d3d9_sampler_value_valid）、保存與客體端鏡像、綁定計數。
        // 檢查不過、D3D8 裝置、找不到該狀態、解除綁定或舊物件會因此銷毀時交回完整路徑。客體端鏡像已擋掉相同值的 SetRenderState／
        // SetSamplerState，會到宿主的幾乎都是換值（每次繪製前切換取樣與混合狀態的程式每秒數萬次）。X64ARM_D3D9_SETTER_APPLY=0 關閉。
        static const bool apply=[] {const auto* value=std::getenv("X64ARM_D3D9_SETTER_APPLY");return !value || std::string_view(value)!="0";}();
        if(kind<4 || kind>6){
            if(!apply || target.legacy8)return false;
            if(kind==1){
                const auto v=static_cast<std::uint32_t>(arg(2));
                if(!target.render.contains(a1) || !d3d9_render_value_valid(a1,v))return false;
                memory.store(GuestAddress{target.root+D9_MIRROR_RENDER+a1*4},32,v);memory.store(GuestAddress{target.root+D9_MIRROR_RENDER_VALID+a1},8,1);target.render[a1]=v;
            }else if(kind==2){
                if(!(a1<16 || (a1>=257 && a1<=260)))return false;
                const auto key=static_cast<std::uint32_t>(arg(2)),v=static_cast<std::uint32_t>(arg(3));if(key>=32)return false;
                const auto state_key=key+texture_slot(a1)*32U;
                if(!target.sampler.contains(state_key) || !d3d9_sampler_value_valid(key,v))return false;
                memory.store(GuestAddress{target.root+D9_MIRROR_SAMPLER+state_key*4},32,v);memory.store(GuestAddress{target.root+D9_MIRROR_SAMPLER_VALID+state_key},8,1);target.sampler[state_key]=v;
            }else if(kind==3){
                const auto frequency=static_cast<std::uint32_t>(arg(2)),mode=frequency&0xc0000000U;
                if(a1>=16 || !(frequency&0x3fffffffU) || mode==0xc0000000U || (mode==0x80000000U && a1==0))return false;
                target.stream_frequency[a1]=frequency;
            }else{
                const auto incoming_address=arg(1);if(!incoming_address)return false;
                auto& bound=kind==7?target.vertex_declaration:target.shaders[kind==9?1:0];
                if(bound!=incoming_address){
                    const auto next=d3d9_->objects.find(incoming_address);
                    if(next==d3d9_->objects.end() || !next->second || next->second->kind!=(kind==7?Kind::VertexDeclaration:kind==9?Kind::PixelShader:Kind::VertexShader) || next->second->parent!=target.root)return false;
                    if(bound){
                        const auto previous=d3d9_->objects.find(bound);
                        if(previous==d3d9_->objects.end() || !previous->second || !previous->second->bound || (!previous->second->references && previous->second->bound==1))return false;
                        --previous->second->bound;
                    }
                    ++next->second->bound;bound=incoming_address;
                }
                if(kind==7)target.fvf=0;
            }
            arg.return_to(state,0);
            return true;
        }
        const auto address=arg(kind==5?1:2);if(!address)return false;
        std::uint64_t* binding=nullptr;
        if(kind==4){if(a1>=16)return false;binding=a1?&target.extra_streams[a1-1].buffer:&target.vertex_buffer;}
        else if(kind==5)binding=&target.index_buffer;
        else{if(!(a1<16 || (a1>=257 && a1<=260)))return false;const auto slot=texture_slot(a1);binding=slot?&target.extra_textures[slot-1]:&target.texture;}
        const auto next=d3d9_->objects.find(address);
        if(next==d3d9_->objects.end() || !next->second || next->second->parent!=target.root)return false;
        auto& incoming=*next->second;
        if(kind==4){if(incoming.kind!=Kind::VertexBuffer || static_cast<std::uint32_t>(arg(3))>=incoming.pixels.size() || static_cast<std::uint32_t>(arg(4))>256)return false;}
        else if(kind==5){if(incoming.kind!=Kind::IndexBuffer)return false;}
        else if(!texture_kind(incoming.kind) || incoming.pool>1)return false;
        if(*binding!=address){
            if(*binding){
                const auto previous=d3d9_->objects.find(*binding);
                if(previous==d3d9_->objects.end() || !previous->second || !previous->second->bound || (!previous->second->references && previous->second->bound==1))return false;
                --previous->second->bound;
            }
            ++incoming.bound;*binding=address;
        }
        if(kind==4){
            const auto offset=static_cast<std::uint32_t>(arg(3)),stride=static_cast<std::uint32_t>(arg(4));
            if(a1){target.extra_streams[a1-1].offset=offset;target.extra_streams[a1-1].stride=stride;}else{target.stream_offset=offset;target.stream_stride=stride;}
        }
    }
    arg.return_to(state,0);
    return true;
}catch(const MemoryFault&){return false;}catch(const HostCallFault&){return false;}
namespace {
// D3DXLoadSurfaceFromMemory 的原始記憶體來源轉成目標格式的緊密列資料：格式展開、色鍵與濾波與本層表面路徑相同，
// 供外部（非本層）目標表面經 LockRect 寫入。
std::vector<std::uint8_t> d3dx_convert_memory(GuestMemory& memory,std::uint64_t pixels,std::uint32_t legacy,std::uint32_t pitch,std::uint64_t palette,std::uint64_t source_rect,
                                              std::uint32_t filter,std::uint32_t key,std::uint32_t target_format,std::array<unsigned,3> destination_size){
    const auto read=[&](std::uint64_t address,std::size_t size){std::vector<std::uint8_t> data(size);memory.read(GuestAddress{address},data);return data;};
    const auto word=[](const std::vector<std::uint8_t>& b,std::size_t at){std::uint32_t value{};std::memcpy(&value,b.data()+at,4);return value;};
    require(pixels && source_rect);require(!depth_format(legacy));
    unsigned format=legacy==24?86:legacy==30?115:legacy==33?28:(legacy==20 || legacy==27 || legacy==29 || legacy==40 || legacy==41 || legacy==52)?28:native_format(legacy);
    require(format);
    const auto block=graphics_format_bc_family(format)?4U:1U;
    const auto rect=read(source_rect,16);const std::array<unsigned,4> box{word(rect,0),word(rect,4),word(rect,8),word(rect,12)};
    require(box[0]<box[2] && box[1]<box[3]);
    const auto left=box[0]/block*block,top=box[1]/block*block;const std::array<unsigned,3> size{box[2]-left,box[3]-top,1};
    require(size[0]<=16384 && size[1]<=16384);
    const unsigned unit=legacy==20?3:(legacy==27 || legacy==41 || legacy==52)?1:(legacy==29 || legacy==40)?2:graphics_format_pitch(format,block,block)[0];
    const auto rows=(size[1]+block-1)/block;const auto row_bytes=std::uint64_t((size[0]+block-1)/block)*unit;
    // pitch 只在讀取多列（區塊）時使用：單列時與官方相同不檢查（小於一個壓縮區塊寬的 mip 常傳入未補齊的 pitch）。
    require((rows<=1 || std::uint64_t(pitch)>=(std::uint64_t(box[2])+block-1)/block*unit) && row_bytes*rows<=512U*1024U*1024U);
    std::vector<std::uint8_t> source(static_cast<std::size_t>(row_bytes*rows));
    for(unsigned y=0;y<rows;++y){const auto row=read(pixels+std::uint64_t(top/block+y)*pitch+std::uint64_t(left/block)*unit,static_cast<std::size_t>(row_bytes));std::memcpy(source.data()+std::size_t(y)*row_bytes,row.data(),row.size());}
    const std::array<unsigned,6> source_box{box[0]-left,box[1]-top,0,size[0],size[1],1};
    if(legacy==50 || legacy==51 || legacy==81){source=sampled_pixels(source,legacy);format=sampled_format(legacy);}
    else if(legacy==24 || legacy==30){for(std::size_t at=1;at<source.size();at+=2)source[at]|=legacy==24?0x80:0xf0;}
    else if(legacy==33){for(std::size_t at=3;at<source.size();at+=4)source[at]=255;}
    else if(legacy==20 || legacy==27 || legacy==29 || legacy==40 || legacy==41 || legacy==52){
        const unsigned step=legacy==20?3:(legacy==29 || legacy==40)?2:1;std::vector<std::uint8_t> colors;if(legacy==40 || legacy==41){require(palette);colors=read(palette,1024);}
        std::vector<std::uint8_t> rgba(source.size()/step*4);
        for(std::size_t i=0;i<rgba.size()/4;++i){const auto* in=source.data()+i*step;auto* out=rgba.data()+i*4;
            if(legacy==20){out[0]=in[2];out[1]=in[1];out[2]=in[0];out[3]=255;}
            else if(legacy==40 || legacy==41){std::copy_n(colors.data()+unsigned(in[0])*4,4,out);if(legacy==40)out[3]=in[1];}
            else if(legacy==52){out[0]=out[1]=out[2]=static_cast<std::uint8_t>((in[0]&15)*17);out[3]=static_cast<std::uint8_t>((in[0]>>4)*17);}
            else {out[0]=static_cast<std::uint8_t>(((in[0]>>5)*255+3)/7);out[1]=static_cast<std::uint8_t>((((in[0]>>2)&7)*255+3)/7);out[2]=static_cast<std::uint8_t>((in[0]&3)*85);out[3]=legacy==29?in[1]:255;}
        }
        source=std::move(rgba);format=28;
    }
    if(filter==UINT32_MAX)filter=0x80004U;
    require((filter&15)>=1 && (filter&15)<=5 && !(filter&~0x7f000fU));
    if(key){
        const std::array<unsigned,6> full{0U,0U,0U,size[0],size[1],size[2]};
        auto colors=texture_image::transform(source,format,size,full,28,size,1);auto values=texture_image::transform(source,format,size,full,2,size,1);
        for(std::size_t at=0;at<colors.size();at+=4){const auto color=(unsigned(colors[at+3])<<24)|(unsigned(colors[at])<<16)|(unsigned(colors[at+1])<<8)|colors[at+2];if(color==key)std::fill_n(values.data()+at*4,16,0);}
        source=std::move(values);format=2;
    }
    return texture_image::transform(source,format,size,source_box,target_format,destination_size,filter);
}
}
namespace {
// 動態頂點／索引緩衝改名與常數更新沿用後端 graphics_write_discard（D3D11 Map(DISCARD) 同一機制），不每次新建 Metal 緩衝。
// 三國志 XI 每幀約 420 次 VertexBuffer Lock／Unlock，每次都新配置整份緩衝。X64ARM_D3D9_DISCARD_RENAME=0 關閉作對照。
bool d3d9_discard_rename(){static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D9_DISCARD_RENAME");return !text || std::string_view(text)!="0";}();return value;}
}
std::optional<std::uint32_t> WindowsServices::invoke_d3d9(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const bool validate_d3d8=service.symbol=="ValidatePixelShader" || service.symbol=="ValidateVertexShader";
    const bool shader_validator=validate_d3d8 || service.symbol=="Direct3DShaderValidatorCreate9" || service.symbol.starts_with("ShaderValidator.");
    if(!shader_validator && !runtime_.network.external_io)throw HostCallFault("Direct3D 9 Metal 裝置不支援 deterministic compare");
    if(!d3d9_)d3d9_=std::make_shared<D3D9State>();auto& bridge=*d3d9_;
#include "d3d9_validator_handlers.inc"
    const WindowsCall arg(state,memory,service);ServiceSymbol symbol{service.symbol};const unsigned ps=x86_?4:8;const auto pb=static_cast<std::uint8_t>(ps*8);
    // 狀態設定的前置路徑（見 d3d9_redundant_state）。worker 分派在資格判定前已做過同一檢查（持同一把圖形鎖，結果不會變），不重做。
    if(!std::exchange(detail::d3d9_front_checked(),false) && d3d9_redundant_state(state,memory,service))return std::nullopt;
    std::vector<GuestCallback> private_callbacks;
    const auto private_ref=[&](std::uint64_t pointer,unsigned slot){const auto table=memory.load(GuestAddress{pointer},pb);private_callbacks.push_back({memory.load(GuestAddress{table+slot*ps},pb),{pointer}});};
    const auto u=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
#include "dxfile_legacy_stream.inc"
    // D3DX 與官方相同只經 IDirect3DDevice9 介面使用裝置：裝置不是本層物件（例如 Steam overlay 或程式自己的包裝代理）時，
    // 經其 vtable 的 CreateTexture(23)／CreateVolumeTexture(24)／CreateCubeTexture(25) 建立，參數預設值與本層實作相同。
    if((symbol=="D3DXCreateTexture" || symbol=="D3DXCreateCubeTexture" || symbol=="D3DXCreateVolumeTexture") && arg(0) && !bridge.objects.contains(arg(0))){
        return service_callback::invoke<std::optional<std::uint32_t>>(this,threads_.current,state,memory,service.symbol,
            [this](GuestState& s,GuestMemory& m,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){start_callbacks(s,m,{{target,std::move(args)}},Continuation::NestedResult,id);},
            [this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(s,m,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
                const auto done=[&](std::uint32_t hr){call.return_to(s,hr);return std::optional<std::uint32_t>{};};
                const auto v=[&](unsigned i){return static_cast<std::uint32_t>(call(i));};
                const bool cube=service.symbol=="D3DXCreateCubeTexture",volume=service.symbol=="D3DXCreateVolumeTexture";
                const unsigned base=cube?2U:volume?4U:3U,destination=base+4U;
                const auto device=call(0),out=call(destination);
                if(!out)co_return done(0x8876086cU);
                try{
                    m.store(GuestAddress{out},bits,0);
                    const auto width=v(1)==UINT32_MAX?256U:v(1),height=v(2)==UINT32_MAX?256U:v(2),depth=v(3)==UINT32_MAX?256U:v(3);
                    const auto levels=v(base)==UINT32_MAX?0U:v(base),usage=v(base+1),format=v(base+2)?v(base+2):21U,pool=v(base+3);
                    const auto table=m.load(GuestAddress{device},bits);
                    const auto method=m.load(GuestAddress{table+(cube?25U:volume?24U:23U)*unit},bits);
                    std::vector<std::uint64_t> args{device,width};
                    if(!cube)args.push_back(height);
                    if(volume)args.push_back(depth);
                    args.insert(args.end(),{levels,usage,format,pool,out,0});
                    co_return done(co_await service_callback::call(method,std::move(args)));
                }catch(const MemoryFault&){co_return done(0x8876086cU);}
            });
    }
    // 外部目標表面（程式自己的代理或 overlay 包裝）：與官方 D3DX 相同經 IDirect3DSurface9::GetDesc(12)／LockRect(13)／UnlockRect(14) 寫入。
    if(symbol=="D3DXLoadSurfaceFromMemory" && arg(0) && !bridge.objects.contains(arg(0))){
        return service_callback::invoke<std::optional<std::uint32_t>>(this,threads_.current,state,memory,service.symbol,
            [this](GuestState& s,GuestMemory& m,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){start_callbacks(s,m,{{target,std::move(args)}},Continuation::NestedResult,id);},
            [this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(s,m,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
                const auto done=[&](std::uint32_t hr){call.return_to(s,hr);return std::optional<std::uint32_t>{};};
                const auto v=[&](unsigned i){return static_cast<std::uint32_t>(call(i));};
                const auto surface=call(0);const auto scratch=allocate_heap(m,64);if(!scratch)co_return done(out_of_memory);
                struct Scratch {WindowsServices& self;GuestState& state;GuestMemory& memory;std::uint64_t pointer;~Scratch(){(void)self.free_heap(memory,pointer,state);}} cleanup{*this,s,m,scratch};
                const auto method=[&](unsigned slot){const auto table=m.load(GuestAddress{surface},bits);return m.load(GuestAddress{table+slot*unit},bits);};
                std::vector<std::uint8_t> converted;std::array<std::uint32_t,2> layout{};
                try{
                    const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(method(12),{surface,scratch}));
                    if(hr&0x80000000U)co_return done(hr);
                    const auto format=static_cast<std::uint32_t>(m.load(GuestAddress{scratch},32));
                    const auto width=static_cast<unsigned>(m.load(GuestAddress{scratch+24},32)),height=static_cast<unsigned>(m.load(GuestAddress{scratch+28},32));
                    std::array<unsigned,4> destination{0,0,width,height};
                    if(call(2))for(unsigned i=0;i<4;++i)destination[i]=static_cast<unsigned>(m.load(GuestAddress{call(2)+i*4},32));
                    require(destination[0]<destination[2] && destination[1]<destination[3] && destination[2]<=width && destination[3]<=height);
                    const auto target=native_format(format);require(target && !depth_format(format));
                    if(graphics_format_bc_family(target))require(!(destination[0]%4) && !(destination[1]%4) && (!(destination[2]%4) || destination[2]==width) && (!(destination[3]%4) || destination[3]==height));
                    const std::array<unsigned,3> size{destination[2]-destination[0],destination[3]-destination[1],1};
                    converted=d3dx_convert_memory(m,call(3),v(4),v(5),call(6),call(7),v(8),v(9),target,size);
                    const auto rows=graphics_format_pitch(target,size[0],size[1]);layout={rows[0],rows[1]};
                    require(converted.size()>=std::size_t(layout[0])*layout[1]);
                }catch(const Failure& error){if(d3d9_trace_graphics_errors())std::fprintf(stderr,"[d3d9] %s HRESULT=%08x (%s:%u)\n",std::string(service.symbol).c_str(),error.value,error.where.file_name(),error.where.line());co_return done(error.value);}catch(const MemoryFault&){co_return done(invalid);}catch(const texture_image::Error& error){co_return done(error.hresult);}
                const auto locked=static_cast<std::uint32_t>(co_await service_callback::call(method(13),{surface,scratch+32,call(2),0}));
                if(locked&0x80000000U)co_return done(locked);
                std::uint32_t result=0;
                try{
                    const auto pitch=static_cast<std::int32_t>(m.load(GuestAddress{scratch+32},32));const auto base=m.load(GuestAddress{scratch+32+unit},bits);
                    for(unsigned y=0;y<layout[1];++y)m.write(GuestAddress{base+static_cast<std::uint64_t>(static_cast<std::int64_t>(y)*pitch)},std::span<const std::uint8_t>(converted.data()+std::size_t(y)*layout[0],layout[0]));
                }catch(const MemoryFault&){result=invalid;}
                const auto unlocked=static_cast<std::uint32_t>(co_await service_callback::call(method(14),{surface}));
                co_return done(result?result:unlocked);
            });
    }
    // 外部裝置的 D3DXCreateTextureFromFileInMemory(Ex)：與官方相同經裝置 CreateTexture(23) 建立，逐層 GetSurfaceLevel(18)，
    // 以表面 GetDesc／LockRect／UnlockRect 寫入；尺寸、層數、格式預設值與各層來源（原始層或前一層濾波）同本層實作。
    if((symbol=="D3DXCreateTextureFromFileInMemoryEx" || symbol=="D3DXCreateTextureFromFileInMemory") && arg(0) && !bridge.objects.contains(arg(0))){
        return service_callback::invoke<std::optional<std::uint32_t>>(this,threads_.current,state,memory,service.symbol,
            [this](GuestState& s,GuestMemory& m,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){start_callbacks(s,m,{{target,std::move(args)}},Continuation::NestedResult,id);},
            [this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(s,m,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
                const auto done=[&](std::uint32_t hr){call.return_to(s,hr);return std::optional<std::uint32_t>{};};
                const auto v=[&](unsigned i){return static_cast<std::uint32_t>(call(i));};
                const bool extended=service.symbol.ends_with("Ex");const unsigned destination=extended?14U:3U;
                const auto device=call(0),out=call(destination);if(!out)co_return done(invalid);
                const auto scratch=allocate_heap(m,96);if(!scratch)co_return done(out_of_memory);
                struct Scratch {WindowsServices& self;GuestState& state;GuestMemory& memory;std::uint64_t pointer;~Scratch(){(void)self.free_heap(memory,pointer,state);}} cleanup{*this,s,m,scratch};
                const auto method=[&](std::uint64_t object,unsigned slot){const auto table=m.load(GuestAddress{object},bits);return m.load(GuestAddress{table+slot*unit},bits);};
                texture_image::Decoded image;unsigned width{},height{},levels{},format{},filter{},mip_filter{},key{};std::uint32_t usage{},pool{1};
                try{
                    m.store(GuestAddress{out},bits,0);
                    require(call(1) && v(2));std::uint64_t size=v(2);if(const auto mapping=m.query(GuestAddress{call(1)});mapping && mapping->base.value+mapping->size>call(1))size=std::min<std::uint64_t>(size,mapping->base.value+mapping->size-call(1));require(size<=512U*1024U*1024U);std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));m.read(GuestAddress{call(1)},bytes);
                    image=texture_image::decode(bytes);const auto& d=image.desc;require(d.dimension==3 && d.layers==1 && !image.pixels.empty(),0x88760b59U);
                    const auto dimension=[](unsigned requested,unsigned original){return !requested || requested==UINT32_MAX?std::bit_ceil(original):requested>=UINT32_MAX-2?original:requested;};
                    width=dimension(extended?v(3):0,d.width);height=dimension(extended?v(4):0,d.height);
                    const auto requested_levels=extended?v(5):0U;levels=requested_levels==UINT32_MAX-2?d.levels:requested_levels==UINT32_MAX?0U:requested_levels;
                    const auto requested_format=extended?v(7):0U;format=!requested_format || requested_format==UINT32_MAX-2?legacy_format(d.format):requested_format;
                    usage=extended?v(6):0U;pool=extended?v(8):1U;filter=extended && v(9)!=UINT32_MAX?v(9):4U;mip_filter=extended && v(10)!=UINT32_MAX?v(10):5U;key=extended?v(11):0U;
                    if(extended)require(!call(13),unavailable);
                    require(native_format(format) && !depth_format(format));
                    if(key){texture_image::convert_format(image,28,1);image.desc.format=28;for(auto& data:image.pixels)for(std::size_t i=0;i<data.size();i+=4){const auto pixel=(unsigned(data[i+3])<<24)|(unsigned(data[i])<<16)|(unsigned(data[i+1])<<8)|data[i+2];if(pixel==key)std::fill_n(data.data()+i,4,0);}}
                }catch(const Failure& error){if(d3d9_trace_graphics_errors())std::fprintf(stderr,"[d3d9] %s HRESULT=%08x (%s:%u)\n",std::string(service.symbol).c_str(),error.value,error.where.file_name(),error.where.line());co_return done(error.value);}catch(const MemoryFault&){co_return done(invalid);}catch(const texture_image::Error& error){co_return done(error.hresult);}
                auto hr=static_cast<std::uint32_t>(co_await service_callback::call(method(device,23),{device,width,height,levels,usage,format,pool,scratch,0}));
                if(hr&0x80000000U)co_return done(hr);
                const auto final_texture=m.load(GuestAddress{scratch},bits);
                // DEFAULT pool 且非 DYNAMIC 的貼圖不能 LockRect：與官方相同先寫入 SYSTEMMEM 暫存貼圖，再以 UpdateTexture(31) 上傳。
                const bool staged=pool==0 && !(usage&0x200U);std::uint64_t texture=final_texture;
                if(staged){
                    hr=static_cast<std::uint32_t>(co_await service_callback::call(method(device,23),{device,width,height,levels,0,format,2,scratch,0}));
                    if(hr&0x80000000U){(void)co_await service_callback::call(method(final_texture,2),{final_texture});co_return done(hr);}
                    texture=m.load(GuestAddress{scratch},bits);
                }
                const auto count=static_cast<unsigned>(co_await service_callback::call(method(texture,13),{texture}));
                const auto target=native_format(format);std::vector<std::uint8_t> previous;std::array<unsigned,2> previous_size{};std::uint32_t failure=0;
                for(unsigned level=0;level<count && !failure;++level){
                    hr=static_cast<std::uint32_t>(co_await service_callback::call(method(texture,18),{texture,level,scratch+8}));
                    if(hr&0x80000000U){failure=hr;break;}
                    const auto surface=m.load(GuestAddress{scratch+8},bits);
                    hr=static_cast<std::uint32_t>(co_await service_callback::call(method(surface,12),{surface,scratch+16}));
                    std::vector<std::uint8_t> converted;std::array<std::uint32_t,2> layout{};std::array<unsigned,2> size{};
                    if(!(hr&0x80000000U))try{
                        size={static_cast<unsigned>(m.load(GuestAddress{scratch+16+24},32)),static_cast<unsigned>(m.load(GuestAddress{scratch+16+28},32))};
                        const bool original=level<image.desc.levels;
                        const std::array<unsigned,3> source_size=original?std::array<unsigned,3>{std::max(1U,image.desc.width>>level),std::max(1U,image.desc.height>>level),1U}:std::array<unsigned,3>{previous_size[0],previous_size[1],1U};
                        const auto& source=original?image.pixels.at(level):previous;
                        converted=texture_image::transform(source,original?image.desc.format:target,source_size,{0,0,0,source_size[0],source_size[1],1},target,{size[0],size[1],1},level?mip_filter:filter);
                        const auto rows=graphics_format_pitch(target,size[0],size[1]);layout={rows[0],rows[1]};require(converted.size()>=std::size_t(layout[0])*layout[1]);
                    }catch(const Failure& error){hr=error.value;if(d3d9_trace_graphics_errors())std::fprintf(stderr,"[d3d9] %s level HRESULT=%08x (%s:%u)\n",std::string(service.symbol).c_str(),error.value,error.where.file_name(),error.where.line());}catch(const texture_image::Error& error){hr=error.hresult;}catch(const MemoryFault&){hr=invalid;}
                    if(!(hr&0x80000000U)){
                        hr=static_cast<std::uint32_t>(co_await service_callback::call(method(surface,13),{surface,scratch+48,0,0}));
                        if(!(hr&0x80000000U)){
                            try{const auto pitch=static_cast<std::int32_t>(m.load(GuestAddress{scratch+48},32));const auto base=m.load(GuestAddress{scratch+48+unit},bits);
                                for(unsigned y=0;y<layout[1];++y)m.write(GuestAddress{base+static_cast<std::uint64_t>(static_cast<std::int64_t>(y)*pitch)},std::span<const std::uint8_t>(converted.data()+std::size_t(y)*layout[0],layout[0]));
                            }catch(const MemoryFault&){hr=invalid;}
                            const auto unlocked=static_cast<std::uint32_t>(co_await service_callback::call(method(surface,14),{surface}));if(!(hr&0x80000000U))hr=unlocked;
                        }
                    }
                    (void)co_await service_callback::call(method(surface,2),{surface});
                    if(hr&0x80000000U){failure=hr;break;}
                    previous=std::move(converted);previous_size=size;
                }
                if(staged){
                    if(!failure){hr=static_cast<std::uint32_t>(co_await service_callback::call(method(device,31),{device,texture,final_texture}));if(hr&0x80000000U)failure=hr;}
                    (void)co_await service_callback::call(method(texture,2),{texture});texture=final_texture;
                }
                if(!failure){
                    try{
                        if(extended && call(12)){const auto& d=image.desc;const std::array<unsigned,7> info{d.width,d.height,d.depth,d.levels,legacy_format(d.format),3U,image.file_format};m.write(GuestAddress{call(12)},std::span(reinterpret_cast<const std::uint8_t*>(info.data()),sizeof(info)));}
                        m.store(GuestAddress{out},bits,texture);
                    }catch(const MemoryFault&){failure=invalid;}
                }
                if(failure)(void)co_await service_callback::call(method(texture,2),{texture});
                co_return done(failure);
            });
    }
    if(symbol.starts_with("D3DPERF_")){
        std::uint32_t result=0;
        if(symbol=="D3DPERF_GetStatus")result=bridge.perf.active()?1:0;
        else if(symbol=="D3DPERF_SetOptions")bridge.perf.options(u(0));
        else if(symbol=="D3DPERF_EndEvent")result=bridge.perf.end(threads_.current);
        else if(symbol=="D3DPERF_QueryRepeatFrame")result=0; // 記錄器沒有提出 frame replay 請求。
        else if(bridge.perf.active()){
            const auto name=arg(1)?utf16_to_utf8(read_utf16(memory,GuestAddress{arg(1)},32768)):std::string{};
            if(symbol=="D3DPERF_BeginEvent")result=bridge.perf.begin(threads_.current,u(0),name);
            else bridge.perf.marker(threads_.current,u(0),name,symbol=="D3DPERF_SetRegion");
        }else if(symbol=="D3DPERF_BeginEvent")result=UINT32_MAX;
        arg.return_to(state,result);return std::nullopt;
    }
    const auto return_scalar=[&](double value,bool single){
        if(x86_){const auto top=((state.x87_status>>11)+7U)&7U;const auto converted=f64_to_extF80({std::bit_cast<std::uint64_t>(value)});state.x87[top]={converted.signif,converted.signExp};state.x87_status=static_cast<std::uint16_t>((state.x87_status&~0x3800U)|(top<<11));state.x87_tag=static_cast<std::uint16_t>((state.x87_tag&~(3U<<(top*2)))|(x87_tag(state.x87[top])<<(top*2)));}
        else {const std::uint64_t raw=single?std::bit_cast<std::uint32_t>(static_cast<float>(value)):std::bit_cast<std::uint64_t>(value);for(unsigned i=0;i<(single?4U:8U);++i)state.xmm[0][i]=static_cast<std::uint8_t>(raw>>(8*i));}
    };
    const auto read=[&](std::uint64_t address,std::size_t size){std::vector<std::uint8_t> data(size);memory.read(GuestAddress{address},data);return data;};
    const auto shader_code=[&](std::uint64_t address){require(address);auto code=read(address,4);const auto version=word(code,0);const bool pixel=(version>>16)==0xffff;require(pixel || (version>>16)==0xfffe || version==0x54580100);
                    // SM2/3 指令內帶 operand 長度；SM1 由公開 token 規則掃描至 END，完整合法性由編譯器檢查。
                    bool ended=false;
                    for(std::size_t at=1;at<1048576;){
                        const auto token=static_cast<std::uint32_t>(memory.load(GuestAddress{address+at*4},32));
                        const auto length=legacy_shader_instruction_words(version,token);
                        require(length && at+*length<=1048576);
                        auto instruction=read(address+at*4,std::size_t(*length)*4);
                        code.insert(code.end(),instruction.begin(),instruction.end());
                        if((token&0xffffU)==0xffffU){ended=true;break;}
                        at+=*length;
                    }
                    require(ended);return code;};
    if(validate_d3d8){
        const bool pixel=symbol=="ValidatePixelShader";
        constexpr std::uint32_t failure=0x80004005U;
        const auto finish=[&](std::uint32_t hr){arg.return_to(state,hr);return std::optional<std::uint32_t>{};};
        // 像素版本收到 NULL code 時會保留呼叫端的錯誤字串指標。
        if(pixel && !arg(0))return finish(failure);
        std::optional<std::string> error;
        try{
            if(!arg(0))error="Missing vertex shader bytecode.";
            else{
                const auto version=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)},32));
                const auto base=pixel?0xffff0100U:0xfffe0100U;
                d3d8_validation::Limits limits;
                if(version<base || version>base+(pixel?4U:1U))error="Unsupported shader version.";
                const auto caps=arg(pixel?1:2);
                if(!error && caps){
                    if(memory.load(GuestAddress{caps+(pixel?204U:196U)},32)<version)error="Shader version exceeds device capabilities.";
                    if(!pixel){
                        limits.streams=static_cast<std::uint32_t>(memory.load(GuestAddress{caps+188},32));
                        limits.stride=static_cast<std::uint32_t>(memory.load(GuestAddress{caps+192},32));
                        limits.constants=static_cast<std::uint32_t>(memory.load(GuestAddress{caps+200},32));
                    }
                }
                std::bitset<16> inputs;
                if(!pixel && !error){
                    if(const auto issue=d3d8_validation::declaration(memory,arg(1),limits,inputs))error=issue;
                }
                if(!error)error=d3d8_validation::program(shader_code(arg(0)),pixel,limits,inputs);
            }
        }catch(const Failure&){error="Malformed shader instruction stream.";}
        catch(const MemoryFault&){error="Unreadable shader or vertex declaration.";}
        catch(const std::bad_alloc&){return finish(out_of_memory);}
        if(const auto output=arg(pixel?3:4)){
            std::uint64_t buffer=0;
            try{
                const std::string_view message=error && u(pixel?2:3)?std::string_view(*error):std::string_view{};
                memory.store(GuestAddress{output},pb,0);
                buffer=allocate_heap(memory,message.size()+1);
                if(!buffer)return finish(out_of_memory);
                if(!message.empty())memory.write(GuestAddress{buffer},std::span(reinterpret_cast<const std::uint8_t*>(message.data()),message.size()));
                memory.store(GuestAddress{buffer+message.size()},8,0);
                memory.store(GuestAddress{output},pb,buffer);
            }catch(const MemoryFault&){if(buffer)(void)free_heap(memory,buffer,state);return finish(failure);}
        }
        return finish(error?failure:0);
    }
    const auto store_pointer=[&](std::uint64_t address,std::uint64_t pointer){require(address!=0);memory.store(GuestAddress{address},pb,pointer);};
    const auto output=[&](unsigned i){store_pointer(arg(i),0);};
    const auto get=[&](std::uint64_t address,Kind kind){const auto it=bridge.objects.find(address);require(it!=bridge.objects.end() && it->second->kind==kind);return it->second;};
    const auto get_texture=[&](std::uint64_t address){const auto it=bridge.objects.find(address);require(it!=bridge.objects.end() && texture_kind(it->second->kind));return it->second;};
#include "graphics_fullscreen_window.inc"
    std::function<std::uint32_t(std::uint64_t)> release;
    std::function<void(const std::shared_ptr<Object>&)> destroy;
    // 引用從 0 變 1 時持有父物件，與 release_body 歸零時一律放開父物件對稱。建立時已由 create 持有父物件；只靠綁定存活、引用為 0 的物件
    // （SetFVF 的內部頂點宣告、程式已放開但仍綁定的著色器、D3D8 handle）被狀態區塊擷取等再持有時，原本只有資源與隱含物件會補持有父物件。
    const auto hold=[&](const std::shared_ptr<Object>& value){require(value->references<UINT32_MAX);
        if(value->parent && !value->references){auto parent=bridge.objects.at(value->parent);require(parent->references<UINT32_MAX);++parent->references;}return ++value->references;};
    const auto drop_binding=[&](std::uint64_t& binding){if(!binding)return;auto entry=bridge.objects.at(binding);binding=0;require(entry->bound!=0);--entry->bound;if(!entry->references && !entry->bound)destroy(entry);};
    const auto bind_target=[&](std::uint64_t& binding,std::uint64_t address){
        if(binding==address)return;
        if(address){auto surface=get(address,Kind::Surface);++surface->bound;auto owner=bridge.objects.at(surface->parent);if(texture_kind(owner->kind))++owner->bound;}
        const auto previous=binding;binding=address;if(!previous)return;
        auto surface=get(previous,Kind::Surface);require(surface->bound!=0);--surface->bound;auto owner=bridge.objects.at(surface->parent);
        if(texture_kind(owner->kind)){require(owner->bound!=0);if(!--owner->bound && !owner->references)destroy(owner);}
        else if(!surface->implicit && !surface->bound && !surface->references)destroy(surface);
    };
    const auto unbind_targets=[&](Object& device){for(auto& target:device.render_targets)bind_target(target,0);bind_target(device.depth_target,0);};
    const auto unbind=[&](Object& device){for(auto& [fvf,pointer]:device.fvf_declarations){(void)fvf;auto pinned=pointer;if(bridge.objects.contains(pinned))drop_binding(pinned);}device.fvf_declarations.clear();for(auto& shader:device.shaders)drop_binding(shader);drop_binding(device.vertex_declaration);drop_binding(device.texture);for(auto& texture:device.extra_textures)drop_binding(texture);drop_binding(device.vertex_buffer);drop_binding(device.index_buffer);for(auto& stream:device.extra_streams){drop_binding(stream.buffer);stream.offset=stream.stride=0;}device.stream_frequency.fill(1);device.stream_offset=device.stream_stride=0;};
    const auto saved_bindings=[](const Object& value){std::array<std::uint64_t,40> pointers{value.shaders[0],value.shaders[1],value.vertex_declaration,value.texture,value.vertex_buffer,value.index_buffer};std::copy(value.extra_textures.begin(),value.extra_textures.end(),pointers.begin()+6);for(unsigned i=0;i<15;++i)pointers[25+i]=value.extra_streams[i].buffer;return pointers;};
    const auto destroy_body=[&](const std::shared_ptr<Object>& value){
        // 協調者本地呼叫時其他 worker 仍在執行：銷毀可能釋放客體 heap、還原全螢幕視窗或啟動私有資料回呼，
        // 物件已無引用與綁定，延到下一次完整 D3D9 呼叫依序銷毀（與 D3D11 本地路徑的延後銷毀契約相同）。
        if(d3d9_local_call_){bridge.deferred_destroys.push_back(value->root);return;}
        if(value->animation_set){auto& set=*value->animation_set;if(set.guest_name)(void)free_heap(memory,set.guest_name,state);for(const auto& animation:set.animations)if(animation.guest_name)(void)free_heap(memory,animation.guest_name,state);}
        if(value->animation_controller){for(auto pointer:value->animation_controller->sets)release(pointer);for(const auto& track:value->animation_controller->tracks)if(track.set)release(track.set);}
        if(value->skin)for(auto& bone:value->skin->bones){if(bone.guest_name)(void)free_heap(memory,bone.guest_name,state);if(bone.guest_offset)(void)free_heap(memory,bone.guest_offset,state);}
        const auto release_effect_value=[&](const std::shared_ptr<fx9::Value>& item){if(item.use_count()==1)for(auto pointer:item->interfaces)if(pointer)release(pointer);};
        if(value->effect){auto& fx=*value->effect;for(const auto& [key,item]:fx.recorded_values){(void)key;release_effect_value(item);}for(const auto& update:fx.recording_updates)if(update.texture)release(update.texture);for(const auto& [key,updates]:fx.blocks){(void)key;for(const auto& update:updates)if(update.texture)release(update.texture);}for(const auto& item:fx.values)release_effect_value(item);fx.values.clear();for(const auto& [key,pointer]:fx.shaders){(void)key;release(pointer);}for(auto pointer:fx.allocations)(void)free_heap(memory,pointer,state);if(fx.manager)private_ref(fx.manager,2);if(fx.pool)release(fx.pool);}
        if(value->effect_pool)for(const auto& [key,item]:value->effect_pool->values){(void)key;release_effect_value(item);}

        for(const auto& [key,data]:value->private_data){(void)key;if(data.second)private_ref(data.second,2);}
        if(value->saved){for(auto pointer:saved_bindings(*value->saved))if(pointer){if(value->legacy8)drop_binding(pointer);else release(pointer);}value->saved.reset();}
        for(auto pointer:value->helper_refs)if(pointer)release(pointer);
        for(const auto& item:value->sprites)if(item.retained)release(item.texture);
        for(const auto& [key,pointer]:value->font_textures){(void)key;release(pointer);}
        if(value->font_dc){auto it=gui_.contexts.find(value->font_dc);if(it!=gui_.contexts.end()){if(it->second.bitmap)gui_.bitmaps.erase(it->second.bitmap);erase_gui_dc(value->font_dc);}gui_.fonts.erase(value->font_handle);}
        if(value->kind==Kind::Mesh || value->kind==Kind::PatchMesh || value->kind==Kind::PMesh || value->kind==Kind::SPMesh){if(value->vertex_buffer)release(value->vertex_buffer);if(value->index_buffer)release(value->index_buffer);}
        if(value->kind==Kind::Device){require(restore_graphics_fullscreen(*value),unavailable);unbind_targets(*value);if(value->recording)unbind(*value->recording);unbind(*value);
            // D3D8 著色器與狀態區塊 handle 不持有裝置：裝置銷毀時放開其綁定（狀態區塊先放開，其擷取的綁定隨之放開）。
            if(value->legacy8_state){const auto legacy=std::move(value->legacy8_state);const auto d8drop=[&](std::uint64_t pointer){if(pointer && bridge.objects.contains(pointer))drop_binding(pointer);};
                for(const auto& [token,block]:legacy->state_blocks){(void)token;d8drop(block);}
                for(const auto& [handle,entry]:legacy->vertex_shaders){(void)handle;d8drop(entry.shader);d8drop(entry.declaration);}
                for(const auto& [handle,entry]:legacy->pixel_shaders){(void)handle;d8drop(entry.shader);}}
            if(bridge.completed.size()<64)bridge.completed.push_back("d3d9_backend=Metal draws="+std::to_string(value->draws)+" frames="+std::to_string(value->frames)+"\n");
            for(auto address:value->swap_buffers)if(address!=value->back){const auto back=get(address,Kind::Surface);require(!back->references);if(back->mapped)(void)free_heap(memory,back->mapped,state);bridge.objects.erase(address);(void)free_heap(memory,address,state);}}
        // 附加交換鏈：放開自己的後緩衝。程式仍持有或仍綁定為 render target 的後緩衝改為一般表面，最後一個引用或綁定放開時銷毀。
        // 與裝置共用視窗的附加交換鏈：釋放呈現內容後把裝置的圖層掛回，視窗不停在原本的非 Metal 圖層。
        // 掛回會同步裝置的命令執行緒，可能帶出先前工作的背景例外：延到本物件的資源全部釋放後才做，例外只記入診斷，不中斷銷毀。
        std::shared_ptr<Object> rebind;
        if(value->kind==Kind::SwapChain && value->native){
            const auto window=value->window;value->present_staging.reset();value->native.reset();
            if(const auto parent=bridge.objects.find(value->parent);parent!=bridge.objects.end() && parent->second->native && parent->second->window==window)rebind=parent->second;
        }
        if(value->kind==Kind::SwapChain && !value->swap_buffers.empty()){
            const auto buffers=std::move(value->swap_buffers);value->swap_buffers.clear();value->back=0;
            for(auto address:buffers){const auto back=get(address,Kind::Surface);if(back->references || back->bound)back->implicit=false;else destroy(back);}
        }
        if(value->chain){auto chain=get(value->chain,Kind::SwapChain);require(!chain->references);bridge.objects.erase(chain->root);(void)free_heap(memory,chain->root,state);}
        if(!value->subresources.empty()){for(auto address:value->subresources){auto surface=get(address,value->kind==Kind::VolumeTexture?Kind::Volume:Kind::Surface);require(!surface->references);if(surface->mapped)(void)free_heap(memory,surface->mapped,state);bridge.objects.erase(address);(void)free_heap(memory,address,state);}}
        else if(value->back){const auto back=get(value->back,Kind::Surface);require(!back->references);if(back->mapped)(void)free_heap(memory,back->mapped,state);bridge.objects.erase(back->root);(void)free_heap(memory,back->root,state);}
        if(value->depth_back){auto depth=get(value->depth_back,Kind::Surface);require(!depth->references);bridge.objects.erase(depth->root);(void)free_heap(memory,depth->root,state);}
        if(value->mapped && value->mapped!=value->lock_shadow)(void)free_heap(memory,value->mapped,state);
        if(value->lock_shadow)(void)free_heap(memory,value->lock_shadow,state);
        bridge.objects.erase(value->root);(void)free_heap(memory,value->root,state);
        if(rebind && rebind->native){
            try{rebind->native->bind();}
            catch(const std::exception& error){if(bridge.completed.size()<64)bridge.completed.push_back(std::string("d3d9_swapchain_rebind_error=")+error.what()+"\n");}
            catch(...){if(bridge.completed.size()<64)bridge.completed.push_back("d3d9_swapchain_rebind_error=unknown\n");}
        }
    };
    const auto release_body=[&](std::uint64_t address)->std::uint32_t{
        const auto value=bridge.objects.at(address);require(value->references!=0);const auto remaining=--value->references;if(remaining)return remaining;
        if(!value->implicit && !value->bound)destroy(value);
        if(value->parent)release(value->parent);return 0;
    };
    // release／destroy 只參照本體（reference_wrapper 放得進小物件緩衝），每次呼叫不配置堆積。
    destroy=std::ref(destroy_body);release=std::ref(release_body);
    const auto create=[&](Kind kind,std::uint64_t parent=0,bool implicit=false,bool ex=false,bool legacy8_root=false){
        // COM 物件數不設固定上限；客體 heap、宿主配置及 GPU backing 各自保留實際額度檢查。
        // d3d8.dll 的物件（Direct3DCreate8 的 factory 及其建立的一切）使用 D3D8 vtable；D3D8 沒有的內部介面（狀態區塊、著色器、宣告）沿用 D3D9 表。
        // 常駐客體入口只替換與 D3D9 同名同 ABI 的共用方法，"D3D8*" 轉換入口一律走宿主。
        const bool legacy8=legacy8_root || (parent && bridge.objects.at(parent)->legacy8);
        const auto legacy_entries=legacy8?d3d8_methods(kind):std::span<const WindowsServiceDescriptor>{};
        const auto key=std::pair{kind,ex};
        if(legacy_entries.empty()?!bridge.tables.contains(key):!bridge.legacy8_tables.contains(kind)){auto entries=legacy_entries.empty()?methods(kind,ex):legacy_entries;const auto address=runtime_allocate(memory,{},entries.size()*ps);
            std::vector<std::uint64_t> targets(entries.size());
            for(std::size_t i=0;i<entries.size();++i){
                auto& target=targets[i];target=resolve(entries[i].family,entries[i].symbol).value;
                static const bool constants_enabled=[] {const auto* v=std::getenv("X64ARM_GUEST_D3D9_CONSTANTS");return !v || std::string_view(v)!="0";}();
                if(!entries[i].symbol.starts_with("D3D8") && (kind==Kind::Factory || (kind==Kind::Device && constants_enabled && !d3d9_trace_constants())))if(const auto image=runtime_.builtin_images.find(callback_return_.value+d3d9_formats::image_offset);image!=runtime_.builtin_images.end()){
                    const auto name=entries[i].symbol.substr(entries[i].symbol.find('.')+1);
                    if(const auto found=image->second.export_names.find(std::string(name));found!=image->second.export_names.end())target=image->first+found->second;
                }
            }
            // 工廠、交換鏈與裝置的方法由所屬 DLL 提供入口，供覆蓋層一類的函式攔截使用。裝置只換生命週期、資源建立與每幀少次的方法
            // （虛擬表開頭到 EndScene，以及 Ex 延伸）；設定狀態與繪製維持原入口，不讓每次呼叫多一段跳躍。
            if(kind==Kind::Factory || kind==Kind::SwapChain || kind==Kind::Device){
                const std::string_view module=legacy8?"d3d8.dll":"d3d9.dll";const std::span all(targets);
                const auto position=[&](std::string_view method){return static_cast<std::size_t>(std::ranges::find_if(entries,
                    [&](const auto& entry){return entry.symbol.substr(entry.symbol.find('.')+1)==method;})-entries.begin());};
                if(kind!=Kind::Device)publish_method_entries(state,memory,module,all);
                else{
                    const auto frame=position("EndScene"),extended=position("SetConvolutionMonoKernel");
                    if(frame<all.size())publish_method_entries(state,memory,module,all.first(frame+1));
                    if(extended<all.size())publish_method_entries(state,memory,module,all.subspan(extended));
                }
            }
            for(std::size_t i=0;i<targets.size();++i)memory.store(GuestAddress{address+i*ps},pb,targets[i]);
            if(legacy_entries.empty())bridge.tables[key]=address;else bridge.legacy8_tables[kind]=address;}
        const auto table=legacy_entries.empty()?bridge.tables.at(key):bridge.legacy8_tables.at(kind);
        static const bool light_objects=[] {const auto* value=std::getenv("X64ARM_D3D9_LIGHT_OBJECTS");return !value || std::string_view(value)!="0";}();
        auto value=light_objects && kind==Kind::VertexDeclaration?std::make_shared<Object>(LightObject{}):std::make_shared<Object>();value->root=allocate_heap(memory,kind==Kind::Device?D9_CONSTANT_DEVICE_BYTES:kind==Kind::LegacyXData?ps+16:ps);require(value->root!=0,out_of_memory);value->kind=kind;value->ex=ex;value->implicit=implicit;value->references=implicit?0:1;
        value->legacy8=legacy8;if(legacy8 && kind==Kind::Device)value->legacy8_state=std::make_shared<D3D8Device>();
        try{
            bridge.objects.emplace(value->root,value);memory.store(GuestAddress{value->root},pb,table);
            if(kind==Kind::Device){
                memory.fill(GuestAddress{value->root+8},0,D9_CONSTANT_DEVICE_BYTES-8);
                value->constants.bind(memory,value->root+D9_CONSTANT_DATA);
                for(const auto& entry:methods(kind,ex)){
                    const auto name=entry.symbol.substr(entry.symbol.find('.')+1);
                    if(name=="SetRenderState" || name=="SetSamplerState"){memory.store(GuestAddress{value->root+D9_MIRROR_HOST+(name=="SetSamplerState"?8U:0U)},pb,resolve(entry.family,entry.symbol).value);continue;}
                    if(name.find("ShaderConstant")==name.npos)continue;
                    const auto stage=name.find("Pixel")!=name.npos?1U:0U,register_set=name.back()=='F'?0U:name.back()=='I'?1U:2U;
                    const auto method=stage*6+register_set*2+(name.starts_with("Get")?1U:0U);
                    memory.store(GuestAddress{value->root+D9_CONSTANT_HOST+method*8},pb,resolve(entry.family,entry.symbol).value);
                }
            }
        }
        catch(...){bridge.objects.erase(value->root);(void)free_heap(memory,value->root,state);throw;}
        value->parent=parent;if(parent && !implicit)hold(bridge.objects.at(parent));return value;
    };
#include "d3d9_state_block.inc"
    const auto set_constants=[&](Object& device,unsigned stage,unsigned register_set,unsigned first,std::span<const std::uint8_t> bytes){
        const auto stride=d9_constant_stride(register_set),limit=d9_constant_limit(stage,register_set);
        require(first<=limit && bytes.size()%stride==0 && bytes.size()/stride<=limit-first);
        auto& target=device.recording?*device.recording:device;
        target.constants.write(stage,register_set,first*stride,bytes);
        if(device.recording)for(unsigned i=0;i<bytes.size()/stride;++i)target.state_mask.emplace(5+stage*3+register_set,first+i);
    };
    const auto visibility_slot=[&](Object& device){
        std::erase_if(device.active_queries,[](const auto& weak){const auto query=weak.lock();return !query || !query->query_active;});
        QuerySlot slot;if(device.active_queries.empty())return slot;
        if(!device.visibility_pool || device.visibility_cursor+8>65536){GraphicsResourceDesc desc;desc.width=65536;device.visibility_pool=device.native->graphics_resource(desc);device.native->graphics_write(GraphicsView{device.visibility_pool},std::vector<std::uint8_t>(65536),0,0);device.visibility_cursor=0;}
        slot={device.visibility_pool,device.visibility_cursor};device.visibility_cursor+=8;
        for(auto& weak:device.active_queries)if(auto query=weak.lock())query->query_slots.push_back(slot);
        return slot;
    };
    // D3D9Ex 和 DXGI 共用控制代碼與原生資源。只在發佈或開啟時進入共用圖形鎖。
    const auto shared_texture=[&](Object& device,unsigned width,unsigned height,unsigned format,std::uint64_t address,std::uint32_t& handle){
        require(device.ex && device.native && width && height && width<=16384 && height<=16384 && render_color_format(format));
        const auto value=memory.load(GuestAddress{address},pb);
        require(value<=UINT32_MAX);
        handle=static_cast<std::uint32_t>(value);
        memory.check(GuestAddress{address},ps,Access::Write);
        GraphicsResourceDesc desc;
        desc.dimension=3;desc.width=width;desc.height=height;desc.format=native_format(format);
        desc.bind=0x28;desc.misc=2;
        std::unique_lock<GraphicsMutex> lock(graphics_mutex(),std::defer_lock);
        lock_graphics(lock);
        auto resource=shared_graphics_texture(d3d11_,device.native,desc,handle);
        require(bool(resource));
        return resource;
    };
    const auto make_texture=[&](const std::shared_ptr<Object>& device,unsigned width,unsigned height,unsigned levels,unsigned usage,unsigned format,unsigned pool,bool cube=false,unsigned depth=1,bool volume=false,std::shared_ptr<GraphicsResource> shared={}){
        require(!cube || (width==height && !volume));require(depth && (!volume || (depth<=2048 && width<=2048 && height<=2048)));require(width && height && width<=16384 && height<=16384 && pool<=3 && (!device->ex || pool!=1));const auto native=native_format(format);const auto maximum=static_cast<unsigned>(std::bit_width(std::max({width,height,depth})));const bool depth_texture=d9_raw_depth(format) || d9_shadow_depth(format);if(!levels)levels=depth_texture?1:maximum;require(levels<=maximum);require(depth_texture?(usage==2 && pool==0 && levels==1 && !volume):(usage==0 || ((usage==0x200 || (usage==1 && render_color_format(format))) && pool==0)),unavailable);
        require(!volume || usage!=1);auto texture=create(volume?Kind::VolumeTexture:cube?Kind::CubeTexture:Kind::Texture,device->root);texture->depth=depth;texture->width=width;texture->height=height;texture->levels=levels;texture->format=format;texture->pool=pool;texture->usage=usage;
        try{if(usage==1 || depth_texture){GraphicsResourceDesc desc;desc.dimension=3;desc.width=width;desc.height=height;desc.levels=levels;desc.layers=cube?6:1;desc.format=native;desc.bind=depth_texture?0x48:0x28;desc.misc=cube?4:0;texture->native_view={shared?std::move(shared):device->native->graphics_resource(desc),native,0,levels,0,desc.layers};texture->native_view.dimension=cube?9:4;}
            texture->subresources.reserve(levels*(cube?6U:1U));for(unsigned face=0;face<(cube?6U:1U);++face)for(unsigned level=0;level<levels;++level){auto surface=create(volume?Kind::Volume:Kind::Surface,texture->root,true);surface->depth=std::max(1U,depth>>level);texture->subresources.push_back(surface->root);if(!face && !level)texture->back=surface->root;surface->width=std::max(1U,width>>level);surface->height=std::max(1U,height>>level);surface->format=format;surface->pool=pool;surface->usage=usage;if(texture->native_view.resource)surface->native_view={texture->native_view.resource,native,level,1,face,1};const auto pitch=graphics_format_pitch(native,surface->width,surface->height);const auto size=std::size_t(pitch[0])*pitch[1]*surface->depth;
                // 原生目標的像素由 Metal 保存，僅在讀回時需要 CPU 影本。
                if(!surface->native_view.resource){surface->storage=reserve_gpu_memory(size);surface->pixels.resize(size);}
            }
        }
        catch(...){release(texture->root);throw;}return texture;
    };
    const auto surface_device=[&](const Object& surface){auto owner=bridge.objects.at(surface.parent);if(texture_kind(owner->kind))owner=bridge.objects.at(owner->parent);require(owner->kind==Kind::Device);return owner;};
    // 跨裝置使用的表面才需在寫入後同步另一個 Metal 佇列，只等用到它的工作。一般紋理沿用原本的非同步路徑。
    const auto publish_surface=[&](const Object& surface){
        if(surface.native_view.resource && (surface.native_view.resource->desc.misc&2))
            surface_device(surface)->native->graphics_wait_resource(surface.native_view.resource);
    };
    // 內容失效與 D3D9 dirty region 分開；NO_DIRTY_UPDATE 仍可能改變取樣內容。
    // surface／volume 的別名一律回到同一個 texture，不另建資源或狀態快取。
    const auto surface_changed=[&](const Object& surface){auto parent=bridge.objects.at(surface.parent);if(texture_kind(parent->kind))parent->texture_pixels_dirty=true;};
    // 16 位元後緩衝的原生資源仍是 BGRA8：鎖定時轉成程式要求的 16 位元格式（X1R5G5B5 以 B5G5R5A1 排列），解鎖寫回時轉回 BGRA8。
    const auto back16_format=[&](const Object& surface)->std::uint32_t{
        return d9_back16(surface.format) && surface.native_view.resource && surface.native_view.format==87?(surface.format==23?85U:86U):0U;};
    const auto read_surface=[&](Object& surface){if(surface.native_view.resource){require(!surface.multisample);surface.pixels=surface_device(surface)->native->graphics_read(surface.native_view);
        if(const auto packed=back16_format(surface))surface.pixels=texture_image::transform(surface.pixels,87,{surface.width,surface.height,1},{0,0,0,surface.width,surface.height,1},packed,{surface.width,surface.height,1},1);
        surface_changed(surface);}};
    const auto write_surface=[&](Object& surface){surface.shadow_synced=false;surface_changed(surface);if(surface.native_view.resource){const auto pitch=graphics_format_pitch(surface.native_view.format,surface.width,surface.height);
        if(const auto packed=back16_format(surface)){
            auto bgra=texture_image::transform(surface.pixels,packed,{surface.width,surface.height,1},{0,0,0,surface.width,surface.height,1},87,{surface.width,surface.height,1},1);
            if(surface.format!=25)for(std::size_t i=3;i<bgra.size();i+=4)bgra[i]=255; // X1R5G5B5 與 R5G6B5 沒有 alpha
            surface_device(surface)->native->graphics_write(surface.native_view,bgra,pitch[0],pitch[0]*pitch[1]);return;}
        surface_device(surface)->native->graphics_write(surface.native_view,surface.pixels,pitch[0],pitch[0]*pitch[1]);publish_surface(surface);}};
    // D3D9 與 D3DX 共用區域寫入，GPU／CPU 資源均保留區域以外的資料。
    const auto write_surface_region=[&](Object& surface,std::span<const std::uint8_t> data,std::array<unsigned,6> box){
        surface.shadow_synced=false;
        const auto format=surface.format==24?86U:native_format(surface.format),block=graphics_format_bc_family(format)?4U:1U;
        require(!surface.mapped && !surface.multisample);
        require(box[0]<box[3] && box[1]<box[4] && box[2]<box[5] && box[3]<=surface.width && box[4]<=surface.height && box[5]<=surface.depth);
        require(!(box[0]%block) && !(box[1]%block) && (!(box[3]%block) || box[3]==surface.width) && (!(box[4]%block) || box[4]==surface.height));
        const auto pitch=graphics_format_pitch(format,box[3]-box[0],box[4]-box[1]);
        const auto slice=std::size_t(pitch[0])*pitch[1];require(data.size()==slice*(box[5]-box[2]));
        if(surface.native_view.resource){require(slice<=UINT32_MAX);
            if(const auto packed=back16_format(surface)){
                const std::uint32_t columns=box[3]-box[0],lines=box[4]-box[1];
                auto bgra=texture_image::transform(data,packed,{columns,lines,1},{0,0,0,columns,lines,1},87,{columns,lines,1},1);
                if(surface.format!=25)for(std::size_t i=3;i<bgra.size();i+=4)bgra[i]=255; // X1R5G5B5 與 R5G6B5 沒有 alpha
                const auto wide=graphics_format_pitch(87,columns,lines);
                surface_device(surface)->native->graphics_write_region(surface.native_view,bgra,wide[0],wide[0]*wide[1],box);surface_changed(surface);return;}
            surface_device(surface)->native->graphics_write_region(surface.native_view,data,pitch[0],static_cast<std::uint32_t>(slice),box);surface_changed(surface);publish_surface(surface);return;}
        const auto row=graphics_format_pitch(format,surface.width,surface.height),unit=graphics_format_pitch(format,block,block);
        require(surface.pixels.size()>=std::size_t(row[0])*row[1]*surface.depth);
        for(unsigned z=0;z<box[5]-box[2];++z)for(unsigned y=0;y<pitch[1];++y)
            std::memcpy(surface.pixels.data()+(std::size_t(box[2]+z)*row[1]+box[1]/block+y)*row[0]+std::size_t(box[0]/block)*unit[0],data.data()+z*slice+std::size_t(y)*pitch[0],pitch[0]);
        surface_changed(surface);
    };
    const auto target_size=[&](const Object& device){auto target=get(device.render_targets[0],Kind::Surface);return std::array<unsigned,2>{target->width,target->height};};
    const auto fixed_targets=[&](Object& device){auto color=get(device.render_targets[0],Kind::Surface);GraphicsView depth;if(device.depth_target)depth=get(device.depth_target,Kind::Surface)->native_view;auto target=color->native_view;target.format=srgb_view_format(target.format,device.render.at(194));device.native->graphics_fixed_targets(target,depth);};
    static const bool resource_cache=[] {const auto* value=std::getenv("X64ARM_D3D9_RESOURCE_CACHE");return !value || std::string_view(value)!="0";}();
    static const bool texture_dirty_cache=[] {const auto* value=std::getenv("X64ARM_D3D9_TEXTURE_DIRTY_CACHE");return !value || std::string_view(value)!="0";}();
    // 未寫入時共用不可變快照；失效後仍比對內容，避免相同資料重複上傳。
    // 新內容建立新 GPU 資源，保留在途命令、故障後重試及所有 mapped 檢查。
    const auto texture_resource=[&](Object& device,Object& texture,bool srgb=false){
        // Metal 的 packed 格式沒有 sRGB view；需要解碼時沿用 RGBA8 內容快照。
        // 先讀回目前 GPU 內容，避免把曾被繪製的紋理誤當成未變動的 CPU 快取。
        if(texture.native_view.resource){
            if(!srgb || !d9_packed_color(texture.format))return texture.native_view.resource;
            for(const auto surface:texture.subresources)read_surface(*get(surface,Kind::Surface));
        }
        const bool cube=texture.kind==Kind::CubeTexture,volume=texture.kind==Kind::VolumeTexture;
        // 固定與可程式化管線共用原生取樣格式；通道排列由 Metal view 承接，
        // 不為固定管線逐張轉成浮點再編碼 RGBA8。3D BC 仍需既有解壓路徑。
        GraphicsResourceDesc d;d.dimension=volume?4:3;d.depth=texture.depth;d.width=texture.width;d.height=texture.height;d.format=volume && graphics_format_bc_family(sampled_format(texture.format))?28:sampled_format(texture.format);d.bind=8;d.levels=texture.levels;d.layers=cube?6:1;d.misc=cube?4:0;
        auto& cached=texture.cached_resource;auto& pixels=texture.cached_pixels;
        bool same=resource_cache && cached && pixels.size()==texture.subresources.size();
        const bool compare=!texture_dirty_cache || texture.texture_pixels_dirty;
        // 繪製時紋理仍在鎖定中（LockRect 後尚未 UnlockRect）：零售版 D3D9 不會讓繪製失敗，取樣到的是上一次解除鎖定時的內容
        //（只有除錯執行階段會警告）。影片播放器常讓解碼執行緒長時間鎖著下一張影格的紋理。
        // 一律以保存的內容（上次解除鎖定的結果）走一般的比對與上傳流程；鎖定期間寫入的資料在 UnlockRect 後才生效。
        for(std::size_t i=0;i<texture.subresources.size();++i){const auto surface=get(texture.subresources[i],volume?Kind::Volume:Kind::Surface);if(same && compare){++bridge.texture_cache_compares;bridge.texture_cache_compare_bytes+=surface->pixels.size();if(pixels[i]!=surface->pixels)same=false;}}
        if(same){if(!compare)++bridge.texture_cache_fast_hits;texture.texture_pixels_dirty=false;return cached;}
        auto native=device.native->graphics_resource(d);std::vector<std::vector<std::uint8_t>> snapshots;
        if(resource_cache)snapshots.reserve(texture.subresources.size());
        for(unsigned face=0;face<d.layers;++face)for(unsigned level=0;level<d.levels;++level){const auto surface=get(texture.subresources.at(face*d.levels+level),volume?Kind::Volume:Kind::Surface);const auto pitch=graphics_format_pitch(d.format,surface->width,surface->height);auto bytes=sampled_pixels(surface->pixels,texture.format);if(d.format!=sampled_format(texture.format))bytes=texture_image::transform(bytes,sampled_format(texture.format),{surface->width,surface->height,surface->depth},{0,0,0,surface->width,surface->height,surface->depth},d.format,{surface->width,surface->height,surface->depth},1);device.native->graphics_write(GraphicsView{native,d.format,level,1,face},bytes,pitch[0],pitch[0]*pitch[1]);if(resource_cache)snapshots.push_back(surface->pixels);}
        ++bridge.texture_cache_uploads;if(resource_cache){cached=native;pixels=std::move(snapshots);texture.texture_pixels_dirty=false;}return native;
    };
    const auto upload=[&](Object& device,Object& texture){
        require(texture.kind!=Kind::VolumeTexture,unavailable);call(device,GlOperation::BindTexture,{0xde1,1});call(device,GlOperation::TexParameteri,{0xde1,0x813d,texture.levels-1});
        device.native->graphics_fixed_texture({});
        {auto native=texture_resource(device,texture,device.sampler.at(11)!=0);GraphicsView view{native,srgb_view_format(native->desc.format,device.sampler.at(11)),texture.lod,texture.levels-texture.lod};view.dimension=4;if(d9_raw_depth(texture.format))view.flags|=texture.format==0x5a544e49U?graphics_view_replicate_red:graphics_view_red_only;if(device.native->graphics_fixed_texture(view))return;}
        for(unsigned level=0;level<texture.levels;++level){
            const auto surface=get(texture.subresources.at(level),Kind::Surface);if(!surface->mapped)read_surface(*surface);auto rgba=sampled_pixels(surface->pixels,texture.format);
            rgba=texture_image::transform(rgba,sampled_format(texture.format),{surface->width,surface->height,1},{0,0,0,surface->width,surface->height,1},28,{surface->width,surface->height,1},1);
            call(device,GlOperation::TexImage2D,{0xde1,level,0x1908,surface->width,surface->height,0,0x1908,0x1401},rgba);check_gpu(device);
        }
    };
    const auto surface_desc=[&](const Object& surface,std::uint64_t address){require(address!=0);const std::array<std::uint32_t,8> desc{surface.format,1,surface.usage,surface.pool,surface.multisample,0,surface.width,surface.height};memory.write(GuestAddress{address},std::span(reinterpret_cast<const std::uint8_t*>(desc.data()),sizeof(desc)));};
    const auto volume_desc=[&](const Object& volume,std::uint64_t address){require(address);const std::array<std::uint32_t,7> desc{volume.format,2,volume.usage,volume.pool,volume.width,volume.height,volume.depth};memory.write(GuestAddress{address},std::span(reinterpret_cast<const std::uint8_t*>(desc.data()),sizeof(desc)));};
    const auto volume_box=[&](const Object& volume,std::uint64_t address){std::array<unsigned,6> box{0,0,volume.width,volume.height,0,volume.depth};if(address){auto data=read(address,24);for(unsigned i=0;i<6;++i)box[i]=word(data,i*4);}require(box[0]<box[2] && box[1]<box[3] && box[4]<box[5] && box[2]<=volume.width && box[3]<=volume.height && box[5]<=volume.depth);return box;};
    const auto volume_lock=[&](Object& volume,std::uint64_t address,std::uint64_t area,unsigned flags){
        require(address && !volume.mapped && (volume.pool!=0 || volume.usage==0x200));require(!(flags&~0xa810U));require(!(flags&0x2000U) || (volume.usage==0x200 && !area));require(!(flags&0x10U) || !(flags&0x2000U));
        memory.check(GuestAddress{address},8+pb/8,Access::Write);const auto box=volume_box(volume,area);const auto format=native_format(volume.format),block=graphics_format_bc_family(format)?4U:1U;require(!(box[0]%block) && !(box[1]%block) && (!(box[2]%block) || box[2]==volume.width) && (!(box[3]%block) || box[3]==volume.height));
        const auto pitch=graphics_format_pitch(format,volume.width,volume.height),unit=graphics_format_pitch(format,block,block);const auto slice=std::size_t(pitch[0])*pitch[1];volume.mapped=allocate_heap(memory,volume.pixels.size());require(volume.mapped,out_of_memory);volume.lock_flags=flags;memory.write(GuestAddress{volume.mapped},volume.pixels);memory.store(GuestAddress{address},32,pitch[0]);memory.store(GuestAddress{address+4},32,slice);store_pointer(address+8,volume.mapped+std::size_t(box[4])*slice+std::size_t(box[1]/block)*pitch[0]+std::size_t(box[0]/block)*unit[0]);
    };
    const auto surface_lock=[&](Object& surface,std::uint64_t address,std::uint64_t area,std::uint32_t flags){
        const auto parent=bridge.objects.at(surface.parent);const bool texture=texture_kind(parent->kind),dynamic=texture && surface.usage==0x200;
        require(address && !surface.mapped && !(flags&~0xe810U) && (!surface.implicit || texture || surface.lockable));require(!surface.native_view.resource || surface.lockable);
        require(!texture || surface.pool!=0 || dynamic);require(!(flags&0x2000) || (dynamic && !area && !(flags&0x10)));
        memory.check(GuestAddress{address},2*ps,Access::Write);
        std::array<std::int32_t,4> rect{0,0,static_cast<std::int32_t>(surface.width),static_cast<std::int32_t>(surface.height)};
        if(area){auto bytes=read(area,16);std::memcpy(rect.data(),bytes.data(),16);}
        require(rect[0]>=0 && rect[1]>=0 && rect[2]>rect[0] && rect[3]>rect[1] && static_cast<std::uint32_t>(rect[2])<=surface.width && static_cast<std::uint32_t>(rect[3])<=surface.height);
        const auto format=surface.format==24?86U:native_format(surface.format),block=graphics_format_bc_family(format)?4U:1U;const auto pitch=graphics_format_pitch(format,surface.width,surface.height),unit_pitch=graphics_format_pitch(format,block,block);require(!(static_cast<unsigned>(rect[0])%block) && !(static_cast<unsigned>(rect[1])%block) && (!(static_cast<unsigned>(rect[2])%block) || static_cast<unsigned>(rect[2])==surface.width) && (!(static_cast<unsigned>(rect[3])%block) || static_cast<unsigned>(rect[3])==surface.height));
        // 診斷：X64ARM_TRACE_D3D9_LOCK=1 列出前 32 次與之後每 1024 次鎖定的資源種類、池、用途、格式、旗標與範圍。
        static const bool trace_lock=std::getenv("X64ARM_TRACE_D3D9_LOCK")!=nullptr;
        if(trace_lock){static std::uint64_t locks=0;if(++locks<=32 || !(locks&1023))std::fprintf(stderr,"[d3d9-lock] n=%llu parent=%u pool=%u usage=0x%x lockable=%d native=%d format=%u size=%ux%u flags=0x%x rect=%d,%d,%d,%d\n",
            static_cast<unsigned long long>(locks),static_cast<unsigned>(parent->kind),surface.pool,surface.usage,surface.lockable?1:0,surface.native_view.resource?1:0,surface.format,surface.width,surface.height,flags,rect[0],rect[1],rect[2],rect[3]);}
        // 非 MANAGED 表面（SYSTEMMEM、DYNAMIC、SCRATCH）與 Windows 相同保留常駐系統記憶體副本：每次鎖定回傳同一位址，解鎖後指標仍有效，
        // 程式在鎖定以外寫入的內容也保留（例如影片解碼器登錄的畫格緩衝）。MANAGED 表面維持解鎖即釋放，避免 32 位元位址空間倍增。
        if(surface.pool!=1){
            if(!surface.lock_shadow || !surface.shadow_synced || surface.native_view.resource){read_surface(surface);if(!surface.lock_shadow){surface.lock_shadow=allocate_heap(memory,surface.pixels.size());require(surface.lock_shadow!=0,out_of_memory);}memory.write(GuestAddress{surface.lock_shadow},surface.pixels);}
            surface.mapped=surface.lock_shadow;surface.lock_flags=flags;
        }else{read_surface(surface);surface.mapped=allocate_heap(memory,surface.pixels.size());require(surface.mapped!=0,out_of_memory);surface.lock_flags=flags;memory.write(GuestAddress{surface.mapped},surface.pixels);}
        memory.store(GuestAddress{address},32,pitch[0]);store_pointer(address+ps,surface.mapped+std::uint64_t{static_cast<unsigned>(rect[1])/block}*pitch[0]+std::uint64_t{static_cast<unsigned>(rect[0])/block}*unit_pitch[0]);
    };
    const auto surface_unlock=[&](Object& surface){require(surface.mapped!=0);if(!(surface.lock_flags&0x10)){surface.pixels=read(surface.mapped,surface.pixels.size());
            // 診斷（X64ARM_TRACE_D3D9_LOCK）：寬條狀 16 位元貼圖（文字條）解鎖時的非零位元組數，分辨是應用程式沒寫入內容還是上傳／繪製端的問題。
            if(static const bool trace_unlock=std::getenv("X64ARM_TRACE_D3D9_LOCK")!=nullptr;trace_unlock && surface.format==26 && surface.width>=256){
                static std::atomic<unsigned> printed{0};
                if(printed.fetch_add(1,std::memory_order_relaxed)%300<2)std::fprintf(stderr,"[d3d9-unlock] format=26 size=%ux%u bytes=%zu nonzero=%zu\n",surface.width,surface.height,surface.pixels.size(),
                    static_cast<std::size_t>(std::count_if(surface.pixels.begin(),surface.pixels.end(),[](auto b){return b!=0;})));
            }
            write_surface(surface);}if(surface.mapped==surface.lock_shadow)surface.shadow_synced=true;else (void)free_heap(memory,surface.mapped,state);surface.mapped=0;};
    const auto current_mode=[&](){if(native_gui_)if(auto mode=native_gui_->current_display_mode())return *mode;
        const auto rect=gui_screen_area();return GuiDisplayMode{static_cast<std::uint32_t>(rect[2]-rect[0]),static_cast<std::uint32_t>(rect[3]-rect[1]),60,1};};
    // D3DRASTER_STATUS {InVBlank, ScanLine}：依顯示模式更新率與主機單調時間推算掃描線，垂直空白占週期的 1/21（掃描線回報 0）。
    const auto raster_status=[&](const Object& device,std::uint64_t address){
        require(address!=0);const auto mode=device.presentation_mode?*device.presentation_mode:current_mode();
        const double rate=mode.refresh_numerator && mode.refresh_denominator?static_cast<double>(mode.refresh_numerator)/mode.refresh_denominator:60.0;
        const double period=1e9/std::max(1.0,rate);const auto now=static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        const double phase=std::fmod(now,period)/period;const auto height=std::max(1U,mode.height);const auto line=static_cast<std::uint32_t>(phase*height*21.0/20.0);
        const bool blank=line>=height;memory.store(GuestAddress{address},32,blank?1U:0U);memory.store(GuestAddress{address+4},32,blank?0U:line);};
    const auto display_modes=[&](){auto modes=native_gui_?native_gui_->display_modes():std::vector<GuiDisplayMode>{};if(modes.empty())modes.push_back(current_mode());return modes;};
    const auto mode_rate=[](const GuiDisplayMode& mode){return mode.refresh_denominator?static_cast<std::uint32_t>((std::uint64_t{mode.refresh_numerator}+mode.refresh_denominator/2)/mode.refresh_denominator):0U;};
    const auto display=[&](std::uint64_t address,const std::optional<GuiDisplayMode>& selected={},std::uint32_t format=22){const auto mode=selected.value_or(current_mode());const std::array<std::uint32_t,4> data{mode.width,mode.height,mode_rate(mode),format};require(address!=0);memory.write(GuestAddress{address},std::span(reinterpret_cast<const std::uint8_t*>(data.data()),sizeof(data)));};
    const auto display_ex=[&](std::uint64_t address,std::uint64_t rotation,const std::optional<GuiDisplayMode>& selected={}){
        require(address || rotation);if(address){require(memory.load(GuestAddress{address},32)==24);const auto mode=selected.value_or(current_mode());const std::array<std::uint32_t,6> data{24,mode.width,mode.height,mode_rate(mode),22,mode.scanline};memory.write(GuestAddress{address},std::span(reinterpret_cast<const std::uint8_t*>(data.data()),24));}
        if(rotation)memory.store(GuestAddress{rotation},32,1);
    };
    const auto present=[&](Object& device,std::uint64_t source,std::uint64_t destination,std::uint64_t window,std::uint64_t dirty,std::uint32_t flags){
        require(!device.scene && !source && !destination && (!window || window==device.window) && !dirty && !flags);require(gui_.windows.contains(device.window));
        if(device.device_type==4){++device.frames;return;}
        device.native->bind();auto back=get(device.back,Kind::Surface);require(!back->mapped);const auto drawable=device.native->graphics_drawable(false);
        if(back->multisample)device.native->graphics_resolve(drawable,back->native_view,back->native_view.format);
        else if(word(device.presentation,24)==2 || device.swap_buffers.size()>1)device.native->graphics_copy(drawable,back->native_view,{0,0,0},{0,0,0,device.width,device.height,1});
        if(device.front_capture.resource){
            if(back->multisample)device.native->graphics_resolve(device.front_capture,back->native_view,back->native_view.format);
            else device.native->graphics_copy(device.front_capture,back->native_view,{0,0,0},{0,0,0,device.width,device.height,1});
        }
        require(device.native->swap(),unavailable);++device.frames;
        // 後端已放開的描述：放掉資源參照；已是乾淨的不重做。
        device.draw_pool_clean.resize(device.draw_pool.size());
        for(std::size_t i=0;i<device.draw_pool.size();++i)if(device.draw_pool[i].use_count()==1 && !device.draw_pool_clean[i]){reset_d3d9_draw(*device.draw_pool[i]);device.draw_pool_clean[i]=1;}
        // 診斷：X64ARM_TRACE_D3D9_DRAW_PROFILE=1 每幀列出與上一幀的間隔與繪製次數（分辨週期性長幀是遊戲多做了事，還是被外部停住）。
        if(static const bool frame_profile=std::getenv("X64ARM_TRACE_D3D9_DRAW_PROFILE")!=nullptr;frame_profile){
            static std::chrono::steady_clock::time_point last_present{};static std::uint64_t last_draws=0;
            const auto now=std::chrono::steady_clock::now();
            std::fprintf(stderr,"[d3d9-frame] 間隔=%.1fms 繪製=%llu 繪製服務=%.1fms\n",std::chrono::duration<double,std::milli>(now-last_present).count(),static_cast<unsigned long long>(device.draws-last_draws),static_cast<double>(d3d9_profile_frame_draw_ns.exchange(0))/1e6);
            last_present=now;last_draws=device.draws;
        }
        if(const auto* directory=std::getenv("X64ARM_D3D9_CAPTURE_DIR");directory && *directory){bool capture=device.frames==1;if(const auto* frames=std::getenv("X64ARM_D3D9_CAPTURE_FRAMES")){std::istringstream input(frames);std::string token;while(std::getline(input,token,',')){char* end=nullptr;const auto frame=std::strtoull(token.c_str(),&end,10);if(end && !*end && frame==device.frames)capture=true;}}if(capture){if(std::getenv("X64ARM_D3D9_CAPTURE_SURFACES"))for(const auto& [id,surface]:bridge.objects)if(surface->kind==Kind::Surface && (surface->usage&1) && !surface->multisample && surface->native_view.resource && surface_device(*surface)->root==device.root){const auto bytes=device.native->graphics_read(surface->native_view);std::ofstream out(std::filesystem::path(directory)/("surface-"+std::to_string(id)+"-frame-"+std::to_string(device.frames)+"-format-"+std::to_string(surface->native_view.format)+"-"+std::to_string(surface->width)+"x"+std::to_string(surface->height)+".bin"),std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));}(void)device.native->capture(std::filesystem::path(directory)/("device-"+std::to_string(device.root)+(device.frames==1?std::string{}:"-frame-"+std::to_string(device.frames))+".png"));}}
        if(D3D9FrameCapture::enabled()){if(!device.frame_capture)device.frame_capture=std::make_shared<D3D9FrameCapture>();device.frame_capture->presented(device.root,device.frames);}
        const bool flip=word(device.presentation,24)==2;
        if(flip || device.swap_buffers.size()>1){
            auto next=flip?std::move(device.flip_front):std::move(back->native_view);
            if(flip)device.flip_front=std::move(back->native_view);
            for(std::size_t i=1;i<device.swap_buffers.size();++i)get(device.swap_buffers[i-1],Kind::Surface)->native_view=std::move(get(device.swap_buffers[i],Kind::Surface)->native_view);
            get(device.swap_buffers.back(),Kind::Surface)->native_view=std::move(next);fixed_targets(device);
        }
        graphics_close_after_present(device.window,device.frames,[&](std::uint64_t target){enqueue_gui_message({target,0,0,0x10});return true;});
    };
    // 附加交換鏈的呈現：讀回後緩衝（多重取樣先解析），經綁定目標視窗的呈現內容寫入暫存貼圖並複製到該視窗的 drawable；
    // 多個後緩衝與 FLIP 依呈現順序輪替（與隱含交換鏈相同）。呈現參數的限制與裝置的 Present 相同。
    const auto present_chain=[&](Object& device,Object& chain,std::uint64_t source,std::uint64_t destination,std::uint64_t window,std::uint64_t dirty,std::uint32_t flags){
        require(!source && !destination && (!window || window==chain.window) && !dirty && !flags);require(gui_.windows.contains(chain.window));
        if(device.device_type==4 || !chain.native){++chain.frames;return;}
        // bind 只把呈現內容的圖層掛到視窗上；裝置內容的解析、複製與讀回不需要 bind，不切換共用視窗的可見圖層（最後一次 Present 的畫面留在視窗）。
        auto back=get(chain.back,Kind::Surface);require(!back->mapped);GraphicsView image=back->native_view;
        if(back->multisample){
            if(!chain.present_resolve.resource){GraphicsResourceDesc desc;desc.dimension=3;desc.width=chain.width;desc.height=chain.height;desc.format=87;desc.bind=0x20;chain.present_resolve={device.native->graphics_resource(desc),87};}
            device.native->graphics_resolve(chain.present_resolve,back->native_view,back->native_view.format);image=chain.present_resolve;
        }
        if(chain.front_capture.resource)device.native->graphics_copy(chain.front_capture,image,{0,0,0},{0,0,0,chain.width,chain.height,1});
        const auto pixels=device.native->graphics_read(image);const auto pitch=graphics_format_pitch(87,chain.width,chain.height);
        chain.native->bind();
        if(!chain.present_staging){GraphicsResourceDesc desc;desc.dimension=3;desc.width=chain.width;desc.height=chain.height;desc.format=87;chain.present_staging=chain.native->graphics_resource(desc);}
        const GraphicsView staging{chain.present_staging,87};chain.native->graphics_write(staging,pixels,pitch[0],pitch[0]*pitch[1]);
        chain.native->graphics_copy(chain.native->graphics_drawable(false),staging,{0,0,0},{0,0,0,chain.width,chain.height,1});
        const bool swapped=chain.native->swap();require(swapped,unavailable);++chain.frames; // 裝置下次 Present 時自行掛回自己的圖層
        const bool flip=word(chain.presentation,24)==2;
        if(flip || chain.swap_buffers.size()>1){
            auto next=flip?std::move(chain.flip_front):std::move(back->native_view);
            if(flip)chain.flip_front=std::move(back->native_view);
            for(std::size_t i=1;i<chain.swap_buffers.size();++i)get(chain.swap_buffers[i-1],Kind::Surface)->native_view=std::move(get(chain.swap_buffers[i],Kind::Surface)->native_view);
            get(chain.swap_buffers.back(),Kind::Surface)->native_view=std::move(next);fixed_targets(device);
        }
    };
    // GetFrontBufferData：第一次呼叫後每次呈現另存一份前緩衝影像（GPU 複製），之後讀回目前顯示的畫面；第一次以最近呈現的影像初始化
    //（FLIP 的前景、多個後緩衝時輪替到最後的緩衝，否則是後緩衝，單一緩衝呈現後內容仍在）。目的表面須為同一裝置、SYSTEMMEM 或 SCRATCH 的
    // A8R8G8B8，尺寸等於顯示模式；全螢幕占滿畫面，視窗模式放到客戶區在螢幕上的位置並依客戶區大小縮放（與呈現相同），其餘桌面區域填黑
    //（沙盒不擷取其他程式的畫面）。
    const auto front_buffer_data=[&](Object& device,Object* chain,std::uint64_t destination){
        auto target=get(destination,Kind::Surface);
        require(surface_device(*target)->root==device.root && (target->pool==2 || target->pool==3) && target->format==21 && !target->mapped && !target->multisample);
        const auto mode=device.presentation_mode?*device.presentation_mode:current_mode();require(target->width==mode.width && target->height==mode.height);
        Object& owner=chain?*chain:device;const auto width=chain?chain->width:device.width,height=chain?chain->height:device.height;
        std::vector<std::uint8_t> image;
        if(device.device_type!=4 && width && height){
            if(!owner.front_capture.resource){
                GraphicsResourceDesc desc;desc.dimension=3;desc.width=width;desc.height=height;desc.format=87;desc.bind=0x20;GraphicsView capture{device.native->graphics_resource(desc),87};
                auto back=get(owner.back,Kind::Surface);GraphicsView latest=back->native_view;bool needs_resolve=back->multisample!=0;
                if(word(owner.presentation,24)==2 && owner.flip_front.resource){latest=owner.flip_front;needs_resolve=false;}
                else if(owner.swap_buffers.size()>1){latest=get(owner.swap_buffers.back(),Kind::Surface)->native_view;}
                if(latest.resource){if(needs_resolve)device.native->graphics_resolve(capture,latest,latest.format);else device.native->graphics_copy(capture,latest,{0,0,0},{0,0,0,width,height,1});}
                owner.front_capture=std::move(capture);
            }
            image=device.native->graphics_read(owner.front_capture);
        }
        image.resize(std::size_t{width}*height*4);
        std::int64_t left=0,top=0;std::uint32_t area_width=mode.width,area_height=mode.height;const auto window=chain?chain->window:device.window;
        if((chain || !device.fullscreen) && gui_.windows.contains(window)){const auto origin=gui_client_origin(gui_,window);left=origin[0];top=origin[1];area_width=gui_.windows.at(window).width;area_height=gui_.windows.at(window).height;}
        std::vector<std::uint8_t> pixels(std::size_t{mode.width}*mode.height*4);for(std::size_t i=3;i<pixels.size();i+=4)pixels[i]=255;
        if(width && height && area_width && area_height)for(std::uint32_t y=0;y<area_height;++y){
            const auto screen_y=top+y;if(screen_y<0 || screen_y>=static_cast<std::int64_t>(mode.height))continue;const auto from_y=std::uint64_t{y}*height/area_height;
            for(std::uint32_t x=0;x<area_width;++x){
                const auto screen_x=left+x;if(screen_x<0 || screen_x>=static_cast<std::int64_t>(mode.width))continue;const auto from_x=std::uint64_t{x}*width/area_width;
                std::memcpy(pixels.data()+(static_cast<std::size_t>(screen_y)*mode.width+static_cast<std::size_t>(screen_x))*4,image.data()+(from_y*width+from_x)*4,3);
            }
        }
        target->pixels=std::move(pixels);write_surface(*target);
    };
    // CreateAdditionalSwapChain：視窗模式的附加交換鏈。後緩衝是裝置 Metal 內容中的 render target（可 SetRenderTarget、GetBackBuffer、LockRect），
    // 呈現時由 present_chain 送到 hDeviceWindow（NULL 時為裝置焦點視窗）。參數依 D3DPRESENT_PARAMETERS 驗證，寬高為 0 取客戶區、格式 UNKNOWN
    // 取顯示格式，並回寫實際值。已知限制：全螢幕附加交換鏈回 D3DERR_INVALIDCALL；EnableAutoDepthStencil 不另建深度緩衝。
    const auto create_additional_chain=[&](Object& device,std::uint64_t address)->std::shared_ptr<Object>{
        require(address!=0);const unsigned pointer_offset=x86_?28:32,tail=pointer_offset+ps;auto pp=read(address,x86_?56:64);const auto n=[&](unsigned at){return word(pp,at);};
        memory.check(GuestAddress{address},pp.size(),Access::Write);
        const auto window=memory.load(GuestAddress{address+pointer_offset},pb);const auto target=window?window:device.focus;
        require(target && gui_.windows.contains(target) && n(tail)!=0 && !n(tail+16));
        const auto count=std::max(1U,n(12)),effect=n(24);
        const auto width=n(0)?n(0):gui_.windows.at(target).width,height=n(4)?n(4):gui_.windows.at(target).height,format=n(8)?n(8):22;
        require(width && height && width<=16384 && height<=16384 && std::uint64_t{width}*height<=64*1024*1024);
        require((color_format(format) || d9_back16(format)) && count<=(device.ex?30U:3U) && effect>=1 && effect<=3 && (effect!=3 || count==1));
        require((!n(16) || (n(16)>=2 && n(16)<=16 && effect==1)) && !n(20) && !(n(tail+12)&~3U) && (!(n(tail+12)&1U) || !n(16)));
        require(!n(tail+4) || depth_format(n(tail+8)),unavailable);
        require(n(tail+20)==0 || n(tail+20)==1 || n(tail+20)==0x80000000U,unavailable);
        const auto samples=n(16)?n(16):1;require(device.native->graphics_samples_supported(87,samples),unavailable);
        std::shared_ptr<NativeOpenGlContext> presenter;
        if(device.device_type!=4){presenter=make_metal_opengl(native_gui_?claim_graphics_view(target):nullptr,width,height);require(bool(presenter),unavailable);require(presenter->swap_interval(n(tail+20)==0x80000000U?0:1),unavailable);
            if(target==device.window)device.native->bind();} // 與裝置共用視窗：附加交換鏈第一次呈現前仍顯示裝置目前的畫面
        auto chain=create(Kind::SwapChain,device.root,false,device.ex);
        try{
            chain->native=std::move(presenter);chain->window=target;chain->width=width;chain->height=height;chain->format=format;
            put(pp,0,width);put(pp,4,height);put(pp,8,format);put(pp,12,count);chain->presentation=pp;
            GraphicsResourceDesc desc;desc.dimension=3;desc.width=width;desc.height=height;desc.format=87;desc.samples=samples;desc.bind=0x20;
            for(unsigned i=0;i<count;++i){
                auto surface=create(Kind::Surface,device.root,true);chain->swap_buffers.push_back(surface->root);
                surface->width=width;surface->height=height;surface->format=format;surface->pool=0;surface->usage=1;surface->multisample=n(16);surface->lockable=n(tail+12)&1U;
                surface->native_view={device.native->graphics_resource(desc),87};
            }
            chain->back=chain->swap_buffers.front();
            if(effect==2){desc.samples=1;chain->flip_front={device.native->graphics_resource(desc),87};}
        }catch(...){release(chain->root);throw;}
        memory.write(GuestAddress{address},pp);return chain;
    };
    // CreateDevice／Reset 成功後把實際採用的後台緩衝寬、高、格式與數量回寫到 D3DPRESENT_PARAMETERS：視窗模式傳 0 的寬高取自視窗
    // 客戶區、格式 UNKNOWN 取顯示格式、數量 0 視為 1，應用程式會讀回這些欄位決定繪製範圍（Ys Origin 以讀回的寬高當場景複製的目的矩形，
    // 原本 Reset 後被清成 0，StretchRect 的目的矩形成為空矩形而整個畫面全黑）。
    const auto presentation_writeback=[&](Object& device,std::uint64_t address){
        const auto& back=*get(device.back,Kind::Surface);
        memory.store(GuestAddress{address},32,back.width);memory.store(GuestAddress{address+4},32,back.height);memory.store(GuestAddress{address+8},32,back.format);
        if(!memory.load(GuestAddress{address+12},32))memory.store(GuestAddress{address+12},32,1);
    };
    const auto setup=[&](Object& device,std::uint64_t address,bool preserve=false,std::uint64_t ex_mode=0,bool extended=false){
        require(address!=0);const unsigned pointer_offset=x86_?28:32,tail=pointer_offset+ps;auto pp=read(address,x86_?56:64);const auto n=[&](unsigned at){return word(pp,at);};
        memory.check(GuestAddress{address},pp.size(),Access::Write);
        const auto window=memory.load(GuestAddress{address+pointer_offset},pb);const auto target=window?window:device.focus;
        const bool windowed=n(tail)!=0;const auto count=std::max(1U,n(12)),effect=n(24);
        // 無呈現視窗但明確指定尺寸的裝置仍可執行離屏資源／軟體網格處理。
        require((target && gui_.windows.contains(target)) || (!target && n(0) && n(4) && windowed));
        require(windowed || (n(0) && n(4) && n(8) && device.focus && gui_.windows.contains(device.focus) && !gui_.windows.at(device.focus).parent));
        const auto width=n(0)?n(0):gui_.windows.at(target).width,height=n(4)?n(4):gui_.windows.at(target).height,format=n(8)?n(8):22;
        require(width && height && width<=16384 && height<=16384 && std::uint64_t{width}*height<=64*1024*1024);
        require((color_format(format) || d9_back16(format)) && count<=(device.ex?30U:3U) && effect>=1 && effect<=3 && (effect!=3 || count==1));
        require((!n(16) || (n(16)>=2 && n(16)<=16 && effect==1)) && !n(20));
        require(!(n(tail+12)&~3U) && (!(n(tail+12)&1U) || !n(16)) && (!windowed || !n(tail+16)));
        require(!n(tail+4) || depth_format(n(tail+8)),unavailable);
        require(n(tail+20)==0 || n(tail+20)==1 || n(tail+20)==0x80000000U,unavailable);
        std::optional<GuiDisplayMode> mode;unsigned scanline=0;
        if(extended){require(windowed?!ex_mode:bool(ex_mode));if(ex_mode){const auto data=read(ex_mode,24);require(word(data,0)==24 && word(data,4)==width && word(data,8)==height && word(data,16)==format && word(data,12)==n(tail+16) && word(data,20)<=2);scanline=word(data,20);}}
        if(!windowed){
            const auto current=current_mode();for(const auto& candidate:display_modes())if(candidate.width==width && candidate.height==height && (!n(tail+16) || n(tail+16)==mode_rate(candidate)) && (!scanline || scanline==candidate.scanline)){
                if(!mode || candidate.native_id==current.native_id)mode=candidate;
            }
            require(bool(mode),unavailable);
            for(const auto& [pointer,other]:bridge.objects){(void)pointer;require(other->kind!=Kind::Device || other->root==device.root || !other->fullscreen,unavailable);}
        }
        auto native=make_metal_opengl(native_gui_ && target && device.device_type!=4?claim_graphics_view(target):nullptr,width,height);require(bool(native),unavailable);
        // 診斷：X64ARM_D3D9_FORCE_IMMEDIATE=1 一律以立即呈現（不等垂直同步）建立，用來量測未被呈現間隔量化的實際幀率；不作成績。
        static const bool force_immediate=[] {const auto* value=std::getenv("X64ARM_D3D9_FORCE_IMMEDIATE");return value && std::string_view(value)=="1";}();
        require(native->swap_interval(force_immediate || n(tail+20)==0x80000000U?0:1),unavailable);
        require(native->graphics_samples_supported(87,n(16)?n(16):1),unavailable);
        if(n(tail+4))require(native->graphics_samples_supported(depth_format(n(tail+8)),n(16)?n(16):1),unavailable);
        // FLIP 的前景與全部後景各有實際 backing；呈現只沿用 Metal 的 copy／swap。
        GraphicsResourceDesc desc;desc.dimension=3;desc.width=width;desc.height=height;desc.format=87;desc.samples=n(16)?n(16):1;desc.bind=0x20;
        std::vector<GraphicsView> views;views.reserve(count);
        for(unsigned i=0;i<count;++i)views.push_back(effect==2 || count>1 || n(16)?GraphicsView{native->graphics_resource(desc),desc.format}:native->graphics_drawable(false));
        GraphicsView front,depth_view;
        if(effect==2)front={native->graphics_resource(desc),desc.format};
        if(n(tail+4)){desc.format=depth_format(n(tail+8));desc.bind=0x40;depth_view={native->graphics_resource(desc),desc.format};native->graphics_clear(depth_view,{1,0,0,0},n(tail+8)==75?3:1);}
        auto slots=device.swap_buffers;if(slots.empty())slots.push_back(device.back);std::vector<std::uint64_t> created;auto depth_id=device.depth_back;bool committed=false;
        try{
        while(slots.size()<count){auto surface=create(Kind::Surface,device.root,true);created.push_back(surface->root);slots.push_back(surface->root);}
        if(n(tail+4) && !depth_id){depth_id=create(Kind::Surface,device.root,true)->root;created.push_back(depth_id);}
        if(device.fullscreen && (windowed || target!=device.window))require(restore_graphics_fullscreen(device),unavailable);
        const auto old_window=device.window;device.window=target;
        if(!windowed && !enter_graphics_fullscreen(device,mode)){device.window=old_window;throw Failure{unavailable};}
        unbind_targets(device);
        if(!preserve){memory.fill(GuestAddress{device.root+D9_MIRROR_SAMPLER_VALID},0,640);unbind(device);device.constants.clear();device.sampler=Object{}.sampler;device.stage=d3d9_fixed::default_stage_states();}
        // D3D9 裝置的 Metal 編碼移到專用宿主執行緒（與 D3D11 相同的 metal_command_thread 代理）：繪製、寫入、複製與清除依序排入，
        // 讀回、呈現與固定管線先等佇列清空。X64ARM_D3D9_COMMAND_THREAD=0 改回在呼叫端執行緒直接編碼。
        static const bool d3d9_command_thread=[] {const auto* value=std::getenv("X64ARM_D3D9_COMMAND_THREAD");return !value || std::string_view(value)!="0";}();
        if(d3d9_command_thread && device.device_type!=4)native=make_metal_command_thread(std::move(native));
        device.native=std::move(native);device.sampler_cache={};device.constant_resources={};device.constant_values={};device.fixed_constant_resources={};device.fixed_constant_values={};device.window=target;device.width=width;device.height=height;device.format=format;device.auto_depth=n(tail+4)!=0;
        device.presentation_mode=mode;device.flip_front=std::move(front);device.depth_back=depth_id;device.front_capture={};
        for(std::size_t i=count;i<slots.size();++i){auto surface=get(slots[i],Kind::Surface);if(surface->references)surface->implicit=false;else{bridge.objects.erase(surface->root);(void)free_heap(memory,surface->root,state);}}
        slots.resize(count);device.swap_buffers=std::move(slots);committed=true;
        if(!preserve){memory.fill(GuestAddress{device.root+D9_MIRROR_RENDER_VALID},0,256);device.render=Object{}.render;device.render[7]=device.auto_depth?1U:0U;
        device.transforms={{2,identity()},{3,identity()},{256,identity()}};device.fvf=0;
        device.viewport={0,0,width,height,bits(0),bits(1)};device.scissor={0,0,static_cast<std::int32_t>(width),static_cast<std::int32_t>(height)};}
        put(pp,0,width);put(pp,4,height);put(pp,8,format);put(pp,12,count);device.presentation=pp;memory.write(GuestAddress{address},pp);
        for(unsigned i=0;i<count;++i){auto back=get(device.swap_buffers[i],Kind::Surface);back->width=width;back->height=height;back->format=format;back->pool=0;back->usage=1;back->multisample=n(16);back->lockable=n(tail+12)&1U;back->native_view=std::move(views[i]);back->pixels.clear();}
        bind_target(device.render_targets[0],device.back);
        if(device.auto_depth){auto depth=get(device.depth_back,Kind::Surface);depth->width=width;depth->height=height;depth->format=n(tail+8);depth->pool=0;depth->usage=2;depth->multisample=n(16);depth->native_view=std::move(depth_view);bind_target(device.depth_target,depth->root);}
        else if(device.depth_back)get(device.depth_back,Kind::Surface)->native_view={};
        fixed_targets(device);
        }catch(...){if(!committed)for(auto pointer:created){bridge.objects.erase(pointer);(void)free_heap(memory,pointer,state);}throw;}
    };
    std::uint64_t result=0;
    try {
        // 完整呼叫（全停或單核）開始時，依發生順序銷毀協調者本地呼叫延後的物件；仍無引用與綁定者才銷毀，
        // 私有資料回呼併入本次呼叫收尾啟動。
        if(!d3d9_local_call_ && !bridge.deferred_destroys.empty()){
            const auto pending=std::exchange(bridge.deferred_destroys,{});
            for(const auto address:pending)
                if(const auto found=bridge.objects.find(address);found!=bridge.objects.end() && !found->second->references && !found->second->bound){
                    const auto object=found->second; // destroy 會從表中移除，不能傳入表內元素的參照。
                    destroy(object);
                }
        }
const auto d3dx_path=[&](std::string_view path){return utf16_to_utf8(normalized_windows_path(utf8_to_utf16(path),runtime_.current_directory));};
#include "d3dx9_mesh_handlers.inc"
        if(mesh_handled){}
        else if(symbol=="DebugSetMute"){}
        else if(symbol=="Direct3DShaderValidatorCreate9"){
            auto validator=std::make_shared<d3d9_validator::Shader>();
            auto object=create(Kind::ShaderValidator);
            object->validator=std::move(validator);
            result=object->root;
        }
        else if(symbol=="Direct3DCreate9" || symbol=="Direct3DCreate9Ex" || symbol=="Direct3DCreate9On12"){
            const bool ex=symbol=="Direct3DCreate9Ex";
            // D3D9ON12_ARGS：{BOOL Enable9On12; IUnknown* pD3D12Device; IUnknown* ppD3D12Queues[2]; UINT NumQueues; UINT NodeMask}。
            if(symbol=="Direct3DCreate9On12" && u(2))memory.check(GuestAddress{arg(1)},static_cast<std::size_t>(u(2))*(x86_?24U:40U),Access::Read);if(ex)output(1);require(u(0)==32,unavailable);{auto native=make_metal_opengl(nullptr,1,1);require(bool(native),unavailable);auto factory=create(Kind::Factory,0,false,ex);factory->native=std::move(native);if(ex)store_pointer(arg(1),factory->root);else result=factory->root;}
        }else if(symbol=="Direct3DCreate8" || symbol.starts_with("D3D8")){
#include "d3d8_methods.inc"
        }else {
            const auto dot=symbol.find('.');require(dot!=std::string_view::npos);const auto prefix=symbol.substr(0,dot);symbol.remove_prefix(dot+1);
            const auto kind=prefix.starts_with("Factory")?Kind::Factory:prefix.starts_with("Device")?Kind::Device:prefix.starts_with("SwapChain")?Kind::SwapChain:prefix=="Query"?Kind::Query:prefix=="ShaderValidator"?Kind::ShaderValidator:prefix=="StateBlock"?Kind::StateBlock:prefix=="VertexShader"?Kind::VertexShader:prefix=="PixelShader"?Kind::PixelShader:prefix=="VertexDeclaration"?Kind::VertexDeclaration:prefix=="Texture"?Kind::Texture:prefix=="CubeTexture"?Kind::CubeTexture:prefix=="VolumeTexture"?Kind::VolumeTexture:prefix=="Volume"?Kind::Volume:prefix=="VertexBuffer"?Kind::VertexBuffer:prefix=="IndexBuffer"?Kind::IndexBuffer:Kind::Surface;auto value=get(arg(0),kind);const bool recording=kind==Kind::Device && value->recording && recordable(symbol);auto& object=recording?*value->recording:*value;
            if(symbol=="QueryInterface"){
                output(2);Guid requested{};memory.read(GuestAddress{arg(1)},requested);if(!(object.legacy8 && !d3d8_methods(kind).empty()?d3d8_supports(kind,requested):supports(kind,requested,object.ex)))result=no_interface;
                else {hold(value);store_pointer(arg(2),object.root);}
            }else if(symbol=="AddRef")result=hold(value);
            else if(symbol=="Release")result=release(object.root);
            else if(kind==Kind::Query){
#include "d3d9_query_handlers.inc"
            }
            else if(kind==Kind::StateBlock){
                if(symbol=="GetDevice"){output(1);hold(get(object.parent,Kind::Device));store_pointer(arg(1),object.parent);}
                else if(symbol=="Capture")capture_state(value,*get(object.parent,Kind::Device));
                else if(symbol=="Apply"){auto device=get(object.parent,Kind::Device);require(!device->recording);apply_state(*device,*object.saved,object.state_mask);
                    // D3D8 MIXED 裝置：還原的 SOFTWAREVERTEXPROCESSING 一併切換軟體頂點處理（與 SetRenderState 相同）。
                    if(device->legacy8 && (device->flags&0x80U) && device->render.contains(153))device->software_vertex=device->render.at(153)!=0;}
                else require(false);
            }
            else if((resource_interface(kind) || kind==Kind::Volume) && (symbol=="SetPrivateData" || symbol=="GetPrivateData" || symbol=="FreePrivateData")){
                Guid key{};require(arg(1));memory.read(GuestAddress{arg(1)},key);auto it=object.private_data.find(key);
                if(symbol=="SetPrivateData"){
                    require(arg(2) && u(3) && u(3)<=64*1024*1024 && !(u(4)&~1U));std::pair<std::vector<std::uint8_t>,std::uint64_t> data;
                    if(u(4)){require(u(3)==ps);data.second=arg(2);data.first.resize(ps);std::memcpy(data.first.data(),&data.second,ps);private_ref(data.second,1);}else data.first=read(arg(2),u(3));
                    if(it!=object.private_data.end() && it->second.second)private_ref(it->second.second,2);object.private_data[key]=std::move(data);
                }else {require(it!=object.private_data.end(),0x88760866U);
                    if(symbol=="FreePrivateData"){if(it->second.second)private_ref(it->second.second,2);object.private_data.erase(it);}
                    else {require(arg(3));const auto capacity=memory.load(GuestAddress{arg(3)},32);memory.store(GuestAddress{arg(3)},32,it->second.first.size());require(arg(2) && capacity>=it->second.first.size(),0x88760867U);memory.write(GuestAddress{arg(2)},it->second.first);if(it->second.second)private_ref(it->second.second,1);}
                }
            }
            else if(kind==Kind::Factory){
                if(symbol=="GetAdapterModeCountEx" || symbol=="EnumAdapterModesEx"){
                    require(!u(1) && arg(2));auto filter=read(arg(2),12);const bool valid=word(filter,0)==12 && word(filter,4)==22 && word(filter,8)<=2;
                    auto modes=display_modes();if(word(filter,8))std::erase_if(modes,[&](const auto& mode){return mode.scanline!=word(filter,8);});
                    if(symbol=="GetAdapterModeCountEx")result=valid?modes.size():0;else{require(valid && u(3)<modes.size());display_ex(arg(4),0,modes[u(3)]);}
                }else if(symbol=="GetAdapterDisplayModeEx"){require(!u(1));display_ex(arg(2),arg(3));}
                else if(symbol=="GetAdapterLUID"){require(!u(1) && arg(2));memory.store(GuestAddress{arg(2)},64,display_identity::adapter_luid);}
                else if(symbol=="GetAdapterCount")result=1;
                else if(symbol=="GetAdapterModeCount")result=u(1)==0 && d9_display(u(2))?display_modes().size():0; // 16 位元模式與 32 位元同一組解析度（系統模擬）
                else if(symbol=="GetAdapterMonitor")result=u(1)==0?1:0;
                else if(symbol=="GetAdapterIdentifier"){
                    require(!u(1) && !(u(2)&~2U) && arg(3));std::vector<std::uint8_t> data(x86_?1100:1104);
                    const auto text=[&](unsigned offset,unsigned size,std::string source){source.resize(std::min<std::size_t>(source.size(),size-1));std::copy(source.begin(),source.end(),data.begin()+offset);};
                    text(0,512,"x64arm Metal");text(512,512,object.native->info().renderer);text(1024,32,"\\\\.\\DISPLAY1");put(data,1064,display_identity::reported_vendor_id());constexpr auto identifier=display_identity::directdraw_identifier(1);std::copy(identifier.begin(),identifier.end(),data.begin()+1080);memory.write(GuestAddress{arg(3)},data);
                }else if(symbol=="GetAdapterDisplayMode"){require(!u(1));display(arg(2));}
                else if(symbol=="EnumAdapterModes"){require(!u(1) && d9_display(u(2)));const auto modes=display_modes();require(u(3)<modes.size());display(arg(4),modes[u(3)],u(2));}
                else if(symbol=="GetDeviceCaps"){require(!u(1) && (u(2)==1 || u(2)==4) && arg(3));caps(memory,arg(3));memory.store(GuestAddress{arg(3)},32,u(2));}
                else if(symbol=="CheckDeviceType")result=d9_check_type(u(1),u(2),u(3),u(4),u(5));
                else if(symbol=="CheckDeviceFormat"){
                    if(d3d9_trace_graphics_errors())std::fprintf(stderr,"[d3d9-format] adapter=%u device=%u display=%u usage=%08x type=%u format=%08x\n",u(1),u(2),u(3),u(4),u(5),u(6));
                    result=d9_check_format(u(1),u(2),u(3),u(4),u(5),u(6));
                }else if(symbol=="CheckDepthStencilMatch")result=d9_check_depth(u(1),u(2),u(3),u(4),u(5));
                else if(symbol=="CheckDeviceMultiSampleType"){
                    if(arg(6))memory.store(GuestAddress{arg(6)},32,0);require(!u(1) && (u(2)==1 || u(2)==4) && (!u(5) || (u(5)>=2 && u(5)<=16)),unavailable);const auto format=depth_format(u(3))?depth_format(u(3)):render_color_format(u(3))?native_format(u(3)):0;require(format && object.native->graphics_samples_supported(format,u(5)?u(5):1),unavailable);if(arg(6))memory.store(GuestAddress{arg(6)},32,1);
                }else if(symbol=="CheckDeviceFormatConversion")result=d9_check_conversion(u(1),u(2),u(3),u(4));
                else if(symbol=="CreateDevice" || symbol=="CreateDeviceEx"){
                    const auto out=symbol=="CreateDeviceEx"?7U:6U;output(out);const auto processing=u(4)&0xe0U;
                    // D3DCREATE_*：FPU_PRESERVE、MULTITHREADED、PUREDEVICE、三種頂點處理、DISABLE_DRIVER_MANAGEMENT(_EX)、ADAPTERGROUP_DEVICE、
                    // NOWINDOWCHANGES 與 9Ex 的 DISABLE_PSGP_THREADING、ENABLE_PRESENTSTATS、DISABLE_PRINTSCREEN、SCREENSAVER。頂點處理恰取一種；
                    // PUREDEVICE 只能搭配硬體頂點處理（否則 D3DERR_INVALIDCALL）。純裝置的 Get* 仍照常回傳狀態（較寬鬆、相容）。
                    require(!u(1) && (u(2)==1 || u(2)==4) && (processing==0x20 || processing==0x40 || processing==0x80) && !(u(4)&~0x1000eff6U),unavailable);require(!(u(4)&0x10U) || processing==0x40);require(!arg(3) || gui_.windows.contains(arg(3)));
                    auto device=create(Kind::Device,object.root,false,object.ex);device->creator=threads_.current;device->focus=arg(3);device->flags=u(4);memory.store(GuestAddress{device->root+D9_CONSTANT_FLAGS},32,device->flags&4U);device->device_type=u(2);device->software_vertex=processing==0x20;
                    try{device->chain=create(Kind::SwapChain,device->root,true,object.ex)->root;device->back=create(Kind::Surface,device->root,true)->root;setup(*device,arg(5),false,out==7?arg(6):0,out==7);presentation_writeback(*device,arg(5));}
                    catch(...){release(device->root);throw;}
                    store_pointer(arg(out),device->root);
                }else if(symbol=="RegisterSoftwareDevice")result=unavailable;
                else throw HostCallFault("尚未實作 Direct3D 9 factory 方法："+std::string(symbol));
            }else if(kind==Kind::Surface || kind==Kind::Volume){
                if(symbol=="GetDevice"){output(1);auto parent=bridge.objects.at(object.parent);if(texture_kind(parent->kind))parent=get(parent->parent,Kind::Device);hold(parent);store_pointer(arg(1),parent->root);}
                else if(symbol=="GetType")result=1;
                else if(symbol=="SetPriority" || symbol=="GetPriority"){
                    auto parent=bridge.objects.at(object.parent);if(texture_kind(parent->kind) && parent->pool==1){result=parent->priority;if(symbol=="SetPriority")parent->priority=u(1);}
                }
                else if(symbol=="GetDesc"){if(kind==Kind::Volume)volume_desc(object,arg(1));else surface_desc(object,arg(1));}
                else if(symbol=="LockBox")volume_lock(object,arg(1),arg(2),u(3));
                else if(symbol=="UnlockBox")surface_unlock(object);
                else if(symbol=="LockRect")surface_lock(object,arg(1),arg(2),u(3));
                else if(symbol=="UnlockRect")surface_unlock(object);
                else if(symbol=="GetContainer"){
                    output(2);auto parent=bridge.objects.at(object.parent);Guid requested{};memory.read(GuestAddress{arg(1)},requested);
                    if(!object.legacy8 && parent->kind==Kind::Device && std::find(parent->swap_buffers.begin(),parent->swap_buffers.end(),object.root)!=parent->swap_buffers.end())parent=get(parent->chain,Kind::SwapChain);
                    // 附加交換鏈的後緩衝（D3D8 與 D3D9 相同）：容器是該交換鏈。
                    else if(parent->kind==Kind::Device)for(const auto& [address,entry]:bridge.objects){(void)address;
                        if(entry->kind==Kind::SwapChain && entry->parent==parent->root && std::find(entry->swap_buffers.begin(),entry->swap_buffers.end(),object.root)!=entry->swap_buffers.end()){parent=entry;break;}}
                    if(!(parent->legacy8 && !d3d8_methods(parent->kind).empty()?d3d8_supports(parent->kind,requested):supports(parent->kind,requested,parent->ex)))result=no_interface;
                    else{hold(parent);store_pointer(arg(2),parent->root);}
                }
                else throw HostCallFault("尚未實作 Direct3D 9 surface 方法："+std::string(symbol));
            }else if(kind==Kind::SwapChain){
                // 隱含交換鏈的狀態在裝置上；CreateAdditionalSwapChain 建立的交換鏈自帶後緩衝、呈現參數與呈現內容。
                auto device=get(object.parent,Kind::Device);const bool additional=object.root!=device->chain;
                if(symbol=="Present"){if(additional)present_chain(*device,object,arg(1),arg(2),arg(3),arg(4),u(5));else present(*device,arg(1),arg(2),arg(3),arg(4),u(5));}
                else if(symbol=="GetBackBuffer"){output(3);const auto& buffers=additional?object.swap_buffers:device->swap_buffers;require(u(1)<buffers.size() && !u(2));auto back=get(buffers[u(1)],Kind::Surface);hold(back);store_pointer(arg(3),back->root);}
                else if(symbol=="GetFrontBufferData")front_buffer_data(*device,additional?&object:nullptr,arg(1));
                else if(symbol=="GetPresentStats"){
                    // D3DPRESENTSTATS（pack 4，28 位元組）：呈現次數，最近一次呈現與目前的垂直更新序號、該次垂直空白的 QPC 時間（依顯示更新率
                    // 與客體 QPC 時鐘推算，兩個序號相同），GPU 時間不提供（0）。
                    require(arg(1)!=0);const auto mode=device->presentation_mode?*device->presentation_mode:current_mode();
                    const double rate=mode.refresh_numerator && mode.refresh_denominator?static_cast<double>(mode.refresh_numerator)/mode.refresh_denominator:60.0;
                    const auto period=std::max<std::uint64_t>(1,static_cast<std::uint64_t>(1e7/std::max(1.0,rate)));const auto refresh=runtime_.clock_ticks/period;
                    memory.check(GuestAddress{arg(1)},28,Access::Write);memory.store(GuestAddress{arg(1)},32,static_cast<std::uint32_t>(additional?object.frames:device->frames));
                    memory.store(GuestAddress{arg(1)+4},32,static_cast<std::uint32_t>(refresh));memory.store(GuestAddress{arg(1)+8},32,static_cast<std::uint32_t>(refresh));
                    memory.store(GuestAddress{arg(1)+12},64,refresh*period);memory.store(GuestAddress{arg(1)+20},64,0);
                }
                else if(symbol=="GetDevice"){output(1);hold(device);store_pointer(arg(1),device->root);}
                else if(symbol=="GetDisplayMode")display(arg(1),device->presentation_mode);
                else if(symbol=="GetDisplayModeEx")display_ex(arg(1),arg(2),device->presentation_mode);
                else if(symbol=="GetPresentParameters"){require(arg(1)!=0);memory.write(GuestAddress{arg(1)},additional?object.presentation:device->presentation);}
                else if(symbol=="GetLastPresentCount"){require(arg(1)!=0);memory.store(GuestAddress{arg(1)},32,static_cast<std::uint32_t>(additional?object.frames:device->frames));}
                else if(symbol=="GetRasterStatus")raster_status(*device,arg(1));
                else throw HostCallFault("尚未實作 Direct3D 9 swap chain 方法："+std::string(symbol));
            }else if(kind==Kind::VertexBuffer || kind==Kind::IndexBuffer){
                if(symbol=="GetDevice"){output(1);auto parent=get(object.parent,Kind::Device);hold(parent);store_pointer(arg(1),parent->root);}
                else if(symbol=="GetType")result=kind==Kind::VertexBuffer?6:7;
                else if(symbol=="GetDesc"){
                    require(arg(1)!=0);const std::array<std::uint32_t,6> desc{object.format,kind==Kind::VertexBuffer?6U:7U,object.usage,object.pool,static_cast<std::uint32_t>(object.pixels.size()),object.fvf};
                    memory.write(GuestAddress{arg(1)},std::span(reinterpret_cast<const std::uint8_t*>(desc.data()),kind==Kind::VertexBuffer?24:20));
                }else if(symbol=="SetPriority" || symbol=="GetPriority"){result=object.priority;if(symbol=="SetPriority" && object.pool==1)object.priority=u(1);}
                else if(symbol=="Lock"){
                    output(3);const auto offset=u(1),size=u(2)?u(2):static_cast<std::uint32_t>(object.pixels.size())-offset,flags=u(4);
                    require(offset<object.pixels.size() && size && std::uint64_t{offset}+size<=object.pixels.size() && !(flags&~0xb810U));
                    require(!(flags&0x3000) || (object.usage&0x200));require(!(flags&0x10) || !(object.usage&8));require(!(flags&0x10) || !(flags&0x3000));require(!(flags&0x2000) || !object.mapped);
                    if(object.shadow_buffer){
                        if(!object.lock_shadow){object.lock_shadow=allocate_heap(memory,object.pixels.size());require(object.lock_shadow!=0,out_of_memory);memory.write(GuestAddress{object.lock_shadow},object.pixels);}
                        if(!object.mapped){object.mapped=object.lock_shadow;object.lock_writable=false;object.dirty_begin=UINT32_MAX;object.dirty_end=0;}
                        if(!(flags&0x10)){object.dirty_begin=std::min(object.dirty_begin,offset);object.dirty_end=std::max(object.dirty_end,offset+size);if(!(flags&0x1000) || (flags&0x2000))object.upload_rename=true;}
                    }else if(!object.mapped){object.mapped=allocate_heap(memory,object.pixels.size());require(object.mapped!=0,out_of_memory);memory.write(GuestAddress{object.mapped},object.pixels);object.lock_writable=false;}
                    require(object.lock_count<65536);++object.lock_count;object.lock_writable|=!(flags&0x10);store_pointer(arg(3),object.mapped+offset);
                }else if(symbol=="Unlock"){
                    require(object.lock_count!=0);if(!--object.lock_count){
                        if(object.shadow_buffer){
                            if(object.lock_writable && object.dirty_begin<object.dirty_end){const auto bytes=read(object.lock_shadow+object.dirty_begin,object.dirty_end-object.dirty_begin);std::copy(bytes.begin(),bytes.end(),object.pixels.begin()+object.dirty_begin);
                                ++object.content_generation;object.upload_begin=std::min(object.upload_begin,object.dirty_begin);object.upload_end=std::max(object.upload_end,object.dirty_end);}
                            object.mapped=0;
                        }else{if(object.lock_writable)object.pixels=read(object.mapped,object.pixels.size());(void)free_heap(memory,object.mapped,state);object.mapped=0;}}
                }else if(symbol=="PreLoad"){
                    // 軟體 vertex processing 的 buffer 常駐於受額度限制的 backing；draw 時再提交 Metal。
                }else throw HostCallFault("尚未實作 Direct3D 9 buffer 方法："+std::string(symbol));
            }else if(texture_kind(kind)){
                const bool cube=kind==Kind::CubeTexture,volume=kind==Kind::VolumeTexture;
                const auto level_surface=[&](unsigned level,unsigned face=0){require(level<object.levels && face<(cube?6U:1U));return get(object.subresources.at(face*object.levels+level),volume?Kind::Volume:Kind::Surface);};
                if(symbol=="GetDevice"){output(1);auto parent=get(object.parent,Kind::Device);hold(parent);store_pointer(arg(1),parent->root);}
                else if(symbol=="GetType")result=volume?4:cube?5:3;
                else if(symbol=="GetLevelCount")result=object.levels;
                else if(symbol=="GetAutoGenFilterType"){
                    // CreateTexture 家族尚不接受 AUTOGEN；普通 mipmap 的查詢契約為 NONE。
                    require(!(object.usage&0x400),unavailable);result=0;
                }else if(symbol=="SetAutoGenFilterType" || symbol=="GenerateMipSubLevels"){
                    // 官方契約：非 AUTOGEN 紋理不受這兩個方法影響，保留應用程式寫入的各層內容。
                    require(!(object.usage&0x400),unavailable);
                }
                else if(symbol=="GetLOD")result=object.pool==1?object.lod:0;
                else if(symbol=="SetLOD"){result=object.pool==1?object.lod:0;if(object.pool==1)object.lod=std::min(u(1),object.levels-1);}
                else if(symbol=="GetPriority")result=object.priority;
                else if(symbol=="SetPriority"){result=object.priority;if(object.pool==1)object.priority=u(1);}
                else if(symbol=="GetLevelDesc"){if(volume)volume_desc(*level_surface(u(1)),arg(2));else surface_desc(*level_surface(u(1)),arg(2));}
                else if(symbol=="GetVolumeLevel"){output(2);auto level=level_surface(u(1));hold(level);store_pointer(arg(2),level->root);}
                else if(symbol=="LockBox")volume_lock(*level_surface(u(1)),arg(2),arg(3),u(4));
                else if(symbol=="UnlockBox")surface_unlock(*level_surface(u(1)));
                else if(symbol=="AddDirtyBox"){(void)volume_box(*level_surface(0),arg(1));}
                else if(symbol=="GetSurfaceLevel"){output(2);auto surface=level_surface(u(1));hold(surface);store_pointer(arg(2),surface->root);}
                else if(symbol=="GetCubeMapSurface"){output(3);auto surface=level_surface(u(2),u(1));hold(surface);store_pointer(arg(3),surface->root);}
                else if(symbol=="LockRect")surface_lock(*level_surface(u(cube?2:1),cube?u(1):0),arg(cube?3:2),arg(cube?4:3),u(cube?5:4));
                else if(symbol=="UnlockRect")surface_unlock(*level_surface(u(cube?2:1),cube?u(1):0));
                else if(symbol=="PreLoad"){if(object.pool<=1){auto device=get(object.parent,Kind::Device);if(volume)(void)texture_resource(*device,object);else if(!cube)upload(*device,object);}}
                else if(symbol=="AddDirtyRect"){
                    // 尚未做局部上傳最佳化；每次同步完整 level 0，包含所有 dirty 區域。
                    require(!cube || u(1)<6);if(arg(cube?2:1)){auto rect=read(arg(cube?2:1),16);require(word(rect,0)<word(rect,8) && word(rect,4)<word(rect,12) && word(rect,8)<=object.width && word(rect,12)<=object.height);}
                }else throw HostCallFault("尚未實作 Direct3D 9 texture 方法："+std::string(symbol));
            }else if(kind==Kind::VertexShader || kind==Kind::PixelShader || kind==Kind::VertexDeclaration){
                if(symbol=="GetDevice"){output(1);auto parent=get(object.parent,Kind::Device);hold(parent);store_pointer(arg(1),parent->root);}
                else if(symbol=="GetFunction" || symbol=="GetDeclaration"){
                    // GetFunction(pData,pSizeOfData) 以位元組計；GetDeclaration(pElement,pNumElements) 以 8 位元組 D3DVERTEXELEMENT9 計，含 D3DDECL_END。
                    // 資料指標為 NULL 時只回報所需大小；GetFunction 的緩衝不足時回報所需大小並回傳 D3DERR_INVALIDCALL。
                    require(arg(2)!=0);const bool elements=symbol=="GetDeclaration";require(elements==(kind==Kind::VertexDeclaration));
                    const auto needed=static_cast<std::uint32_t>(elements?object.pixels.size()/8:object.pixels.size());
                    if(arg(1) && !elements && memory.load(GuestAddress{arg(2)},32)<needed){memory.store(GuestAddress{arg(2)},32,needed);result=invalid;}
                    else{if(arg(1))memory.write(GuestAddress{arg(1)},std::span<const std::uint8_t>(object.pixels.data(),elements?needed*8ULL:needed));memory.store(GuestAddress{arg(2)},32,needed);}
                }else throw HostCallFault("尚未實作 Direct3D 9 shader 方法："+std::string(symbol));
            }else {
                bool legacy8_recorded=false; // D3D8 專屬狀態分支已自行記入錄製遮罩
                if(symbol=="CreateStateBlock"){output(2);require(!object.recording && u(1)>=1 && u(1)<=3);auto block=create(Kind::StateBlock,object.root);block->state_mask=state_mask(object,u(1));capture_state(block,object);store_pointer(arg(2),block->root);}
                else if(symbol=="BeginStateBlock"){require(!object.recording);auto record=std::make_shared<Object>(object);record->saved.reset();record->state_mask.clear();record->fvf_declarations.clear();for(auto pointer:saved_bindings(*record))if(pointer)++bridge.objects.at(pointer)->bound;object.recording=std::move(record);memory.store(GuestAddress{object.root+D9_CONSTANT_FLAGS},32,(object.flags&4U)|1U);}
                else if(symbol=="EndStateBlock"){output(1);require(bool(object.recording));auto block=create(Kind::StateBlock,object.root);block->state_mask=object.recording->state_mask;capture_state(block,*object.recording);unbind(*object.recording);object.recording.reset();memory.store(GuestAddress{object.root+D9_CONSTANT_FLAGS},32,object.flags&4U);store_pointer(arg(1),block->root);}
                else if(symbol=="TestCooperativeLevel")require(gui_.windows.contains(object.window));
                else if(symbol=="SetGammaRamp" || symbol=="GetGammaRamp"){
                    // D3DGAMMARAMP（R、G、B 各 256 個 WORD）：裝置記住最後一次曲線，未設定時回恆等曲線；
                    // 只有全螢幕裝置才套用到實體輸出（與 GDI SetDeviceGammaRamp、DXGI SetGammaControl 共用原生曲線）。
                    const bool set=symbol=="SetGammaRamp";const auto ramp_at=arg(set?3:2);require(!u(1) && ramp_at!=0);
                    memory.check(GuestAddress{ramp_at},1536,set?Access::Read:Access::Write);
                    if(set){
                        std::array<std::uint16_t,768> ramp{};for(unsigned i=0;i<768;++i)ramp[i]=static_cast<std::uint16_t>(memory.load(GuestAddress{ramp_at+2ULL*i},16));
                        object.gamma_ramp=ramp;
                        if(object.fullscreen && native_gui_){
                            if(!runtime_.network.external_io)throw HostCallFault("原生 gamma ramp 不支援 deterministic compare");
                            (void)native_gui_->set_gamma_ramp(ramp);
                        }
                    }else for(unsigned i=0;i<768;++i)memory.store(GuestAddress{ramp_at+2ULL*i},16,object.gamma_ramp?(*object.gamma_ramp)[i]:static_cast<std::uint16_t>((i%256)*257));
                }
                else if(symbol=="GetAvailableTextureMem"){const auto stats=gpu_memory_stats();result=std::min<std::uint64_t>(UINT32_MAX,stats.limit-stats.used);}
                else if(symbol=="GetDirect3D"){output(1);auto factory=get(object.parent,Kind::Factory);hold(factory);store_pointer(arg(1),factory->root);}
                else if(symbol=="CreateQuery"){
                    if(arg(2))output(2);const auto type=u(1);require(type>=8 && type<=12,unavailable);
                    require(type<10 || object.native->graphics_timestamp_supported(),unavailable);
                    if(arg(2)){auto query=create(Kind::Query,object.root);query->query_type=type;store_pointer(arg(2),query->root);}
                }
                else if(symbol=="GetDeviceCaps"){require(arg(1)!=0);caps(memory,arg(1));memory.store(GuestAddress{arg(1)},32,object.device_type);}
                else if(symbol=="GetDisplayMode"){require(!u(1));display(arg(2),object.presentation_mode);}
                else if(symbol=="GetCreationParameters"){
                    require(arg(1)!=0);memory.check(GuestAddress{arg(1)},12+ps,Access::Write);memory.store(GuestAddress{arg(1)},32,0);memory.store(GuestAddress{arg(1)+4},32,object.device_type);store_pointer(arg(1)+8,object.focus);memory.store(GuestAddress{arg(1)+8+ps},32,object.flags);
                }else if(symbol=="GetNumberOfSwapChains")result=1;
                else if(symbol=="GetSwapChain"){output(2);require(!u(1));auto chain=get(object.chain,Kind::SwapChain);hold(chain);store_pointer(arg(2),chain->root);}
                else if(symbol=="CreateAdditionalSwapChain"){output(2);store_pointer(arg(2),create_additional_chain(object,arg(1))->root);}
                else if(symbol=="GetFrontBufferData"){require(!u(1));front_buffer_data(object,nullptr,arg(2));} // iSwapChain 只有隱含交換鏈 0
                else if(symbol=="ProcessVertices"){
#include "d3d9_process_vertices.inc"
                }else if(symbol=="SetConvolutionMonoKernel"){
                    // (width, height, rows, columns)：D3DTEXF_CONVOLUTIONMONO 的單色可分離核心，寬高 1～7（D3DCONVOLUTIONMONO_MAXWIDTH／MAXHEIGHT），
                    // 權重陣列為 NULL 時全部是 1.0。裝置保存核心；此過濾未回報於 TextureFilterCaps，SetSamplerState 仍拒絕該過濾（已知限制）。
                    const auto width=u(1),height=u(2);require(width>=1 && width<=7 && height>=1 && height<=7);std::vector<float> kernel(width+height,1.F);
                    if(arg(3)){const auto data=read(arg(3),width*4);for(unsigned i=0;i<width;++i)kernel[i]=real(word(data,i*4));}
                    if(arg(4)){const auto data=read(arg(4),height*4);for(unsigned i=0;i<height;++i)kernel[width+i]=real(word(data,i*4));}
                    object.convolution_kernel=std::move(kernel);object.convolution_width=width;
                }else if(symbol=="ComposeRects"){
                    // (pSrc, pDst, pSrcRectDescs, NumRects, pDstRectDescs, Operation, Xoffset, Yoffset)：只作用於 D3DFMT_A1 表面。本引擎的 CheckDeviceFormat
                    // 不支援 A1，無法建立合法的來源或目的，依序檢查參數後回 D3DERR_INVALIDCALL（已知限制）。
                    auto source=get(arg(1),Kind::Surface),target=get(arg(2),Kind::Surface);(void)get(arg(3),Kind::VertexBuffer);(void)get(arg(5),Kind::VertexBuffer);
                    require(u(4)<=0xffff && u(6)>=1 && u(6)<=4 && source->format==118 && target->format==118);
                }else if(symbol=="GetGPUThreadPriority"){require(arg(1)!=0);memory.store(GuestAddress{arg(1)},32,object.priority);}
                else if(symbol=="SetGPUThreadPriority"){
                    // -7～7；Metal 不開放命令佇列排程優先權，裝置保存設定值供 GetGPUThreadPriority 取回（裝置物件的 priority 欄位不作他用）。
                    const auto priority=static_cast<std::int32_t>(u(1));require(priority>=-7 && priority<=7);object.priority=static_cast<std::uint32_t>(priority);
                }else if(symbol=="WaitForVBlank"){
                    // 等到下一個垂直空白：交給客體 Sleep 讓出 vCPU（與 DXGI 的 WaitForVBlank 相同），剩餘不足 1 ms 時直接返回。
                    require(!u(1));const auto mode=object.presentation_mode?*object.presentation_mode:current_mode();
                    const double rate=mode.refresh_numerator && mode.refresh_denominator?static_cast<double>(mode.refresh_numerator)/mode.refresh_denominator:60.0;
                    const auto period=std::max<std::uint64_t>(1,static_cast<std::uint64_t>(1e7/std::max(1.0,rate)));const auto now=runtime_.clock_ticks;
                    const auto milliseconds=static_cast<std::uint32_t>(((now/period+1)*period-now)/10000);
                    if(milliseconds)private_callbacks.push_back({resolve("kernel32.dll","Sleep").value,{milliseconds}});
                }else if(symbol=="CheckResourceResidency"){
                    // (IDirect3DResource9** pResourceArray, UINT32 NumResources)：統一記憶體下 GPU 直接存取所有資源，回 S_OK（全部常駐）。
                    // 每個項目須為本裝置的表面、體積、貼圖或緩衝；數目上限 65535。
                    const auto count=u(2);require(count<=65535 && (!count || arg(1)));
                    for(std::uint32_t i=0;i<count;++i){
                        const auto found=bridge.objects.find(memory.load(GuestAddress{arg(1)+std::uint64_t{i}*ps},pb));require(found!=bridge.objects.end());const auto entry=found->second;
                        require(entry->kind==Kind::Surface || entry->kind==Kind::Volume || texture_kind(entry->kind) || entry->kind==Kind::VertexBuffer || entry->kind==Kind::IndexBuffer);
                        const auto owner=entry->kind==Kind::Surface?surface_device(*entry)->root:entry->kind==Kind::Volume?bridge.objects.at(entry->parent)->parent:entry->parent;require(owner==object.root);
                    }
                }
                else if(symbol=="Reset" || symbol=="ResetEx"){
                    const bool preserve=symbol=="ResetEx";require(!object.scene && object.creator==threads_.current);
                    if(!preserve){require(!get(object.back,Kind::Surface)->references && !get(object.chain,Kind::SwapChain)->references && (!object.depth_back || !get(object.depth_back,Kind::Surface)->references));for(const auto& [address,entry]:bridge.objects){(void)address;require(!resource(entry->kind) || entry->parent!=object.root || entry->pool!=0 || !entry->references);require(entry->kind!=Kind::SwapChain || entry->parent!=object.root || entry->root==object.chain); /* 附加交換鏈須先放開 */}}
                    setup(object,arg(1),preserve,preserve?arg(2):0,preserve);presentation_writeback(object,arg(1));
                }else if(symbol=="Present" || symbol=="PresentEx")present(object,arg(1),arg(2),arg(3),arg(4),symbol=="PresentEx"?u(5):0);
                else if(symbol=="GetDisplayModeEx"){require(!u(1));display_ex(arg(2),arg(3),object.presentation_mode);}
                else if(symbol=="CheckDeviceState"){require(gui_.windows.contains(arg(1)));result=gui_.windows.at(arg(1)).visible?0:0x08760878U;}
                else if(symbol=="SetMaximumFrameLatency"){require(u(1)<=20);object.latency=u(1)?u(1):3;} // 同步 Present 目前至多一個待完成 frame，符合此上限。
                else if(symbol=="GetMaximumFrameLatency"){require(arg(1)!=0);memory.store(GuestAddress{arg(1)},32,object.latency);}
                else if(symbol=="GetBackBuffer" || symbol=="GetRenderTarget" || symbol=="GetDepthStencilSurface"){
                    const bool backbuffer=symbol=="GetBackBuffer",depth=symbol=="GetDepthStencilSurface";const unsigned dest=backbuffer?4:depth?1:2;output(dest);require(depth || (backbuffer?(!u(1) && u(2)<object.swap_buffers.size() && !u(3)):u(1)<4));const auto address=depth?object.depth_target:backbuffer?object.swap_buffers[u(2)]:object.render_targets[u(1)];require(address!=0,0x88760866U);auto surface=get(address,Kind::Surface);hold(surface);store_pointer(arg(dest),address);
                }else if(symbol=="SetRenderTarget" || symbol=="SetDepthStencilSurface"){
                    const bool depth=symbol=="SetDepthStencilSurface";const auto address=arg(depth?1:2);require(depth || (u(1)<4 && (u(1) || address)));if(address){auto surface=get(address,Kind::Surface);require(surface_device(*surface)->root==object.root && (surface->usage&(depth?2U:1U)) && surface->native_view.resource && !surface->mapped);}
                    bind_target(depth?object.depth_target:object.render_targets[u(1)],address);if(!depth && address){auto surface=get(address,Kind::Surface);object.viewport={0,0,surface->width,surface->height,bits(0),bits(1)};object.scissor={0,0,static_cast<std::int32_t>(surface->width),static_cast<std::int32_t>(surface->height)};}
                }else if(symbol=="CreateRenderTarget" || symbol=="CreateDepthStencilSurface" || symbol=="CreateRenderTargetEx" || symbol=="CreateDepthStencilSurfaceEx"){
                    // 9Ex 版本多一個 Usage：只接受 RESTRICTED_CONTENT 與 RESTRICT_SHARED_RESOURCE(_DRIVER)（沙盒不跨程序共用資源，限制自然成立）。
                    output(7);if(symbol.ends_with("Ex"))require(!(u(9)&~0x3800U));const bool depth=symbol.starts_with("CreateDepthStencilSurface");const auto format=depth?depth_format(u(3)):render_color_format(u(3))?native_format(u(3)):0;require(u(1) && u(2) && u(1)<=16384 && u(2)<=16384 && format && !u(5) && u(6)<=1 && (!arg(8) || (!depth && !u(4))));require(u(4)==0 || (u(4)>=2 && u(4)<=16));require(depth || !u(6) || !u(4));const auto samples=u(4)?u(4):1;require(object.native->graphics_samples_supported(format,samples),unavailable);
                    auto surface=create(Kind::Surface,object.root);try{surface->width=u(1);surface->height=u(2);surface->format=u(3);surface->usage=depth?2:1;surface->pool=0;surface->multisample=u(4);surface->lockable=!depth && u(6);GraphicsResourceDesc desc;desc.dimension=3;desc.width=u(1);desc.height=u(2);desc.format=format;desc.samples=samples;desc.bind=depth?0x40:0x20;
                        std::uint32_t handle=0;
                        auto resource=arg(8)?shared_texture(object,u(1),u(2),u(3),arg(8),handle):object.native->graphics_resource(desc);
                        surface->native_view={std::move(resource),format};
                        if(arg(8))store_pointer(arg(8),handle);
                    }catch(...){release(surface->root);throw;}
                    store_pointer(arg(7),surface->root);
                }
                else if(symbol=="CreateVertexBuffer" || symbol=="CreateIndexBuffer"){
                    output(5);const bool vertex=symbol=="CreateVertexBuffer";require(u(1) && u(1)<=64*1024*1024 && !(u(2)&~0x218U) && u(4)<=2 && (!object.ex || u(4)!=1) && !arg(6));
                    require(!(u(2)&0x200) || u(4)!=1);if(!vertex)require((u(3)==101 && !(u(1)%2)) || (u(3)==102 && !(u(1)%4)));
                    auto buffer=create(vertex?Kind::VertexBuffer:Kind::IndexBuffer,object.root);try{buffer->pool=u(4);buffer->usage=u(2);buffer->format=vertex?100:u(3);buffer->fvf=vertex?u(3):0;buffer->storage=reserve_gpu_memory(u(1));buffer->pixels.resize(u(1));buffer->shadow_buffer=true;}catch(...){release(buffer->root);throw;}store_pointer(arg(5),buffer->root);
                }else if(symbol=="SetStreamSource" || symbol=="SetIndices"){
                    const bool vertex=symbol=="SetStreamSource";if(vertex)require(u(1)<16);const auto slot=vertex?u(1):0;const auto address=arg(vertex?2:1);std::shared_ptr<Object> buffer;
                    if(address){buffer=get(address,vertex?Kind::VertexBuffer:Kind::IndexBuffer);require(buffer->parent==object.root);if(vertex)require(u(3)<buffer->pixels.size() && u(4)<=256);}
                    auto& binding=vertex?(slot?object.extra_streams[slot-1].buffer:object.vertex_buffer):object.index_buffer;if(address!=binding){if(buffer)++buffer->bound;drop_binding(binding);binding=address;}
                    if(vertex){if(slot){object.extra_streams[slot-1].offset=address?u(3):0;object.extra_streams[slot-1].stride=address?u(4):0;}else{object.stream_offset=address?u(3):0;object.stream_stride=address?u(4):0;}}
                }else if(symbol=="GetStreamSource" || symbol=="GetIndices"){
                    const bool vertex=symbol=="GetStreamSource";const auto dest=vertex?2U:1U;output(dest);if(vertex)require(u(1)<16 && arg(3) && arg(4));const auto slot=vertex?u(1):0;
                    if(vertex){memory.store(GuestAddress{arg(3)},32,slot?object.extra_streams[slot-1].offset:object.stream_offset);memory.store(GuestAddress{arg(4)},32,slot?object.extra_streams[slot-1].stride:object.stream_stride);}
                    const auto binding=vertex?(slot?object.extra_streams[slot-1].buffer:object.vertex_buffer):object.index_buffer;if(binding){auto buffer=bridge.objects.at(binding);hold(buffer);store_pointer(arg(dest),binding);}
                }else if(symbol=="SetStreamSourceFreq"){
                    // INDEXEDDATA 可設在任何串流（非 0 號串流視為逐頂點資料）；只拒絕兩旗標並用、INSTANCEDATA 用在 0 號串流及除數為 0。
                    const auto slot=u(1),frequency=u(2),mode=frequency&0xc0000000U;require(slot<16 && (frequency&0x3fffffffU) && mode!=0xc0000000U && (mode!=0x80000000U || slot!=0));object.stream_frequency[slot]=frequency;
                }else if(symbol=="GetStreamSourceFreq"){require(u(1)<16 && arg(2));memory.store(GuestAddress{arg(2)},32,object.stream_frequency[u(1)]);}
                else if(symbol=="CreateTexture"){
                    output(7);
                    std::uint32_t handle=0;
                    std::shared_ptr<GraphicsResource> shared;
                    if(arg(8)){
                        require(u(3)==1 && u(4)==1 && !u(6));
                        shared=shared_texture(object,u(1),u(2),u(5),arg(8),handle);
                    }
                    auto texture=make_texture(get(object.root,Kind::Device),u(1),u(2),u(3),u(4),u(5),u(6),false,1,false,std::move(shared));
                    if(arg(8))store_pointer(arg(8),handle);
                    store_pointer(arg(7),texture->root);
                }else if(symbol=="CreateVolumeTexture"){output(8);require(!arg(9));auto texture=make_texture(get(object.root,Kind::Device),u(1),u(2),u(4),u(5),u(6),u(7),false,u(3),true);store_pointer(arg(8),texture->root);
                }else if(symbol=="CreateCubeTexture"){output(6);require(!arg(7));auto texture=make_texture(get(object.root,Kind::Device),u(1),u(1),u(2),u(3),u(4),u(5),true);store_pointer(arg(6),texture->root);
                }else if(symbol=="SetTexture"){
                    const auto slot=texture_slot(u(1));auto& binding=slot?object.extra_textures[slot-1]:object.texture;std::shared_ptr<Object> texture;if(arg(2)){texture=get_texture(arg(2));require(texture->parent==object.root && texture->pool<=1);}
                    if(arg(2)!=binding){if(texture)++texture->bound;drop_binding(binding);binding=arg(2);}
                    if(!u(1) && !binding){const std::uint32_t name=1;call(object,GlOperation::DeleteTextures,{1},std::span(reinterpret_cast<const std::uint8_t*>(&name),4));check_gpu(object);}
                }else if(symbol=="GetTexture"){output(2);const auto slot=texture_slot(u(1));const auto binding=slot?object.extra_textures[slot-1]:object.texture;if(binding){auto texture=get_texture(binding);hold(texture);store_pointer(arg(2),texture->root);}}
                else if(symbol=="UpdateTexture"){
                    auto source=get_texture(arg(1)),target=get_texture(arg(2));require(source->kind==target->kind);
                    require(source->parent==object.root && target->parent==object.root && source->pool==2 && target->pool==0 && source->format==target->format);
                    unsigned first=0;while(first<source->levels && (std::max(1U,source->width>>first)!=target->width || std::max(1U,source->height>>first)!=target->height || std::max(1U,source->depth>>first)!=target->depth))++first;require(first<source->levels && target->levels<=source->levels-first);
                    for(unsigned face=0;face<(source->kind==Kind::CubeTexture?6U:1U);++face)for(unsigned level=0;level<target->levels;++level)require(!get(source->subresources.at(face*source->levels+first+level),source->kind==Kind::VolumeTexture?Kind::Volume:Kind::Surface)->mapped && !get(target->subresources.at(face*target->levels+level),source->kind==Kind::VolumeTexture?Kind::Volume:Kind::Surface)->mapped);
                    for(unsigned face=0;face<(source->kind==Kind::CubeTexture?6U:1U);++face)for(unsigned level=0;level<target->levels;++level){auto surface=get(target->subresources.at(face*target->levels+level),source->kind==Kind::VolumeTexture?Kind::Volume:Kind::Surface);surface->pixels=get(source->subresources.at(face*source->levels+first+level),source->kind==Kind::VolumeTexture?Kind::Volume:Kind::Surface)->pixels;write_surface(*surface);}
                }else if(symbol=="EvictManagedResources"){
                    const std::uint32_t name=1;call(object,GlOperation::DeleteTextures,{1},std::span(reinterpret_cast<const std::uint8_t*>(&name),4));check_gpu(object);
                }else if(object.legacy8 && (symbol=="SetTextureStageState" || symbol=="GetTextureStageState") && d3d8_sampler_state(u(2))){
                    // D3D8 的定址、過濾、LOD 偏移、mip 層與非等向狀態屬於貼圖階段，D3D9 移到取樣器：存進同一取樣器表，
                    // 繪製、狀態區塊與客體鏡像都和 SetSamplerState 共用（值依 d3d8_sampler_value 夾到 D3D9 的合法範圍）。
                    require(u(1)<8);const auto sampler_key=u(1)*32U+d3d8_sampler_state(u(2));require(object.sampler.contains(sampler_key));
                    if(symbol=="GetTextureStageState"){require(arg(3)!=0);memory.store(GuestAddress{arg(3)},32,object.sampler.at(sampler_key));}
                    else{const auto sampler_value=d3d8_sampler_value(d3d8_sampler_state(u(2)),u(3));object.sampler[sampler_key]=sampler_value;
                        if(recording){object.state_mask.emplace(1,sampler_key);legacy8_recorded=true;}
                        else{memory.store(GuestAddress{object.root+D9_MIRROR_SAMPLER+sampler_key*4},32,sampler_value);memory.store(GuestAddress{object.root+D9_MIRROR_SAMPLER_VALID+sampler_key},8,1);}}
                }else if(symbol=="SetSamplerState" || symbol=="GetSamplerState" || symbol=="SetTextureStageState" || symbol=="GetTextureStageState"){
                    const bool sampler=symbol.find("Sampler")!=std::string_view::npos,write=symbol.starts_with("Set");const auto slot=sampler?texture_slot(u(1)):u(1);require(sampler || slot<8);const auto state_key=u(2)+slot*(sampler?32U:d3d9_fixed::stage_stride);require(sampler?object.sampler.contains(state_key):object.stage.contains(state_key));
                    if(!write){require(arg(3)!=0);memory.store(GuestAddress{arg(3)},32,sampler?object.sampler.at(state_key):object.stage.at(state_key));}
                    else{const auto key=u(2),v=u(3);bool valid=false;
                        if(sampler)valid=d3d9_sampler_value_valid(key,v);
                        // 貼圖階段狀態與 D3D9 執行環境相同，設定時只檢查狀態種類；運算或參數是否可繪製在 Draw 時依共用固定像素管線判斷。
                        else valid=d3d9_fixed::valid_stage_key(key);
                        require(valid,unavailable);if(sampler){object.sampler[state_key]=v;if(!recording){memory.store(GuestAddress{object.root+D9_MIRROR_SAMPLER+state_key*4},32,v);memory.store(GuestAddress{object.root+D9_MIRROR_SAMPLER_VALID+state_key},8,1);}}else object.stage[state_key]=v;}
                }else if(symbol=="CreateOffscreenPlainSurface" || symbol=="CreateOffscreenPlainSurfaceEx"){
                    output(5);if(symbol.ends_with("Ex"))require(!(u(7)&~0x3800U));require(u(1) && u(2) && u(1)<=16384 && u(2)<=16384 && std::uint64_t{u(1)}*u(2)<=64*1024*1024 && render_color_format(u(3)) && (u(4)==0 || u(4)==2 || u(4)==3) && (!arg(6) || !u(4)));
                    auto surface=create(Kind::Surface,object.root);try{surface->width=u(1);surface->height=u(2);surface->format=u(3);surface->pool=u(4);
                        if(arg(6)){
                            std::uint32_t handle=0;
                            surface->native_view={shared_texture(object,u(1),u(2),u(3),arg(6),handle),native_format(u(3))};
                            surface->lockable=true;
                            store_pointer(arg(6),handle);
                        }else{
                            const auto pitch=graphics_format_pitch(native_format(u(3)),u(1),u(2));
                            const auto size=std::size_t(pitch[0])*pitch[1];
                            surface->storage=reserve_gpu_memory(size);surface->pixels.resize(size);
                        }
                    }catch(...){release(surface->root);throw;}
                    store_pointer(arg(5),surface->root);

#include "d3d9_surface_transfer.inc"
                }else if(symbol=="GetRenderTargetData"){
                    auto source=get(arg(1),Kind::Surface),target=get(arg(2),Kind::Surface);auto owner=bridge.objects.at(target->parent);if(owner->kind==Kind::Texture)owner=get(owner->parent,Kind::Device);require(surface_device(*source)->root==object.root && (source->usage&1) && !source->multisample && owner->root==object.root && target->pool==2 && !target->mapped && source->width==target->width && source->height==target->height && source->format==target->format);target->shadow_synced=false;target->pixels=object.native->graphics_read(source->native_view);if(source->format==22)for(std::size_t i=3;i<target->pixels.size();i+=4)target->pixels[i]=255;surface_changed(*target);
                }else if(symbol=="BeginScene"){require(!object.scene);object.scene=true;}
                else if(symbol=="EndScene"){require(object.scene);object.scene=false;call(object,GlOperation::Flush);check_gpu(object);}
                else if(symbol=="Clear"){
                    require(u(3) && !(u(3)&~7U) && (!(u(3)&6) || object.depth_target));if(u(3)&4){const auto format=get(object.depth_target,Kind::Surface)->format;require(format==75 || format==0x5a544e49U);}fixed_targets(object);const auto size=target_size(object);const auto z=real(u(5));require(std::isfinite(z) && z>=0 && z<=1);require(!u(1) || (arg(2) && u(1)<=65536));
                    std::vector<std::array<std::int32_t,4>> rects;const auto& v=object.viewport;
                    const std::array<std::int32_t,4> viewport{static_cast<std::int32_t>(v[0]),static_cast<std::int32_t>(v[1]),static_cast<std::int32_t>(v[0]+v[2]),static_cast<std::int32_t>(v[1]+v[3])};
                    auto bounds=viewport;bounds[2]=std::min(bounds[2],static_cast<std::int32_t>(size[0]));bounds[3]=std::min(bounds[3],static_cast<std::int32_t>(size[1]));
                    if(object.render.at(174)){bounds[0]=std::max(bounds[0],object.scissor[0]);bounds[1]=std::max(bounds[1],object.scissor[1]);bounds[2]=std::min(bounds[2],object.scissor[2]);bounds[3]=std::min(bounds[3],object.scissor[3]);}
                    if(u(1)){auto bytes=read(arg(2),std::size_t{u(1)}*16);rects.resize(u(1));std::memcpy(rects.data(),bytes.data(),bytes.size());for(const auto& r:rects)require(r[2]>=r[0] && r[3]>=r[1]);}else rects.push_back(viewport);
                    call(object,GlOperation::ColorMask,{1,1,1,1});auto rgba=color(u(4));call(object,GlOperation::ClearColor,{bits(rgba[0]),bits(rgba[1]),bits(rgba[2]),bits(rgba[3])});call(object,GlOperation::ClearDepth,{std::bit_cast<std::uint64_t>(static_cast<double>(z))});call(object,GlOperation::DepthMask,{1});call(object,GlOperation::ClearStencil,{u(6)});toggle(object,0xc11,true);
                    for(auto r:rects){r[0]=std::max(r[0],bounds[0]);r[1]=std::max(r[1],bounds[1]);r[2]=std::min(r[2],bounds[2]);r[3]=std::min(r[3],bounds[3]);if(r[2]<=r[0] || r[3]<=r[1])continue;
                        call(object,GlOperation::Scissor,{static_cast<unsigned>(r[0]),size[1]-static_cast<unsigned>(r[3]),static_cast<unsigned>(r[2]-r[0]),static_cast<unsigned>(r[3]-r[1])});call(object,GlOperation::Clear,{((u(3)&1)?0x4000U:0U)|((u(3)&2)?0x100U:0U)|((u(3)&4)?0x400U:0U)});if(u(3)&1)for(unsigned slot=1;slot<4;++slot)if(object.render_targets[slot]){auto target=get(object.render_targets[slot],Kind::Surface);object.native->graphics_fixed_targets(target->native_view,{});call(object,GlOperation::Clear,{0x4000});}fixed_targets(object);}
                    check_gpu(object);
                }else if(symbol=="SetViewport" || symbol=="GetViewport"){
                    require(arg(1)!=0);if(symbol=="GetViewport")memory.write(GuestAddress{arg(1)},std::span(reinterpret_cast<const std::uint8_t*>(object.viewport.data()),24));
                    else{auto data=read(arg(1),24);std::array<std::uint32_t,6> v{};std::memcpy(v.data(),data.data(),24);const auto size=target_size(*value);require(v[2] && v[3] && std::uint64_t{v[0]}+v[2]<=size[0] && std::uint64_t{v[1]}+v[3]<=size[1] && std::isfinite(real(v[4])) && std::isfinite(real(v[5])) && real(v[4])>=0 && real(v[5])<=1 && real(v[4])<=real(v[5]));object.viewport=v;}
                }else if(symbol=="SetScissorRect" || symbol=="GetScissorRect"){
                    require(arg(1)!=0);if(symbol=="GetScissorRect")memory.write(GuestAddress{arg(1)},std::span(reinterpret_cast<const std::uint8_t*>(object.scissor.data()),16));
                    // 矩形須在目前 render target 內且不顛倒；寬或高為 0 的空矩形接受（三國志 XI 每幀設定 0,0,0,0），繪製與 Clear 時不寫入任何像素。
                    else{auto data=read(arg(1),16);std::array<std::int32_t,4> r{};std::memcpy(r.data(),data.data(),16);const auto size=target_size(*value);
                        const bool valid=r[0]>=0 && r[1]>=0 && r[2]>=r[0] && r[3]>=r[1] && static_cast<unsigned>(r[2])<=size[0] && static_cast<unsigned>(r[3])<=size[1];
                        if(!valid && d3d9_trace_graphics_errors())std::fprintf(stderr,"[d3d9-scissor] rect=%d,%d,%d,%d target=%ux%u\n",r[0],r[1],r[2],r[3],size[0],size[1]);require(valid);object.scissor=r;}
                }else if(symbol=="SetTransform" || symbol=="GetTransform" || symbol=="MultiplyTransform"){
                    require(arg(2) && (u(1)==2 || u(1)==3 || (u(1)>=16 && u(1)<24) || (u(1)>=256 && u(1)<512)));auto& matrix=object.transforms.try_emplace(u(1),identity()).first->second;
                    if(symbol=="GetTransform")memory.write(GuestAddress{arg(2)},std::span(reinterpret_cast<const std::uint8_t*>(matrix.data()),64));
                    else{auto data=read(arg(2),64);Matrix m{};std::memcpy(m.data(),data.data(),64);for(auto element:m)require(std::isfinite(element));
                        if(symbol=="SetTransform")matrix=m;else{Matrix next{};for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)for(unsigned k=0;k<4;++k)next[r*4+c]+=m[r*4+k]*matrix[k*4+c];matrix=next;}}
#include "d3d9_lighting_handlers.inc"
                }else if(object.legacy8 && symbol=="SetRenderState" && d3d8_render_state(u(1))){
                    // D3D8 專屬 render state：LINEPATTERN、ZVISIBLE、EDGEANTIALIAS、PATCHSEGMENTS 保存供查詢與狀態區塊（繪製不使用，已知限制）；
                    // ZBIAS 另換算成 D3D9 DEPTHBIAS（每級 -0.000005）；SOFTWAREVERTEXPROCESSING 只在 MIXED 裝置切換軟體頂點處理，其他裝置只保存值。
                    const auto render_key=u(1),render_value=u(2);
                    const auto d8store=[&](std::uint32_t slot_key,std::uint32_t slot_value){object.render[slot_key]=slot_value;if(recording)object.state_mask.emplace(0,slot_key);
                        else{memory.store(GuestAddress{object.root+D9_MIRROR_RENDER+slot_key*4},32,slot_value);memory.store(GuestAddress{object.root+D9_MIRROR_RENDER_VALID+slot_key},8,1);}};
                    d8store(render_key,render_value);if(render_key==47)d8store(195,bits(-0.000005f*static_cast<float>(render_value)));
                    if(render_key==153 && (object.flags&0x80U))object.software_vertex=render_value!=0;legacy8_recorded=true;
                }else if(symbol=="SetRenderState" || symbol=="GetRenderState"){
                    // DITHERENABLE 影響 16-bit 表面；目前 32-bit target 保留可查詢／state block 還原的值，不改變色彩。
                    require(object.render.contains(u(1)));if(symbol=="GetRenderState"){require(arg(2)!=0);memory.store(GuestAddress{arg(2)},32,object.render.at(u(1)));}
                    else{const auto key=u(1),v=u(2);const bool valid=d3d9_render_value_valid(key,v);require(valid,unavailable);object.render[key]=v;if(!recording){memory.store(GuestAddress{object.root+D9_MIRROR_RENDER+key*4},32,v);memory.store(GuestAddress{object.root+D9_MIRROR_RENDER_VALID+key},8,1);}}
                }else if(symbol=="SetFVF"){
                    // 重設相同的 FVF（目前宣告就是由同一 FVF 建立）沒有可觀察的效果，不再每次建立新的宣告物件（也讓這種呼叫可走本地路徑，見 d3d9_local_eligible）。
                    if(u(1) && !d3d9_same_fvf(bridge.objects,object,u(1))){
                        // 換回 SetFVF 用過的 FVF 時重用裝置保留的宣告物件，不再每次建立（建立要配置客體記憶體，只能走完整路徑）。
                        // FINAL FANTASY XIII 主執行緒每幀約 5 次切換 FVF，原本每次全停約 1 ms。
                        if(const auto cached=d3d9_cached_fvf(bridge.objects,object,u(1))){auto decl=bridge.objects.at(cached);++decl->bound;drop_binding(object.vertex_declaration);object.vertex_declaration=cached;object.fvf=u(1);}
                        else{auto data=fvf_decl(u(1));auto decl=create(Kind::VertexDeclaration,object.root);decl->pixels=std::move(data);decl->fvf=u(1);++decl->bound;drop_binding(object.vertex_declaration);object.vertex_declaration=decl->root;
                            if(object.fvf_declarations.size()<64){++decl->bound;object.fvf_declarations.push_back({u(1),decl->root});}
                            release(decl->root);object.fvf=u(1);}
                    }
                }else if(symbol=="GetFVF"){require(arg(1)!=0);memory.store(GuestAddress{arg(1)},32,object.fvf);}
                else if(symbol=="SetSoftwareVertexProcessing"){require((object.flags&0x80) || object.software_vertex==(u(1)!=0));object.software_vertex=u(1)!=0;}
                else if(symbol=="GetSoftwareVertexProcessing")result=object.software_vertex;
                else if(symbol=="CreateVertexShader" || symbol=="CreatePixelShader"){
                    output(2);require(arg(1));auto code=shader_code(arg(1));const auto version=word(code,0);const bool pixel=symbol=="CreatePixelShader";require((version>>16)==(pixel?0xffffU:0xfffeU));
                    auto native=object.native->graphics_shader(pixel?1:0,code);auto shader=create(pixel?Kind::PixelShader:Kind::VertexShader,object.root);shader->pixels=std::move(code);shader->shader=std::move(native);store_pointer(arg(2),shader->root);
                }else if(symbol=="CreateVertexDeclaration"){
                    output(2);require(arg(1));std::vector<std::uint8_t> data;for(unsigned i=0;i<65;++i){auto e=read(arg(1)+i*8,8);data.insert(data.end(),e.begin(),e.end());if(e[0]==255 && e[1]==0 && e[4]==17)break;require(i<64 && e[0]<16 && !e[1] && e[4]<17 && e[5]<=6);}auto vertex_decl=create(Kind::VertexDeclaration,object.root);vertex_decl->pixels=std::move(data);store_pointer(arg(2),vertex_decl->root);
                }else if(symbol=="SetVertexShader" || symbol=="SetPixelShader" || symbol=="SetVertexDeclaration"){
                    const bool vertex_decl=symbol=="SetVertexDeclaration",pixel=symbol=="SetPixelShader";auto& bound=vertex_decl?object.vertex_declaration:object.shaders[pixel?1:0];if(arg(1)!=bound){std::shared_ptr<Object> shader;if(arg(1)){shader=get(arg(1),vertex_decl?Kind::VertexDeclaration:pixel?Kind::PixelShader:Kind::VertexShader);require(shader->parent==object.root);++shader->bound;}drop_binding(bound);bound=arg(1);}if(vertex_decl)object.fvf=0;
                }else if(symbol=="GetVertexShader" || symbol=="GetPixelShader" || symbol=="GetVertexDeclaration"){
                    output(1);const auto pointer=symbol=="GetVertexDeclaration"?object.vertex_declaration:object.shaders[symbol=="GetPixelShader"?1:0];if(pointer){hold(bridge.objects.at(pointer));store_pointer(arg(1),pointer);}
                }else if(symbol.starts_with("SetVertexShaderConstant") || symbol.starts_with("SetPixelShaderConstant") || symbol.starts_with("GetVertexShaderConstant") || symbol.starts_with("GetPixelShaderConstant")){
                    const bool pixel=symbol.find("Pixel")!=symbol.npos,write=symbol.starts_with("Set");const auto register_set=symbol.back()=='F'?0U:symbol.back()=='I'?1U:2U;const unsigned stage=pixel?1U:0U,limit=d9_constant_limit(stage,register_set),stride=d9_constant_stride(register_set);require(u(1)<=limit && u(3)<=limit-u(1));if(u(3)){const auto offset=u(1)*stride,size=u(3)*stride;if(write){auto data=read(arg(2),size);set_constants(*value,stage,register_set,u(1),data);if(d3d9_trace_constants()){std::fprintf(stderr,"[d3d9 constants] %s set=%u first=%u count=%u",pixel?"PS":"VS",register_set,u(1),u(3));for(unsigned at=0;at<size;at+=4)std::fprintf(stderr," %08x",word(data,at));std::fprintf(stderr,"\n");}}else memory.write(GuestAddress{arg(2)},object.constants.read(stage,register_set,offset,size));}
                }
                else if(symbol=="DrawPrimitiveUP" || symbol=="DrawIndexedPrimitiveUP" || symbol=="DrawPrimitive" || symbol=="DrawIndexedPrimitive"){
                    // scene 配對仍由 BeginScene／EndScene 驗證；一般 D3D9 執行環境也接受
                    // 配對區段外的 Draw，離屏貼圖合成不應因此被丟棄。四種入口共用此契約。
                    const bool up=symbol.ends_with("UP"),indexed=symbol.find("Indexed")!=std::string_view::npos,rhw=(object.fvf&0xe)==4;
                    const auto type=u(1),primitives=up?u(indexed?4:2):u(indexed?6:3),stride=up?u(indexed?8:4):object.stream_stride;
                    if(object.device_type==4){
                        require(type>=1 && type<=6 && (!indexed || type!=1) && primitives<=349525);
                        if(up){drop_binding(object.vertex_buffer);object.stream_offset=object.stream_stride=0;if(indexed)drop_binding(object.index_buffer);}
                        ++object.draws;arg.return_to(state,0);return std::nullopt;
                    }
                    // 純固定管線：GL 單一紋理路徑無法表達的貼圖階段（多階段、MODULATE2X 等運算、TEMP／CONSTANT 參數）或已轉換頂點的鏡面色與霧化，
                    // 改由可程式化繪製的固定頂點＋固定像素產生器處理；頂點端須無光照（或已轉換頂點）、無頂點混合與使用者剪裁面，
                    // 階段不使用座標產生或紋理變換。
                    // 單一基本階段原本走 GL 相容路徑（每次繪製數十個 GL 狀態操作；已轉換頂點逐頂點以立即模式送出、每次新建緩衝）。
                    // 頂點端條件相同時一併改走可程式化路徑（三國志 XI 每幀數百次 2D／介面繪製）。X64ARM_D3D9_FIXED_PROGRAMMABLE_ALL=0 恢復舊分流。
                    static const bool programmable_all=[] {const auto* value=std::getenv("X64ARM_D3D9_FIXED_PROGRAMMABLE_ALL");return !value || std::string_view(value)!="0";}();
                    const bool fixed_programmable=!object.shaders[0] && !object.shaders[1] &&
                        (programmable_all || !d3d9_fixed::single_stage_basic(object.stage) || (rhw && (object.render.at(29) || object.render.at(28)))) &&
                        d3d9_fixed::vertex_side_basic(object.stage) && (rhw || !object.render.at(137)) && !object.render.at(151) && !object.render.at(152);
                    // 診斷：X64ARM_TRACE_D3D9_DRAWS=1 列出不重複的繪製組態（著色器版本、FVF、光照、霧化、啟用的貼圖階段運算）。
                    if(static const bool trace_draws=std::getenv("X64ARM_TRACE_D3D9_DRAWS")!=nullptr;trace_draws){
                        const auto version=[&](unsigned stage)->unsigned{if(!object.shaders[stage])return 0;const auto& code=get(object.shaders[stage],stage?Kind::PixelShader:Kind::VertexShader)->pixels;return code.size()>=4?static_cast<unsigned>(code[0]|(code[1]<<8)|(code[2]<<16)|(code[3]<<24))&0xffffU:0;};
                        std::string signature="vs="+std::to_string(version(0))+" ps="+std::to_string(version(1))+" fvf="+std::to_string(object.fvf)+" rhw="+std::to_string(rhw)+" light="+std::to_string(object.render.at(137))+
                            " fog="+std::to_string(object.render.at(28))+"/"+std::to_string(object.render.at(35))+"/"+std::to_string(object.render.at(140))+"/"+std::to_string(object.render.at(48))+" spec="+std::to_string(object.render.at(29))+
                            " blend="+std::to_string(object.render.at(151))+" route="+std::to_string(fixed_programmable)+" stages=";
                        for(unsigned stage=0;stage<d3d9_fixed::active_stages(object.stage);++stage)signature+=std::to_string(d3d9_fixed::state(object.stage,stage,1))+":"+std::to_string(d3d9_fixed::state(object.stage,stage,4))+",";
                        static std::set<std::string> seen;static std::mutex seen_lock;std::lock_guard guard(seen_lock);if(seen.insert(signature).second)std::fprintf(stderr,"[d3d9-draw] %s\n",signature.c_str());
                    }
                    if(object.shaders[0] || object.shaders[1] || fixed_programmable){
#include "d3d9_programmable_draw.inc"
                        arg.return_to(state,0);return std::nullopt;
                    }
                    require(!object.shaders[1],unavailable);
                    const auto position_format=object.fvf&0x400e;const bool blended_fvf=position_format>=6 && position_format<=14;
                    require(object.fvf && type>=1 && type<=6 && (!indexed || type!=1) && (position_format==2 || blended_fvf || rhw));require(primitives<=349525);
                    const auto clear_up=[&](){if(up){drop_binding(object.vertex_buffer);object.stream_offset=object.stream_stride=0;if(indexed)drop_binding(object.index_buffer);}};
                    if(!primitives){clear_up();arg.return_to(state,0);return std::nullopt;}
                    const std::uint32_t count=type==1?primitives:type==2?primitives*2:type==3?primitives+1:type==4?primitives*3:primitives+2;
                    const unsigned betas=blended_fvf?(position_format-4)/2:0,normal_offset=(rhw?16U:12U)+betas*4;const bool vertex_blending=!rhw && object.render.at(151)!=0,blend_indexed=vertex_blending && object.render.at(167)!=0;const unsigned blend_weights=object.render.at(151)==256?0:object.render.at(151);
                    const bool fvf_indices=(object.fvf&0x9000)!=0;require(!vertex_blending || (blend_weights<=3 && betas>=blend_weights+(blend_indexed?1U:0U) && (!blend_indexed || fvf_indices)));
                    const auto drawing_world=vertex_blending?identity():object.transforms.at(256);
                    const auto color_offset=normal_offset+((object.fvf&0x10)?12U:0U)+((object.fvf&0x20)?4U:0U),specular_offset=color_offset+((object.fvf&0x40)?4U:0U),tex_offset=specular_offset+((object.fvf&0x80)?4U:0U);const auto vertex_size=tex_offset+((object.fvf&0x100)?8U:0U);require(stride>=vertex_size && stride<=256);
                    const auto min=indexed?u(up?2:3):up?0:u(2),vertices=indexed?u(up?3:4):count;require(std::uint64_t{min}+vertices<=1048576 && vertices);
                    const std::int64_t base=!up && indexed?static_cast<std::int32_t>(u(2)):0;require(base+min>=0);
                    std::vector<std::uint8_t> bytes;const auto extent=std::size_t{vertices-1}*stride+vertex_size;
                    if(up){const auto address=arg(indexed?7:3);require(address && address<=UINT64_MAX-std::uint64_t{min}*stride);bytes=read(address+std::uint64_t{min}*stride,extent);}
                    else{auto buffer=get(object.vertex_buffer,Kind::VertexBuffer);const auto at=object.stream_offset+static_cast<std::uint64_t>(base+min)*stride;
                        require(!buffer->mapped && at<=buffer->pixels.size() && extent<=buffer->pixels.size()-at);bytes.assign(buffer->pixels.begin()+static_cast<std::ptrdiff_t>(at),buffer->pixels.begin()+static_cast<std::ptrdiff_t>(at+extent));}
                    std::vector<std::uint32_t> indices(count);
                    if(indexed){std::vector<std::uint8_t> data;unsigned size=0;
                        if(up){require(arg(5) && (u(6)==101 || u(6)==102));size=u(6)==101?2:4;data=read(arg(5),std::size_t{count}*size);}
                        else{auto buffer=get(object.index_buffer,Kind::IndexBuffer);size=buffer->format==101?2:4;const auto at=std::uint64_t{u(5)}*size,extent_index=std::uint64_t{count}*size;
                            require(!buffer->mapped && at<=buffer->pixels.size() && extent_index<=buffer->pixels.size()-at);data.assign(buffer->pixels.begin()+static_cast<std::ptrdiff_t>(at),buffer->pixels.begin()+static_cast<std::ptrdiff_t>(at+extent_index));}
                        for(unsigned i=0;i<count;++i){std::uint32_t index=0;std::memcpy(&index,data.data()+i*size,size);require(index>=min && index-min<vertices);indices[i]=index;}}
                    else for(unsigned i=0;i<count;++i)indices[i]=min+i;
                    const bool gpu_vertices=!rhw && object.native->fixed_vertex_supported();
                    std::vector<FixedGraphicsVertex> packed;packed.reserve(gpu_vertices?std::min(count,vertices):count);const auto& v=object.viewport;
                    std::vector<std::uint32_t> slots(gpu_vertices?vertices:0,UINT32_MAX),packed_indices;if(gpu_vertices)packed_indices.reserve(count);
                    for(auto index:indices){
                        if(gpu_vertices && slots[index-min]!=UINT32_MAX){packed_indices.push_back(slots[index-min]);continue;}
                        if(gpu_vertices){slots[index-min]=static_cast<std::uint32_t>(packed.size());packed_indices.push_back(slots[index-min]);}
                        const auto at=std::size_t{index-min}*stride;Vector position{real(word(bytes,at)),real(word(bytes,at+4)),real(word(bytes,at+8)),1}; // 頂點浮點值交由 GPU 裁切；退化圖元不應使整次 API 呼叫失敗。
                        Vector vertex_color=(object.fvf&0x40)?color(word(bytes,at+color_offset)):Vector{1,1,1,1},secondary{};
                        const auto vertex_specular=(object.fvf&0x80)?color(word(bytes,at+specular_offset)):Vector{};
                        Vector normal{};if(object.fvf&0x10)for(unsigned component=0;component<3;++component)normal[component]=real(word(bytes,at+normal_offset+component*4));
#include "d3d9_vertex_blend.inc"
                        if(!rhw && object.render.at(137)){auto lit=lit_colors(object,position,normal,vertex_color,vertex_specular,(object.fvf&0x40)!=0,(object.fvf&0x80)!=0,vertex_blending);vertex_color=lit.first;secondary=lit.second;}
                        else if(object.render.at(29))secondary=vertex_specular;
                        require(gpu_vertices || !object.render.at(29),unavailable);
                        if(rhw){const auto reciprocal=real(word(bytes,at+12));require(std::isfinite(reciprocal) && reciprocal>0);const auto w=1/reciprocal;position={(2*(position[0]-static_cast<float>(v[0])+0.5F)/static_cast<float>(v[2])-1)*w,(1-2*(position[1]-static_cast<float>(v[1])+0.5F)/static_cast<float>(v[3]))*w,(2*position[2]-1)*w,w};}
                        else if(!gpu_vertices){position=transform(transform(transform(position,drawing_world),object.transforms.at(2)),object.transforms.at(3));position[0]+=position[3]/static_cast<float>(v[2]);position[1]-=position[3]/static_cast<float>(v[3]);position[2]=2*position[2]-position[3];}
                        Vector texcoord{0,0,0,1};if(object.fvf&0x100){texcoord[0]=real(word(bytes,at+tex_offset));texcoord[1]=real(word(bytes,at+tex_offset+4));}
                        packed.push_back({position,vertex_color,texcoord,secondary});
                    }
                    auto drawing_type=type;
                    if(object.render.at(9)==1 && type!=1){
                        // 平面著色使用 D3D 圖元的第一頂點色；展開 strip/fan 保留個別圖元顏色。
                        std::vector<FixedGraphicsVertex> flat;
                        const auto vertex=[&](unsigned n)->const FixedGraphicsVertex&{return packed[gpu_vertices?packed_indices[n]:n];};
                        const auto emit=[&](std::initializer_list<unsigned> group,unsigned first){const auto& provoking=vertex(first);for(auto n:group){auto value=vertex(n);value.color=provoking.color;value.secondary=provoking.secondary;flat.push_back(value);}};
                        if(type==2){flat.reserve(count);for(unsigned n=0;n+1<count;n+=2)emit({n,n+1},n);}
                        else if(type==3){flat.reserve(std::size_t(count-1)*2);for(unsigned n=0;n+1<count;++n)emit({n,n+1},n);drawing_type=2;}
                        else if(type==4){flat.reserve(count);for(unsigned n=0;n+2<count;n+=3)emit({n,n+1,n+2},n);}
                        else if(type==5){flat.reserve(std::size_t(count-2)*3);for(unsigned n=0;n+2<count;++n)emit({n+(n&1U),n+1-(n&1U),n+2},n);drawing_type=4;}
                        else {flat.reserve(std::size_t(count-2)*3);for(unsigned n=1;n+1<count;++n)emit({n,n+1,0},n);drawing_type=4;}
                        packed=std::move(flat);packed_indices.clear();
                    }
                    fixed_targets(object);const auto target_dimensions=target_size(object);
                    const bool two_sided=object.render.at(185) && type>=4;object.native->graphics_fixed_stencil({object.render.at(52),object.render.at(57),object.render.at(58),object.render.at(59),object.render.at(56),object.render.at(53),object.render.at(54),object.render.at(55),object.render.at(two_sided?189:56),object.render.at(two_sided?186:53),object.render.at(two_sided?187:54),object.render.at(two_sided?188:55)});
                    call(object,GlOperation::DepthRange,{std::bit_cast<std::uint64_t>(rhw?0.:static_cast<double>(real(v[4]))),std::bit_cast<std::uint64_t>(rhw?1.:static_cast<double>(real(v[5])))});call(object,GlOperation::Viewport,{v[0],target_dimensions[1]-v[1]-v[3],v[2],v[3]});toggle(object,0xb71,object.render.at(7));call(object,GlOperation::DepthFunc,{0x1ff+object.render.at(23)});call(object,GlOperation::DepthMask,{object.render.at(14)});
                    // 霧化：GL 路徑（未轉換頂點）以 GPU 頂點的視空間 z 計算；FOGTABLEMODE 優先，其次 FOGVERTEXMODE（EXP、EXP2、LINEAR）。
                    {const auto fog_mode=object.render.at(35)?object.render.at(35):object.render.at(140);toggle(object,0xb60,object.render.at(28) && fog_mode);
                     if(object.render.at(28) && fog_mode){constexpr std::array<unsigned,4> modes{0,0x800,0x801,0x2601};call(object,GlOperation::Fogi,{0xb65,modes[fog_mode]});
                         call(object,GlOperation::Fogf,{0xb63,object.render.at(36)});call(object,GlOperation::Fogf,{0xb64,object.render.at(37)});call(object,GlOperation::Fogf,{0xb62,object.render.at(38)});
                         const auto fog_color=color(object.render.at(34));call(object,GlOperation::Fogfv,{0xb66},std::span(reinterpret_cast<const std::uint8_t*>(fog_color.data()),16));}}toggle(object,0xbc0,object.render.at(15));call(object,GlOperation::AlphaFunc,{0x1ff+object.render.at(25),bits(static_cast<float>(object.render.at(24))/255)});
                    toggle(object,0xbe2,object.render.at(27));
                    // D3DBLEND 1～11 與 14／15（BLENDFACTOR／INVBLENDFACTOR → GL 常數混合色）；12／13 不被 SetRenderState 接受，佔位不會用到。
                    const std::array<unsigned,15> blend{0,1,0x300,0x301,0x302,0x303,0x304,0x305,0x306,0x307,0x308,0x302,0x303,0x8001,0x8002};const bool separate_alpha=object.render.at(206)!=0;
                    {const auto factor=object.render.at(193);call(object,GlOperation::BlendColor,{bits(static_cast<float>((factor>>16)&255)/255.F),bits(static_cast<float>((factor>>8)&255)/255.F),bits(static_cast<float>(factor&255)/255.F),bits(static_cast<float>(factor>>24)/255.F)});}
                    call(object,GlOperation::BlendFuncSeparate,{blend[object.render.at(19)-1],blend[object.render.at(20)-1],blend[object.render.at(separate_alpha?207:19)-1],blend[object.render.at(separate_alpha?208:20)-1]});
                    const std::array<unsigned,5> equations{0x8006,0x800a,0x800b,0x8007,0x8008};call(object,GlOperation::BlendEquationSeparate,{equations[object.render.at(171)-1],equations[object.render.at(separate_alpha?209:171)-1]});
                    const auto mask=object.render.at(168);call(object,GlOperation::ColorMask,{mask&1,mask&2,mask&4,mask&8});
                    // DEPTHBIAS／SLOPESCALEDEPTHBIAS：以深度值計的偏移換成最小可解析單位（D16 為 2^16，其餘 24 位元／浮點深度為 2^24）。
                    {const auto bias=real(object.render.at(195)),slope=real(object.render.at(175));const bool offset=(bias!=0 && std::isfinite(bias)) || (slope!=0 && std::isfinite(slope));toggle(object,0x8037,offset);
                     if(offset){bool d16=false;if(object.depth_target)if(const auto found=bridge.objects.find(object.depth_target);found!=bridge.objects.end())d16=found->second->format==70 || found->second->format==80;
                         call(object,GlOperation::PolygonOffset,{bits(std::isfinite(slope)?slope:0.F),bits(std::isfinite(bias)?bias*(d16?65536.F:16777216.F):0.F)});}}
                    toggle(object,0xb44,object.render.at(22)!=1);call(object,GlOperation::FrontFace,{0x900});call(object,GlOperation::CullFace,{object.render.at(22)==2?0x404U:0x405U});
                    toggle(object,0xc11,object.render.at(174));{const auto width=static_cast<std::int32_t>(target_dimensions[0]),height=static_cast<std::int32_t>(target_dimensions[1]);const auto& r=object.scissor;
                     const auto left=std::clamp(r[0],0,width),top=std::clamp(r[1],0,height),right=std::clamp(r[2],left,width),bottom=std::clamp(r[3],top,height);
                     call(object,GlOperation::Scissor,{static_cast<unsigned>(left),static_cast<unsigned>(height-bottom),static_cast<unsigned>(right-left),static_cast<unsigned>(bottom-top)});}
                    const bool textured=object.texture && object.stage.at(1)!=1;toggle(object,0xde1,textured);
                    const auto factor=color(object.render.at(60));call(object,GlOperation::TexEnvfv,{0x2300,0x2201},std::span(reinterpret_cast<const std::uint8_t*>(factor.data()),16));
                    const auto uses_texture=[&](unsigned op,unsigned first,unsigned second){return ((op==2 || op==4) && (first&15U)==2) || ((op==3 || op==4) && (second&15U)==2);};
                    const bool combine=object.stage.at(1)!=1 && (textured || !uses_texture(object.stage.at(1),object.stage.at(2),object.stage.at(3)));
                    call(object,GlOperation::TextureCombine,{object.stage.at(1)==1?2U:object.stage.at(1),object.stage.at(4)==1?3U:object.stage.at(4),0x80000000U|object.stage.at(2)|(object.stage.at(3)<<6)|(object.stage.at(5)<<12)|((object.stage.at(4)==1?1U:object.stage.at(6))<<18),combine?1U:0U});
                    if(textured){auto texture=get(object.texture,Kind::Texture);upload(object,*texture);
                        const bool configured=object.native->graphics_fixed_sampler(object.native->graphics_sampler(sampler_desc(object,0,texture->lod,texture->levels)));
                        require(configured || (!object.sampler.at(8) && !object.sampler.at(9)),unavailable);
                        call(object,GlOperation::TexParameteri,{0xde1,0x2802,object.sampler.at(1)==1?0x2901U:object.sampler.at(1)==2?0x8370U:0x812fU});call(object,GlOperation::TexParameteri,{0xde1,0x2803,object.sampler.at(2)==1?0x2901U:object.sampler.at(2)==2?0x8370U:0x812fU});
                        call(object,GlOperation::TexParameteri,{0xde1,0x84fe,(object.sampler.at(5)==3 || object.sampler.at(6)==3)?object.sampler.at(10):1U});
                        const auto mip=object.sampler.at(7),linear=object.sampler.at(6)>=2?1U:0U;call(object,GlOperation::TexParameteri,{0xde1,0x2801,mip?0x2700U+(mip==2?2U:0U)+linear:0x2600U+linear});call(object,GlOperation::TexParameteri,{0xde1,0x2800,object.sampler.at(5)==1?0x2600U:0x2601U});check_gpu(object);}
                    const auto visibility=visibility_slot(object);object.native->graphics_fixed_visibility(visibility.buffer,visibility.offset);
                    struct VisibilityReset {NativeGraphics& native;~VisibilityReset(){native.graphics_fixed_visibility({},0);}} visibility_reset{*object.native};
                    if(gpu_vertices)object.native->graphics_fixed_draw({packed,indexed?std::span<const std::uint32_t>(packed_indices):std::span<const std::uint32_t>{},{drawing_world,object.transforms.at(2),object.transforms.at(3)},{static_cast<float>(v[2]),static_cast<float>(v[3])},drawing_type});
                    else {
                    const std::array<unsigned,6> modes{0,1,3,4,5,6};call(object,GlOperation::Begin,{modes[drawing_type-1]});
                    for(const auto& entry:packed){call(object,GlOperation::TexCoord4fv,{},std::span(reinterpret_cast<const std::uint8_t*>(entry.texcoord.data()),16));call(object,GlOperation::Color4fv,{},std::span(reinterpret_cast<const std::uint8_t*>(entry.color.data()),16));call(object,GlOperation::Vertex4fv,{},std::span(reinterpret_cast<const std::uint8_t*>(entry.position.data()),16));}
                    call(object,GlOperation::End);}
                    check_gpu(object);
#include "d3d9_fixed_capture.inc"
                    ++object.draws;clear_up();
                }else if(symbol=="SetDialogBoxMode"){
                    // 全螢幕時需要可鎖定、非多重取樣的後緩衝；視窗模式下 GDI 對話方塊本來就可見，只記錄設定。
                    if(object.fullscreen){require(!object.swap_buffers.empty());const auto back=get(object.swap_buffers.front(),Kind::Surface);require(back->lockable && !back->multisample);}
                    object.dialog_box_mode=u(1)!=0;
                }else if(symbol=="SetCursorProperties"){
                    // (XHotSpot, YHotSpot, pCursorBitmap)：A8R8G8B8、2 的冪尺寸（≤256）、熱點在範圍內；轉成原生游標圖像。
                    const auto surface=get(arg(3),Kind::Surface);
                    require(surface->format==21 && std::has_single_bit(surface->width) && std::has_single_bit(surface->height) && surface->width<=256 && surface->height<=256 && u(1)<surface->width && u(2)<surface->height && !surface->mapped);
                    read_surface(*surface);
                    const auto rgba=texture_image::transform(surface->pixels,native_format(21),{surface->width,surface->height,1},{0,0,0,surface->width,surface->height,1},28,{surface->width,surface->height,1},1);
                    GuiIcon icon;icon.width=surface->width;icon.height=surface->height;icon.hotspot_x=u(1);icon.hotspot_y=u(2);icon.is_icon=false;icon.alpha=true;icon.rgba.resize(rgba.size()/4);
                    for(std::size_t i=0;i<icon.rgba.size();++i)icon.rgba[i]=std::uint32_t{rgba[i*4]}|(std::uint32_t{rgba[i*4+1]}<<8)|(std::uint32_t{rgba[i*4+2]}<<16)|(std::uint32_t{rgba[i*4+3]}<<24);
                    object.cursor_icon=std::move(icon);if(object.cursor_visible && native_gui_ && interactive_station())(void)native_gui_->set_cursor(&*object.cursor_icon,true);
                }else if(symbol=="ShowCursor"){
                    // 回傳先前的顯示狀態；設定過游標圖像時同步原生游標。
                    result=object.cursor_visible?1U:0U;object.cursor_visible=u(1)!=0;
                    if(object.cursor_icon && native_gui_ && interactive_station())(void)native_gui_->set_cursor(&*object.cursor_icon,object.cursor_visible);
                }else if(symbol=="SetCursorPosition"){
                    // (X, Y, Flags)：虛擬桌面座標，與 user32 SetCursorPos 共用游標移動；本方法沒有回傳值。
                    (void)nested_service(state,memory,"user32.dll","SetCursorPos",{arg(1),arg(2)});result=0;
                }else if(symbol=="GetRasterStatus"){require(!u(1));raster_status(object,arg(2));}
                else if(symbol=="ValidateDevice"){require(arg(1)!=0);memory.store(GuestAddress{arg(1)},32,1);}
                else if(symbol=="SetClipStatus" || symbol=="GetClipStatus"){
                    // D3DCLIPSTATUS9 {ClipUnion, ClipIntersection}：保存並回傳最後設定值。
                    require(arg(1)!=0);if(symbol=="SetClipStatus"){const auto data=read(arg(1),8);object.clip_status={word(data,0),word(data,4)};}
                    else {memory.store(GuestAddress{arg(1)},32,object.clip_status[0]);memory.store(GuestAddress{arg(1)+4},32,object.clip_status[1]);}
                }else if(symbol=="SetPaletteEntries" || symbol=="GetPaletteEntries"){
                    // (PaletteNumber, PALETTEENTRY[256])：未宣告 ALPHAPALETTE，peFlags 必須為 0xFF。
                    require(u(1)<=0xffff && arg(2));
                    if(symbol=="SetPaletteEntries"){auto data=read(arg(2),1024);for(unsigned i=0;i<256;++i)require(data[i*4+3]==0xff);object.palettes[u(1)]=std::move(data);}
                    else {const auto found=object.palettes.find(u(1));require(found!=object.palettes.end());memory.write(GuestAddress{arg(2)},found->second);}
                }else if(symbol=="SetCurrentTexturePalette"){require(object.palettes.contains(u(1)));object.current_palette=u(1);}
                else if(symbol=="GetCurrentTexturePalette"){require(arg(1)!=0);memory.store(GuestAddress{arg(1)},32,object.current_palette);}
                else if(symbol=="SetNPatchMode"){const auto segments=real(u(1));require(std::isfinite(segments) && segments>=0);object.npatch_segments=u(1);}
                else if(symbol=="GetNPatchMode"){guest_float_result(state,x86_,real(object.npatch_segments));}
                else if(symbol=="DrawRectPatch" || symbol=="DrawTriPatch" || symbol=="DeletePatch"){
                    // 未宣告 D3DDEVCAPS_RTPATCHES／NPATCHES，也就沒有可用的 patch handle：與 D3D9 相同回 INVALIDCALL。
                    require(false);
                }else throw HostCallFault("尚未實作 Direct3D 9 device 方法："+std::string(symbol));
                if(recording && !legacy8_recorded)record_state(object,symbol,u(1),u(2),u(3));
            }
        }
    }catch(const Failure& error){result=(service.symbol=="Direct3DCreate8" || service.symbol=="Direct3DCreate9" || service.symbol=="Direct3DCreate9On12" || service.symbol=="Direct3DShaderValidatorCreate9" || service.symbol=="FactoryEx.GetAdapterModeCountEx")?0:error.value;if(d3d9_trace_graphics_errors())std::fprintf(stderr,"[d3d9] %s HRESULT=%08x arg1=%llx arg2=%llx arg3=%llx (%s:%u)\n",std::string(service.symbol).c_str(),error.value,static_cast<unsigned long long>(arg(1)),static_cast<unsigned long long>(arg(2)),static_cast<unsigned long long>(arg(3)),error.where.file_name(),error.where.line());}
    catch(const texture_image::Error& error){result=error.hresult;if(d3d9_trace_graphics_errors())std::fprintf(stderr,"[d3d9] %s: %s\n",std::string(service.symbol).c_str(),error.what());}
    catch(const std::bad_alloc&){result=service.symbol=="Direct3DCreate8" || service.symbol=="Direct3DCreate9" || service.symbol=="Direct3DCreate9On12" || service.symbol=="Direct3DShaderValidatorCreate9"?0:out_of_memory;}
    catch(const std::invalid_argument& error){result=invalid;if(d3d9_trace_graphics_errors())std::fprintf(stderr,"[d3d9] %s: %s\n",std::string(service.symbol).c_str(),error.what());}
    for(auto it=bridge.prt_engine_operations.begin();it!=bridge.prt_engine_operations.end();)if(it->second.thread==threads_.current && it->second.stack==state.reg(Gpr::Rsp) && it->second.service.symbol==service.symbol)it=bridge.prt_engine_operations.erase(it);else ++it;
    for(auto it=bridge.prt_comp_operations.begin();it!=bridge.prt_comp_operations.end();)if(it->second.thread==threads_.current && it->second.stack==state.reg(Gpr::Rsp) && it->second.service.symbol==service.symbol)it=bridge.prt_comp_operations.erase(it);else ++it;
    for(auto it=bridge.fill_operations.begin();it!=bridge.fill_operations.end();)if(it->second.thread==threads_.current && it->second.stack==state.reg(Gpr::Rsp) && it->second.service.symbol==service.symbol){if(it->second.temporary)(void)free_heap(memory,it->second.temporary,state);it=bridge.fill_operations.erase(it);}else ++it;
    for(auto it=bridge.pm_streams.begin();it!=bridge.pm_streams.end();){
        const auto& op=it->second;
        if(op.thread==threads_.current && op.stack==state.reg(Gpr::Rsp) && op.service.symbol==service.symbol){
            if(op.buffer)(void)free_heap(memory,op.buffer,state);
            it=bridge.pm_streams.erase(it);
        }else ++it;
    }
    for(auto it=bridge.hierarchy_operations.begin();it!=bridge.hierarchy_operations.end();)if(it->second.thread==threads_.current && it->second.stack==state.reg(Gpr::Rsp) && it->second.service.symbol==service.symbol){for(auto pointer:it->second.owned)release(pointer);for(auto pointer:it->second.temporaries)(void)free_heap(memory,pointer,state);it=bridge.hierarchy_operations.erase(it);}else ++it;
    for(auto it=bridge.atlas_operations.begin();it!=bridge.atlas_operations.end();)if(it->second.thread==threads_.current && it->second.stack==state.reg(Gpr::Rsp) && it->second.service.symbol==service.symbol){
        if(it->second.sample_buffer)(void)free_heap(memory,it->second.sample_buffer,state);
        it=bridge.atlas_operations.erase(it);
    }else ++it;
    // 診斷：X64ARM_TRACE_D3D9_FACTORY=1 列出 IDirect3D9 方法（Factory.*）的前五個參數與回傳值。
    if(service.symbol.starts_with("Factory")){static const bool trace_factory=std::getenv("X64ARM_TRACE_D3D9_FACTORY")!=nullptr;
        if(trace_factory){const WindowsCall args(state,memory,service);std::uint64_t caller=0;try{caller=memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64);}catch(const MemoryFault&){}
            std::fprintf(stderr,"[d3d9-factory] caller=%llx\n",static_cast<unsigned long long>(caller));
            // X64ARM_TRACE_D3D9_FACTORY=code：另列呼叫端之後 384 位元組的客體程式碼（十六進位），供分析遊戲對回傳值的判斷。
            // X64ARM_TRACE_D3D9_DUMP=<十六進位位址>:<長度>：第一次 Factory 呼叫時列出該客體位址範圍（分析用）。
            // 可用逗號列出多段：<位址>:<長度>,<位址>:<長度>…
            if(const char* dump=std::getenv("X64ARM_TRACE_D3D9_DUMP")){static bool done=false;if(!done){done=true;const char* cursor=dump;
                while(cursor && *cursor){char* end=nullptr;const auto at=std::strtoull(cursor,&end,16);std::uint64_t length=256;if(end && *end==':')length=std::strtoull(end+1,&end,10);
                    std::vector<std::uint8_t> code(std::min<std::uint64_t>(length,4096));
                    try{memory.read(GuestAddress{at},code);std::string hex;for(const auto byte:code){char text[3];std::snprintf(text,sizeof(text),"%02x",byte);hex+=text;}
                        std::fprintf(stderr,"[d3d9-factory] dump %llx %s\n",static_cast<unsigned long long>(at),hex.c_str());}catch(const MemoryFault&){}
                    cursor=end && *end==','?end+1:nullptr;}}}
            if(caller && std::string_view(std::getenv("X64ARM_TRACE_D3D9_FACTORY"))=="code"){
                static std::set<std::uint64_t> dumped;if(dumped.insert(caller).second){std::vector<std::uint8_t> code(384);try{memory.read(GuestAddress{caller-64},code);
                    std::string hex;for(const auto byte:code){char text[3];std::snprintf(text,sizeof(text),"%02x",byte);hex+=text;}std::fprintf(stderr,"[d3d9-factory] code %llx %s\n",static_cast<unsigned long long>(caller-64),hex.c_str());}catch(const MemoryFault&){}}}
            std::fprintf(stderr,"[d3d9-factory] %s %llx %llx %llx %llx %llx -> %08llx\n",std::string(service.symbol).c_str(),
            static_cast<unsigned long long>(service.arguments>1?args(1):0),static_cast<unsigned long long>(service.arguments>2?args(2):0),static_cast<unsigned long long>(service.arguments>3?args(3):0),
            static_cast<unsigned long long>(service.arguments>4?args(4):0),static_cast<unsigned long long>(service.arguments>5?args(5):0),static_cast<unsigned long long>(result));
            if(service.symbol=="Factory.EnumAdapterModes" && !result && args(4))try{std::fprintf(stderr,"[d3d9-factory]   mode %llux%llu@%llu fmt=%llu\n",static_cast<unsigned long long>(memory.load(GuestAddress{args(4)},32)),
                static_cast<unsigned long long>(memory.load(GuestAddress{args(4)+4},32)),static_cast<unsigned long long>(memory.load(GuestAddress{args(4)+8},32)),static_cast<unsigned long long>(memory.load(GuestAddress{args(4)+12},32)));}catch(const MemoryFault&){}}}
    // D3D8 轉換在合成框架上巢狀呼叫本函式（d3d8_methods.inc）：巢狀呼叫的私有資料回呼交給外層呼叫一併啟動。
    if(d3d9_nested_sink && d3d9_nested_sink!=&private_callbacks){for(auto& pending:private_callbacks)d3d9_nested_sink->push_back(std::move(pending));private_callbacks.clear();}
    if(!private_callbacks.empty()){
        // 本地資格只收不建立私有資料、不銷毀物件的方法（銷毀已延後），此處不應有回呼。
        if(d3d9_local_call_)throw std::logic_error("D3D9 協調者本地服務不得啟動客體回呼");
        start_callbacks(state,memory,std::move(private_callbacks),Continuation::Return,result);return std::nullopt;
    }
    // worker 繪製已放開映射共用鎖：不再讀客體堆疊，以持鎖時讀好的返回位址與彈出量返回（x64 只彈返回位址；x86 stdcall 連同參數槽）。
    if(const auto& worker_release=detail::d3d9_worker_release();worker_release.released){
        state.rip=GuestAddress{worker_release.return_target};
        if(x86_){state.reg(Gpr::Rax)=static_cast<std::uint32_t>(result);state.reg(Gpr::Rsp)=static_cast<std::uint32_t>(state.reg(Gpr::Rsp)+worker_release.pop);}
        else {state.reg(Gpr::Rax)=result;state.reg(Gpr::Rsp)+=worker_release.pop;}
        return std::nullopt;
    }
    arg.return_to(state,result);return std::nullopt;
}
}
