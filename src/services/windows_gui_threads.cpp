#include "gui_message_contract.hpp"
#include "x64arm/windows_services.hpp"
#include <algorithm>

namespace x64arm {
bool WindowsServices::gui_message_matches(const GuiMessage& message,std::uint64_t thread,std::uint64_t window,std::uint32_t minimum,std::uint32_t maximum) const {
    if(x86_ && window==UINT32_MAX)window=UINT64_MAX;
    const auto target=gui_.windows.find(message.window);
    const auto owner=message.window?(target==gui_.windows.end()?0:target->second.thread):(message.thread?message.thread:1);
    if(owner!=thread)return false;
    if(message.hook_stage==2 || (message.hook_stage==1 && !gui_.hooks.empty() && runtime_.clock_ticks-message.hook_value<low_level_hook_timeout))return false;
    if(message.queue_priority==gui_quit_priority)return true;
    if(window==UINT64_MAX && message.window)return false;
    if(window && window!=UINT64_MAX){
        auto child=message.window;bool belongs=false;
        for(unsigned depth=0;child && depth<64;++depth){
            if(child==window){belongs=true;break;}
            const auto entry=gui_.windows.find(child);if(entry==gui_.windows.end())break;child=entry->second.parent;
        }
        if(!belongs)return false;
    }
    return (!minimum && !maximum) || (message.message>=minimum && message.message<=maximum);
}
bool WindowsServices::pending_gui_send(std::uint64_t thread,bool callbacks) const {
    if(!gui_.hooks.empty() && std::any_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& item){return item.hook_stage==1 && low_level_hook_owner(item)==thread;}))return true;
    if(std::any_of(gui_.mouse_inputs.begin(),gui_.mouse_inputs.end(),[&](const auto& item){return item.second.thread==thread && !item.second.active;}))return true;
    if(callbacks && std::any_of(gui_.send_callbacks.begin(),gui_.send_callbacks.end(),[&](const auto& event){return event.thread==thread;}))return true;
    if(std::any_of(gui_.event_queue.begin(),gui_.event_queue.end(),[&](const auto& event){const auto hook=gui_.event_hooks.find(event.hook);return hook!=gui_.event_hooks.end() && hook->second.owner==thread;}))return true;
    return std::any_of(gui_.sent_messages.begin(),gui_.sent_messages.end(),[&](const auto& entry){return entry.second.receiver==thread && !entry.second.active && !entry.second.done;});
}
void WindowsServices::cancel_gui_send(std::uint64_t token,std::uint32_t error) {
    const auto found=gui_.sent_messages.find(token);if(found==gui_.sent_messages.end())return;
    if(found->second.remote_sequence){auto& request=found->second;if(!request.remote_server)cancel_remote_family_request(request.remote_process,request.remote_sequence);request.error=error;request.result=0;request.done=true;request.active=false;return;}
    if(found->second.done){found->second.active=false;if(!found->second.sender)gui_.sent_messages.erase(found);return;}
    if(found->second.kind!=GuiSentMessage::Kind::Synchronous){queue_gui_send_callback(found->second,0);gui_.sent_messages.erase(found);return;}
    if(!found->second.sender && !found->second.abandoned && !found->second.rpc)discard_gui_control_notify(found->second.message);
    found->second.error=error;found->second.result=0;found->second.done=true;found->second.active=false;
}
void WindowsServices::reset_input_queue(std::uint64_t thread){
    std::set<std::uint64_t> group{thread};
    std::vector<std::uint64_t> pending{thread};
    for(std::size_t i=0;i<pending.size();++i){
        for(const auto& [a,b]:gui_.input_attachments){
            const auto peer=a==pending[i]?b:b==pending[i]?a:0;
            if(peer && group.insert(peer).second)pending.push_back(peer);
        }
    }
    const auto owner=*group.begin();
    auto& queue=threads_.items.at(owner).keyboard_queue;
    std::int64_t count=0;
    for(auto id:group)count+=threads_.items.at(id).cursor_show_delta;
    queue.cursor_count=static_cast<std::int32_t>(std::clamp<std::int64_t>(count,INT32_MIN,INT32_MAX));
    queue.keys.fill(0);
    queue.last_physical=gui_.input_keyboard;
    for(auto id:group)threads_.items.at(id).keyboard_queue_owner=id==owner?0:owner;
    const auto active=gui_.windows.find(gui_.active);
    if(group.contains(active==gui_.windows.end()?1:active->second.thread)){
        present_gui_cursor();
    }
}
void WindowsServices::cancel_gui_thread(std::uint64_t thread,GuestMemory& memory,const GuestState& state) {
    gdi_batches_.erase(thread);
    gui_.clipboard_notifications.erase(thread);
    if(gui_.clipboard_open_thread==thread){const auto closed=clipboard_notice(ClipboardNoticeAction::Close,0,thread);gui_.clipboard_open_thread=gui_.clipboard_open_window=0;if(closed.notify)notify_clipboard(&closed);}
    std::vector<std::uint64_t> text_operations;
    for(const auto& [token,operation]:gui_text_thunks_)if(operation.thread==thread)text_operations.push_back(token);
    for(const auto token:text_operations)discard_gui_text_thunk(memory,state,token);
    std::erase_if(gui_.deferred_positions,[&](const auto& item){return item.second.thread==thread;});
    std::vector<std::uint64_t> positions;
    for(const auto& [id,operation]:gui_.position_operations)if(operation.thread==thread)positions.push_back(id);
    for(const auto id:positions)discard_gui_window_pos(memory,state,id);
    std::vector<std::uint64_t> drags;
    for(const auto& [id,operation]:gui_.drag_detections)if(operation.thread==thread)drags.push_back(id);
    for(const auto id:drags)discard_gui_drag(memory,state,id);
    std::vector<std::uint64_t> moves;for(const auto& [id,operation]:gui_.move_sizes)if(operation.thread==thread)moves.push_back(id);
    for(const auto id:moves)discard_gui_move_size(memory,state,id);
    std::erase_if(gui_.mouse_inputs,[&](const auto& item){return item.second.thread==thread;});
    release_raw_input(0,0,thread);
    std::erase_if(gui_.hotkeys,[&](const auto& entry){return entry.thread==thread;});
    std::vector<std::uint64_t> peers;
    std::erase_if(gui_.input_attachments,[&](const auto& link){
        if(link.first!=thread && link.second!=thread)return false;
        peers.push_back(link.first==thread?link.second:link.first);return true;
    });
    for(auto peer:peers)reset_input_queue(peer);
    gui_.keyboard_translation.erase(thread);
    if(const auto caret=gui_.carets.find(thread);caret!=gui_.carets.end()){draw_gui_caret(memory,caret->second,false);gui_.carets.erase(caret);}
    gui_.mouse_clicks.erase(thread);
    std::erase_if(gui_.send_callbacks,[&](const auto& entry){return entry.thread==thread;});
    std::erase_if(gui_.async_sends,[&](const auto& entry){return entry.second.thread==thread;});
    std::vector<std::uint64_t> creations;
    for(const auto& [id,operation]:gui_.creation_operations)if(operation.thread==thread)creations.push_back(id);
    for(const auto id:creations)cancel_gui_creation(id,memory,state);
    std::vector<std::uint64_t> actions;
    for(const auto& [id,action]:gui_.cbt_actions)if(action.thread==thread)actions.push_back(id);
    for(const auto id:actions)cancel_gui_cbt_action(id,memory,state);
    gui_.cbt_replay.erase(thread);
    gui_.input_defaults.erase(thread);
    gui_.input_windows.erase(thread);gui_.input_window_targets.erase(thread);
    for(const auto& [handle,context]:gui_.input_contexts)if(context.thread==thread)imm_release_context_storage(memory,state,handle);
    std::erase_if(gui_.input_contexts,[&](const auto& entry){return entry.second.thread==thread;});
    std::erase_if(gui_.input_associations,[&](const auto& entry){return entry.second && !gui_.input_contexts.contains(entry.second);});
    std::erase_if(gui_.input_borrows,[&](const auto& entry){return !gui_.input_contexts.contains(entry.first.second);});
    std::erase_if(gui_.event_hooks,[&](const auto& entry){return entry.second.owner==thread;});
    std::erase_if(legacy_hooks_,[&](const auto& entry){const auto hook=gui_.hooks.find(entry.second);return hook!=gui_.hooks.end() && (hook->second.thread==thread || hook->second.owner==thread);});
    std::erase_if(gui_.hooks,[&](const auto& entry){return entry.second.thread==thread || (!entry.second.thread && entry.second.owner==thread);});
    foreground_idle_notified_.erase(thread);
    std::erase_if(gui_.event_queue,[&](const auto& event){return !gui_.event_hooks.contains(event.hook);});
    std::erase_if(gui_.timers,[&](const auto& entry){return entry.second.thread==thread;});
    std::vector<std::uint64_t> fonts;
    for(const auto& [token,operation]:font_enumerations_)if(operation.thread==thread)fonts.push_back(token);
    for(const auto token:fonts)discard_font_enumeration(token,memory,state);
    gui_.exiting_message_threads.erase(thread);
    gui_.message_threads.erase(thread);
    if(const auto current=opengl_.current.find(thread);current!=opengl_.current.end()){
        auto& context=opengl_.contexts.at(current->second);
        context.native->execute(GlOperation::Flush);
        context.thread=0;
        opengl_.current.erase(current);
    }
    std::erase_if(gui_.hooks,[&](const auto& entry){return entry.second.owner==thread || entry.second.thread==thread;});
    for(auto it=gui_.sent_messages.begin();it!=gui_.sent_messages.end();){
        auto& request=it->second;
        if(request.kind!=GuiSentMessage::Kind::Synchronous){
            if(request.receiver==thread){queue_gui_send_callback(request,0);it=gui_.sent_messages.erase(it);continue;}
            // 通知已交給接收者；發送執行緒結束只撤掉它的回呼。
            if(request.sender==thread){request.sender=0;request.callback=0;}
            ++it;continue;
        }
        if(request.sender==thread){
            if(request.remote_sequence && !request.remote_server)cancel_remote_family_request(request.remote_process,request.remote_sequence);
            if(request.active && request.receiver!=thread){request.sender=0;if(request.timed || request.rpc)request.abandoned=true;++it;}
            else {if(!request.sender && !request.rpc)discard_gui_control_notify(request.message);it=gui_.sent_messages.erase(it);}
        }else {if(request.receiver==thread){
            const auto token=it->first;const auto next=std::next(it);const bool abandoned=request.abandoned;
            cancel_gui_send(token,1400);
            if(!gui_.sent_messages.contains(token)){it=next;continue;}
            if(abandoned){it=gui_.sent_messages.erase(it);continue;}
        }++it;}
    }
    std::erase_if(gui_.message_wait_deadlines,[&](const auto& entry){return entry.first.first==thread;});
    cancel_power_notifications(0,thread);
    std::erase_if(gui_.queue,[&](const auto& message){return !message.window && message.thread==thread;});
    std::vector<std::uint64_t> windows;
    for(const auto& [handle,window]:gui_.windows)if(window.thread==thread)windows.push_back(handle);
    for(const auto handle:windows)if(gui_.windows.contains(handle))erase_window(handle);
}
std::uint64_t WindowsServices::gui_send_deadline(const GuiSentMessage& request) const {
    auto deadline=request.deadline;if(!request.timed)return deadline;
    const auto receiver=threads_.items.find(request.receiver);if(receiver==threads_.items.end())return deadline;
    const auto active_until=receiver->second.gui_pump_time>UINT64_MAX-50000000?UINT64_MAX:receiver->second.gui_pump_time+50000000;
    if(request.timeout_flags&8U)deadline=std::max(deadline,active_until);
    if(request.timeout_flags&2U)deadline=std::min(deadline,active_until);
    return deadline;
}
bool WindowsServices::route_gui_send(GuestState& state,GuestMemory& memory,const GuiMessage& message,bool wide,bool timed,std::uint32_t flags,std::uint32_t timeout,std::uint64_t result_pointer) {
    // 用實際 API frame 辨識重試；收到反向 SendMessage 的 callback 仍可再發出巢狀 send。
    auto found=std::find_if(gui_.sent_messages.begin(),gui_.sent_messages.end(),[&](const auto& entry){
        const auto& request=entry.second;
        return !request.rpc && request.kind==GuiSentMessage::Kind::Synchronous && request.sender==threads_.current && request.sender_stack==state.reg(Gpr::Rsp) && request.sender_rip==state.rip.value;
    });
    // X64ARM_TRACE_GUI_SEND：列出每次同步送訊比對到的進行中請求（診斷重試辨識）。
    static const bool trace_send=std::getenv("X64ARM_TRACE_GUI_SEND")!=nullptr;
    if(trace_send){
        std::fprintf(stderr,"[gui-send] thread=%llu window=0x%llx message=0x%x rsp=0x%llx",static_cast<unsigned long long>(threads_.current),static_cast<unsigned long long>(message.window),static_cast<unsigned>(message.message),static_cast<unsigned long long>(state.reg(Gpr::Rsp)));
        if(found==gui_.sent_messages.end())std::fprintf(stderr," retry=none\n");
        else std::fprintf(stderr," retry=%llu queued_window=0x%llx queued_message=0x%x done=%d active=%d result=%llu error=%u receiver=%llu\n",static_cast<unsigned long long>(found->first),static_cast<unsigned long long>(found->second.message.window),static_cast<unsigned>(found->second.message.message),found->second.done,found->second.active,static_cast<unsigned long long>(found->second.result),found->second.error,static_cast<unsigned long long>(found->second.receiver));
    }
    if(found==gui_.sent_messages.end()){
        const auto target=gui_.windows.find(message.window);
        if(target==gui_.windows.end() || target->second.thread==threads_.current)return false;
        const auto receiver=threads_.items.find(target->second.thread);
        if(receiver==threads_.items.end() || receiver->second.status==ThreadStatus::Exited){last_error_=1400;complete_call(state,memory,0);return true;}
        if(gui_.sent_messages.size()>=8192){last_error_=1816;complete_call(state,memory,0);return true;}
        GuiSentMessage request;request.message=message;request.sender=threads_.current;request.receiver=target->second.thread;
        request.sender_stack=state.reg(Gpr::Rsp);request.sender_rip=state.rip.value;request.wide=wide;
        request.timed=timed;request.timeout_flags=flags;request.result_pointer=result_pointer;
        if(const auto source=input_message_source(false)){request.source_device=static_cast<std::uint8_t>((*source)[0]);request.source_origin=static_cast<std::uint8_t>((*source)[1]);}
        if(timed && timeout)request.deadline=runtime_.clock_ticks>UINT64_MAX-static_cast<std::uint64_t>(timeout)*10000?UINT64_MAX:runtime_.clock_ticks+static_cast<std::uint64_t>(timeout)*10000;
        found=gui_.sent_messages.emplace(gui_.next_object++,std::move(request)).first;
    }
    if(found->second.done){
        const auto result=found->second.result;const auto error=found->second.error;
        if(error)last_error_=error;
        if(found->second.timed && found->second.result_pointer)memory.store(GuestAddress{found->second.result_pointer},x86_?32:64,error?0:result);
        const auto returned=found->second.timed?(error?0:1):result;
        if(found->second.active){found->second.sender=0;found->second.abandoned=true;found->second.result_pointer=0;}
        else gui_.sent_messages.erase(found);
        threads_.items.at(threads_.current).wait={};
        complete_call(state,memory,returned);return true;
    }
    const auto deadline=gui_send_deadline(found->second);
    if(found->second.timed && deadline<=runtime_.clock_ticks){
        if(found->second.result_pointer)memory.store(GuestAddress{found->second.result_pointer},x86_?32:64,0);
        if(found->second.active){found->second.sender=0;found->second.abandoned=true;}else gui_.sent_messages.erase(found);
        threads_.items.at(threads_.current).wait={};last_error_=1460;complete_call(state,memory,0);return true;
    }
    if(!(found->second.timeout_flags&1U) && dispatch_gui_send(state,memory,0,false))return true;
    auto& sender=threads_.items.at(threads_.current);
    sender.wait={};sender.wait.kind=ThreadWaitKind::GuiSend;sender.wait.handles={found->first};sender.wait.deadline=deadline;sender.status=ThreadStatus::Waiting;
    schedule(state,memory);return true;
}
bool WindowsServices::dispatch_gui_send(GuestState& state,GuestMemory& memory,std::uint64_t modal,bool callbacks,bool wait_message) {
    // 協調者本地服務（PeekMessage 不停其他 worker）不能啟動客體回呼；下方各迴圈都先把事件移出佇列才啟動回呼，
    // 拒絕必須在任何移除之前，交回完整路徑時事件仍在原佇列。
    if(local_plain_service_){
        const auto current=threads_.current;
        const bool pending=(callbacks && std::any_of(gui_.send_callbacks.begin(),gui_.send_callbacks.end(),[&](const auto& item){return item.thread==current;})) ||
            std::any_of(gui_.event_queue.begin(),gui_.event_queue.end(),[&](const auto& item){
                const auto hook=gui_.event_hooks.find(item.hook);return hook==gui_.event_hooks.end() || hook->second.owner==current;}) ||
            std::any_of(gui_.sent_messages.begin(),gui_.sent_messages.end(),[&](const auto& item){
                return item.second.receiver==current && !item.second.active && !item.second.done;}) ||
            // 滑鼠輸入的命中測試同樣要啟動回呼：dispatch_gui_mouse 會先標記 active，本地模式拒絕後完整路徑就不再處理。
            std::any_of(gui_.mouse_inputs.begin(),gui_.mouse_inputs.end(),[&](const auto& item){return item.second.thread==current && !item.second.active;}) ||
            (!gui_.hooks.empty() && std::any_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& item){return item.hook_stage==1 && low_level_hook_owner(item)==current;}));
        if(pending)throw LocalServiceRefused{};
    }
    if(const auto thread=threads_.items.find(threads_.current);thread!=threads_.items.end())thread->second.gui_pump_time=runtime_.clock_ticks;
    if(callbacks)for(auto it=gui_.send_callbacks.begin();it!=gui_.send_callbacks.end();){
        const auto thread=threads_.items.find(it->thread);
        if(thread==threads_.items.end() || thread->second.status==ThreadStatus::Exited){it=gui_.send_callbacks.erase(it);continue;}
        if(it->thread!=threads_.current){++it;continue;}
        const auto event=*it;gui_.send_callbacks.erase(it);
        start_callbacks(state,memory,{{event.procedure,{event.window,event.message,event.data,event.result}}},wait_message?Continuation::GuiWaitMessage:Continuation::GuiWinEvent,modal);return true;
    }
    for(auto it=gui_.event_queue.begin();it!=gui_.event_queue.end();){
        const auto hook=gui_.event_hooks.find(it->hook);if(hook==gui_.event_hooks.end()){it=gui_.event_queue.erase(it);continue;}
        if(hook->second.owner!=threads_.current){++it;continue;}
        const auto event=*it;const auto procedure=hook->second.procedure;gui_.event_queue.erase(it);
        start_callbacks(state,memory,{{procedure,{event.hook,event.event,event.window,event.object,event.child,event.thread,event.time}}},wait_message?Continuation::GuiWaitMessage:Continuation::GuiWinEvent,modal);return true;
    }
    // 低階鍵盤／滑鼠掛勾由安裝者執行緒依輸入順序執行；掛勾已解除的輸入直接放行。
    if(!gui_.hooks.empty())for(auto& message:gui_.queue)if(message.hook_stage==1){
        const auto owner=low_level_hook_owner(message);
        if(!owner)message.hook_stage=0;
        else if(owner==threads_.current && start_gui_input_hook(state,memory,message,gui_input_hook_type(message,true),true,modal,wait_message))return true;
    }
    for(auto it=gui_.sent_messages.begin();it!=gui_.sent_messages.end();){
        const auto token=it->first;auto& request=it->second;++it;
        if(request.receiver!=threads_.current || request.active || request.done)continue;
        if(request.rpc){
            request.active=true;request.resume_modal=modal;request.resume_wait=wait_message;
            try {start_callbacks(state,memory,{*request.rpc},Continuation::GuiSentMessage,token);}
            catch(...){cancel_gui_send(token,995);throw;}
            return true;
        }
        const auto target=gui_.windows.find(request.message.window);
        if(target==gui_.windows.end() || target->second.thread!=threads_.current){cancel_gui_send(token,1400);continue;}
        const auto message=request.message;
        request.active=true;request.resume_modal=modal;request.resume_wait=wait_message;
        if(message.message==gui_destroy_child_message){
            const auto parent=gui_.windows.find(message.wparam);
            if(request.remote_server || parent==gui_.windows.end() || !parent->second.destroying ||
               parent->second.thread!=request.sender || target->second.parent!=message.wparam){
                finish_gui_send(memory,token,0);continue;
            }
            start_callbacks(state,memory,{{resolve("user32.dll","DestroyWindow").value,{message.window}}},Continuation::GuiSentMessage,token);
            return true;
        }
        if(message.message==gui_move_minimized_window){
            if(!(target->second.style&0x20000000U)){finish_gui_send(memory,token,0);continue;}
            start_callbacks(state,memory,{{resolve("user32.dll","SetWindowPos").value,
                {message.window,0,message.wparam,message.lparam,0,0,0x15}}},Continuation::GuiSentMessage,token);
            return true;
        }
        if(request.remote_server && message.message==gui_owned_popup_request){
            const auto& window=target->second;
            const bool show=message.lparam!=0;
            if(window.destroying || window.parent || window.owner!=message.wparam ||
               !(show?window.owned_popup_hidden:window.visible)){finish_gui_send(memory,token,0);continue;}
            start_callbacks(state,memory,{{resolve("user32.dll","SendMessageW").value,
                {message.window,0x18,show?1U:0U,show?3U:1U}}},Continuation::GuiSentMessage,token);
            return true;
        }
        if(message.message==gui_show_window_message){
            start_callbacks(state,memory,{{resolve("user32.dll","ShowWindow").value,{message.window,message.wparam}}},Continuation::GuiSentMessage,token);
            return true;
        }
        if(message.message==gui_set_parent_message){
            start_callbacks(state,memory,{{resolve("user32.dll","SetParent").value,{message.window,message.wparam}}},Continuation::GuiSentMessage,token);
            return true;
        }
        if(begin_gui_text_thunk(state,memory,message,request.wide,Continuation::GuiSentMessage,token))return true;
        request.active=false;
        if(const auto result=default_gui_control(memory,message,request.wide)){finish_gui_send(memory,token,*result);continue;}
        const auto procedure=target->second.procedure;
        if(!procedure){finish_gui_send(memory,token,0);continue;}
        ++gui_.dispatched;request.active=true;request.resume_modal=modal;request.resume_wait=wait_message;
        start_callbacks(state,memory,{{procedure,{message.window,message.message,message.wparam,message.lparam}}},Continuation::GuiSentMessage,token);
        return true;
    }
    return dispatch_gui_mouse(state,memory,modal,wait_message);
}
std::optional<std::uint32_t> WindowsServices::resume_gui_send(GuestState& state,GuestMemory& memory,const CallbackFrame& frame,std::uint64_t result) {
    const auto found=gui_.sent_messages.find(frame.value);std::uint64_t modal=0;bool wait_message=false;
    if(found!=gui_.sent_messages.end()){
        auto& request=found->second;modal=request.resume_modal;wait_message=request.resume_wait;
        if(!request.done && (request.timeout_flags&0x20U) && !gui_.windows.contains(request.message.window)){request.error=1400;result=0;}
        finish_gui_send(memory,frame.value,result);
    }
    // Get/Peek/MsgWait 與 blocked Send 會重新執行原 API；模態迴圈直接續接，不能重建 DialogBox。
    if(modal)return advance_gui_modal(state,memory,modal);
    if(wait_message)complete_call(state,memory,1);
    return std::nullopt;
}
void WindowsServices::wait_gui_input(GuestState& state,GuestMemory& memory,ThreadWait wait,std::uint64_t modal) {
    if(modal)start_callbacks(state,memory,{},Continuation::GuiModalDispatch,modal);
    auto& thread=threads_.items.at(threads_.current);wait.kind=ThreadWaitKind::GuiInput;
    if(!runtime_.callbacks.empty() && state.rip==resolve("internal-gui-drag","ReadMessage")){
        const auto& frame=runtime_.callbacks.back();
        if(frame.continuation==Continuation::GuiDragDetection)wait.gui_drag_detection=frame.value;
    }
    if(!runtime_.callbacks.empty() && state.rip==resolve("internal-window-interaction","ReadMessage") && runtime_.callbacks.back().continuation==Continuation::GuiMoveSize)wait.gui_move_size=runtime_.callbacks.back().value;
    thread.wait=std::move(wait);thread.status=ThreadStatus::Waiting;schedule(state,memory);
}
}
