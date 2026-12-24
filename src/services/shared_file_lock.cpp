#include "shared_file_lock.hpp"
#include "foreground_share.hpp"
#include "x64arm/host_yield.hpp"
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#if !defined(_WIN32)
#include <sys/file.h>
#include <unistd.h>
#endif
namespace x64arm::detail {
bool lock_shared_file(int descriptor, int mode) noexcept {
#if defined(_WIN32)
    (void)descriptor;
    (void)mode;
    return false;
#else
    for (;;) {
        if (!::flock(descriptor, mode | LOCK_NB)) return true;
        if (errno == EINTR) continue;
        if (errno != EWOULDBLOCK) return false;
        break;
    }
    if (ForegroundShare::lowering()) {
        using Clock = std::chrono::steady_clock;
        // 一般持鎖只有數微秒到數百微秒；超過 2 毫秒多半是持有者排不到核心。
        const auto start = Clock::now();
        auto lift = start + std::chrono::milliseconds(2);
        bool lifted{};
        for (unsigned attempt = 0;; ++attempt) {
            host_backoff(attempt);
            if (!::flock(descriptor, mode | LOCK_NB)) {
                static const bool trace = std::getenv("X64ARM_TRACE_FOREGROUND_SHARE") != nullptr;
                if (trace && lifted)
                    std::fprintf(stderr, "[foreground-share] pid=%d lock_wait_ms=%.1f lifted\n", static_cast<int>(::getpid()),
                                 std::chrono::duration<double, std::milli>(Clock::now() - start).count());
                return true;
            }
            if (errno != EWOULDBLOCK && errno != EINTR) return false;
            if (attempt >= 64 && Clock::now() >= lift) {
                ForegroundShare::lift();
                lifted = true;
                lift = Clock::now() + std::chrono::milliseconds(10);
            }
        }
    }
    while (::flock(descriptor, mode) < 0)
        if (errno != EINTR) return false;
    return true;
#endif
}
}
