#pragma once
#include <array>
#include <atomic>
#include <cstdint>
// SRW／臨界區段不交接（srw_retry_waits、critical_retry_waits）的「已喚醒、尚未重新嘗試」標記（臨界區段由客體快速路徑取得，釋放時經服務清除）：協調者喚醒最早的等待者時，若這把鎖還有其他等待者（bit1 保留，
// 被喚醒者重新取得一定走 worker／協調者的慢路徑），以該執行緒 TEB 為鍵記下鎖位址；被喚醒者第一次對這把鎖呼叫任何 SRW 服務時清除。
// 標記存在期間 resolve_thread_waits 不再喚醒同一把鎖的下一位：多 vCPU 時被喚醒者上 vCPU 到真正執行 Acquire 之間常有其他解析
//（例如釋放者接著結束執行緒），鎖字組仍顯示可取得，原本會多喚醒一位而打亂進入順序。被喚醒者暫停、結束或重新等待時不再擋住
//（由協調者核對執行緒狀態）。鍵以 TEB 頁號混合後取 256 格，碰撞只會讓標記失效或提早清除（退回多喚醒，不影響互斥）。
namespace x64arm::detail {
inline std::atomic<std::uint64_t>& srw_retry_mark(std::uint64_t teb) noexcept {
    static std::array<std::atomic<std::uint64_t>,256> marks{};
    const auto page=teb>>12;
    return marks[static_cast<std::size_t>((page^(page>>8)^(page>>16))&255U)];
}
// 被喚醒者（或任何執行緒）對 address 呼叫 SRW 服務：清除自己對這把鎖的標記。
inline void srw_retry_attempted(std::uint64_t teb,std::uint64_t address) noexcept {
    auto& mark=srw_retry_mark(teb);
    if(mark.load(std::memory_order_relaxed)!=address)return;
    auto expected=address;(void)mark.compare_exchange_strong(expected,0,std::memory_order_acq_rel,std::memory_order_relaxed);
}
}
