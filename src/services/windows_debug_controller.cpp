#include "x64arm/windows_services.hpp"
#include "x64arm/process_debugger.hpp"
#include "x64arm/thread_context.hpp"
#include "x64arm/windows_security_attributes.hpp"
#include "windows_debug_state.hpp"
#include <chrono>
#include <system_error>
#include <thread>

namespace x64arm {
namespace {
void append(std::vector<std::uint8_t>& bytes,std::uint64_t value){for(unsigned i=0;i<8;++i)bytes.push_back(static_cast<std::uint8_t>(value>>(i*8)));}
std::uint64_t word(std::span<const std::uint8_t> bytes,std::size_t offset=0){
    if(offset>bytes.size() || bytes.size()-offset<8)throw debugger::Error{13};std::uint64_t value=0;
    for(unsigned i=0;i<8;++i)value|=std::uint64_t{bytes[offset+i]}<<(i*8);return value;
}
// DEBUG_READ_EVENT 1、DEBUG_PROCESS_ASSIGN 2、DEBUG_SET_INFORMATION 4、DEBUG_QUERY_INFORMATION 8。
constexpr std::uint32_t debug_all_access=0x1f000fU;
std::uint32_t debug_status(std::uint32_t error){
    switch(error){case 0:return 0;case 5:return 0xc0000022U;case 6:return 0xc0000008U;case 8:return 0xc0000017U;case 13:return 0xc0000001U;
    case 50:return 0xc00000bbU;case 121:return 0x102U;case 998:return 0xc0000005U;case 1460:return 0xc00000b5U;default:return 0xc000000dU;}
}
}
std::uint32_t WindowsServices::debugger_request(GuestMemory& memory,std::uint32_t pid,std::uint32_t kind,std::uint64_t a,std::uint64_t b,std::vector<std::uint8_t>& data){
    if(!runtime_.network.external_io)throw HostCallFault("比較模式不允許跨程序偵錯");
    if(!debug_memory_ || debug_memory_->owner!=this)return 50;
    auto& channel=*debug_memory_;const auto found=channel.controllers.find(pid);if(found==channel.controllers.end())return 87;
    auto& controller=found->second;if(controller.disconnected || channel.next==UINT64_MAX)return controller.disconnected?87U:8U;
    const auto peer=controller.peer;
    if(channel.active.contains(peer.connection))return 170;
    debugger::Frame request;request.kind=kind;request.sequence=channel.next++;
    for(auto value:{peer.birth,controller.owner,a,b})append(request.payload,value);
    request.payload.insert(request.payload.end(),data.begin(),data.end());
    struct Active {DebugMemoryState& channel;std::uint64_t peer;~Active(){channel.active.erase(peer);channel.disconnected.erase(peer);std::erase_if(channel.replies,[&](const auto& item){return item.first.first==peer;});}} active{channel,peer.connection};
    channel.active.emplace(peer.connection,request.sequence);
    try {
        channel.transport.send(peer,request);const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        for(;;){
            poll_handle_transfers(memory,true);poll_debug_memory(memory,1);
            const auto identity=process_debugger::query(pid);
            if(identity.error || identity.exited || identity.identity!=peer.birth || channel.disconnected.contains(peer.connection)){controller.disconnected=true;return 87;}
            const auto reply=channel.replies.find({peer.connection,request.sequence});
            if(reply!=channel.replies.end()){
                if(reply->second.kind!=kind || reply->second.flags!=1 || (reply->second.error && !reply->second.payload.empty()))return 13;
                if(reply->second.error)return reply->second.error;
                data=std::move(reply->second.payload);return 0;
            }
            if(std::chrono::steady_clock::now()>=deadline)return 1460;
        }
    }catch(const std::system_error&){controller.disconnected=true;return 87;}
     catch(const std::invalid_argument&){controller.disconnected=true;return 13;}
}
std::optional<std::uint32_t> WindowsServices::debug_thread_control(GuestMemory& memory,std::uint32_t pid,std::uint64_t birth,std::uint32_t tid,std::uint32_t operation,ExecutionMode mode,std::uint32_t flags,std::uint32_t& value,std::vector<std::uint8_t>& bytes){
    if(!debug_memory_ || debug_memory_->owner!=this)return {};
    const auto found=debug_memory_->controllers.find(pid);if(found==debug_memory_->controllers.end())return {};
    if(found->second.peer.birth!=birth)return 87;
    const auto kind=operation==1?0x306U:operation==4?0x307U:operation==2 || operation==5?0x309U:operation==3?0x30aU:0U;
    if(!kind)return 87;
    const auto spec=operation==1 || operation==4?((std::uint64_t{mode==ExecutionMode::X86?32U:64U}<<32)|flags):0;
    if(const auto error=debugger_request(memory,pid,kind,tid,spec,bytes))return error;
    const auto expected=operation==1?thread_context::size(mode):operation==4?0U:8U;
    if(bytes.size()!=expected)return 13;
    if(operation==2 || operation==3 || operation==5){value=static_cast<std::uint32_t>(word(bytes));bytes.clear();}
    else value=1;
    return 0;
}
bool WindowsServices::finish_debug_wait(GuestState& state,GuestMemory& memory,std::uint64_t waiter,std::uint64_t deadline,std::uint64_t native_object,bool dbgui){
    // NtWaitForDebugEvent(handle, alertable, timeout, DBGUI_WAIT_STATE_CHANGE*)／DbgUiWaitStateChange(state, timeout) 回 NTSTATUS；
    // WaitForDebugEvent(DEBUG_EVENT*, ms) 回 BOOL。
    const bool native=native_object!=0;
    const WindowsCall call(state,memory,native && !dbgui?4:2);const auto output=call(native && !dbgui?3:0);
    const auto fail=[&](std::uint32_t error){
        if(native){call.return_to(state,debug_status(error));return true;}
        if(waiter==threads_.current)last_error_=error;
        if(const auto thread=threads_.items.find(waiter);thread!=threads_.items.end())memory.store(GuestAddress{thread->second.teb+(x86_?0x34:0x68)},32,error);
        call.return_to(state,0);return true;
    };
    if(native && !debug_object_records_.contains(native_object)){call.return_to(state,0xc0000354U);return true;} // STATUS_DEBUGGER_INACTIVE
    if(!output)return fail(native?998:87);
    // Win32 介面使用呼叫執行緒 TEB 的 debug object（DbgUiConnectToDbg 建立）。
    std::uint64_t owner=native_object;
    if(!native){std::uint32_t ignored{};owner=debug_object_identity(thread_debug_handle(memory,waiter),0,ignored);if(!owner)return fail(87);}
    const auto timed_out=[&]{if(runtime_.clock_ticks<deadline)return false;call.return_to(state,0x102U);return true;};
    if(!debug_memory_ || debug_memory_->owner!=this){
        if(!native)return fail(87);
        try{memory.check(GuestAddress{output},x86_?96:184,Access::Write);}catch(const MemoryFault&){return fail(998);}
        return timed_out();
    }
    bool owned=false;
    try {
        memory.check(GuestAddress{output},native?(x86_?96:184):(x86_?96:176),Access::Write);
        for(auto& [pid,controller]:debug_memory_->controllers){
            if(controller.owner!=owner)continue;owned=true;
            if(debug_memory_->unicode_owners.contains(owner) && !controller.unicode){
                std::vector<std::uint8_t> reply;const auto error=debugger_request(memory,pid,0x30b,0,0,reply);
                if(error || !reply.empty())return fail(error?error:13U);
                controller.unicode=true;controller.offered.reset();
            }
            if(controller.delivered)continue;
            if(!controller.offered){
                std::vector<std::uint8_t> reply;const auto error=debugger_request(memory,pid,0x302,0,0,reply);
                if(error==121)continue;if(error)return fail(error);if(reply.size()!=184)return fail(13);
                debugger::Envelope envelope{word(reply),controller.peer.birth,debugger::decode(std::span<const std::uint8_t>(reply).subspan(8),ExecutionMode::X64)};
                if(!envelope.sequence || envelope.event.pid!=pid)return fail(13);
                controller.offered=std::move(envelope);
            }
            auto event=controller.offered->event;
            const auto thread_handle=[&](){
                const auto existing=controller.thread_handles.find(event.tid);if(existing!=controller.thread_handles.end())return existing->second;
                const auto handle=make_debug_handle(pid,controller.peer.birth,event.tid);if(!handle)throw debugger::Error{last_error_};
                try{controller.thread_handles.emplace(event.tid,handle);}catch(...){close_process(handle);throw;}return handle;
            };
            if(auto* created=std::get_if<debugger::CreateProcess>(&event.payload)){
                if(!controller.process_handle)controller.process_handle=make_debug_handle(pid,controller.peer.birth,0);
                if(!controller.process_handle)return fail(last_error_);created->process=controller.process_handle;created->thread=thread_handle();created->file=0;
                controller.thread_tebs[created->thread]=created->teb;
            }else if(auto* created_thread=std::get_if<debugger::CreateThread>(&event.payload)){
                created_thread->thread=thread_handle();controller.thread_tebs[created_thread->thread]=created_thread->teb;
            }else if(auto* loaded=std::get_if<debugger::LoadDll>(&event.payload))loaded->file=0;
            event.tid=remote_thread_identifier(pid,controller.peer.birth,event.tid);
            const auto mode=x86_?ExecutionMode::X86:ExecutionMode::X64;
            const auto encoded=native?debugger::encode_state_change(event,mode):debugger::encode(event,mode);
            std::vector<std::uint8_t> previous(encoded.size());memory.read(GuestAddress{output},previous);
            memory.write(GuestAddress{output},encoded);
            std::vector<std::uint8_t> reply;const auto error=debugger_request(memory,pid,0x303,controller.offered->sequence,0,reply);
            if(error || !reply.empty()){memory.write(GuestAddress{output},previous);return fail(error?error:13U);}
            controller.delivered=std::move(controller.offered);controller.offered.reset();call.return_to(state,native?0U:1U);return true;
        }
        // NtWaitForDebugEvent 在沒有附加程序時照常等待到期限；Win32 介面沿用既有 ERROR_INVALID_PARAMETER／ERROR_SEM_TIMEOUT。
        if(native)return timed_out();
        if(!owned)return fail(87);
        if(runtime_.clock_ticks>=deadline)return fail(121);
        return false;
    }catch(const MemoryFault&){return fail(998);}catch(const debugger::Error& error){return fail(error.code);}catch(const std::bad_alloc&){return fail(8);}
}
std::optional<std::uint32_t> WindowsServices::invoke_debugger(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall call(state,memory,service);const auto symbol=service.symbol;
    const auto fail=[&](std::uint32_t error){last_error_=error;call.return_to(state,0);return std::optional<std::uint32_t>{};};
    if(symbol=="DebugBreakProcess" || symbol=="DbgUiIssueRemoteBreakin"){
        // 與 Windows 相同：在目標程序以 ntdll!DbgUiRemoteBreakin 建立執行緒（預設堆疊），由它引發 EXCEPTION_BREAKPOINT 通知偵錯器；
        // 沒有偵錯器時中斷點照一般例外流程處理。入口由目標程序自行解析（跨程序時以建立請求的旗標要求）。
        // Win32 版回傳 BOOL 並關閉執行緒控制代碼；ntdll 版回傳 NTSTATUS、不改 last error。
        const bool native=symbol=="DbgUiIssueRemoteBreakin";const auto process=call(0);
        const auto status=[](std::uint32_t error){return error==5?0xc0000022U:error==6?0xc0000008U:error==8?0xc0000017U:error==50?0xc00000bbU:0xc000000dU;};
        const auto failed=[&](std::uint32_t error){if(native){call.return_to(state,status(error));return std::optional<std::uint32_t>{};}return fail(error);};
        if(!process_handle_pid(process,0x43a))return failed(process_object_type(process)==u"Process"?5U:6U);
        try{
            // 執行緒物件沿用預設安全描述元（與 lpThreadAttributes 為 NULL 的 CreateRemoteThread 相同）。
            const auto security=synchronization_descriptor(memory,0);
            GuestThreadBootstrap bootstrap;bootstrap.security_descriptor=security.bytes;bootstrap.inherit=security.inherit;
            if(current_process_handle(process)){
                const auto handle=create_guest_thread(state,memory,resolve("ntdll.dll","DbgUiRemoteBreakin").value,0,thread_stack_reservation(0,false),0,&bootstrap);
                if(!handle)return failed(last_error_?last_error_:8U);
                (void)close_process(handle);runtime_.handle_flags.erase(handle);
                call.return_to(state,native?0U:1U);return std::nullopt;
            }
            if(!runtime_.network.external_io)throw HostCallFault("比較模式不允許跨程序偵錯 API");
            RemoteThreadOutputs outputs;outputs.arguments=service.arguments;outputs.native=native;outputs.boolean=!native;outputs.break_in=true;outputs.default_stack=true;
            if(const auto error=begin_remote_thread_creation(memory,process,0x43a,0,0,0,bootstrap,std::move(outputs)))return failed(error);
            schedule(state,memory);return std::nullopt;
        }catch(const SecurityDescriptorError& error){return failed(error.code);}
         catch(const std::bad_alloc&){return failed(8);}catch(const MemoryFault&){return failed(87);}
    }
    // ---- NT debug object 家族（DbgUi* 以呼叫執行緒 TEB DbgSsReserved[1] 的 debug object 轉呼叫 Nt*）----
    const auto status_return=[&](std::uint32_t status){call.return_to(state,status);return std::optional<std::uint32_t>{};};
    const auto teb_slot=[&](std::uint64_t thread)->std::uint64_t{
        const auto found=threads_.items.find(thread);if(found==threads_.items.end() || !found->second.teb)throw debugger::Error{87};
        return found->second.teb+(x86_?0xf24U:0x16a8U);
    };
    const auto connect=[&]{
        if(thread_debug_handle(memory,threads_.current))return;
        // 與 Windows 相同：DEBUG_ALL_ACCESS、DEBUG_KILL_ON_CLOSE，預設安全描述元。
        const auto handle=create_debug_object(true,debug_all_access,synchronization_descriptor(memory,0,false).bytes);
        memory.store(GuestAddress{teb_slot(threads_.current)},x86_?32:64,handle);
    };
    if(symbol=="DbgUiGetThreadDebugObject"){call.return_to(state,thread_debug_handle(memory,threads_.current));return std::nullopt;}
    if(symbol=="DbgUiSetThreadDebugObject"){
        try{memory.store(GuestAddress{teb_slot(threads_.current)},x86_?32:64,call(0));}catch(const debugger::Error&){}
        call.return_to(state,0);return std::nullopt;
    }
    if(symbol=="DbgUiConnectToDbg"){
        try{connect();return status_return(0);}
        catch(const SecurityDescriptorError& error){return status_return(debug_status(error.code));}
        catch(const std::bad_alloc&){return status_return(0xc0000017U);}catch(const debugger::Error& error){return status_return(debug_status(error.code));}
    }
    if(symbol=="DbgUiConvertStateChangeStructure" || symbol=="DbgUiConvertStateChangeStructureEx"){
        // DBGUI_WAIT_STATE_CHANGE → DEBUG_EVENT。Ex 版另把 DBG_PRINTEXCEPTION_WIDE_C 轉成 Unicode 除錯字串（WaitForDebugEventEx）。
        const bool extended=symbol.ends_with("Ex");const unsigned unit=x86_?4U:8U;const std::size_t info=x86_?12:24,base=x86_?12:16;
        try{
            const auto in=[&](std::size_t at,unsigned bits){return memory.load(GuestAddress{call(0)+at},static_cast<std::uint8_t>(bits));};
            const auto pointer_in=[&](std::size_t at){return in(info+at,unit*8);};
            const auto value_in=[&](std::size_t at){return static_cast<std::uint32_t>(in(info+at,32));};
            std::vector<std::uint8_t> bytes(x86_?96:176);
            const auto put=[&](std::size_t at,unsigned count,std::uint64_t value){for(unsigned i=0;i<count;++i)bytes.at(at+i)=static_cast<std::uint8_t>(value>>(i*8));};
            const auto pointer=[&](std::size_t at,std::uint64_t value){put(base+at,unit,value);};
            const auto value=[&](std::size_t at,std::uint32_t number){put(base+at,4,number);};
            // lpThreadLocalBase：Windows 以 NtQueryInformationThread 取 TEB，查不到時為 NULL。
            const auto teb=[&](std::uint64_t handle)->std::uint64_t{
                if(debug_memory_ && debug_memory_->owner==this)
                    for(const auto& [pid,controller]:debug_memory_->controllers){(void)pid;if(const auto found=controller.thread_tebs.find(handle);found!=controller.thread_tebs.end())return found->second;}
                if(const auto id=thread_id(handle);id)if(const auto found=threads_.items.find(id);found!=threads_.items.end())return found->second.teb;
                return 0;
            };
            put(4,4,in(unit,32));put(8,4,in(unit*2,32));
            switch(static_cast<std::uint32_t>(in(0,32))){
            case 2:{const auto thread=pointer_in(0);put(0,4,2);pointer(0,thread);pointer(unit,teb(thread));pointer(unit*2,pointer_in(unit*2));break;}
            case 3:{const auto thread=pointer_in(unit);put(0,4,3);pointer(0,pointer_in(unit*3));pointer(unit,pointer_in(0));pointer(unit*2,thread);pointer(unit*3,pointer_in(unit*4));
                value(unit*4,value_in(unit*5));value(unit*4+4,value_in(unit*5+4));pointer(unit*4+8,teb(thread));pointer(unit*5+8,pointer_in(unit*6+8));pointer(unit*6+8,0);put(base+unit*7+8,2,1);break;}
            case 4:case 5:put(0,4,in(0,32));value(0,value_in(0));break;
            case 6:case 7:case 8:{
                const auto code=value_in(0);const auto parameter=[&](unsigned n){return pointer_in((x86_?20U:32U)+n*unit);};
                if(code==0x40010006U || (extended && code==0x4001000AU)){put(0,4,8);pointer(0,parameter(1));put(base+unit,2,code==0x4001000AU);put(base+unit+2,2,parameter(0));}
                else if(code==0x40010007U){put(0,4,9);value(0,static_cast<std::uint32_t>(parameter(0)));value(4,static_cast<std::uint32_t>(parameter(1)));}
                else{
                    put(0,4,1);const std::size_t record=x86_?80:152;std::vector<std::uint8_t> raw(record+4);memory.read(GuestAddress{call(0)+info},raw);
                    std::copy(raw.begin(),raw.end(),bytes.begin()+static_cast<std::ptrdiff_t>(base));
                }
                break;}
            case 9:put(0,4,6);pointer(0,pointer_in(0));pointer(unit,pointer_in(unit));value(unit*2,value_in(unit*2));value(unit*2+4,value_in(unit*2+4));pointer(unit*2+8,pointer_in(unit*2+8));put(base+unit*3+8,2,1);break;
            case 10:put(0,4,7);pointer(0,pointer_in(0));break;
            default:return status_return(0xc0000001U);
            }
            memory.write(GuestAddress{call(1)},bytes);return status_return(0);
        }catch(const MemoryFault&){return status_return(0xc0000005U);}
    }
    const bool nt_api=symbol.starts_with("Nt") || symbol.starts_with("Zw");
    const auto nt_name=nt_api?symbol.substr(2):std::string_view{};
    const bool dbgui=symbol=="DbgUiWaitStateChange" || symbol=="DbgUiContinue" || symbol=="DbgUiStopDebugging" || symbol=="DbgUiDebugActiveProcess";
    if(nt_api || dbgui){
        // NtXxx(object, …)；DbgUiXxx 由 TEB 取得 debug object，引數往前移一格。
        std::uint64_t object_handle{};
        try{object_handle=dbgui?thread_debug_handle(memory,threads_.current):call(nt_name=="DebugActiveProcess" || nt_name=="RemoveProcessDebug"?1:0);}
        catch(const MemoryFault&){return status_return(0xc0000005U);}
        // NtDebugContinue(object, client, status)／DbgUiContinue(client, status)。
        const auto continue_arg=[&](unsigned n){return call(dbgui?n-1:n);};
        const bool wait=nt_name=="WaitForDebugEvent" || symbol=="DbgUiWaitStateChange";
        const bool resume=nt_name=="DebugContinue" || symbol=="DbgUiContinue";
        const bool attach=nt_name=="DebugActiveProcess" || symbol=="DbgUiDebugActiveProcess";
        const bool remove=nt_name=="RemoveProcessDebug" || symbol=="DbgUiStopDebugging";
        // DEBUG_READ_EVENT：等待／繼續；DEBUG_PROCESS_ASSIGN：附加／解除。
        std::uint32_t status{};const auto object=debug_object_identity(object_handle,wait || resume?1U:2U,status);
        if(!object)return status_return(status);
        if(wait){
            // NtWaitForDebugEvent(handle, alertable, timeout, state)；DbgUiWaitStateChange(state, timeout) 一律可警示。
            auto& thread=threads_.items.at(threads_.current);
            const bool alertable=dbgui || static_cast<std::uint8_t>(call(1))!=0;
            if(alertable && !thread.apcs.empty()){thread.wait={};if(dispatch_user_apc(state,memory,0xc0))return std::nullopt;}
            std::uint64_t deadline=UINT64_MAX;
            try{
                const auto timeout=dbgui?call(1):call(2);
                if(timeout){
                    const auto value=static_cast<std::int64_t>(memory.load(GuestAddress{timeout},64));
                    if(value!=INT64_MIN){
                        const auto now=runtime_.system_filetime();
                        const auto ticks=value<0?static_cast<std::uint64_t>(-value):static_cast<std::uint64_t>(value)>now?static_cast<std::uint64_t>(value)-now:0;
                        deadline=ticks>UINT64_MAX-runtime_.clock_ticks?UINT64_MAX:runtime_.clock_ticks+ticks;
                    }
                }
            }catch(const MemoryFault&){return status_return(0xc0000005U);}
            if(finish_debug_wait(state,memory,threads_.current,deadline,object,dbgui))return std::nullopt;
            // handles＝{debug object 身分, DbgUi 版}：排程器以此重建 NT 介面的輸出位置。
            thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::DebugEvent;thread.wait.deadline=deadline;
            thread.wait.handles={object,dbgui?1U:0U};thread.wait.alertable=alertable;
            schedule(state,memory);return std::nullopt;
        }
        if(!runtime_.network.external_io)throw HostCallFault("比較模式不允許跨程序偵錯 API");
        if(!debug_memory_ || debug_memory_->owner!=this)return status_return(0xc00000bbU);
        auto& channel=*debug_memory_;
        try{
            if(attach || remove){
                // PROCESS_SUSPEND_RESUME；不能偵錯自己。
                const auto process=call(0);
                if(current_process_handle(process))return status_return(0xc0000022U);
                const auto pid=process_handle_pid(process,0x800);
                if(!pid)return status_return(process_object_type(process)==u"Process"?0xc0000022U:object_type(process).empty()?0xc0000008U:0xc0000024U);
                if(attach){
                    if(channel.controllers.contains(pid))return status_return(0xc0000048U); // STATUS_PORT_ALREADY_SET
                    const auto error=attach_debug_controller(memory,pid,object,debug_object_records_.at(object).kill_on_close,symbol=="DbgUiDebugActiveProcess");
                    return status_return(error==5?0xc0000048U:debug_status(error));
                }
                const auto found=channel.controllers.find(pid);
                if(found==channel.controllers.end() || found->second.owner!=object)return status_return(0xc0000353U); // STATUS_PORT_NOT_SET
                std::vector<std::uint8_t> reply;if(const auto error=debugger_request(memory,pid,0x305,0,0,reply))return status_return(debug_status(error));
                if(!reply.empty())return status_return(0xc0000001U);
                release_debug_controllers(memory,object,pid);return status_return(0);
            }
            // NtDebugContinue(handle, CLIENT_ID*, status)：只接受 Windows 定義的繼續狀態。
            const auto client=continue_arg(1);const auto continue_status=static_cast<std::uint32_t>(continue_arg(2));
            const unsigned unit=x86_?4U:8U;
            const auto width=static_cast<std::uint8_t>(unit*8);
            const auto pid=static_cast<std::uint32_t>(memory.load(GuestAddress{client},width)),tid=static_cast<std::uint32_t>(memory.load(GuestAddress{client+unit},width));
            if(continue_status!=0x10001U && continue_status!=0x10002U && continue_status!=0x80010001U && continue_status!=0x40010001U &&
               continue_status!=0x40010003U && continue_status!=0x40010004U)return status_return(0xc000000dU);
            const auto found=channel.controllers.find(pid);
            if(found==channel.controllers.end() || found->second.owner!=object)return status_return(0xc000000dU);
            const auto error=continue_debug_controller(memory,pid,tid,continue_status);
            return status_return(debug_status(error));
        }catch(const MemoryFault&){return status_return(0xc0000005U);}
         catch(const debugger::Error& error){return status_return(debug_status(error.code));}
         catch(const std::system_error&){return status_return(0xc000000dU);}catch(const std::bad_alloc&){return status_return(0xc0000017U);}
         catch(const std::invalid_argument&){return status_return(0xc000000dU);}
    }
    // ---- Win32 偵錯 API：以呼叫執行緒 TEB 的 debug object 為控制者 ----
    std::uint32_t ignored_status{};
    const auto own_object=[&]{return debug_object_identity(thread_debug_handle(memory,threads_.current),0,ignored_status);};
    if(symbol=="DebugSetProcessKillOnExit"){
        // 設定呼叫執行緒 debug object 的 DEBUG_KILL_ON_CLOSE；沒有 debug object 時與 Windows 相同回 ERROR_INVALID_HANDLE。
        // 已附加的被偵錯程序立即更新，之後附加的沿用同一設定。
        const auto object=own_object();if(!object)return fail(6);
        const bool kill=static_cast<std::uint32_t>(call(0))!=0;
        if(const auto error=set_debug_kill_on_close(memory,object,kill))return fail(error);
        call.return_to(state,1);return std::nullopt;
    }
    if(!runtime_.network.external_io)throw HostCallFault("比較模式不允許跨程序偵錯 API");
    if(!debug_memory_ || debug_memory_->owner!=this)return fail(50);
    auto& channel=*debug_memory_;
    if(symbol=="WaitForDebugEvent" || symbol=="WaitForDebugEventEx"){
        const auto object=own_object();
        if(symbol=="WaitForDebugEventEx" && object)channel.unicode_owners.insert(object);
        const auto duration=static_cast<std::uint32_t>(call(1));
        const auto deadline=duration==UINT32_MAX?UINT64_MAX:runtime_.clock_ticks+std::uint64_t{duration}*10000;
        if(finish_debug_wait(state,memory,threads_.current,deadline))return std::nullopt;
        auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::DebugEvent;thread.wait.deadline=deadline;
        schedule(state,memory);return std::nullopt;
    }
    const auto pid=static_cast<std::uint32_t>(call(0));
    if(!pid || pid==process_id())return fail(87);
    try {
        if(symbol=="DebugActiveProcess"){
            if(channel.controllers.contains(pid))return fail(5);
            // 與 Windows 相同：DbgUiConnectToDbg 先建立呼叫執行緒的 debug object（附加失敗也保留），再 DbgUiDebugActiveProcess。
            connect();const auto object=own_object();if(!object)return fail(6);
            if(const auto error=attach_debug_controller(memory,pid,object,debug_object_records_.at(object).kill_on_close,true))return fail(error);
            call.return_to(state,1);return std::nullopt;
        }
        const auto found=channel.controllers.find(pid);if(found==channel.controllers.end())return fail(87);
        if(found->second.owner!=own_object())return fail(5);
        if(symbol=="DebugActiveProcessStop"){
            std::vector<std::uint8_t> reply;if(const auto error=debugger_request(memory,pid,0x305,0,0,reply))return fail(error);if(!reply.empty())return fail(13);
            release_debug_controllers(memory,found->second.owner,pid);call.return_to(state,1);return std::nullopt;
        }
        const auto tid=static_cast<std::uint32_t>(call(1)),status=static_cast<std::uint32_t>(call(2));
        if(status!=debugger::handled && status!=debugger::not_handled && status!=debugger::reply_later)return fail(87);
        if(const auto error=continue_debug_controller(memory,pid,tid,status))return fail(error);
        call.return_to(state,1);return std::nullopt;
    }catch(const debugger::Error& error){return fail(error.code);}catch(const std::system_error&){return fail(87);}catch(const std::bad_alloc&){return fail(8);}catch(const std::invalid_argument&){return fail(87);}
     catch(const SecurityDescriptorError& error){return fail(error.code);}
}
// 附加 pid，控制者為 debug object 身分 owner。break_in：DbgUiDebugActiveProcess／DebugActiveProcess 的初始中斷；NtDebugActiveProcess 不中斷。
std::uint32_t WindowsServices::attach_debug_controller(GuestMemory& memory,std::uint32_t pid,std::uint64_t owner,bool kill,bool break_in){
    auto& channel=*debug_memory_;
    if(channel.controllers.contains(pid))return 5;if(channel.controllers.size()>=64)return 8;
    const auto identity=process_debugger::query(pid);if(identity.error || identity.exited || !identity.identity)return 87;
    DebugControllerState controller;controller.peer=channel.transport.connect(pid,identity.identity);controller.owner=owner;
    const auto peer=controller.peer;
    try{channel.controllers.emplace(pid,std::move(controller));}catch(...){channel.transport.close(peer);throw;}
    const auto rollback=[&](std::uint32_t error){channel.controllers.erase(pid);channel.transport.close(peer);return error;};
    std::vector<std::uint8_t> reply;auto error=debugger_request(memory,pid,0x308,0,0,reply);
    if(error)return rollback(error);if(reply.size()!=8 || (word(reply)!=32 && word(reply)!=64))return rollback(13);
    if(x86_ && word(reply)==64)return rollback(50);
    const auto flags=(kill?0U:1U)|(break_in?0U:2U);
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    do{reply.clear();error=debugger_request(memory,pid,0x301,flags,0,reply);if(error!=170)break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}while(std::chrono::steady_clock::now()<deadline);
    if(error || !reply.empty())return rollback(error?error:13U);
    return 0;
}
// 交付中事件的繼續：DBG_CONTINUE／DBG_EXCEPTION_HANDLED 視為已處理；DBG_EXCEPTION_NOT_HANDLED 交回例外分派。
std::uint32_t WindowsServices::continue_debug_controller(GuestMemory& memory,std::uint32_t pid,std::uint32_t tid,std::uint32_t status){
    auto& channel=*debug_memory_;const auto found=channel.controllers.find(pid);if(found==channel.controllers.end())return 87;auto& controller=found->second;
    if(!controller.delivered || remote_thread_identifier(pid,controller.peer.birth,controller.delivered->event.tid)!=tid)return 87;
    // DBG_TERMINATE_THREAD／PROCESS 原樣傳給目標端（事件視為已處理後以該狀態碼強制結束）。
    const auto disposition=status==0x80010001U?debugger::not_handled:status==debugger::reply_later || status==0x40010003U || status==0x40010004U?status:debugger::handled;
    const auto internal_tid=controller.delivered->event.tid;
    std::vector<std::uint8_t> reply;if(const auto error=debugger_request(memory,pid,0x304,controller.delivered->sequence,(std::uint64_t{internal_tid}<<32)|disposition,reply))return error;if(!reply.empty())return 13;
    const auto close_handle=[&](std::uint64_t handle){if(handle){(void)close_process(handle);runtime_.handle_flags.erase(handle);}};
    if(const auto* exited=std::get_if<debugger::ExitProcess>(&controller.delivered->event.payload)){
        finish_debug_handles(pid,controller.peer.birth,0,exited->code);release_debug_controllers(memory,controller.owner,pid);return 0;
    }
    if(const auto* exited_thread=std::get_if<debugger::ExitThread>(&controller.delivered->event.payload)){
        finish_debug_handles(pid,controller.peer.birth,internal_tid,exited_thread->code);
        if(const auto handle=controller.thread_handles.find(internal_tid);handle!=controller.thread_handles.end()){controller.thread_tebs.erase(handle->second);close_handle(handle->second);controller.thread_handles.erase(handle);}
    }
    controller.delivered.reset();
    return 0;
}
// 更新 debug object 的 KillOnClose 並同步到已附加的被偵錯程序。
std::uint32_t WindowsServices::set_debug_kill_on_close(GuestMemory& memory,std::uint64_t object,bool kill){
    if(debug_memory_ && debug_memory_->owner==this)
        for(auto& [pid,controller]:debug_memory_->controllers){
            if(controller.owner!=object || controller.disconnected)continue;
            std::vector<std::uint8_t> reply;
            if(const auto error=debugger_request(memory,pid,0x30c,kill?1U:0U,0,reply))return error;
            if(!reply.empty())return 13;
        }
    debug_object_records_.at(object).kill_on_close=kill;return 0;
}
std::uint64_t WindowsServices::create_debug_object(bool kill_on_close,std::uint32_t access,std::vector<std::uint8_t> descriptor){
    const auto handle=runtime_.allocate_wait_handle();
    if(handle>UINT32_MAX)throw debugger::Error{8};
    debug_object_records_.emplace(handle,DebugObjectRecord{kill_on_close,std::move(descriptor)});
    debug_object_handles_.emplace(handle,std::pair{handle,access});
    return handle;
}
std::uint64_t WindowsServices::thread_debug_handle(GuestMemory& memory,std::uint64_t thread){
    const auto found=threads_.items.find(thread);if(found==threads_.items.end() || !found->second.teb)return 0;
    return memory.load(GuestAddress{found->second.teb+(x86_?0xf24U:0x16a8U)},x86_?32:64);
}
std::uint64_t WindowsServices::debug_object_identity(std::uint64_t handle,std::uint32_t required,std::uint32_t& status)const{
    const auto found=debug_object_handles_.find(handle);
    if(found==debug_object_handles_.end()){status=object_type(handle).empty()?0xc0000008U:0xc0000024U;return 0;}
    if((found->second.second&required)!=required){status=0xc0000022U;return 0;}
    status=0;return found->second.first;
}
// 解除 object 控制的偵錯連線（只限 pid 時解除該程序）：關閉控制程序端的程序／執行緒 handle 與 transport；
// 目標端依附加時的 KillOnClose 決定結束或繼續執行。
void WindowsServices::release_debug_controllers(GuestMemory&,std::uint64_t object,std::optional<std::uint32_t> pid){
    if(!debug_memory_ || debug_memory_->owner!=this)return;
    auto& channel=*debug_memory_;
    const auto close_handle=[&](std::uint64_t handle){if(handle){(void)close_process(handle);runtime_.handle_flags.erase(handle);}};
    for(auto at=channel.controllers.begin();at!=channel.controllers.end();){
        if(at->second.owner!=object || (pid && at->first!=*pid)){++at;continue;}
        for(const auto& [tid,handle]:at->second.thread_handles){(void)tid;close_handle(handle);}
        close_handle(at->second.process_handle);
        const auto peer=at->second.peer;at=channel.controllers.erase(at);
        try{channel.transport.close(peer);}catch(const std::system_error&){}
    }
    if(!pid)channel.unicode_owners.erase(object);
}
bool WindowsServices::close_debug_object(GuestMemory& memory,std::uint64_t handle){
    const auto found=debug_object_handles_.find(handle);if(found==debug_object_handles_.end())return false;
    const auto object=found->second.first;debug_object_handles_.erase(found);
    // 最後一個 handle 關閉：解除所有附加程序（KillOnClose 由目標端套用），等待中的 NtWaitForDebugEvent 得到 STATUS_DEBUGGER_INACTIVE。
    if(std::none_of(debug_object_handles_.begin(),debug_object_handles_.end(),[&](const auto& item){return item.second.first==object;})){
        release_debug_controllers(memory,object);debug_object_records_.erase(object);
    }
    return true;
}
std::uint64_t WindowsServices::open_process_debug_object(std::uint32_t pid){
    if(!pid || !debug_memory_ || debug_memory_->owner!=this)return 0;
    const auto found=debug_memory_->controllers.find(pid);
    if(found==debug_memory_->controllers.end() || found->second.disconnected || !debug_object_records_.contains(found->second.owner))return 0;
    const auto handle=runtime_.allocate_wait_handle();
    debug_object_handles_.emplace(handle,std::pair{found->second.owner,debug_all_access});return handle;
}
}
