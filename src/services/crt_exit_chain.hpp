#pragma once
#include "x64arm/windows_runtime.hpp"
#include <cstdlib>
#include <string_view>

namespace x64arm::detail {
inline bool exit_registration(std::string_view symbol) noexcept {
    return symbol=="_crt_atexit" || symbol=="atexit" || symbol=="_onexit" ||
           symbol=="_crt_at_quick_exit" || symbol=="at_quick_exit";
}

template<class State>
auto& exit_chain_table(State& runtime,std::uint64_t flags) noexcept {
    return flags&(UINT64_C(1)<<33)?runtime.quick_exit_callbacks:runtime.exit_callbacks;
}

// TLS 解構有獨立參數。最後一筆返回仍須由完整路徑沖洗串流、結束程序或返回 _cexit。
inline bool reusable_exit_frame(const RuntimeState& runtime,const CallbackFrame& frame,bool x86,std::size_t depth) noexcept {
    if(x86 || frame.continuation!=Continuation::CrtExit || frame.index || frame.callbacks.size()!=1 ||
       frame.exception_depth!=depth || frame.loader_notification_lock || frame.unwind_target ||
       !frame.shell_deliveries.empty() || frame.callbacks.front().user_mode_callback ||
       !frame.callbacks.front().arguments.empty() || exit_chain_table(runtime,frame.value).empty())return false;
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_CRT_EXIT_CHAIN");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
}
