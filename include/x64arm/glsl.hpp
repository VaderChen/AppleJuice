#pragma once
#include "x64arm/gl_tessellation.hpp"
#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace x64arm {
inline constexpr unsigned gl_vertex_shader=0x8b31,gl_fragment_shader=0x8b30,gl_compute_shader=0x91b9;
inline constexpr unsigned gl_tess_control_shader=0x8e88,gl_tess_evaluation_shader=0x8e87;
inline constexpr std::array gl_shader_stages{gl_vertex_shader,gl_fragment_shader,gl_compute_shader,gl_tess_control_shader,gl_tess_evaluation_shader};
inline constexpr unsigned gl_shader_stage_count=gl_shader_stages.size();
constexpr unsigned gl_shader_stage_index(unsigned stage){
    switch(stage){
    case gl_vertex_shader:return 0;
    case gl_fragment_shader:return 1;
    case gl_compute_shader:return 2;
    case gl_tess_control_shader:return 3;
    case gl_tess_evaluation_shader:return 4;
    default:return gl_shader_stage_count;
    }
}
constexpr bool gl_supported_shader_stage(unsigned stage){return gl_shader_stage_index(stage)<gl_shader_stage_count;}
inline constexpr std::array<unsigned,3> gl_compute_local_limits{1024,1024,64};
inline constexpr unsigned gl_compute_invocation_limit=1024,gl_compute_group_limit=65535;
constexpr bool gl_valid_compute_local_size(const std::array<unsigned,3>& shape,
    const std::array<unsigned,3>& limits=gl_compute_local_limits,unsigned invocations=gl_compute_invocation_limit){
    unsigned total=1;
    for(unsigned i=0;i<shape.size();++i){
        if(!shape[i] || shape[i]>limits[i] || total>invocations/shape[i])return false;
        total*=shape[i];
    }
    return true;
}
struct GlslSource { std::uint32_t stage{};std::string source;std::string preamble{}; };
struct GlslAttribute {
    std::string name;std::uint32_t location{},components{},columns{1},scalar_type{0x1406};
    std::uint32_t conventional_array{UINT32_MAX};
    bool operator==(const GlslAttribute&)const=default;
};
struct GlslVarying {
    std::string name;
    std::uint32_t location{},component{},scalar_type{},width{},components{};
    bool explicit_location{};
};
struct GlslUniform {
    std::string name;
    std::uint32_t type{},components{1},columns{1},count{1},offset{},array_stride{},matrix_stride{};
    bool operator==(const GlslUniform&)const=default;
};
inline constexpr unsigned glsl_legacy_texture_coordinates=8;
inline constexpr unsigned glsl_fixed_fog_location=4,glsl_fixed_texture_location=5;
inline constexpr unsigned glsl_fixed_flat_color_location=glsl_fixed_texture_location+glsl_legacy_texture_coordinates;
enum class GlslMatrixState : unsigned { modelview,projection,modelview_projection,texture,normal,normal_scale };
enum class GlslMatrixForm : unsigned { direct,inverse,transpose,inverse_transpose };
struct GlslMatrixUniform {
    unsigned uniform{};
    GlslMatrixState state{};
    GlslMatrixForm form{};
};
constexpr unsigned gl_uniform_scalar_size(unsigned type){return type==0x140a?8U:4U;}
struct GlslSampler {
    std::string name;
    std::uint32_t texture{},sampler{},count{1},type{0x8b5e};
    bool operator==(const GlslSampler&)const=default;
    bool volume()const{return type==0x8b5f;}
    bool cube()const{return type==0x8b60;}
    bool one_d()const{return type==0x8b5d;}
    unsigned texture_array_target()const{
        switch(type){
        case 0x8dc0:return 0x8c18;
        case 0x8dc1:return 0x8c1a;
        case 0x900c:return 0x9009;
        default:return 0;
        }
    }
    bool multisample()const{return type>=0x9108 && type<=0x910d;}
    bool multisample_array()const{return type>=0x910b && type<=0x910d;}
    bool buffer()const{return type==0x8dc2 || type==0x8dd0 || type==0x8dd8;}
};
constexpr unsigned gl_draw_buffer_count=8;
constexpr unsigned gl_dual_source_draw_buffer_count=1;
struct GlslFragmentBinding {
    std::uint32_t location{},index{};
    bool operator==(const GlslFragmentBinding&)const=default;
};
using GlslFragmentBindings=std::map<std::string,GlslFragmentBinding,std::less<>>;
struct GlslFragmentOutput {
    std::string name;
    GlslFragmentBinding binding;
    std::uint32_t array_size{}; // 非陣列為 0。
    bool operator==(const GlslFragmentOutput&)const=default;
};
// SPIRV-Cross 反射的片段資源使用 argument buffer 0。覆蓋遮罩由 Metal 指令另行寫入。
constexpr unsigned gl_sample_coverage_buffer=30;
constexpr unsigned gl_point_coord_buffer=29;
constexpr unsigned gl_sample_builtin_buffer=28;
constexpr unsigned gl_fragment_output_state_buffer=27;
inline constexpr unsigned gl_fragment_alpha_to_one=1U<<16;
inline constexpr std::string_view gl_fragment_alpha_test_macro="X64ARM_GL_FRAGMENT_ALPHA_TEST";
inline constexpr unsigned gl_uniform_binding_count=36,gl_stage_uniform_blocks=12;
inline constexpr unsigned gl_uniform_block_limit=65536,gl_uniform_offset_alignment=256;
inline constexpr unsigned gl_storage_binding_count=16,gl_stage_storage_blocks=8;
inline constexpr unsigned gl_storage_block_limit=128U*1024U*1024U,gl_storage_offset_alignment=256;
inline constexpr unsigned gl_storage_buffer_argument=1,gl_storage_length_argument=14;
inline constexpr unsigned gl_atomic_counter_binding_count=8,gl_stage_atomic_counter_buffers=4;
inline constexpr unsigned gl_stage_atomic_counters=1024,gl_atomic_counter_buffer_limit=65536;
inline constexpr unsigned gl_atomic_counter_buffer_argument=gl_storage_buffer_argument+gl_stage_storage_blocks;
inline constexpr unsigned gl_unsigned_int_atomic_counter=0x92db;
struct GlslStageAtomicCounterBuffer {
    std::uint32_t argument{},binding{};bool writable{};
    bool operator==(const GlslStageAtomicCounterBuffer&)const=default;
};
inline constexpr unsigned gl_image_unit_count=8,gl_stage_image_units=8;
enum GlslImageAccess : std::uint32_t {gl_image_read=1,gl_image_write=2,gl_image_atomic=4};
inline constexpr unsigned gl_image_read_write=gl_image_read|gl_image_write;
inline constexpr unsigned gl_image_atomic_access=gl_image_read_write|gl_image_atomic;
constexpr bool gl_image_atomic_format(unsigned format){return format==0x8235 || format==0x8236;}
// 順序對應 SPIR-V Image Format 1 至 39，涵蓋 OpenGL 的尺寸化影像格式。
inline constexpr std::array<unsigned,40> gl_image_formats{
    0,0x8814,0x881a,0x822e,0x8058,0x8f97,0x8230,0x822f,0x8c3a,0x822d,
    0x805b,0x8059,0x822c,0x822b,0x822a,0x8229,0x8f9b,0x8f99,0x8f95,0x8f98,0x8f94,
    0x8d82,0x8d88,0x8d8e,0x8235,0x823b,0x8239,0x8237,0x8233,0x8231,
    0x8d70,0x8d76,0x8d7c,0x8236,0x906f,0x823c,0x823a,0x8238,0x8234,0x8232};
