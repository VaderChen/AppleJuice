#pragma once

#include "x64arm/glsl.hpp"
#include <optional>
#include <string_view>

namespace x64arm {
inline constexpr std::uint32_t gl_shader_binary_format_spir_v=0x9551;
inline constexpr std::uint32_t gl_spir_v_binary=0x9552;
inline constexpr std::uint32_t gl_spir_v_extensions=0x9553;
inline constexpr std::uint32_t gl_num_spir_v_extensions=0x9554;
inline constexpr std::uint32_t gl_max_uniform_locations=1024;

struct GlSpirvUniform {
    std::optional<std::uint32_t> location;
    std::optional<std::uint32_t> texture_unit;
};
using GlSpirvUniforms=std::map<std::string,GlSpirvUniform,std::less<>>;
struct GlSpirvSpecialization {
    GlslSource source;
    GlSpirvUniforms uniforms;
    std::string log;
    std::uint32_t error{};
    bool compiled{};
};

bool validate_gl_spirv_module(std::span<const std::uint32_t> words)noexcept;
GlSpirvSpecialization specialize_gl_spirv(std::span<const std::uint32_t> words,
    std::uint32_t stage,std::string_view entry,std::span<const std::uint32_t> indices,
    std::span<const std::uint32_t> values);
}
