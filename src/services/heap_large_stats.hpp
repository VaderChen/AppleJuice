#pragma once
#include <cstdint>

namespace x64arm::detail {
// heap 大區塊（4 KiB 以上、由宿主管理者）的配置與釋放結果。只由協調者更新，X64ARM_SERVICE_COUNTS 傾印時一併列出：
// 未命中的配置與未保留的釋放都要改映射而全停，是判斷級距、深度與額度是否合適的依據。
struct HeapLargeStats {
    std::uint64_t requests{};  // 落在保留範圍內的配置次數
    std::uint64_t huge{};      // 超過保留範圍，必定新建映射
    std::uint64_t reused{};    // 由清單重用
    std::uint64_t freed{};     // 大區塊釋放次數（含超過範圍者）
    std::uint64_t retained{};  // 釋放後保留映射
    std::uint64_t evicted{};   // 額度不足而淘汰
};
HeapLargeStats& heap_large_stats() noexcept;
}
