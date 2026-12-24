#pragma once
#include <cstdint>
#ifdef __OBJC__
#import <Metal/Metal.h>
#endif
namespace x64arm {
namespace metal_detail {
// 固定節奏且 GPU 仍有餘裕時，不為維持頻率額外提交工作。啟動和退出共用相同界線。
constexpr bool steady_with_headroom(double share, double spread) noexcept {
    return share < 0.6 && spread < 0.05;
}

// 自動升頻只判斷持續的負載。每段略過一次最長間隔，避免單次讀取、編譯或切換視窗
// 就讓已達目標的遊戲持續填充佇列。這只影響啟動判斷，原始幀距與統計全部保留。
class PaceActivation {
public:
    void observe(double interval) noexcept {
        if (interval > longest_) longest_ = interval;
    }
    bool finish(unsigned count, double elapsed, double target, bool eligible) noexcept {
        const bool slow = eligible && count > 1 && count - 1 < target * (elapsed - longest_);
        const bool activate = slow && previous_slow_;
        previous_slow_ = slow && !activate;
        longest_ = 0;
        return activate;
    }
    void reset() noexcept { *this = {}; }
private:
    double longest_{};
    bool previous_slow_{};
};
} // namespace metal_detail

// 本程序累計的真實呈現次數（D3D／OpenGL／Vulkan 共用），供前景讓路判斷（foreground_share.hpp）。
void count_host_present() noexcept;
std::uint64_t host_present_count() noexcept;
// GDI 光柵畫面的呈現次數。與上面分開計數，不影響前景讓路與長幀診斷。
void count_raster_present() noexcept;
std::uint64_t raster_present_count() noexcept;
// 診斷：X64ARM_TRACE_THREAD_DUMP_FRAME_MS=<毫秒> 時，取出最近一次超過門檻的呈現間隔（毫秒），沒有則為 0。
unsigned take_long_present() noexcept;
#ifdef __OBJC__
// GPU 頻率維持（metal_gpu_pace.mm）：登記即將 commit 的命令緩衝，空檔時以極短工作避免調速器降頻。
void pace_gpu_commands(id<MTLCommandBuffer> commands);
// 每次真實呈現（不含生成畫面）呼叫一次，作為自動啟用判斷的依據。
void pace_gpu_present();
#endif
}
