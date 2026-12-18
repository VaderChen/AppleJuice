#pragma once

namespace x64arm { struct D3D11State; }
namespace x64arm::detail {
// windows_d3d11.cpp：曾建立 D3D11 裝置內容時為 true（worker 的 Map 資格判定會讀 allocations_，此時不用狀態寫鎖改 heap 表格）。
bool d3d11_device_contexts(const D3D11State* bridge) noexcept;
// 協調者本地 HeapAlloc／HeapFree 以狀態寫鎖執行的期間（見 windows_services.cpp 的 heap_state_only 預檢）。
// 狀態寫者不排空圖形範圍的讀者，持有期間不可改映射：allocate_heap／free_heap／retain_heap_quick 在任何會配置、
// 解除映射或淘汰保留區塊的分支前檢查此旗標，於改動任何表格之前拋出 HostCallFault，由 run_plain_local 還原後交回完整路徑。
inline bool& heap_state_writer_active() noexcept { static thread_local bool active{}; return active; }
struct HeapStateWriterScope {
    bool previous;
    explicit HeapStateWriterScope(bool enable) noexcept:previous(heap_state_writer_active()){heap_state_writer_active()=enable;}
    ~HeapStateWriterScope(){heap_state_writer_active()=previous;}
    HeapStateWriterScope(const HeapStateWriterScope&)=delete;HeapStateWriterScope& operator=(const HeapStateWriterScope&)=delete;
};
}
