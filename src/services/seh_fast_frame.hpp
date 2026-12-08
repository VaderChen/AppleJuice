#pragma once
// worker 本地的結構化例外（SEH）派送：沒有向量處理常式的 #UD，比照 RtlDispatchException 的搜尋階段在 worker 上沿模組的
// .pdata 逐框架虛擬展開，找到第一個帶 UNW_FLAG_EHANDLER 的語言處理常式後，在客體堆疊上建立與 Windows 相同內容的
// CONTEXT＋EXCEPTION_RECORD＋MACHINE_FRAME（與 vectored_fast 相同的 0x598 版面）、DISPATCHER_CONTEXT 與展開到呼叫者的
// CONTEXT，直接呼叫處理常式，返回位址是回呼頁 +0xd0 的返回入口。整個派送不建立宿主框架：處理常式自行以 NtContinue
// 續行時不留下任何宿主狀態；回傳 ExceptionContinueExecution 時由返回入口以（可能被修改的）CONTEXT 續行；其他結果
// （繼續搜尋、巢狀、碰撞展開）與需要 continue handler 的續行交回協調者，重建到同一框架後由完整派送接續。
//
// 版面（stack＝(原 RSP-0x598)&~15）：
//   stack+0x000 CONTEXT（0x4d0）、+0x4d0 EXCEPTION_RECORD（0x98）、+0x570 MACHINE_FRAME（RIP、CS、EFLAGS、RSP、SS）
//   P＝stack-0x40：+0 ExceptionRecord、+8 ContextRecord、+0x10 驗證字、+0x18 處理常式所在的框架序號（從 0 起）、
//                  +0x20 建立時的 ContextFlags、+0x28 EstablisherFrame、+0x30 LanguageHandler
//   D＝P-0x50：DISPATCHER_CONTEXT（ControlPc、ImageBase、FunctionEntry、EstablisherFrame、TargetIp、ContextRecord、
//              LanguageHandler、HandlerData、HistoryTable、ScopeIndex）
//   W＝D-0x4d0：展開到呼叫者的 CONTEXT（DispatcherContext->ContextRecord，與 prepare_handler 的搜尋階段相同）
//   呼叫處理常式時 RSP＝W-0x28（返回位址＋影子空間），返回入口時 RSP＝W-0x20，因此 P＝RSP+0x540。
#include "x64arm/memory.hpp"
#include "x64arm/state.hpp"
#include "x64arm/windows_unwind.hpp"
#include "vectored_fast_frame.hpp"
#include <array>
#include <cstdint>
#include <optional>

