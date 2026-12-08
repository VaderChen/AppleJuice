#pragma once
// worker 本地的向量例外處理（VEH）派送：worker 停在沒有本體的無效指令（#UD）時，比照 Windows 核心在客體堆疊上建立
// CONTEXT＋EXCEPTION_RECORD＋MACHINE_FRAME（與 enter_user_exception 相同的 0x598 版面），再像 RtlDispatchException 的向量階段
// 依序直接呼叫已登錄的處理常式，返回位址是回呼頁 +0xc0 的返回入口。整個派送不建立宿主框架（例外堆疊、回呼框架），處理常式
// 以 NtContinue 直接續行時不必清理任何東西；返回入口依參數區決定續行、呼叫下一個處理常式，或交回協調者以完整派送接續
// （SEH 搜尋、continue handler、跨越回呼框架的續行、不可繼續的例外）。
//
// 版面（stack＝(原 RSP-0x598)&~15）：
//   stack+0x000 CONTEXT（0x4d0）、+0x4d0 EXCEPTION_RECORD（0x98）、+0x570 MACHINE_FRAME（RIP、CS、EFLAGS、RSP、SS）
//   P＝stack-0x40：+0 ExceptionRecord、+8 ContextRecord（即 EXCEPTION_POINTERS）、+0x10 驗證字、
//                  +0x18 已呼叫的處理常式數｜(處理常式總數<<32)、+0x20 建立時的 ContextFlags
//   H＝P-0x100：最多 32 個處理常式位址（派送開始時的快照，與 begin_exception 快照 vectors 相同）
//   呼叫處理常式時 RSP＝H-0x28（返回位址＋影子空間，16 位元組對齊後減 8），返回入口時 RSP＝H-0x20，因此 P＝RSP+0x120。
#include "x64arm/memory.hpp"
#include "x64arm/state.hpp"
#include "x64arm/windows_unwind.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace x64arm::detail::vectored_fast {
inline constexpr std::uint64_t frame_size=0x598,block_size=0x40,handler_area=0x100,return_offset=0xc0;
inline constexpr std::size_t max_handlers=handler_area/8;
inline std::uint64_t stack_of(std::uint64_t rsp) noexcept {return (rsp-frame_size)&~UINT64_C(15);}
inline std::uint64_t params_of(std::uint64_t stack) noexcept {return stack-block_size;}
inline std::uint64_t handlers_of(std::uint64_t params) noexcept {return params-handler_area;}
inline std::uint64_t call_stack(std::uint64_t params) noexcept {return handlers_of(params)-0x28;}
inline std::uint64_t params_at_return(std::uint64_t rsp) noexcept {return rsp+0x20+handler_area;}
inline std::uint64_t cookie(std::uint64_t params,std::uint64_t key) noexcept {return params^key^UINT64_C(0x5645484641535421);}
// 框架占用的最低位址（含呼叫處理常式的返回位址槽）到 stack+0x598。
inline std::uint64_t lowest(std::uint64_t rsp) noexcept {return call_stack(params_of(stack_of(rsp)));}

