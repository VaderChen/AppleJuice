#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace x64arm {

inline constexpr unsigned gl_patches=0x000e,gl_patch_vertices=0x8e72;
inline constexpr unsigned gl_patch_default_inner_level=0x8e73,gl_patch_default_outer_level=0x8e74;
inline constexpr unsigned gl_tess_control_output_vertices=0x8e75,gl_tess_gen_mode=0x8e76;
inline constexpr unsigned gl_tess_gen_spacing=0x8e77,gl_tess_gen_vertex_order=0x8e78,gl_tess_gen_point_mode=0x8e79;
inline constexpr unsigned gl_max_patch_vertices=0x8e7d,gl_max_tess_gen_level=0x8e7e;
inline constexpr unsigned gl_patch_vertex_limit=32,gl_tessellation_generation_limit=64;
inline constexpr unsigned gl_tess_params_buffer=29,gl_tess_input_buffer=22,gl_tess_output_buffer=28;
inline constexpr unsigned gl_tess_patch_output_buffer=27,gl_tess_raw_factor_buffer=26,gl_tess_patch_input_buffer=20;
inline constexpr unsigned gl_tess_ranges_buffer=21,gl_tess_batch_buffer=23;
inline constexpr unsigned gl_tess_batch_patches=256;

enum class GlTessellationDomain : std::uint32_t {triangles,quads,isolines};
enum class GlTessellationSpacing : std::uint32_t {equal,fractional_odd,fractional_even};

constexpr unsigned gl_tess_primitive_mode(GlTessellationDomain domain,bool point_mode){
    return point_mode?0U:domain==GlTessellationDomain::isolines?1U:4U;
}

constexpr unsigned gl_complete_patch_vertices(unsigned count,unsigned points){
    return points?count-count%points:0;
}

constexpr bool gl_tess_expands_primitives(GlTessellationDomain domain,bool point_mode){
    return domain==GlTessellationDomain::isolines || point_mode;
}

constexpr unsigned gl_tess_batches(unsigned patches){
    return patches/gl_tess_batch_patches+(patches%gl_tess_batch_patches!=0);
}

struct GlIsolinePatchRange {
    std::uint32_t end,lines,segments;
    float level;
};
static_assert(sizeof(GlIsolinePatchRange)==16);

struct GlTessellationPointRange {
    struct Edge {std::uint32_t segments;float level;};
    std::uint32_t end;
    std::array<Edge,6> edges;
};
static_assert(sizeof(GlTessellationPointRange)==52);

constexpr unsigned gl_patch_level_components(unsigned pname){
    return pname==gl_patch_default_inner_level?2U:pname==gl_patch_default_outer_level?4U:0U;
}

struct GlPatchLevels {
    std::array<float,4> outer{1,1,1,1};
    std::array<float,2> inner{1,1};
};
static_assert(sizeof(GlPatchLevels)==6*sizeof(float));

struct GlPatchState {
    std::uint32_t vertices{3};
    GlPatchLevels defaults;

    constexpr unsigned set_vertices(unsigned pname,std::uint32_t value){
        if(pname!=gl_patch_vertices)return 0x500;
        if(!value || value>gl_patch_vertex_limit)return 0x501;
        vertices=value;
        return 0;
    }
    constexpr unsigned set_levels(unsigned pname,std::span<const float> values){
        const auto count=gl_patch_level_components(pname);
        if(!count)return 0x500;
        if(values.size()!=count)return 0x501;
        const auto out=pname==gl_patch_default_inner_level?std::span<float>(defaults.inner):std::span<float>(defaults.outer);
        for(unsigned i=0;i<count;++i)out[i]=values[i];
        return 0;
    }
};

}
