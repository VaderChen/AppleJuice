#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "guest_counted_string.hpp"
#include "service_callback_task.hpp"
#include <bit>
#include <algorithm>

namespace x64arm {
std::span<const WindowsServiceDescriptor> hook_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
        {"win32u.dll","NtUserSetWinEventHook",8},
        {"win32u.dll","NtUserSetWindowsHookEx",6,0,0,0x2c},
        {"win32u.dll","NtUserCallNextHookEx",4,0,0,0x9},
        {"user32.dll","NotifyWinEvent",4},{"user32.dll","SetWinEventHook",7},{"user32.dll","UnhookWinEvent",1},{"user32.dll","IsWinEventHookInstalled",1},
        {"user32.dll","SetWindowsHookExA",4},{"user32.dll","SetWindowsHookExW",4},
        {"user32.dll","UnhookWindowsHookEx",1},{"user32.dll","CallNextHookEx",4},
        {"user32.dll","CallMsgFilterA",2},{"user32.dll","CallMsgFilterW",2}
    };
    return table;
}
bool WindowsServices::enter_gui_hook(GuestState& state,GuestMemory& memory,GuiHookFrame frame,
                                    std::int32_t code,std::uint64_t wparam,std::uint64_t lparam) {
    // 快照保留鏈的順序；callback 途中解除的 hook 不可再執行。
    while(frame.index<frame.handles.size() && !gui_.hooks.contains(frame.handles[frame.index]))++frame.index;
    if(frame.index==frame.handles.size())return false;
    const auto& hook=gui_.hooks.at(frame.handles[frame.index]);const auto procedure=hook.procedure;
    try{
    if(frame.type==5 && code==3 && hook.wide!=frame.wide){
        const unsigned unit=x86_?4U:8U;
        const std::uint8_t bits=x86_?32:64;
        const auto source=memory.load(GuestAddress{lparam},bits);
        std::vector<std::uint8_t> data(x86_?48:80);memory.read(GuestAddress{source},data);
        const auto target=allocate_gui_scratch(memory,frame.scratch,data);
        const unsigned name_offset=x86_?36U:56U;
        for(const auto offset:{name_offset,name_offset+unit}){const auto pointer=memory.load(GuestAddress{source+offset},bits);if(pointer<=65535)continue;
            const auto text=frame.wide?read_utf16(memory,GuestAddress{pointer}):ansi_to_utf16_lossy(read_ansi(memory,pointer));std::uint64_t encoded;
            if(hook.wide)encoded=allocate_gui_scratch(memory,frame.scratch,utf16_bytes(text));else {const auto ansi=utf16_to_ansi(text);std::vector<std::uint8_t> bytes(ansi.begin(),ansi.end());bytes.push_back(0);encoded=allocate_gui_scratch(memory,frame.scratch,bytes);}
            memory.store(GuestAddress{target+offset},bits,encoded);
        }
        frame.cbt_source=lparam;frame.cbt_marshaled=allocate_gui_scratch(memory,frame.scratch,{},2*unit);
        memory.store(GuestAddress{frame.cbt_marshaled},bits,target);
        memory.store(GuestAddress{frame.cbt_marshaled+unit},bits,memory.load(GuestAddress{lparam+unit},bits));lparam=frame.cbt_marshaled;
    }
    frame.wide=hook.wide;
    start_callbacks(state,memory,{{procedure,{static_cast<std::uint32_t>(code),wparam,lparam}}},Continuation::GuiHook);
    runtime_.callbacks.back().hook=std::move(frame);
    return true;
    }catch(...){release_gui_scratch(memory,state,frame.scratch);throw;}
}
bool WindowsServices::start_gui_hooks(GuestState& state,GuestMemory& memory,std::int32_t type,std::int32_t code,
                                     std::uint64_t wparam,std::uint64_t lparam,Continuation completion,std::uint64_t value,bool wide) {
    GuiHookFrame frame;frame.continuation=completion;frame.value=value;frame.type=type;frame.wide=wide;
    // Thread hooks 先於 desktop hooks，同類型依最後安裝的優先。
    for(const bool global:{false,true})for(auto it=gui_.hooks.rbegin();it!=gui_.hooks.rend();++it) {
        const auto& hook=it->second;
        if(hook.type==type && thread_desktop_object(hook.owner)==thread_desktop_object(threads_.current) && (global?hook.thread==0:hook.thread==threads_.current))frame.handles.push_back(it->first);
    }
    return enter_gui_hook(state,memory,std::move(frame),code,wparam,lparam);
}
std::optional<std::uint32_t> WindowsServices::resume_gui_hook(GuestState& state,GuestMemory& memory,
                                                            const CallbackFrame& finished,std::uint64_t result) {
    if(finished.continuation==Continuation::GuiMsgFilterSystem) {
        const WindowsCall arg(state,memory,2);
        if(!finished.value && !result && start_gui_hooks(state,memory,-1,std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(1))),0,arg(0),Continuation::GuiMsgFilterSystem,1))return std::nullopt;
        arg.return_to(state,result?1U:0U);return std::nullopt;
    }
    try{if(finished.hook.cbt_source){
        const unsigned unit=x86_?4U:8U;
        const std::uint8_t bits=x86_?32:64;
        const auto source=memory.load(GuestAddress{finished.hook.cbt_marshaled},bits),target=memory.load(GuestAddress{finished.hook.cbt_source},bits);
        for(unsigned i=0;i<4;++i){
            const auto offset=4*unit+4*i;
            memory.store(GuestAddress{target+offset},32,memory.load(GuestAddress{source+offset},32));
        }
        memory.store(GuestAddress{finished.hook.cbt_source+unit},bits,memory.load(GuestAddress{finished.hook.cbt_marshaled+unit},bits));
    }
    }catch(...){release_gui_scratch(memory,state,finished.hook.scratch);
        if(finished.hook.continuation==Continuation::GuiCbtCreate)cancel_gui_creation(finished.hook.value,memory,state);
        if(finished.hook.continuation==Continuation::GuiCbtAction)cancel_gui_cbt_action(finished.hook.value,memory,state);
        throw;
    }
    release_gui_scratch(memory,state,finished.hook.scratch);
    if(finished.hook.continuation==Continuation::ReturnCallback) {
        complete_call(state,memory,result);return std::nullopt;
    }
    if(finished.hook.continuation==Continuation::GuiRetrievedMessage){
        // WH_GETMESSAGE 可改 MSG，但 LRESULT 不取代 GetMessage／PeekMessage 的 BOOL。
        // WM_QUEUESYNC 仍沿原有 CBT 通知；兩種 hook 都不能吞掉已取出的訊息。
        const auto value=finished.hook.value&1U;
        if((finished.hook.value&2U) && start_gui_hooks(state,memory,5,2,0,0,Continuation::Return,value))return std::nullopt;
        complete_call(state,memory,value);return std::nullopt;
    }
    // 後續 modal/menu continuation 必須取得 hook 的 LRESULT，且保留 API 的
    // 原始呼叫框架；不可將其當成一般 callback queue 自動呼叫下一個 hook。
    auto continuation=finished;continuation.continuation=finished.hook.continuation;
    continuation.value=finished.hook.value;continuation.callbacks.clear();continuation.index=0;continuation.hook={};
    runtime_.callbacks.push_back(std::move(continuation));state.rip=callback_return_;state.reg(Gpr::Rax)=result;
    return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::invoke_hooks(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;
    const auto dword=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    std::uint64_t result=0;const auto fail=[&](std::uint32_t error){last_error_=error;};
    if(symbol=="SetWinEventHook" || symbol=="NtUserSetWinEventHook"){
        const bool native=symbol=="NtUserSetWinEventHook";
        const unsigned proc_index=native?4U:3U;
        const auto minimum=dword(0),maximum=dword(1),flags=dword(proc_index+3);
        const auto pid=dword(proc_index+1),identifier=dword(proc_index+2);
        const auto thread=thread_from_identifier(identifier),procedure=arg(proc_index);
        if((flags&4U) && !arg(2))fail(1428);
        else if(minimum>maximum)fail(1426);
        else if(!procedure)fail(1427);
        else if(!minimum || maximum>0x7fffffffU || (flags&~7U))fail(87);
        else if(identifier && (!thread || !threads_.items.contains(thread) || threads_.items.at(thread).status==ThreadStatus::Exited))fail(1444);
        else if((flags&4U) && pid!=process_id() && !(pid==0 && thread))fail(50); // 程序內掛勾不能把客體 DLL 注入其他程序。
        else if(identifier && pid && pid!=process_id())fail(1444);
        else if((flags&4U) && (!module_image(arg(2)) || module_image(procedure,true)!=module_image(arg(2))))fail(1427);
        else if(gui_.event_hooks.size()>=4096)fail(8);
        else try{
            if(native && !identifier && arg(2)){
                if(!arg(3)){last_error_=87;arg.return_to(state,0);return std::nullopt;}
                const auto path=read_counted_header(memory,arg(3),x86_);
                if((path.length&1U) || path.length>path.capacity || !path.length || !path.buffer){last_error_=87;arg.return_to(state,0);return std::nullopt;}
                memory.check(GuestAddress{path.buffer},path.length,Access::Read);
            }
            memory.check(GuestAddress{procedure},1,Access::Execute);result=gui_.next_object++;
            gui_.event_hooks.emplace(result,GuiWinEventHook{procedure,threads_.current,thread,minimum,maximum,flags,pid});
            // 其他程序的事件由共用視窗表的狀態變更產生；先建立比對基準，既有視窗不補發通知。
            if(pid!=process_id() && !thread){initialize_shared_windows();poll_window_events();}
        }catch(const MemoryFault&){fail(998);}
    }else if(symbol=="UnhookWinEvent"){
        const auto hook=gui_.event_hooks.find(arg(0));if(hook==gui_.event_hooks.end())fail(1404);else if(hook->second.owner!=threads_.current)fail(5);
        else {gui_.event_hooks.erase(hook);std::erase_if(gui_.event_queue,[&](const auto& event){return event.hook==arg(0);});result=1;}
    }else if(symbol=="IsWinEventHookInstalled"){
        result=std::any_of(gui_.event_hooks.begin(),gui_.event_hooks.end(),[&](const auto& entry){return dword(0)>=entry.second.minimum && dword(0)<=entry.second.maximum;});
    }else if(symbol=="NotifyWinEvent"){
        return nested_continuation(state,memory,"WinEvent 通知",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto event=static_cast<std::uint32_t>(call(0)),object=static_cast<std::uint32_t>(call(2)),child=static_cast<std::uint32_t>(call(3));
            const auto window=call(1),thread=threads_.current;
            const auto tid=thread_identifier(thread),time=static_cast<std::uint32_t>(runtime_.clock_ticks/10000);
            if(!window){last_error_=1400;call.return_to(s,0);co_return std::nullopt;}
            std::vector<std::uint64_t> immediate;
            for(const auto& [handle,hook]:gui_.event_hooks){
                if(event<hook.minimum || event>hook.maximum || (hook.thread && hook.thread!=thread) ||
                   (hook.process && hook.process!=process_id()) ||
                   (hook.flags&2U) || ((hook.flags&1U) && hook.owner==thread) ||
                   thread_desktop_object(hook.owner)!=thread_desktop_object(thread))continue;
                if(hook.flags&4U)immediate.push_back(handle);
                else{
                    if(gui_.event_queue.size()>=10000)throw HostCallFault("WinEvent 通知佇列超過上限");
                    gui_.event_queue.push_back({handle,window,tid,event,object,child,time});
                }
            }
            for(const auto handle:immediate){
                const auto hook=gui_.event_hooks.find(handle);
                if(hook!=gui_.event_hooks.end())
                    (void)co_await service_callback::call(hook->second.procedure,{handle,event,window,object,child,tid,time});
            }
            call.return_to(s,0);co_return std::nullopt;
        });
    }else if(symbol.starts_with("SetWindowsHookEx") || symbol=="NtUserSetWindowsHookEx") {
        const bool native=symbol=="NtUserSetWindowsHookEx";
        const auto type=std::bit_cast<std::int32_t>(dword(native?3:0));
        const auto identifier=dword(native?2:3);
        const auto thread=thread_from_identifier(identifier);
        const auto module=arg(native?0:2),procedure=arg(native?4:1);
        const bool wide=native?!dword(5):symbol.ends_with('W');
        if(type < -1 || type>14 || type==8)fail(1426);
        else if(!procedure)fail(1427);
        else if(identifier && !thread)fail(1444);
        else if(thread && thread!=threads_.current && (!threads_.items.contains(thread) || threads_.items.at(thread).status==ThreadStatus::Exited))fail(1444);
        else if(!thread && !module)fail(1428);
        else if(module && !module_image(module))fail(126);
        else if(type==6 && thread)fail(1429);
        else if(type!=-1 && type!=3 && type!=6 && type!=5)fail(50); // 尚無事件來源的 hook 不宣稱安裝成功。
        else if(gui_.hooks.size()>=4096)fail(8);
        else try{
            if(native && arg(1)){
                const auto path=read_counted_header(memory,arg(1),x86_);
                if((path.length&1) || path.length>path.capacity || (path.length && !path.buffer)){
                    fail(87);arg.return_to(state,0);return std::nullopt;
                }
                if(path.length)memory.check(GuestAddress{path.buffer},path.length,Access::Read);
            }
            memory.check(GuestAddress{procedure},1,Access::Execute);
            result=gui_.next_object++;
            gui_.hooks.emplace(result,GuiHook{type,procedure,module,thread,threads_.current,wide});
            if(thread)legacy_hooks_[{thread,static_cast<std::uint32_t>(type),procedure}]=result;
        }catch(const MemoryFault&){fail(998);}
         catch(const std::bad_alloc&){if(result)gui_.hooks.erase(result);result=0;fail(8);}
    } else if(symbol=="UnhookWindowsHookEx") {
        if(const auto found=gui_.hooks.find(arg(0));found!=gui_.hooks.end()){
            const auto& hook=found->second;
            const auto indexed=legacy_hooks_.find({hook.thread,static_cast<std::uint32_t>(hook.type),hook.procedure});
            if(indexed!=legacy_hooks_.end() && indexed->second==found->first)legacy_hooks_.erase(indexed);
            gui_.hooks.erase(found);
            result=1;
        }else fail(1404);
    } else if(symbol=="CallNextHookEx" || symbol=="NtUserCallNextHookEx") {
        // hhk 依 Win32 契約不參與查找；鏈由此執行緒最內層 hook callback 決定。
        for(auto it=runtime_.callbacks.rbegin();it!=runtime_.callbacks.rend();++it)if(it->continuation==Continuation::GuiHook) {
            auto frame=it->hook;frame.scratch.clear();++frame.index;frame.continuation=Continuation::ReturnCallback;frame.value=0;frame.cbt_source=0;frame.cbt_marshaled=0;
            const bool native=symbol=="NtUserCallNextHookEx";
            if(native)frame.wide=!dword(3);
            const unsigned code=native?0U:1U;
            if(enter_gui_hook(state,memory,std::move(frame),std::bit_cast<std::int32_t>(dword(code)),arg(code+1),arg(code+2)))return std::nullopt;
            break;
        }
    } else {
        if(!arg(0))fail(87);
        else try{
            memory.check(GuestAddress{arg(0)},x86_?28:48,Access::Read);
            const auto code=std::bit_cast<std::int32_t>(dword(1));
            if(start_gui_hooks(state,memory,6,code,0,arg(0),Continuation::GuiMsgFilterSystem) ||
               start_gui_hooks(state,memory,-1,code,0,arg(0),Continuation::GuiMsgFilterSystem,1))return std::nullopt;
        }catch(const MemoryFault&){fail(998);}
    }
    arg.return_to(state,result);return std::nullopt;
}
}
