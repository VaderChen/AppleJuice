#pragma once
#include "x64arm/windows_runtime.hpp"
#include <algorithm>
#include <bit>

namespace x64arm::callback_stack {
inline std::uint64_t original(const CallbackFrame& frame){
    const auto sp=frame.saved.reg(Gpr::Rsp);
    return native_apc_continuation(frame.continuation)?std::min(sp,frame.value):sp;
}
inline std::uint64_t entry(const CallbackFrame& frame,bool win32){
    const auto reserved=original(frame)-256;
    return win32?(reserved&~UINT64_C(3)):(reserved&~UINT64_C(15))-8;
}
// 客體方法尾呼叫丟出例外的服務時，服務已依 ABI 取走返回位址，Win32 還可能清掉堆疊引數。
inline std::uint64_t throw_position(const CallbackFrame& frame,bool win32,std::uint64_t sp,bool at_return){
    if(!at_return || frame.index>=frame.callbacks.size())return sp;
    const auto& cb=frame.callbacks[frame.index];
    const auto base=entry(frame,win32);
    const auto words=cb.arguments.size()-cb.x86_register_arguments+static_cast<unsigned>(std::popcount(cb.wide_arguments));
    const auto end=base+(win32?4*(1+words):8);
    return sp>=base && sp<=end?base:sp;
}
}
