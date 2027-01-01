#pragma once
#include "x64arm/windows_graphics.hpp"

namespace x64arm {
// 線段與三角形 GS 的運算介面，沿用現代著色器的 D3D 資源對應表。
// 合成的幾何輸入與輸出緩衝只占 Metal 槽位，不占 D3D 暫存器。
struct GraphicsGeometryStream {
    struct Field {
        std::string semantic;
        uint32_t index{},reg{},component{},width{},component_type{};
        bool input{},position{};
        uint32_t layer{}; // 9 SV_RenderTargetArrayIndex、10 SV_ViewportArrayIndex（GS 輸出的系統值），0 一般暫存器
    };
    std::vector<Field> interface;
    GraphicsModernShader shader;
    uint32_t input_slot{},output_slot{},input_vertices{},output_width{},max_vertices{};
    uint32_t input_registers{},output_registers{},output_primitive_words{},input_primitive_words{};
    bool primitive_id{}; // GS 讀取 SV_PrimitiveID：值放在 input_primitive_words 的最後一字
};
GraphicsGeometryStream graphics_modern_geometry_stream(std::span<const uint8_t> bytes);
}
