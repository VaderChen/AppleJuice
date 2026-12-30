#pragma once
#include <atomic>
#include <cstdint>
#include <memory>

namespace x64arm {
// 提交執行緒重播 Signal 後叫醒本程序的協調者。共用喚醒會叫醒同一工作階段的所有程序，所以只在協調者正閒置等待時才推進；
// 其餘時候只記在 raised，協調者下次要閒置前由 pending() 看到，與推進過共用喚醒的結果相同。
// 協調者先設 idle 再查 raised，提交執行緒先增加 raised 再查 idle，都是 seq_cst：至少一邊會看到另一邊。
struct GpuSignalWake {
    std::atomic<std::uint64_t> raised{},seen{};
    std::atomic<bool> idle{};
    // 回傳是否需要推進共用喚醒。
    bool raise() noexcept {raised.fetch_add(1,std::memory_order_seq_cst);return idle.load(std::memory_order_seq_cst);}
    bool pending() const noexcept {return raised.load(std::memory_order_seq_cst)!=seen.load(std::memory_order_relaxed);}
    void enter_idle() noexcept {idle.store(true,std::memory_order_seq_cst);}
    void leave_idle() noexcept {idle.store(false,std::memory_order_relaxed);}
    // 協調者開始一輪完整輪詢：在此之前的 Signal 都會被這一輪處理。
    void polled() noexcept {seen.store(raised.load(std::memory_order_seq_cst),std::memory_order_relaxed);}
};
}
