#pragma once
// 閒置成本累計（診斷用）。X64ARM_TRACE_IDLE_COST=1 時，協調者的排程迴圈、排程輪詢各段、GUI 幫浦各階段與常駐等待解析
// 各段累計次數與耗時（牆鐘），SIGUSR2 執行緒傾印時列出（idle_cost 行，自程序啟動起累計；相隔一段時間傾印兩次相減）。
// X64ARM_TRACE_IDLE_COST=cpu 另外累計執行緒 CPU 時間（每個量測點多一次系統呼叫，會墊高很短的階段）。
// 取樣工具以 1 ms 間隔暫停程序時會與協調者的 1 ms 輪詢相位鎖定、高估輪詢路徑；這裡的數字不受影響。
// 未啟用時每個量測點只有一次靜態布林判斷。量測點都在協調者執行緒；其他執行緒經過時計數可能略有誤差，不影響執行。
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#if !defined(_WIN32)
#include <time.h>
#else
#include <chrono>
#endif

namespace x64arm::idle_cost {
inline int mode() {
    static const int value = [] {
        const auto *setting = std::getenv("X64ARM_TRACE_IDLE_COST");
        if (!setting || !*setting || std::string_view(setting) == "0") return 0;
        return std::string_view(setting) == "cpu" ? 2 : 1;
    }();
    return value;
}
inline bool enabled() { return mode() != 0; }
struct Entry {
    const char *group{}, *name{};
    std::uint64_t calls{}, wall_ns{}, cpu_ns{};
};
inline std::array<Entry, 160> &table() {
    static std::array<Entry, 160> entries{};
    return entries;
}
inline std::uint64_t wall_now() {
#if defined(__APPLE__)
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#elif !defined(_WIN32)
    timespec value{};
    clock_gettime(CLOCK_MONOTONIC, &value);
    return static_cast<std::uint64_t>(value.tv_sec) * 1000000000U + static_cast<std::uint64_t>(value.tv_nsec);
#else
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}
inline std::uint64_t cpu_now() {
    if (mode() != 2) return 0;
#if defined(__APPLE__)
    return clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
#elif !defined(_WIN32)
    timespec value{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &value);
    return static_cast<std::uint64_t>(value.tv_sec) * 1000000000U + static_cast<std::uint64_t>(value.tv_nsec);
#else
    return 0;
#endif
}
inline void add(const char *group, const char *name, std::uint64_t wall_ns, std::uint64_t cpu_ns) {
    for (auto &entry : table()) {
        if (!entry.name) {
            entry.group = group;
            entry.name = name;
        }
        // 同一個字面值多半是同一個位址；不同編譯單元的相同名稱以內容比對合併。
        if ((entry.name == name || !std::strcmp(entry.name, name)) && (entry.group == group || !std::strcmp(entry.group, group))) {
            ++entry.calls;
            entry.wall_ns += wall_ns;
            entry.cpu_ns += cpu_ns;
            return;
        }
    }
}
// 連續階段計時：建構時開始第一個階段，next() 結束目前階段並開始下一個，解構時結束最後一個；只量一段時不呼叫 next()。
class Lap {
    const char *group_{}, *stage_{};
    std::uint64_t wall_{}, cpu_{};

  public:
    Lap(const char *group, const char *stage) {
        if (!enabled()) return;
        group_ = group;
        stage_ = stage;
        cpu_ = cpu_now();
        wall_ = wall_now();
    }
    void next(const char *stage) {
        if (!group_) return;
        const auto wall = wall_now(), cpu = cpu_now();
        add(group_, stage_, wall - wall_, cpu - cpu_);
        stage_ = stage;
        cpu_ = cpu_now();
        wall_ = wall_now();
    }
    ~Lap() {
        if (!group_) return;
        const auto wall = wall_now(), cpu = cpu_now();
        add(group_, stage_, wall - wall_, cpu - cpu_);
    }
    Lap(const Lap &) = delete;
    Lap &operator=(const Lap &) = delete;
};
inline void dump(std::FILE *out) {
    if (!enabled()) return;
    auto entries = table();
    std::stable_sort(entries.begin(), entries.end(), [](const Entry &left, const Entry &right) { return left.wall_ns > right.wall_ns; });
    for (const auto &entry : entries) {
        if (!entry.name) continue;
        std::fprintf(out, "  idle_cost %s.%s calls=%llu wall_us=%llu cpu_us=%llu\n", entry.group, entry.name, static_cast<unsigned long long>(entry.calls),
                     static_cast<unsigned long long>(entry.wall_ns / 1000), static_cast<unsigned long long>(entry.cpu_ns / 1000));
    }
}
} // namespace x64arm::idle_cost
