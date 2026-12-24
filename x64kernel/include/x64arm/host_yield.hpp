#pragma once
#include <chrono>
#include <thread>
#if defined(__APPLE__)
#include <mach/mach_init.h>
#include <mach/thread_switch.h>
#endif

namespace x64arm {
// 等待另一條宿主執行緒時讓出核心。macOS 的 sched_yield（std::this_thread::yield）會把呼叫者的優先序暫時壓到最低：宿主閒置時
// 約 1 µs 就返回，但只要另有滿載的一般工作（編譯、轉檔），平均約 85 µs、最長整整 10 ms 才排得回來，繪圖流程因此停頓。
// 不帶降級選項的 thread_switch 只讓給同級以上的執行緒，在相同負載下仍約 1 µs。
inline void host_yield() noexcept {
#if defined(__APPLE__)
    (void)::thread_switch(MACH_PORT_NULL,SWITCH_OPTION_NONE,0);
#else
    std::this_thread::yield();
#endif
}
// 自旋用盡後的等待；attempt 由 0 起算。對方可能優先序較低而排不到核心，因此讓出數十次仍未完成就改為短睡，
// 真正交出這顆核心，也不必長時間空轉。
inline void host_backoff(unsigned attempt) noexcept {
    if(attempt<64)host_yield();
    else std::this_thread::sleep_for(std::chrono::microseconds(50));
}
}
