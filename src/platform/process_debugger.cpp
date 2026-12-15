#include "x64arm/process_debugger.hpp"
#include "x64arm/process_identity.hpp"
#include <chrono>
#include <cstdint>
#include <mutex>
#include <unistd.h>

namespace x64arm::process_debugger {
Result query(std::uint32_t pid) {
    const auto result = process_identity::query(pid);
    return {result.error, result.traced, result.identity.birth, result.exited};
}
Result self(GuestMemory &memory, GuestAddress peb, bool refresh) {
    if (!refresh)
        return {0, memory.load(GuestAddress{peb.value + 2}, 8) != 0, 0};
    // 宿主追蹤狀態要查程序資訊（每次約 100 µs），而 IsDebuggerPresent／NtQueryInformationProcess 可能每秒被呼叫數十次
    //（保護層輪詢，且在協調者持映射寫鎖時進行）：100 ms 內沿用上一次成功的結果，PEB 仍照常更新。
    static std::mutex mutex;
    static std::uint64_t expires = 0;
    static Result cached{};
    const auto now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    Result result{};
    {
        const std::lock_guard lock(mutex);
        if (now < expires)
            result = cached;
        else {
            result = query(static_cast<std::uint32_t>(::getpid()));
            if (!result.error) {
                cached = result;
                expires = now + UINT64_C(100000000);
            }
        }
    }
    if (!result.error) {
        // 匯入盤點／純 API 測試可能尚未建立 PEB；只更新可寫的實際 PEB。
        try {
            memory.store(GuestAddress{peb.value + 2}, 8, result.present);
        } catch (const MemoryFault &) {
        }
    }
    return result;
}
} // namespace x64arm::process_debugger
