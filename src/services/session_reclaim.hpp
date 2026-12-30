#pragma once
#include <chrono>
#include <cstddef>
#include <string>
namespace x64arm::detail {
// 被其他程序強制終止（或宿主直接結束）的程序來不及移除自己在工作階段目錄的紀錄：程序與執行緒身分、通訊端、具名物件與管道。
// 這些檔案原本要等整個工作階段結束才消失；具名區段連同內容留下，工作階段目錄也越來越大，列舉一次越來越久。
// 這裡在背景回收「建立者已結束」且「核心確認沒有任何程序開著」的項目，仍有持有者的一律保留。
// X64ARM_SESSION_RECLAIM=0 關閉。
//
// 排程一次背景回收；同一程序已有排程時合併成一次。其他程序正在回收或剛回收過時：retry 為 false 就放棄（程序啟動時的例行檢查），
// 為 true 則隔一段時間再試（剛終止其他程序，別人的回收不一定看到這一次）。
void schedule_session_reclaim(const std::string& session, std::chrono::milliseconds delay, bool retry) noexcept;
// 立即回收一次，回傳移除的項目數。
std::size_t reclaim_session(const std::string& session) noexcept;
}
