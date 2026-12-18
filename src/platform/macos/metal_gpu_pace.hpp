#pragma once
#include <cstdint>
#ifdef __OBJC__
#import <Metal/Metal.h>
#endif
namespace x64arm {
// 本程序累計的真實呈現次數（D3D／OpenGL／Vulkan 共用），供前景讓路判斷（foreground_share.hpp）。
void count_host_present() noexcept;
std::uint64_t host_present_count() noexcept;
// 診斷：X64ARM_TRACE_THREAD_DUMP_FRAME_MS=<毫秒> 時，取出最近一次超過門檻的呈現間隔（毫秒），沒有則為 0。
unsigned take_long_present() noexcept;
#ifdef __OBJC__
// GPU 頻率維持（metal_gpu_pace.mm）：登記即將 commit 的命令緩衝，空檔時以極短工作避免調速器降頻。
void pace_gpu_commands(id<MTLCommandBuffer> commands);
// 每次真實呈現（不含生成畫面）呼叫一次，作為自動啟用判斷的依據。
void pace_gpu_present();
#endif
}
