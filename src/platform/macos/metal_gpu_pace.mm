// GPU 頻率維持：macOS 的 GPU 調速依占用率決定頻率，GPU 只要每幀出現幾毫秒空檔就會降頻。
// 遊戲若在 CPU 與 GPU 之間串接等待（每幀等本幀 GPU 完成、或讀回結果後才繼續），空檔必然存在，
// 於是 GPU 停在最高頻率的一半左右，整幀時間被拉長，卻又達不到升頻條件（M4 Pro 實測：占用 84%、平均 950／1578 MHz）。
// 這裡在「遊戲自己的命令緩衝全部完成、下一批尚未送出」的空檔送出單一執行緒的極短運算工作（約 0.24 ms），
// 讓調速器看到連續的占用而維持高頻；遊戲工作在途時不送，所以最多只延後下一批一個極短工作的長度。
// 遊戲停止送出工作 60 ms 後自動停止。只使用公開的 Metal 介面。
// 預設依呈現狀況決定（見 evaluate）。連續兩段呈現率未達目標且 GPU 工作占一定比例時啟用。達到目標且 GPU 有餘裕、
// 幀距固定（程式自己限制幀率）、低耗電模式或過熱時關閉，不讓本來就達到上限的程式多耗電。
// 不以「試開後有沒有變快」判斷：遊戲內一兩秒間的幀率起伏（±15%）大於增益，比較結果不可靠。
// X64ARM_METAL_GPU_PACE：0 關閉、1 一律啟用；X64ARM_TRACE_GPU_PACE=1 印出狀態變化。
#include "metal_gpu_pace.hpp"