namespace x64arm::detail::seh_fast {
inline constexpr std::uint64_t frame_size=vectored_fast::frame_size,block_size=0x40,dispatcher_size=0x50,walk_size=0x4d0,return_offset=0xd0;
inline constexpr std::uint32_t max_frames=64;
inline std::uint64_t stack_of(std::uint64_t rsp) noexcept {return (rsp-frame_size)&~UINT64_C(15);}
inline std::uint64_t params_of(std::uint64_t stack) noexcept {return stack-block_size;}
inline std::uint64_t dispatcher_of(std::uint64_t params) noexcept {return params-dispatcher_size;}
inline std::uint64_t walk_of(std::uint64_t params) noexcept {return dispatcher_of(params)-walk_size;}
inline std::uint64_t call_stack(std::uint64_t params) noexcept {return walk_of(params)-0x28;}
inline std::uint64_t params_at_return(std::uint64_t rsp) noexcept {return rsp+0x20+walk_size+dispatcher_size;}
inline std::uint64_t cookie(std::uint64_t params,std::uint64_t key) noexcept {return params^key^UINT64_C(0x5345484641535421);}
// 框架占用的最低位址（含呼叫處理常式的返回位址槽）到 stack+0x598。
inline std::uint64_t lowest(std::uint64_t rsp) noexcept {return call_stack(params_of(stack_of(rsp)));}

// 搜尋階段找到的處理常式（RtlDispatchException 傳給語言處理常式的 DISPATCHER_CONTEXT 內容）。
struct Handler {
    std::uint64_t pc{},image_base{},function_entry{},establisher{},handler{},handler_data{};
    GuestState caller{};
    std::uint32_t frame{};
};

// 建立框架並轉入處理常式。呼叫端已核對 [lowest, stack+0x598) 可寫。
inline void enter(GuestState& state,GuestMemory& memory,std::uint32_t code,const Handler& found,std::uint64_t return_address,std::uint64_t key){
    const auto stack=vectored_fast::write_user_frame(memory,state,code);const auto record=stack+0x4d0;
    const auto params=params_of(stack),dispatcher=dispatcher_of(params),walk=walk_of(params);
    memory.write(GuestAddress{walk},std::array<std::uint8_t,walk_size+dispatcher_size+block_size>{});
    write_context(memory,walk,found.caller);
    const std::array<std::uint64_t,9> fields{found.pc,found.image_base,found.function_entry,found.establisher,0,walk,found.handler,found.handler_data,0};
    for(std::size_t i=0;i<fields.size();++i)memory.store(GuestAddress{dispatcher+i*8},64,fields[i]);
    memory.store(GuestAddress{params},64,record);memory.store(GuestAddress{params+8},64,stack);
    memory.store(GuestAddress{params+0x10},64,cookie(params,key));
    memory.store(GuestAddress{params+0x18},64,found.frame);
    memory.store(GuestAddress{params+0x20},64,memory.load(GuestAddress{stack+0x30},32));
    memory.store(GuestAddress{params+0x28},64,found.establisher);memory.store(GuestAddress{params+0x30},64,found.handler);
    const auto sp=call_stack(params);memory.store(GuestAddress{sp},64,return_address);
    state.reg(Gpr::Rsp)=sp;state.reg(Gpr::Rcx)=record;state.reg(Gpr::Rdx)=found.establisher;
    state.reg(Gpr::R8)=stack;state.reg(Gpr::R9)=dispatcher;state.rip=GuestAddress{found.handler};
    state.rflags&=~UINT64_C(0x500); // 派送以清除 TF、DF 的狀態執行；CONTEXT 保留原值。
}

// 返回入口看到的派送狀態；驗證字不符（不是本路徑建立的框架）時回傳空值。讀不到時拋 MemoryFault。
struct Return {
    std::uint64_t params{},stack{},dispatcher{},walk{},establisher{},handler{};
    std::uint32_t frame{},result{},flags{},context_flags{},created_flags{};
};
inline std::optional<Return> inspect_params(const GuestMemory& memory,std::uint64_t params,std::uint64_t key){
    Return info;info.params=params;
    if(memory.load(GuestAddress{params+0x10},64)!=cookie(params,key))return std::nullopt;
    info.stack=params+block_size;info.dispatcher=dispatcher_of(params);info.walk=walk_of(params);
    if(memory.load(GuestAddress{params+8},64)!=info.stack || memory.load(GuestAddress{params},64)!=info.stack+0x4d0)return std::nullopt;
    const auto frame=memory.load(GuestAddress{params+0x18},64);if(frame>=max_frames)return std::nullopt;
    info.frame=static_cast<std::uint32_t>(frame);
    info.establisher=memory.load(GuestAddress{params+0x28},64);info.handler=memory.load(GuestAddress{params+0x30},64);
    info.flags=static_cast<std::uint32_t>(memory.load(GuestAddress{info.stack+0x4d0+4},32));
    info.context_flags=static_cast<std::uint32_t>(memory.load(GuestAddress{info.stack+0x30},32));
    info.created_flags=static_cast<std::uint32_t>(memory.load(GuestAddress{params+0x20},32));
    return info;
}
inline std::optional<Return> inspect(const GuestMemory& memory,const GuestState& state,std::uint64_t key){
    auto info=inspect_params(memory,params_at_return(state.reg(Gpr::Rsp)),key);
    if(info)info->result=static_cast<std::uint32_t>(state.reg(Gpr::Rax));
    return info;
}
}
