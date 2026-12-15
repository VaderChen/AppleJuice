#pragma once
#include <memory>

namespace x64arm {
class SharedWake;
// 跨程序喚醒的延後送出。worker 服務在共用映射讀鎖內設定跨程序事件或釋放號誌時，喚醒其他程序的系統呼叫
//（os_sync_wake_by_address_all；同一 session 有 Steam 等多個程序在等時每次十幾 µs）原本也在讀鎖內，協調者要取獨占鎖就得等它。
// 範圍內只記錄要喚醒的物件，離開範圍（讀鎖已放開）才遞增世代並喚醒；共用物件的狀態本身照常立即改變，
// 延後的只有通知，時間是服務剩下的部分（微秒級）。範圍可巢狀，最外層離開時送出；最多記錄 8 個不同的喚醒物件，額滿時當場送出。
// X64ARM_PARALLEL_WAKE_DEFER=0 關閉（一律當場送出）。
class SharedWakeDeferral {
public:
    SharedWakeDeferral() noexcept;
    ~SharedWakeDeferral();
    SharedWakeDeferral(const SharedWakeDeferral&)=delete;
    SharedWakeDeferral& operator=(const SharedWakeDeferral&)=delete;
};
// 送出一次跨程序喚醒；在 SharedWakeDeferral 範圍內改為記錄，離開範圍時送出（同一物件只送一次）。
void notify_shared_wake(const std::shared_ptr<SharedWake>& wake) noexcept;
}