#include <time.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace x64arm {
namespace {

constexpr std::uint32_t fill_iterations = 5000; // M4 Pro 約 0.24 ms；較慢的 GPU 依比例較長，仍遠小於一幀。
constexpr std::uint64_t idle_limit_ns = 60'000'000;
// 進入目標範圍就不再主動加工作，已開啟時保留原本的退出判斷，避免在邊界反覆切換。
constexpr double activation_rate = 55;
constexpr double target_rate = 57;
constexpr double busy_share = 0.35;     // 遊戲自己的 GPU 執行時間占比；低於此值時頻率不是主要因素。

int pace_mode() {
    static const int value = [] {
        const char* text = std::getenv("X64ARM_METAL_GPU_PACE");
        return !text || !*text ? -1 : std::atoi(text);
    }();
    return value;
}

std::uint64_t now_ns() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

class GpuPace {
public:
    static GpuPace& instance() {
        // 刻意不解構：程序結束時完成回呼可能仍在執行。
        static GpuPace* pace = new GpuPace();
        return *pace;
    }
    void commit(id<MTLCommandBuffer> commands) {
        {
            const std::lock_guard lock(mutex_);
            ++busy_;
            last_commit_ = now_ns();
            if (active_ && !preparing_) prepare(commands.device);
        }
        [commands addCompletedHandler:^(id<MTLCommandBuffer> completed) {
            const double start = completed.GPUStartTime, end = completed.GPUEndTime;
            const std::lock_guard lock(mutex_);
            --busy_;
            if (end > start && start > 0) {
                gpu_seconds_ += std::max(0.0, end - std::max(start, gpu_end_));
                gpu_end_ = std::max(gpu_end_, end);
            }
            fill();
        }];
    }
    void present() {
        if (pace_mode() == 1) return;
        const std::lock_guard lock(mutex_);
        const auto now = now_ns();
        const double interval = static_cast<double>(now - last_present_) / 1e9;
        const bool first = !last_present_ || interval > 1; // 第一次呈現，或中間停頓（讀取、最小化）後重新起算。
        last_present_ = now;
        if (first) {
            elapsed_ = spread_ = gpu_seconds_ = 0;
            presents_ = steady_ = light_ = 0;
            activation_.reset();
            return;
        }
        activation_.observe(interval);
        ++presents_;
        elapsed_ += interval;
        spread_ += std::abs(interval - average_);
        if (elapsed_ < 1) return;
        const double rate = presents_ / elapsed_, share = gpu_seconds_ / elapsed_, spread = spread_ / elapsed_;
        average_ = elapsed_ / presents_;
        evaluate(now, rate, share, spread);
        elapsed_ = spread_ = gpu_seconds_ = 0;
        presents_ = 0;
    }

private:
    // 以下皆持有 mutex_。每累計約 1 秒的呈現評估一次。
    void evaluate(std::uint64_t now, double rate, double share, double spread) {
        NSProcessInfo* process = NSProcessInfo.processInfo;
        bool restricted = process.thermalState >= NSProcessInfoThermalStateSerious;
        if (@available(macOS 12.0, *)) restricted = restricted || process.lowPowerModeEnabled;
        const bool steady = metal_detail::steady_with_headroom(share, spread);
        const bool eligible = !active_ && !restricted && !steady && rate < activation_rate && share >= busy_share && now >= retry_at_;
        const bool activate = activation_.finish(presents_, elapsed_, activation_rate, eligible);
        if (!active_) {
            if (activate)
                change(now, true, 0, "on", rate, share, spread);
            return;
        }
        // 滿頻下已達目標而 GPU 仍很空：降頻也跟得上。固定節奏且 GPU 未滿：程式自己限制幀率，提高頻率不會更快。
        light_ = rate >= target_rate && share < busy_share ? light_ + 1 : 0;
        steady_ = rate < target_rate && steady ? steady_ + 1 : 0;
        if (restricted) change(now, false, 10'000'000'000, "restricted", rate, share, spread);
        else if (light_ >= 10) change(now, false, 2'000'000'000, "light", rate, share, spread);
        else if (steady_ >= 5) change(now, false, 60'000'000'000, "steady", rate, share, spread);
    }
    void change(std::uint64_t now, bool active, std::uint64_t pause, const char* reason, double rate, double share, double spread) {
        static const bool trace = std::getenv("X64ARM_TRACE_GPU_PACE") != nullptr;
        if (trace) std::fprintf(stderr, "[gpu-pace] %s rate=%.1f share=%.2f spread=%.3f\n", reason, rate, share, spread);
        active_ = active;
        retry_at_ = now + pause;
        steady_ = light_ = 0;
        fill();
    }
    // 在背景佇列建立，不在持鎖時呼叫 Metal 編譯器：著色器已在快取時完成回呼會同步執行。完成前不填充。
    void prepare(id<MTLDevice> device) {
        preparing_ = true;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ build(device); });
    }
    void build(id<MTLDevice> device) {
        id<MTLCommandQueue> queue = [device newCommandQueue];
        id<MTLBuffer> buffer = [device newBufferWithLength:64 options:MTLResourceStorageModePrivate];
        queue.label = @"x64arm.gpu.pace";
        NSString* source = @"#include <metal_stdlib>\nusing namespace metal;\n"
                            "kernel void pace(device float* result [[buffer(0)]], constant uint& count [[buffer(1)]]) {\n"
                            "    float x = 0.1f;\n"
                            "    for (uint i = 0; i < count; ++i) x = fma(x, x, 0.31f) - 0.17f * sin(x);\n"
                            "    result[0] = x;\n"
                            "}\n";
        id<MTLLibrary> library = [device newLibraryWithSource:source options:nil error:nil];
        id<MTLFunction> function = [library newFunctionWithName:@"pace"];
        id<MTLComputePipelineState> pipeline = function ? [device newComputePipelineStateWithFunction:function error:nil] : nil;
        const std::lock_guard lock(mutex_);
        if (!queue || !buffer || !pipeline) return; // 無法建立時維持不填充。
        queue_ = queue;
        buffer_ = buffer;
        pipeline_ = pipeline;
        fill();
    }
    // 維持兩個在途：前一個完成到下一個開始之間不留空隙。只留一個時 GPU 仍會停在約 1100～1250 MHz，
    // 完全填滿才到 1578 MHz（M4 Pro；FH6 公路、仁王第一關）。
    void fill() {
        static const unsigned depth = [] {
            const char* text = std::getenv("X64ARM_METAL_GPU_PACE_DEPTH");
            return text ? static_cast<unsigned>(std::atoi(text)) : 2U;
        }();
        while (filling_ < depth && fill_one()) {}
    }
    bool fill_one() {
        if (!pipeline_ || busy_ > 0 || failed_ || !active_ || now_ns() - last_commit_ > idle_limit_ns) return false;
        @autoreleasepool {
            id<MTLCommandBuffer> commands = [queue_ commandBufferWithUnretainedReferences];
            id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
            if (!encoder) {
                failed_ = true;
                return false;
            }
            [encoder setComputePipelineState:pipeline_];
            [encoder setBuffer:buffer_ offset:0 atIndex:0];
            [encoder setBytes:&fill_iterations length:sizeof fill_iterations atIndex:1];
            [encoder dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
            [encoder endEncoding];
            [commands addCompletedHandler:^(id<MTLCommandBuffer> completed) {
                const std::lock_guard lock(mutex_);
                --filling_;
                if (completed.status == MTLCommandBufferStatusError) failed_ = true; // 不重試，避免干擾遊戲自己的錯誤處理。
                else fill();
            }];
            ++filling_;
            [commands commit];
            return true;
        }
    }

    std::mutex mutex_;
    int busy_{};
    bool active_{pace_mode() == 1}, preparing_{}, failed_{};
    unsigned filling_{};
    std::uint64_t last_commit_{};
    double gpu_seconds_{}, gpu_end_{}; // 本視窗內遊戲命令緩衝的 GPU 執行時間（合併重疊區間）。
    std::uint64_t last_present_{}, retry_at_{};
    metal_detail::PaceActivation activation_;
    unsigned presents_{}, steady_{}, light_{};
    double elapsed_{}, spread_{}, average_{};
    id<MTLCommandQueue> queue_;
    id<MTLBuffer> buffer_;
    id<MTLComputePipelineState> pipeline_;
};

} // namespace

void pace_gpu_commands(id<MTLCommandBuffer> commands) {
    if (commands && pace_mode()) GpuPace::instance().commit(commands);
}

namespace {
std::atomic<std::uint64_t> host_presents{},raster_presents{};
std::atomic<unsigned> long_present{};
}
void count_host_present() noexcept {
    host_presents.fetch_add(1, std::memory_order_relaxed);
    static const unsigned limit = [] {
        const char* text = std::getenv("X64ARM_TRACE_THREAD_DUMP_FRAME_MS");
        return text ? static_cast<unsigned>(std::atoi(text)) : 0U;
    }();
    if (!limit) return;
    static std::atomic<std::uint64_t> last{};
    const auto now = now_ns(), previous = last.exchange(now);
    if (const auto ms = static_cast<unsigned>((now - previous) / 1'000'000); previous && ms >= limit && ms < 2000) long_present = ms;
}
unsigned take_long_present() noexcept { return long_present.exchange(0); }
std::uint64_t host_present_count() noexcept { return host_presents.load(std::memory_order_relaxed); }
void count_raster_present() noexcept { raster_presents.fetch_add(1, std::memory_order_relaxed); }
std::uint64_t raster_present_count() noexcept { return raster_presents.load(std::memory_order_relaxed); }

void pace_gpu_present() {
    count_host_present();
    if (pace_mode()) GpuPace::instance().present();
}

} // namespace x64arm
