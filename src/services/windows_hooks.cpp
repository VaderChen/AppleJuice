#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "guest_counted_string.hpp"
#include "service_callback_task.hpp"
#include <bit>
#include <algorithm>

namespace x64arm::detail {void peek_idle_invalidate() noexcept;}
namespace x64arm {
std::span<const WindowsServiceDescriptor> hook_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
        {"win32u.dll","NtUserSetWinEventHook",8},
        {"win32u.dll","NtUserSetWindowsHookEx",6,0,0,0x2c},
        {"win32u.dll","NtUserCallNextHookEx",4,0,0,0x9},
        {"user32.dll","NotifyWinEvent",4},{"user32.dll","SetWinEventHook",7},{"user32.dll","UnhookWinEvent",1},{"user32.dll","IsWinEventHookInstalled",1},
        {"user32.dll","SetWindowsHookExA",4},{"user32.dll","SetWindowsHookExW",4},
        {"user32.dll","UnhookWindowsHookEx",1},{"user32.dll","CallNextHookEx",4},
        {"user32.dll","CallMsgFilterA",2},{"user32.dll","CallMsgFilterW",2},
        {"internal-gui-hooks","SentMessage",6}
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
// 只有真正的輸入（非 PostMessage 模擬）經過鍵盤與滑鼠掛勾；非工作區滑鼠訊息也屬於滑鼠掛勾。
std::int32_t WindowsServices::gui_input_hook_type(const GuiMessage& message,bool low_level) noexcept {
    if(message.queue_priority!=1 || !message.input_order)return 0;
    const auto code=message.message;
    if(code==0x100 || code==0x101 || code==0x104 || code==0x105)return low_level?13:2;
    return (code>=0x200 && code<=0x20e) || (code>=0xa0 && code<=0xad)?(low_level?14:7):0;
}
bool WindowsServices::gui_hook_installed(std::int32_t type) const {
    return std::any_of(gui_.hooks.begin(),gui_.hooks.end(),[&](const auto& item){const auto& hook=item.second;
        return hook.type==type && (!hook.thread || hook.thread==threads_.current) && thread_desktop_object(hook.owner)==thread_desktop_object(threads_.current);});
}
std::uint64_t WindowsServices::gui_hook_procedure(std::int32_t type) const {
    for(const bool global:{false,true})for(auto it=gui_.hooks.rbegin();it!=gui_.hooks.rend();++it) {
        const auto& hook=it->second;
        if(hook.type==type && thread_desktop_object(hook.owner)==thread_desktop_object(threads_.current) && (global?hook.thread==0:hook.thread==threads_.current))return hook.procedure;
    }
    return 0;
}
// 低階掛勾在安裝者執行緒執行：最後安裝者先呼叫，其餘由 CallNextHookEx 接續。
std::uint64_t WindowsServices::low_level_hook_owner(const GuiMessage& message) const {
    const auto type=gui_input_hook_type(message,true);if(!type)return 0;
    for(auto it=gui_.hooks.rbegin();it!=gui_.hooks.rend();++it)if(it->second.type==type && thread_desktop_object(it->second.owner)==gui_.input_desktop){
        const auto thread=threads_.items.find(it->second.owner);
        if(thread!=threads_.items.end() && thread->second.status!=ThreadStatus::Exited)return it->second.owner;
    }
    return 0;
}
bool WindowsServices::start_gui_input_hook(GuestState& state,GuestMemory& memory,GuiMessage& message,std::int32_t type,
                                          bool remove,std::uint64_t modal,bool wait_message) {
    const bool low_level=type>=13,mouse=type==7 || type==14;
    if(!low_level && !gui_hook_installed(type))return false;
    const auto extra=message.input_extra.value_or(0);const auto code=message.message;
    std::vector<std::uint8_t> data;std::uint64_t wparam=message.wparam&UINT64_C(0xffff),lparam=static_cast<std::uint32_t>(message.lparam);
    const auto put=[&](std::size_t at,std::size_t size,std::uint64_t value){
        if(data.size()<at+size)data.resize(at+size);
        for(std::size_t i=0;i<size;++i)data[at+i]=static_cast<std::uint8_t>(value>>(8*i));
    };
    const std::size_t unit=x86_?4:8;
    if(mouse){
        const bool client=code>=0x200;
        // 滾輪量與 X 按鈕編號都在 WPARAM 的高 16 位元；非工作區訊息的低 16 位元是命中位置。
        const auto buttons=static_cast<std::uint32_t>(message.wparam)&0xffff0000U;
        const auto detail=code==0x20a || code==0x20e || (code>=0x20b && code<=0x20d) || (code>=0xab && code<=0xad)?buttons:0U;
        for(unsigned i=0;i<2;++i)put(i*4,4,static_cast<std::uint32_t>(message.queued_cursor[i]));
        if(low_level){
            // 低階掛勾早於命中測試與雙擊判斷：一律回報工作區形式的移動、按下與放開。
            auto raw=client?code:code-0xa0U+0x200U;
            if(raw==0x203 || raw==0x206 || raw==0x209 || raw==0x20d)raw-=2;
            wparam=raw;put(8,4,detail);put(12,4,message.injected?1U:0U);put(16,4,message.queued_time);put(x86_?20:24,unit,extra);
        }else{
            wparam=code;put(8,unit,message.window);put(8+unit,4,client?1U:static_cast<std::uint32_t>(message.wparam)&0xffffU);
            put(8+2*unit,unit,extra);put(8+3*unit,4,detail);if(!x86_)put(36,4,0);
        }
    }else if(low_level){
        const auto key=static_cast<unsigned>(wparam),scan=(static_cast<std::uint32_t>(message.lparam)>>16)&255U;
        const bool extended=message.lparam&0x1000000U;
        const auto vk=key==16?(scan==0x36?0xa1U:0xa0U):key==17?(extended?0xa3U:0xa2U):key==18?(extended?0xa5U:0xa4U):key;
        put(0,4,vk);put(4,4,scan);
        put(8,4,(extended?1U:0U)|(message.injected?0x10U:0U)|((message.lparam&0x20000000U)?0x20U:0U)|((message.lparam&0x80000000U)?0x80U:0U));
        put(12,4,message.queued_time);put(16,unit,extra);wparam=code;
    }
    std::vector<std::uint64_t> scratch;
    try{
        if(!data.empty())lparam=allocate_gui_scratch(memory,scratch,data);
        const auto order=message.input_order,value=message.hook_value;const auto stage=message.hook_stage;
        message.hook_stage=2;message.hook_value=modal;message.hook_wait=wait_message;
        bool started=false;
        // HC_ACTION＝0；PM_NOREMOVE 的查看為 HC_NOREMOVE＝3。
        try{started=start_gui_hooks(state,memory,type,low_level || remove?0:3,wparam,lparam,Continuation::GuiInputHook,order);}
        catch(...){message.hook_stage=stage;message.hook_value=value;throw;}
        if(started){auto& owned=runtime_.callbacks.back().hook.scratch;owned.insert(owned.end(),scratch.begin(),scratch.end());return true;}
        message.hook_stage=low_level?0:stage;message.hook_value=value;
    }catch(...){release_gui_scratch(memory,state,scratch);throw;}
    release_gui_scratch(memory,state,scratch);return false;
}
void WindowsServices::cancel_gui_input_hook(std::int32_t type,std::uint64_t order) {
    for(auto& message:gui_.queue)if(message.hook_stage==2 && message.input_order==order){message.hook_stage=type>=13?0:3;message.hook_value=0;}
}
std::optional<std::uint32_t> WindowsServices::finish_gui_input_hook(GuestState& state,GuestMemory& memory,std::int32_t type,
                                                                  std::uint64_t order,std::uint64_t result) {
    if(x86_)result&=UINT32_MAX;
    std::uint64_t modal=0;bool wait=false;
    const auto found=std::find_if(gui_.queue.begin(),gui_.queue.end(),[&](const auto& item){return item.hook_stage==2 && item.input_order==order;});
    if(found!=gui_.queue.end()){
        modal=found->hook_value;wait=found->hook_wait;found->hook_value=0;
        if(!result)found->hook_stage=type>=13?0:3;
        else {if(type<13)consume_gui_input(*found);gui_.queue.erase(found);} // 被丟棄的輸入仍更新取出端的按鍵狀態。
        detail::peek_idle_invalidate();
    }
    // 呼叫端的 Get／Peek／MsgWait 會重新執行；模態迴圈與 WaitMessage 直接續接。
    if(modal)return advance_gui_modal(state,memory,modal);
    if(wait)complete_call(state,memory,1);
    return std::nullopt;
}
// WH_CALLWNDPROC／WH_CALLWNDPROCRET：視窗程序的進入點分散在各 USER32 服務，統一在建立回呼時改經 SentMessage 前後呼叫掛勾。
void WindowsServices::wrap_sent_messages(std::vector<GuestCallback>& callbacks,Continuation continuation) {
    if(continuation==Continuation::GuiModalDispatch || (!gui_hook_installed(4) && !gui_hook_installed(12)))return;
    for(auto& callback:callbacks){
        if(callback.arguments.size()!=4)continue;
        const auto window=gui_.windows.find(callback.arguments[0]);
        if(window==gui_.windows.end() || window->second.procedure!=callback.target || window->second.thread!=threads_.current ||
           unhooked_message_==static_cast<std::uint32_t>(callback.arguments[1]))continue;
        callback.arguments.insert(callback.arguments.begin(),callback.target);
        callback.arguments.push_back(continuation==Continuation::GuiSentMessage?0U:1U);
        if(!callback.argument_bytes.empty())++callback.argument_bytes_index;
        callback.target=resolve("internal-gui-hooks","SentMessage").value;callback.user_mode_callback=true;
    }
}
std::optional<std::uint32_t> WindowsServices::invoke_sent_message(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    return service_callback::invoke<std::optional<std::uint32_t>>(this,threads_.current,state,memory,"送出訊息的掛勾",
        [this](GuestState& s,GuestMemory& m,std::uint64_t target,std::vector<std::uint64_t> arguments,std::uint64_t id){
            if(target){
                const UnhookedMessage entered(*this,static_cast<std::uint32_t>(arguments.at(1)));
                start_callbacks(s,m,{{target,std::move(arguments)}},Continuation::NestedResult,id);
            }else if(!start_gui_hooks(s,m,static_cast<std::int32_t>(arguments.at(0)),0,arguments.at(1),arguments.at(2),Continuation::NestedResult,id))
                throw HostCallFault("送出訊息的掛勾在呼叫前消失");
        },
        [this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto procedure=call(0),window=call(1),message=call(2),wparam=call(3),lparam=call(4),same_thread=call(5);
            struct Scratch {
                WindowsServices& self;GuestMemory& memory;GuestState& state;std::vector<std::uint64_t> blocks{};
                ~Scratch(){if(!blocks.empty())self.release_gui_scratch(memory,state,blocks);}
            } scratch{*this,m,s};
            // CWPSTRUCT：lParam、wParam、message、hwnd；CWPRETSTRUCT 在最前面多一個 lResult。
            const auto describe=[&](std::optional<std::uint64_t> result){
                const std::size_t unit=x86_?4:8;std::vector<std::uint8_t> data;
                const auto put=[&](std::uint64_t value,std::size_t size){for(std::size_t i=0;i<unit;++i)data.push_back(i<size?static_cast<std::uint8_t>(value>>(8*i)):std::uint8_t{});};
                if(result)put(*result,unit);
                put(lparam,unit);put(wparam,unit);put(message,4);put(window,unit);
                return allocate_gui_scratch(m,scratch.blocks,data);
            };
            if(gui_hook_installed(4)){const auto data=describe(std::nullopt);(void)co_await service_callback::call_value(0,{4,same_thread,data});}
            const auto result=co_await service_callback::call_value(procedure,{window,message,wparam,lparam});
            if(gui_hook_installed(12)){const auto data=describe(result);(void)co_await service_callback::call_value(0,{12,same_thread,data});}
            call.return_to(s,result);co_return std::nullopt;
        });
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
    if(finished.hook.continuation==Continuation::GuiInputHook)return finish_gui_input_hook(state,memory,finished.hook.type,finished.hook.value,result);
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
    const auto symbol=service.symbol;
    if(symbol=="SentMessage")return invoke_sent_message(state,memory,service);
    const WindowsCall arg(state,memory,service);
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
        const bool low_level=type==13 || type==14; // 只能全域安裝，在安裝者執行緒執行，不需要 DLL。
        if(type < -1 || type>14 || type==8)fail(1426);
        else if(!procedure)fail(1427);
        else if(identifier && !thread)fail(1444);
        else if(thread && thread!=threads_.current && (!threads_.items.contains(thread) || threads_.items.at(thread).status==ThreadStatus::Exited))fail(1444);
        else if((type==6 || low_level) && thread)fail(1429);
        else if(!thread && !module && !low_level)fail(1428);
        else if(module && !module_image(module))fail(126);
        // 日誌（0、1）、偵錯（9）與 Shell（10）掛勾尚無事件來源，不宣稱安裝成功。
        else if(type==0 || type==1 || type==9 || type==10)fail(50);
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
        // 啟動下一個掛勾前不改動任何共享狀態：協調者本地換入框架時可直接啟動，失敗就還原交回完整路徑。
        if(local_plain_service_){if(!local_callback_frames_)throw LocalServiceRefused{};local_callback_start_=true;}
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
