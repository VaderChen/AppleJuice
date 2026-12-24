#pragma once
#include <cstdint>
#include <memory>

namespace x64arm {
struct D3D11State;
struct GraphicsResource;
struct GraphicsResourceDesc;
class NativeOpenGlContext;

// 由呼叫端持有圖形鎖。傳入空控制代碼時建立可由 DXGI 開啟的 2D 資源，
// 既有控制代碼則開啟同一份資源。控制代碼表只持有弱參考。
std::shared_ptr<GraphicsResource> shared_graphics_texture(std::shared_ptr<D3D11State>&,
    const std::shared_ptr<NativeOpenGlContext>&,const GraphicsResourceDesc&,std::uint32_t& handle);
}