// KiUserExceptionDispatcher 匯出樁（版面見 windows_modules.cpp）：cld、mov rax,[rip+準備回呼]、test、jz、lea rcx,[rsp+0x4d0]、
// mov rdx,rsp、call rax、jmp [rip+服務樁]。回傳尾端 jmp 的目標；版面不符回 0。讀不到時拋 MemoryFault。
inline std::uint64_t dispatcher_jump_target(const GuestMemory& memory,std::uint64_t entry){
    if(memory.load(GuestAddress{entry+26},16)!=0x25ffU)return 0;
    const auto displacement=static_cast<std::int32_t>(memory.load(GuestAddress{entry+28},32));
    return memory.load(GuestAddress{entry+32+static_cast<std::uint64_t>(static_cast<std::int64_t>(displacement))},64);
}
// 匯出樁仍是原始版面、準備回呼為 0、尾端跳到 service：執行它只等於 CLD 後轉入落地服務（客體未攔截派送）。
inline bool dispatcher_pristine(const GuestMemory& memory,std::uint64_t entry,std::uint64_t service){
    static constexpr std::array<std::uint8_t,32> layout{0xfc,0x48,0x8b,0x05,0,0,0,0,
        0x48,0x85,0xc0,0x74,0x0d,0x48,0x8d,0x8c,0x24,0xd0,0x04,0,0,0x48,0x89,0xe2,0xff,0xd0,0xff,0x25,0,0,0,0};
    for(std::size_t at=0;at<layout.size();++at){
        if((at>=4 && at<8) || at>=28)continue;
        if(memory.load(GuestAddress{entry+at},8)!=layout[at])return false;
    }
    const auto callback=entry+8+static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(memory.load(GuestAddress{entry+4},32))));
    return memory.load(GuestAddress{callback},64)==0 && dispatcher_jump_target(memory,entry)==service;
}

// 在 stack_of(origin RSP) 寫入 Windows 核心交給 KiUserExceptionDispatcher 的使用者例外框架（與 enter_user_exception 相同：
// CONTEXT、沒有參數的 EXCEPTION_RECORD、MACHINE_FRAME），回傳框架位址。VEH／SEH 本地派送與轉入派送器共用。
inline std::uint64_t write_user_frame(GuestMemory& memory,const GuestState& origin,std::uint32_t code){
    const auto stack=stack_of(origin.reg(Gpr::Rsp));
    memory.write(GuestAddress{stack},std::array<std::uint8_t,frame_size>{});
    write_context(memory,stack,origin);
    const auto record=stack+0x4d0;
    memory.store(GuestAddress{record},32,code);memory.store(GuestAddress{record+16},64,origin.rip.value);
    memory.store(GuestAddress{stack+0x570},64,origin.rip.value);memory.store(GuestAddress{stack+0x578},64,0x33);
    memory.store(GuestAddress{stack+0x580},64,memory.load(GuestAddress{stack+0x44},32));
    memory.store(GuestAddress{stack+0x588},64,origin.reg(Gpr::Rsp));memory.store(GuestAddress{stack+0x590},64,0x2b);
    return stack;
}
// stack 是否為 write_user_frame（或核心 enter_user_exception）建立的框架：MACHINE_FRAME 的 RIP／RSP 與 CONTEXT 相符，
// 且 RSP 正好落在框架之上（stack＝(RSP-0x598)&~15）。供堆疊走訪依 MACHINE_FRAME 展開回例外點。讀不到時拋 MemoryFault。
inline bool user_frame_at(const GuestMemory& memory,std::uint64_t stack){
    const auto rsp=memory.load(GuestAddress{stack+0x588},64);
    return stack_of(rsp)==stack && rsp==memory.load(GuestAddress{stack+0x98},64) &&
           memory.load(GuestAddress{stack+0x570},64)==memory.load(GuestAddress{stack+0xf8},64);
}
// 派送器被客體攔截時（dispatcher_pristine 不成立）比照核心轉入 KiUserExceptionDispatcher：寫入框架，RSP／RCX＝CONTEXT、
// RDX＝EXCEPTION_RECORD、RIP＝匯出樁，清除 TF（與 enter_user_exception 相同）。不建立宿主派送狀態：攔截程式以 NtContinue 續行時
// 不需清理；轉回原派送器時由落地服務依客體框架開始派送（finish_user_exception_entry）。呼叫端已核對 [stack, stack+0x598) 可寫。
inline void enter_dispatcher(GuestState& state,GuestMemory& memory,std::uint32_t code,std::uint64_t entry){
    const auto origin=state;const auto stack=write_user_frame(memory,origin,code);
    state.reg(Gpr::Rsp)=stack;state.reg(Gpr::Rcx)=stack;state.reg(Gpr::Rdx)=stack+0x4d0;state.rip=GuestAddress{entry};
    state.rflags&=~UINT64_C(0x100);
}

