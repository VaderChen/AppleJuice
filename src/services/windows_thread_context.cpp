#include "x64arm/windows_services.hpp"
#include "x64arm/thread_context.hpp"

namespace x64arm {
// 跨程序請求共用執行緒控制流程；於協調執行緒的 schedule／wake 處理已保存的 context。
std::uint32_t WindowsServices::local_primary_thread_control(std::uint32_t operation,ExecutionMode mode,std::uint32_t flags,std::uint32_t& value,std::vector<std::uint8_t>& bytes,std::uint32_t target_thread) {
    const auto found=threads_.items.find(target_thread);if(found==threads_.items.end() || found->second.status==ThreadStatus::Exited)return 87;
    const auto actual=x86_?ExecutionMode::X86:ExecutionMode::X64;
    if(!operation){value=actual==ExecutionMode::X86?32:64;return 0;}
    if((operation==1 || operation==4 || operation==5) && mode!=actual)return 87;
    auto& thread=found->second;
    if(operation==1 || operation==4) {
        if(!thread.suspended && !debugger_stopped())return 87;
        if(threads_.current==target_thread && !threads_.context_saved)return 170;
        if(const auto error=thread_context::validate_flags(mode,flags))return error;
        try{
            if(operation==1)bytes=thread_context::capture(thread.context,mode,flags);
            else {
                if(bytes.size()!=thread_context::size(mode))return 87;
                if((flags&1U) && thread.status==ThreadStatus::Waiting)return 170;
                const auto offset=thread_context::flags_offset(mode);std::uint32_t embedded=0;for(unsigned i=0;i<4;++i)embedded|=std::uint32_t{bytes[offset+i]}<<(i*8);
                if(embedded!=flags)return 13;
                thread.context=thread_context::restore(thread.context,mode,bytes);bytes.clear();value=1;
                threads_.remaining=0;threads_.yield=true;notify_concurrency_changed();
            }
        }catch(const std::bad_alloc&){return 8;}catch(const HostCallFault&){return 50;}catch(const std::invalid_argument&){return 87;}
        return 0;
    }
    if(operation==2 || operation==5) {
        if(thread.suspended>=127)return 156;value=thread.suspended++;
    } else if(operation==3) {value=thread.suspended;if(thread.suspended)--thread.suspended;}
    else return 87;
    threads_.remaining=0;threads_.yield=true;notify_concurrency_changed();return 0;
}
std::optional<std::uint32_t> WindowsServices::invoke_thread_control(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    const WindowsCall call(state,memory,service);const bool native=service.family=="ntdll.dll";
    const auto name=native?service.symbol.substr(2):service.symbol;const auto saved_error=last_error_;
    // NtGetContextThread／NtSetContextThread（含 Zw 別名）與 Win32 版共用存取權、暫停與 CONTEXT 驗證；
    // 第二參數是 CONTEXT 而非暫停計數，不寫回 ULONG，錯誤改以 NTSTATUS 回報。
    const bool getter=name=="GetThreadContext" || name=="Wow64GetThreadContext" || (native && name=="GetContextThread");
    const bool setter=name=="SetThreadContext" || name=="Wow64SetThreadContext" || (native && name=="SetContextThread");
    const bool context_call=native && (getter || setter);
    const bool wow64=name.starts_with("Wow64");const bool suspend=name=="SuspendThread" || name=="Wow64SuspendThread";
    const auto mode=wow64 || x86_?ExecutionMode::X86:ExecutionMode::X64;
    const auto fail=[&](std::uint32_t error){
        if(native){
            // CONTEXT 參數錯誤（空指標、旗標、目標未暫停）為 STATUS_INVALID_PARAMETER；暫停服務的 87 表示執行緒正在結束。
            const auto status=error==5?0xc0000022U:error==6?(object_type(call(0)).empty()?0xc0000008U:0xc0000024U):
                error==8?0xc0000017U:error==87?(context_call?0xc000000dU:0xc000004bU):error==156?0xc000004aU:error==998?0xc0000005U:
                error==128?0x80000002U:error==121?0xc00000b5U:error==50?0xc00000bbU:error==170?0xc0000008U:error==13?0xc000000dU:0xc0000001U;
            threads_.items.at(threads_.current).last_native_status=status;last_error_=saved_error;call.return_to(state,status);
        }else{last_error_=error;call.return_to(state,getter || setter?0:UINT32_MAX);}
        return std::optional<std::uint32_t>{};
    };
    const auto finish=[&](std::uint32_t value){
        if(native){
            if(call(1) && !context_call)memory.store(GuestAddress{call(1)},32,value);
            threads_.items.at(threads_.current).last_native_status=0;last_error_=saved_error;
        }
        call.return_to(state,native?0:value);return std::optional<std::uint32_t>{};
    };
    try {
        // 輸出只有 ULONG，且先探測再改計數；自我暫停在寫回及 ABI 返回後才排程。
        if(native && call(1) && !context_call){
            if(call(1)%4)return fail(128);
            memory.check(GuestAddress{call(1)},4,Access::Write);
        }
        const auto id=thread_id(call(0));std::uint32_t pid=0,remote_tid=1,rights=id?thread_access(call(0)):0;std::uint64_t birth=0;
        if(!id)if(const auto error=process_thread_target(call(0),pid,rights,&birth,&remote_tid)){
            if(native && !suspend && error==87 && (rights&0x1002U) && process_signaled(call(0))==true)return finish(0);
            return fail(error);
        }
        if(!(rights&(getter?8U:setter?16U:native && !suspend?0x1002U:2U)))return fail(5);
        if(id && (getter || setter || wow64) && mode!=(x86_?ExecutionMode::X86:ExecutionMode::X64))return fail(87);
        std::uint32_t flags=0,value=0;std::vector<std::uint8_t> context;
        if(getter || setter) {
            if(!call(1))return fail(87);
            if(call(1)%(mode==ExecutionMode::X86?4U:16U))return fail(context_call?128:998);
            memory.check(GuestAddress{call(1)},thread_context::size(mode),Access::Read);
            if(getter)memory.check(GuestAddress{call(1)},thread_context::size(mode),Access::Write);
            flags=static_cast<std::uint32_t>(memory.load(GuestAddress{call(1)+thread_context::flags_offset(mode)},32));
            if(const auto error=thread_context::validate_flags(mode,flags))return fail(error);
            if(setter){context.resize(thread_context::size(mode));memory.read(GuestAddress{call(1)},context);}
        }
        // 診斷（X64ARM_TRACE_THREAD_CONTEXT）：取／設內容時的旗標、Rip／Rsp／Rax 與除錯暫存器，不改變任何結果。
        const auto trace_context=[&](const char* what,const std::vector<std::uint8_t>& bytes,const GuestState* live){
            static const bool enabled=[]{const auto* v=std::getenv("X64ARM_TRACE_THREAD_CONTEXT");return v && *v && *v!='0';}();
            if(!enabled || mode!=ExecutionMode::X64 || bytes.size()<256)return;
            const auto q=[&](unsigned offset){std::uint64_t v=0;for(unsigned i=0;i<8;++i)v|=std::uint64_t{bytes[offset+i]}<<(8*i);return v;};
            std::fprintf(stderr,"[thread_context] pid=%u thread=%llu op=%s target=%llu flags=0x%x rip=0x%llx rsp=0x%llx rax=0x%llx dr0=0x%llx dr1=0x%llx dr2=0x%llx dr3=0x%llx dr6=0x%llx dr7=0x%llx live_rip=0x%llx live_rsp=0x%llx\n",
                process_id(),static_cast<unsigned long long>(threads_.current),what,static_cast<unsigned long long>(id),flags,
                static_cast<unsigned long long>(q(248)),static_cast<unsigned long long>(q(152)),static_cast<unsigned long long>(q(120)),
                static_cast<unsigned long long>(q(72)),static_cast<unsigned long long>(q(80)),static_cast<unsigned long long>(q(88)),static_cast<unsigned long long>(q(96)),
                static_cast<unsigned long long>(q(104)),static_cast<unsigned long long>(q(112)),
                static_cast<unsigned long long>(live?live->rip.value:0),static_cast<unsigned long long>(live?live->reg(Gpr::Rsp):0));
        };
        if(id) {
            auto& thread=threads_.items.at(id);
            // 自己的客體執行緒已在服務邊界停止。重建呼叫返回狀態，避免把
            // syscall 的暫借堆疊／內部返回入口當成使用者的 CONTEXT。
            const auto self_return=[&](bool& syscall){
                auto result=state;call.return_to(result,native?0:1);syscall=false;
                if(native && !thread.system_calls.empty()){
                    const auto& frame=thread.system_calls.back();
                    syscall=result.rip.value==callback_return_.value+0xe0 && result.reg(Gpr::Rsp)==frame.expected_stack;
                    if(syscall){result.rip=GuestAddress{frame.resume};result.reg(Gpr::Rsp)=frame.resume_stack;
                        result.reg(Gpr::Rcx)=frame.resume_rcx;result.reg(Gpr::Rdx)=frame.resume_rdx;
                        result.reg(Gpr::R11)=frame.resume_r11;result.rflags=frame.flags;}
                }
                return result;
            };
            if(thread.status==ThreadStatus::Exited){if(native && !suspend && !context_call)return finish(0);
                if(context_call){threads_.items.at(threads_.current).last_native_status=0xc000004bU;last_error_=saved_error;call.return_to(state,0xc000004bU);return std::nullopt;}
                return fail(87);}
            if(getter) {
                if(id!=threads_.current && !thread.suspended)return fail(87);
                bool syscall=false;
                const auto live=id==threads_.current?self_return(syscall):thread.context;
                context=thread_context::capture(live,mode,flags);
                trace_context("get",context,&live);
            } else if(setter) {
                if(id==threads_.current){
                    bool syscall=false;const auto returned=self_return(syscall);
                    trace_context("set_self",context,&returned);
                    // 完整驗證後才提交，失敗時不能改變暫存器或消耗 syscall 框架。
                    GuestState restored;
                    try{restored=thread_context::restore(returned,mode,context);}catch(const HostCallFault&){return fail(50);}
                    restored.reg(Gpr::Rax)=native?0:1;
                    const bool instrumented=syscall && thread.system_calls.back().instrumented;
                    if(syscall){auto bridge=state;call.return_to(bridge,0);(void)finish_system_call(bridge,memory);}
                    if(native){thread.last_native_status=0;last_error_=saved_error;}
                    state=restored;if(instrumented)enter_process_instrumentation(state);
                    notify_concurrency_changed();return std::nullopt;
                }
                if(!thread.suspended)return fail(87);
                if((flags&1U) && thread.status==ThreadStatus::Waiting)return fail(170);
                trace_context("set",context,&thread.context);
                try{thread.context=thread_context::restore(thread.context,mode,context);}catch(const HostCallFault&){return fail(50);}value=1;
            } else if(suspend) {
                if(thread.suspended>=127)return fail(156);value=thread.suspended++;
                if(id==threads_.current){(void)finish(value);schedule(state,memory);return std::nullopt;}
            } else {value=thread.suspended;if(thread.suspended)--thread.suspended;}
            if(!getter)notify_concurrency_changed();
        } else {
            if(!runtime_.network.external_io)throw HostCallFault("比較模式不允許跨程序執行緒 control");
            const auto operation=getter?1U:setter?4U:suspend?(wow64?5U:2U):3U;
            if(const auto debug=debug_thread_control(memory,pid,birth,remote_tid,operation,mode,flags,value,context)){if(*debug)return fail(*debug);}
            else if(const auto error=transfer_thread_control(memory,pid,operation,mode,flags,value,context,birth,remote_tid))return fail(error);
        }
        if(getter){thread_context::write_selected(memory,call(1),mode,context);value=1;}
        return finish(value);
    } catch(const MemoryFault&){return fail(998);}
      catch(const std::bad_alloc&){return fail(8);}
      catch(const std::invalid_argument&){return fail(87);}
}
}
