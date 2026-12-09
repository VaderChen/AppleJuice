#pragma once
#include <atomic>
#include <cstdint>

namespace x64arm {
// BlockInput 的狀態：封鎖輸入的客體執行緒（0 表示未封鎖）。事件泵在轉譯宿主的鍵盤與滑鼠事件前查詢；
// 封鎖者結束時自動解除（與 Windows 相同）。SendInput 等注入的事件不受影響。
inline std::atomic<std::uint64_t>& gui_input_blocker(){static std::atomic<std::uint64_t> thread{0};return thread;}
}
