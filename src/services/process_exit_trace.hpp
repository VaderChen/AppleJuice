#pragma once
#include "x64arm/windows_services.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace x64arm::detail {
// 診斷（X64ARM_TRACE_THREAD_LIFE=1）：本程序結束時記下結束方式、結束碼、發起的執行緒、返回位址，以及堆疊上落在主程式映像內的
// 前 8 個位址（結束碼 0 也記），用來分辨程式自己結束還是其他元件代為結束。只讀客體堆疊，不改變任何狀態。
inline void trace_process_exit(const GuestState& state, GuestMemory& memory, bool x86, std::uint64_t image_base,
                               std::uint64_t image_size, std::uint64_t thread, std::uint32_t code, const char* via) {
    static const bool enabled = std::getenv("X64ARM_TRACE_THREAD_LIFE") != nullptr;
    if (!enabled)
        return;
    const unsigned unit = x86 ? 4U : 8U;
    const auto bits = static_cast<std::uint8_t>(unit * 8);
    const auto rsp = state.reg(Gpr::Rsp);
    std::string candidates;
    unsigned found = 0;
    for (unsigned i = 0; i < 512 && found < 8; ++i) {
        std::uint64_t value = 0;
        try {
            value = memory.load(GuestAddress{rsp + i * unit}, bits);
        } catch (const MemoryFault&) {
            break;
        }
        if (image_size && value - image_base < image_size) {
            char text[48];
            std::snprintf(text, sizeof text, " [%u]=%#llx", i, static_cast<unsigned long long>(value));
            candidates += text;
            ++found;
        }
    }
    std::uint64_t return_address = 0;
    try {
        return_address = memory.load(GuestAddress{rsp}, bits);
    } catch (const MemoryFault&) {
    }
    std::fprintf(stderr, "[thread_life] t=%.3f 程序結束 via=%s code=%#x thread=%llu rsp=%#llx ret=%#llx 映像位址:%s\n",
                 std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(), via, code,
                 static_cast<unsigned long long>(thread), static_cast<unsigned long long>(rsp),
                 static_cast<unsigned long long>(return_address), candidates.c_str());
}
}
