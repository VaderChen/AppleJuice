#pragma once
#include "x64arm/resource_usage.hpp"
#import <Metal/Metal.h>
#include <functional>
#include <string>
namespace x64arm {
// GPU 卡住防護（metal_gpu_watchdog.mm）：登記即將 commit 的命令緩衝；逾時未完成時印出 describe() 的診斷後結束程序。
void watch_gpu_commands(id<MTLCommandBuffer> commands, std::function<std::string()> describe = {});
// 已有完成回呼的後端共用該次讀取的時間戳與狀態，其他後端仍在提交前個別登記。
inline bool need_gpu_interval() noexcept { return resource_usage_enabled() || gpu_statistics_enabled(); }
inline void finish_gpu_interval(bool timed, double start, double end) noexcept {
    if (timed) record_gpu_interval(start,end);
    else if (resource_usage_enabled()) mark_gpu_sample_incomplete();
}
inline void track_gpu_commands(id<MTLCommandBuffer> commands, std::function<std::string()> describe = {}) {
    watch_gpu_commands(commands, std::move(describe));
    if (!need_gpu_interval()) return;
    [commands addCompletedHandler:^(id<MTLCommandBuffer> completed) {
        const double start=completed.GPUStartTime,end=completed.GPUEndTime;
        finish_gpu_interval(completed.status==MTLCommandBufferStatusCompleted && valid_gpu_interval(start,end),start,end);
    }];
}
}