constexpr bool gl_image_format(unsigned format){
    if(!format)return false;
    for(const auto candidate:gl_image_formats)if(candidate==format)return true;
    return false;
}
constexpr unsigned gl_sized_image_format(unsigned format){
    switch(format){
    case 4:case 0x1908:return 0x8058;
    case 0x1903:return 0x8229;
    case 0x8227:return 0x822b;
    default:return format;
    }
}
constexpr bool gl_image_uniform(unsigned type){return type>=0x904c && type<=0x906c;}
constexpr bool gl_image_atomic_type(unsigned type){
    if(type<0x9057 || type>0x906c)return false;
    switch((type-0x904c)%11){
    case 0:case 1:case 2:case 5:case 6:case 7:return true;
    default:return false;
    }
}
struct GlslImage {
    std::string name;
    std::uint32_t argument{},count{1},type{},format{},access{},first_unit{UINT32_MAX};
    bool operator==(const GlslImage&)const=default;
};
struct GlslStageUniformBlock {
    std::string name;
    std::uint32_t argument{},count{1},data_size{};
    bool operator==(const GlslStageUniformBlock&)const=default;
};
struct GlslUniformBlock {
    std::string name;
    std::uint32_t data_size{},binding{},stages{};
    std::vector<std::uint32_t> uniforms;
};
struct GlslStageStorageBlock {
    std::string name;
    std::uint32_t argument{},count{1},data_size{};
    bool writable{};
    bool operator==(const GlslStageStorageBlock&)const=default;
};
inline constexpr unsigned gl_subroutine_function_limit=256,gl_subroutine_location_limit=1024;
struct GlslSubroutineUniform {
    std::string name,selector;
    std::uint32_t location{},count{};
    std::vector<std::uint32_t> dimensions,compatible;
};
struct GlslSubroutineLayout {
    // 空字串表示顯式索引間的空槽。位置可能同樣不連續。
    std::vector<std::string> functions;
    std::vector<GlslSubroutineUniform> uniforms;
    std::string selector_prefix;
    std::uint32_t locations{};
};
struct GlslStageInterfaceIR {
    std::vector<unsigned> words;
    std::string default_block;
    std::vector<std::string> explicit_inputs,explicit_outputs;
    std::string raster_legacy_prefix;
    bool legacy_fragment_outputs{};
};
struct GlslStage {
    GlslStageInterfaceIR interface_ir;
    std::uint32_t stage{},buffer_index{};
    std::array<unsigned,3> workgroup_size{};
    bool coverage_input{},point_coord_input{},viewport_index{},flat_inputs{},sample_builtins{},color_clamp{},storage_lengths{};
    bool device_buffer_fence{},fixed_vertex{},fixed_fragment{};
    std::string msl,flipped_msl,coverage_msl,sample_msl,entry,clip_mask,point_size_enabled,point_size_value,clip_control,num_samples;
    std::string fixed_flat_colors;
    std::string fixed_vertex_clamp;
    std::array<std::string,3> draw_parameters; // DrawID、BaseVertex、BaseInstance 的內部 uniform。
    std::vector<GlslAttribute> attributes;
    std::vector<GlslVarying> varyings; // 頂點輸出或片段輸入，依 Metal 的位置與分量展開。
    std::vector<GlslUniform> uniforms;
    std::vector<GlslMatrixUniform> legacy_matrices;
    std::vector<GlslStageUniformBlock> uniform_blocks;
    std::vector<GlslStageStorageBlock> storage_blocks;
    std::vector<GlslStageAtomicCounterBuffer> atomic_counter_buffers;
    std::vector<GlslSampler> samplers;
    std::vector<GlslImage> images;
    bool uses_image_atomics()const{
        for(const auto& image:images)if(image.access&gl_image_atomic)return true;
        return false;
    }
    std::vector<GlslFragmentOutput> fragment_outputs;
    std::vector<std::uint8_t> initial_uniforms;
    GlslSubroutineLayout subroutines;
};
struct GlslActiveVariable {
    enum Stage : std::uint32_t { vertex=1,fragment=2,compute=4,tess_control=8,tess_evaluation=16 };
    std::string name;std::uint32_t type{},count{},stages{};
    std::int32_t block{-1},offset{-1},array_stride{-1},matrix_stride{-1},row_major{};
    std::int32_t location{-1};
    std::int32_t atomic_counter_buffer{-1};
};
struct GlslProgramVariable {
    std::string name;
    std::uint32_t type{},count{},stages{},location_stride{1};
    std::int32_t location{-1},component{-1},color_index{-1};
};
struct GlslBufferVariable {
    GlslActiveVariable member;
    std::int32_t top_level_array_size{},top_level_array_stride{};
};
inline constexpr unsigned gl_feedback_interleaved=0x8c8c,gl_feedback_separate=0x8c8d;
inline constexpr unsigned gl_feedback_buffer_count=4,gl_feedback_buffer_components=64;
inline constexpr std::size_t gl_feedback_name_limit=4096;
inline constexpr unsigned gl_feedback_varying_limit=gl_feedback_buffer_count*(gl_feedback_buffer_components+1)-1;
inline constexpr unsigned gl_feedback_capture_argument=13,gl_feedback_raw_vertex=4;
inline constexpr unsigned gl_tess_feedback_buffer=15,gl_tess_feedback_parameters=19;
struct GlslTransformFeedbackRequest {
    unsigned mode{gl_feedback_interleaved};
    std::vector<std::string> names;
};
struct GlslFeedbackVarying {
    std::string name;
    unsigned type{},count{},binding{},offset{};
};
struct GlslTransformFeedbackLayout {
    unsigned mode{gl_feedback_interleaved};
    std::array<unsigned,gl_feedback_buffer_count> strides{};
    std::vector<GlslFeedbackVarying> varyings;
    std::string capture_msl,capture_entry,capture_log;
    std::array<std::string,gl_feedback_buffer_count> pack_entries;
    unsigned index_argument{UINT32_MAX};
    std::string tessellation_raw_prefix;
    unsigned tessellation_bindings{};
    bool captures_binding(unsigned binding)const{
        return (tessellation_bindings&(1U<<binding)) || !pack_entries[binding].empty();
    }
};
constexpr unsigned gl_feedback_skipped_components(std::string_view name){
    constexpr std::string_view prefix="gl_SkipComponents";
    return name.starts_with(prefix) && name.size()==prefix.size()+1 && name.back()>='1' && name.back()<='4'?
        static_cast<unsigned>(name.back()-'0'):0;
}
unsigned gl_transform_feedback_request_error(const GlslTransformFeedbackRequest&);
struct GlslTessellationLayout {
    bool active{},point_mode{},counterclockwise{},feedback{};
    GlTessellationDomain domain{GlTessellationDomain::triangles};
    GlTessellationSpacing spacing{GlTessellationSpacing::equal};
    // 0 表示沒有控制著色器，求值階段從 GL_PATCH_VERTICES 綁定取得步距。
    std::uint32_t control_points{},vertex_index_buffer{UINT32_MAX};
    std::string factor_msl,factor_entry;
    bool expands_primitives()const{return feedback || gl_tess_expands_primitives(domain,point_mode);}
};
struct GlslResult {
    GlslTessellationLayout tessellation;
    bool success{};std::string log;std::vector<GlslStage> stages;
    std::vector<GlslActiveVariable> active_uniforms,active_attributes;
    std::vector<GlslUniformBlock> uniform_blocks;
    std::vector<GlslUniformBlock> storage_blocks;
    std::vector<GlslUniformBlock> atomic_counter_buffers;
    std::vector<GlslBufferVariable> buffer_variables;
    std::vector<GlslProgramVariable> program_inputs,program_outputs;
    GlslTransformFeedbackLayout feedback;
};
// validate 採 OpenGL 語義；link 跨 stage 配置介面並產生 Metal 與反射資料。
GlslResult validate_glsl(const GlslSource& source);
GlslResult link_glsl(std::span<const GlslSource> sources,const GlslFragmentBindings& fragment_bindings={},
                     const GlslTransformFeedbackRequest& feedback={},bool separable=false);
// 若既有片段程式可直接使用，結果不含額外的 Metal 階段。
GlslResult link_glsl_fragment_pipeline(const GlslStage& producer,const GlslStage& fragment);
GlslResult link_glsl_raster_fragment(const GlslStage& fragment);
GlslResult link_glsl_tessellation_pipeline(const GlslStage& vertex,const GlslStage* control,const GlslStage& evaluation,
                                          GlslTessellationLayout layout,const GlslTransformFeedbackLayout& feedback={});
void release_glsl_compiler();
}