// 建立框架並轉入第一個處理常式（handlers 非空、最多 max_handlers）。呼叫端已核對 [lowest, stack+0x598) 可寫。
inline void enter(GuestState& state,GuestMemory& memory,std::uint32_t code,std::span<const std::uint64_t> handlers,
                  std::uint64_t return_address,std::uint64_t key){
    const auto stack=write_user_frame(memory,state,code);const auto record=stack+0x4d0;
    const auto params=params_of(stack),table=handlers_of(params);
    memory.write(GuestAddress{table},std::array<std::uint8_t,handler_area+block_size>{});
    for(std::size_t i=0;i<handlers.size();++i)memory.store(GuestAddress{table+i*8},64,handlers[i]);
    memory.store(GuestAddress{params},64,record);memory.store(GuestAddress{params+8},64,stack);
    memory.store(GuestAddress{params+0x10},64,cookie(params,key));
    memory.store(GuestAddress{params+0x18},64,(static_cast<std::uint64_t>(handlers.size())<<32)|1U);
    memory.store(GuestAddress{params+0x20},64,memory.load(GuestAddress{stack+0x30},32));
    const auto sp=call_stack(params);memory.store(GuestAddress{sp},64,return_address);
    state.reg(Gpr::Rsp)=sp;state.reg(Gpr::Rcx)=params;state.rip=GuestAddress{handlers.front()};
    state.rflags&=~UINT64_C(0x500); // 派送以清除 TF、DF 的狀態執行；CONTEXT 保留原值。
}

// 返回入口看到的派送狀態；驗證字不符（不是本路徑建立的框架）時回傳空值。讀不到時拋 MemoryFault。
struct Return {
    std::uint64_t params{},stack{},handlers{};
    std::uint32_t called{},count{},result{},flags{},context_flags{},created_flags{};
};
inline std::optional<Return> inspect(const GuestMemory& memory,const GuestState& state,std::uint64_t key){
    Return info;info.params=params_at_return(state.reg(Gpr::Rsp));
    if(memory.load(GuestAddress{info.params+0x10},64)!=cookie(info.params,key))return std::nullopt;
    info.stack=info.params+block_size;info.handlers=handlers_of(info.params);
    if(memory.load(GuestAddress{info.params+8},64)!=info.stack || memory.load(GuestAddress{info.params},64)!=info.stack+0x4d0)return std::nullopt;
    const auto progress=memory.load(GuestAddress{info.params+0x18},64);
    info.called=static_cast<std::uint32_t>(progress);info.count=static_cast<std::uint32_t>(progress>>32);
    if(!info.count || info.count>max_handlers || info.called>info.count)return std::nullopt;
    info.result=static_cast<std::uint32_t>(state.reg(Gpr::Rax));
    info.flags=static_cast<std::uint32_t>(memory.load(GuestAddress{info.stack+0x4d0+4},32));
    info.context_flags=static_cast<std::uint32_t>(memory.load(GuestAddress{info.stack+0x30},32));
    info.created_flags=static_cast<std::uint32_t>(memory.load(GuestAddress{info.params+0x20},32));
    return info;
}
// 呼叫下一個處理常式（info.called<info.count）：沿用同一個參數區與返回位址槽，非揮發暫存器由處理常式自行保存。
inline void call_next(GuestState& state,GuestMemory& memory,const Return& info,std::uint64_t return_address){
    const auto handler=memory.load(GuestAddress{info.handlers+info.called*8},64);
    const auto sp=call_stack(info.params);
    memory.store(GuestAddress{sp},64,return_address);
    memory.store(GuestAddress{info.params+0x18},64,(static_cast<std::uint64_t>(info.count)<<32)|(info.called+1U));
    state.reg(Gpr::Rsp)=sp;state.reg(Gpr::Rcx)=info.params;state.rip=GuestAddress{handler};
}
}
