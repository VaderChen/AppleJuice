#pragma once
#include "x64arm/execution_policy.hpp"
#include <cstdlib>
#include <string_view>

namespace x64arm::detail {
// 承載客體的宿主執行緒（vCPU 與協調者）由全程序的客體輪替共用，不可降到 macOS 背景等級（優先權 4、只用效率核）：
// 宿主滿載時它數秒到上百秒排不上 CPU，連調回等級的系統呼叫都要等，其他客體卻得等它交出 vCPU 或全體靜止
// （程式的主執行緒因此長時間停住）。試套用後立即還原也一樣會卡在還原之前。
// X64ARM_ECO_QOS=background 還原舊對應供對照。
inline bool background_execution_allowed() noexcept {
    static const bool value=[] {const auto* text=std::getenv("X64ARM_ECO_QOS");return text && std::string_view(text)=="background";}();
    return value;
}
// 整個程序為背景／閒置／效率模式時的等級：仍低於一般工作，但不會餓死。前景遊戲執行時的讓路由 ForegroundShare 處理。
inline ExecutionPolicy eased_execution_policy() noexcept {
    return background_execution_allowed()?ExecutionPolicy::Efficient:ExecutionPolicy::Utility;
}
}
