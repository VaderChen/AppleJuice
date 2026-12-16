#pragma once
// 診斷統計：worker 服務依客體執行緒與進入點累計 {次數, 奈秒}。讀寫都在 worker_service_counts_mutex_ 下。
#include <array>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string_view>
#include <utility>

namespace x64arm::detail {
inline bool service_counts_by_thread() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_SERVICE_COUNTS_THREADS");return value && std::string_view(value)=="1";}();
    return enabled;
}
inline std::map<std::pair<std::uint32_t,std::uint64_t>,std::array<std::uint64_t,2>>& worker_thread_service_counts(){
    static std::map<std::pair<std::uint32_t,std::uint64_t>,std::array<std::uint64_t,2>> counts;
    return counts;
}
}
