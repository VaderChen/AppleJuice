#pragma once
#include "x64arm/memory.hpp"
#include "x64arm/windows_opengl.hpp"

namespace x64arm {
// 限資源建立期間，每個子資源首次完整寫入。呼叫者須保證資源尚未發布、
// 排入任何其他操作或交由 GPU 使用。成功時已消費全部資料，不保留客體指標。
bool try_graphics_initial_upload(NativeOpenGlContext&,const GraphicsView&,
                                 std::span<const std::uint8_t>,std::uint32_t row,std::uint32_t image);
// 同一生命週期契約。來源跨映射時，呼叫者持有映射讀鎖直到返回。
bool try_graphics_split_initial_upload(NativeOpenGlContext&,const GraphicsView&,const GuestMemory&,
                                      GuestAddress,std::size_t size,std::uint32_t row);
}
