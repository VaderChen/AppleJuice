#include "shared_window_order.hpp"
#include "x64arm/windows_services.hpp"
#include "gui_lifecycle_trace.hpp"
#include "x64arm/windows_geometry.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <optional>

namespace x64arm {
namespace {
std::uint64_t xy(std::int64_t x,std::int64_t y){return (static_cast<std::uint64_t>(x)&65535U)|((static_cast<std::uint64_t>(y)&65535U)<<16);}
std::int32_t integer(std::uint64_t value){return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(value));}
bool button_down(unsigned message){return message==0x201 || message==0x203 || message==0x204 || message==0x206 || message==0x207 || message==0x209 || message==0x20b || message==0x20d;}
void trace_mouse_pipeline(const char* stage,std::uint64_t process,std::uint64_t id,std::uint64_t thread,const GuiMouseInput& input) {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_TRACE_MOUSE_PIPELINE");return value && *value && std::string_view(value)!="0";}();
    if(!enabled)return;
    const auto wall=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::fprintf(stderr,"[mouse-pipeline] stage=%s unix_us=%lld guest_pid=%llu id=%llu thread=%llu hwnd=%llx message=%x phase=%u input_order=%llu\n",
        stage,static_cast<long long>(wall),static_cast<unsigned long long>(process),static_cast<unsigned long long>(id),static_cast<unsigned long long>(thread),
        static_cast<unsigned long long>(input.message.window),input.message.message,static_cast<unsigned>(input.stage),
        static_cast<unsigned long long>(input.message.input_order));
}
void trace_move_size(const char* stage,std::uint64_t id,std::uint64_t thread,std::uint64_t window,
                     std::uint64_t capture,std::uint64_t generation,std::uint64_t expected,unsigned phase,std::uint64_t value) {
    static const bool enabled=std::getenv("X64ARM_TRACE_NATIVE_POINTER")!=nullptr;if(!enabled)return;
    const auto wall=std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::fprintf(stderr,"[move-size] stage=%s unix_time=%.9f id=%llu thread=%llu hwnd=%llx capture=%llx generation=%llu expected=%llu phase=%u value=%llx\n",
        stage,wall,static_cast<unsigned long long>(id),static_cast<unsigned long long>(thread),static_cast<unsigned long long>(window),static_cast<unsigned long long>(capture),
        static_cast<unsigned long long>(generation),static_cast<unsigned long long>(expected),phase,static_cast<unsigned long long>(value));
}
}
std::span<const WindowsServiceDescriptor> gui_move_size_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{{"internal-window-interaction","ReadMessage",4},{"internal-window-interaction","ActivateFocus",1},{"internal-window-interaction","StateChanged",2}};return table;
}
std::uint64_t WindowsServices::gui_root_window(std::uint64_t handle)const {
    for(unsigned depth=0;depth<64;++depth){const auto window=gui_.windows.find(handle);if(window==gui_.windows.end())return 0;
        if(!window->second.parent)return handle;handle=window->second.parent;}
    return 0;
}
// 其他程序有顯示中的視窗疊在上方；常駐置頂的視窗本來就在上方，不算。
bool WindowsServices::foreign_window_above(std::uint64_t handle){
    if(!shared_windows_)return false;
    for(const auto item:snapshot_window_order(shared_windows_.get(),{})){
        if(item==handle)return false;
        if(gui_.windows.contains(item))continue;
        if(const auto info=shared_gui_window(item,false);info && info->visible && info->show!=2 && !(info->ex_style&8U))return true;
    }
    return false;
}
void WindowsServices::raise_gui_window(std::uint64_t handle){
    const auto found=gui_.windows.find(handle);if(found==gui_.windows.end())return;
    // 宿主前景可能比疊放順序先更新，瀏覽器核心收到前景通知時算到的仍是舊順序；提到其他程序上方後再通知一次。
    if(foreign_window_above(handle))gui_.event_tracking.foreground=0;
    std::vector<std::uint64_t> group;
    // 同一 owner 群組仍保持 popup 在 owner 上方，不能把 owner 蓋到 popup 上。
    const auto owned=[&](std::uint64_t item){for(unsigned n=0;n<64 && item;++n){if(item==handle)return true;const auto entry=gui_.windows.find(item);if(entry==gui_.windows.end() || entry->second.parent)break;item=entry->second.owner;}return false;};
    for(const auto item:gui_.z_order)if(owned(item))group.push_back(item);
    for(const auto item:group)std::erase(gui_.z_order,item);
    auto position=gui_.z_order.begin();
    if(!(found->second.ex_style&8U))while(position!=gui_.z_order.end()){
        const auto item=gui_.windows.find(*position);if(item!=gui_.windows.end() && !item->second.parent && !(item->second.ex_style&8U))break;++position;}
    gui_.z_order.insert(position,group.begin(),group.end());
    // 共用順序以所有程序的置頂視窗為界；本程序的置頂視窗可能隱藏在順序後段，不能拿來當位置。
    std::uint64_t after=0;
    if(shared_windows_ && !(found->second.ex_style&8U))for(const auto item:snapshot_window_order(shared_windows_.get(),{})){
        if(std::find(group.begin(),group.end(),item)!=group.end())continue;
        const auto info=shared_gui_window(item,false);if(!info || info->parent)continue;
        if(!(info->ex_style&8U))break;
        after=item;
    }
    for(const auto item:group){publish_window_order(shared_windows_.get(),item,after);after=item;}
    if(native_gui_)for(auto it=group.rbegin();it!=group.rend();++it)native_gui_->reorder(*it,0);
}
std::vector<GuestCallback> WindowsServices::activate_gui_window(std::uint64_t handle,bool mouse,bool native){
    detail::trace_gui_lifecycle("activate",gui_,process_id(),threads_.current,handle,(mouse?1U:0U)|(native?2U:0U));
    std::vector<GuestCallback> callbacks;const auto previous=gui_.active;
    gui_.active=handle;present_gui_cursor();poll_desktop_notifications();
    for(auto owner=handle,depth=UINT64_C(0);owner && depth<64;++depth){const auto entry=gui_.windows.find(owner);if(entry==gui_.windows.end() || entry->second.parent)break;entry->second.last_active_popup=handle;owner=entry->second.owner;}
    const auto notify=[&](std::uint64_t target,unsigned message,std::uint64_t wp,std::uint64_t lp){
        const auto found=gui_.windows.find(target);if(found!=gui_.windows.end())callbacks.push_back({resolve("user32.dll",found->second.unicode?"SendMessageW":"SendMessageA").value,{target,message,wp,lp}});
    };
    if(previous!=handle){
        const auto old=gui_.windows.find(previous),current=gui_.windows.find(handle);
        // WM_ACTIVATEAPP：啟用移到另一個執行緒（含程序第一次啟用）時，先通知舊執行緒的頂層視窗停用、
        // 新執行緒的頂層視窗啟用（lParam 為另一方的執行緒識別碼），再送 WM_NCACTIVATE／WM_ACTIVATE。
        // 依此設定「程式在前景」旗標的遊戲，沒有它會停在 WaitMessage 不更新畫面。
        const auto old_thread=old!=gui_.windows.end()?std::optional<std::uint64_t>{old->second.thread}:std::nullopt;
        const auto new_thread=current!=gui_.windows.end()?std::optional<std::uint64_t>{current->second.thread}:std::nullopt;
        if(old_thread!=new_thread){
            const auto old_id=old_thread?thread_identifier(*old_thread):0U,new_id=new_thread?thread_identifier(*new_thread):0U;
            const auto targets=gui_broadcast_targets();
            if(old_thread)for(const auto target:targets)if(gui_.windows.at(target).thread==*old_thread)notify(target,0x1c,0,new_id);
            if(new_thread)for(const auto target:targets)if(gui_.windows.at(target).thread==*new_thread)notify(target,0x1c,1,old_id);
        }
        notify(previous,0x86,0,handle);
        notify(previous,6,old!=gui_.windows.end() && old->second.show_command==2?0x10000U:0U,handle);
        notify(handle,0x86,1,previous);
        notify(handle,6,(mouse?2U:1U)|(current!=gui_.windows.end() && current->second.show_command==2?0x10000U:0U),previous);
    }
    // 啟用通知送完後，焦點若不在新的作用中視窗內就設到該視窗（Windows 的啟用流程本身會做，不依賴視窗程序把 WM_ACTIVATE 交給
    // DefWindowProc）。自行處理 WM_ACTIVATE 且每幀以 GetFocus 判斷是否接受輸入的程式，少了這一步永遠讀不到輸入。
    // 視窗程序已在通知中把焦點設給自己或子視窗時不再變更（由 ActivateFocus 在回呼當下判斷）。
    if(previous!=handle && handle && gui_.windows.contains(handle))callbacks.push_back({resolve("internal-window-interaction","ActivateFocus").value,{handle}});
    if(handle){raise_gui_window(handle);if(native && native_gui_){native_gui_->activate(handle);if(gui_root_window(gui_.focus)==handle)native_gui_->focus(gui_.focus);}}
    return callbacks;
}
void WindowsServices::queue_gui_mouse(GuiMessage message,bool native_activation){
    const auto target=gui_.windows.find(message.window);if(target==gui_.windows.end())return;
    if(message.queue_priority==1 && !message.input_order)message.input_order=gui_.next_input_order++;
    if(!message.injected)message.queued_time=static_cast<std::uint32_t>(runtime_.clock_ticks/10000);
    if(!native_activation){
        if(!message.keyboard_snapshot){
            auto snapshot=gui_.input_keyboard;
            for(const auto [key,flag]:std::array<std::pair<unsigned,unsigned>,5>{{{1,1},{2,2},{4,16},{5,32},{6,64}}})snapshot[key]=static_cast<std::uint8_t>((snapshot[key]&1U)|((message.wparam&flag)?0x80U:0U));
            for(const auto [key,flag]:std::array<std::pair<unsigned,unsigned>,3>{{{16,1},{17,2},{18,4}}})snapshot[key]=static_cast<std::uint8_t>((snapshot[key]&1U)|((message.modifiers&flag)?0x80U:0U));
            gui_.input_keyboard=snapshot;message.keyboard_snapshot=snapshot;
        }
        if(!message.screen_point){const bool screen=message.message==0x20a || message.message==0x20e || (message.message>=0xa0 && message.message<=0xad);
            auto point=message.has_point?message.point:std::array<std::int32_t,2>{static_cast<std::int16_t>(message.lparam),static_cast<std::int16_t>(message.lparam>>16)};
            const auto origin=screen?std::array<std::int64_t,2>{}:gui_client_origin(gui_,message.window);
            for(unsigned i=0;i<2;++i)message.point[i]=static_cast<std::int32_t>(std::clamp<std::int64_t>(origin[i]+point[i],INT32_MIN,INT32_MAX));
        }
        message.has_point=true;message.screen_point=true;message.queued_cursor=message.point;gui_.pointer_position=message.point;
        // GetMouseMovePointsEx：原生、SendInput 與觸控／筆轉成的移動都在合併前記錄。
        if(message.message==0x200 && message.queue_priority==1 && !(message.injected && message.source_device==2))record_mouse_move_point(message.point[0],message.point[1],message.queued_time,message.input_extra.value_or(0));
    }
    // 原生及 SendInput 共用尚未派送的移動槽。Windows 在取訊息時才為最新位置做
    // 命中測試；逐筆回放舊座標會讓拖曳、hover 與後續按鈕事件排在過時輸入後面。
    // 只合併相鄰且狀態相同的移動，保留鍵盤／按鈕邊界、來源與額外資訊；已進入
    // 回呼或已由 PeekMessage 具體化到 gui_.queue 的訊息，均不在此覆寫。
    if(!native_activation && message.message==0x200 && !message.mouse_no_coalesce && message.input_order && !gui_.mouse_inputs.empty()){
        auto& previous=gui_.mouse_inputs.rbegin()->second;const auto& older=previous.message;
        if(!previous.active && !previous.native_activation && previous.thread==target->second.thread &&
           older.message==message.message && older.window==message.window && !older.mouse_no_coalesce &&
           older.input_order+1==message.input_order && older.injected==message.injected &&
           older.wparam==message.wparam && older.modifiers==message.modifiers &&
           older.keyboard_snapshot==message.keyboard_snapshot && older.input_extra==message.input_extra){
            previous.message=std::move(message);trace_mouse_pipeline("coalesce",process_id(),gui_.mouse_inputs.rbegin()->first,previous.thread,previous);return;
        }
    }
    if(gui_.mouse_inputs.size()>=10000)throw HostCallFault("待處理滑鼠輸入超過上限");
    GuiMouseInput operation;operation.message=std::move(message);operation.thread=target->second.thread;operation.native_activation=native_activation;
    const auto id=gui_.next_object++;
    trace_mouse_pipeline("queue",process_id(),id,operation.thread,operation);
    gui_.mouse_inputs.emplace(id,std::move(operation));
}
bool WindowsServices::dispatch_gui_mouse(GuestState& state,GuestMemory& memory,std::uint64_t modal,bool wait_message){
    // 先讓程式處理較早的按下事件；其中的 SetCapture／SC_MOVE 必須影響後續移動。
    if(std::any_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& message){return message.queue_priority==1 && ((message.message>=0x200 && message.message<=0x20e) || (message.message>=0xa0 && message.message<=0xad)) && gui_message_matches(message,threads_.current);}))return false;
    for(auto& [id,input]:gui_.mouse_inputs)if(input.thread==threads_.current && !input.active){
        // 回呼未能啟動（協調者本地服務改走完整路徑重做等）時還原輸入，否則它會一直標記為處理中而不再派送。
        const auto saved=input;
        try {
            trace_mouse_pipeline("dispatch",process_id(),id,threads_.current,input);
            input.active=true;input.modal=modal;input.wait_message=wait_message;
            if(input.native_activation){input.stage=GuiMouseInput::Stage::Commit;input.root=gui_root_window(input.message.window);
                auto calls=activate_gui_window(input.root,false,false);start_callbacks(state,memory,std::move(calls),Continuation::GuiMouseInput,id);return true;}
            if(gui_.capture && gui_.windows.contains(gui_.capture))input.message.window=gui_.capture;
            const auto target=gui_.windows.find(input.message.window);
            if(target==gui_.windows.end()){input.stage=GuiMouseInput::Stage::Commit;input.eat=true;start_callbacks(state,memory,{},Continuation::GuiMouseInput,id);return true;}
            input.tested.push_back(input.message.window);input.root=gui_root_window(input.message.window);
            const auto send=resolve("user32.dll",target->second.unicode?"SendMessageW":"SendMessageA").value;
            start_callbacks(state,memory,{{send,{input.message.window,0x84,0,xy(input.message.point[0],input.message.point[1])}}},Continuation::GuiMouseInput,id);return true;
        }catch(...){input=saved;trace_mouse_pipeline("retry",process_id(),id,threads_.current,input);throw;}
    }
    return false;
}
std::optional<std::uint32_t> WindowsServices::resume_gui_mouse(GuestState& state,GuestMemory& memory,std::uint64_t id,std::uint64_t value){
    const auto found=gui_.mouse_inputs.find(id);if(found==gui_.mouse_inputs.end())return std::nullopt;
    auto& input=found->second;auto& message=input.message;
    trace_mouse_pipeline("resume",process_id(),id,threads_.current,input);
    const auto callback=[&](GuiMouseInput::Stage stage,std::vector<GuestCallback> calls){input.stage=stage;start_callbacks(state,memory,std::move(calls),Continuation::GuiMouseInput,id);};
    const auto finish=[&](){const auto modal=input.modal;const bool wait=input.wait_message;gui_.mouse_inputs.erase(id);if(modal)return advance_gui_modal(state,memory,modal);if(wait)complete_call(state,memory,1);return std::optional<std::uint32_t>{};};
    if(!gui_.windows.contains(message.window))return finish();
    if(input.stage==GuiMouseInput::Stage::Hit){
        input.hit=gui_.capture==message.window?1:integer(value);
        if(input.hit==-1){ // HTTRANSPARENT 只向同一執行緒的底層兄弟／父視窗轉送。
            const auto& current=gui_.windows.at(message.window);bool below=false;
            for(const auto candidate:gui_.z_order){if(candidate==message.window){below=true;continue;}if(!below)continue;
                const auto target=gui_.windows.find(candidate);if(target==gui_.windows.end() || target->second.parent!=current.parent || target->second.thread!=input.thread || !target->second.visible || !target->second.enabled || std::find(input.tested.begin(),input.tested.end(),candidate)!=input.tested.end() || !gui_window_hit(gui_,candidate,message.point[0],message.point[1]))continue;
                message.window=candidate;input.root=gui_root_window(candidate);input.tested.push_back(candidate);
                callback(GuiMouseInput::Stage::Hit,{{resolve("user32.dll",target->second.unicode?"SendMessageW":"SendMessageA").value,{candidate,0x84,0,xy(message.point[0],message.point[1])}}});return std::nullopt;
            }
            if(current.parent && gui_.windows.contains(current.parent) && std::find(input.tested.begin(),input.tested.end(),current.parent)==input.tested.end()){
                message.window=current.parent;input.tested.push_back(message.window);callback(GuiMouseInput::Stage::Hit,{{resolve("user32.dll","SendMessageW").value,{message.window,0x84,0,xy(message.point[0],message.point[1])}}});return std::nullopt;}
        }
        if(input.hit<=0)return finish();
        // 點擊已在作用中的視窗不重送啟用訊息，但仍要回到其他程序的視窗上方。
        if(button_down(message.message) && gui_.active==input.root && !gui_.capture && foreign_window_above(input.root))raise_gui_window(input.root);
        if(button_down(message.message) && (gui_.active!=input.root || (native_gui_ && !native_gui_->input_active())) && !gui_.capture){
            callback(GuiMouseInput::Stage::Activate,{{resolve("user32.dll",gui_.windows.at(message.window).unicode?"SendMessageW":"SendMessageA").value,{message.window,0x21,input.root,static_cast<std::uint32_t>(input.hit)|(std::uint64_t{message.message}<<16)}}});return std::nullopt;
        }
    }else if(input.stage==GuiMouseInput::Stage::Activate){
        const auto response=static_cast<std::uint32_t>(value);input.eat=response==2 || response==4;
        if((response==1 || response==2) && gui_.windows.contains(input.root) && !(gui_.windows.at(input.root).ex_style&0x08000000U)){
            callback(GuiMouseInput::Stage::Commit,activate_gui_window(input.root,true));return std::nullopt;
        }
    }
    if(!input.eat && !input.native_activation){
        classify_gui_click(memory,message,input.hit);
        const bool wheel=message.message==0x20a || message.message==0x20e;
        if(input.hit!=1 && !wheel){message.message-=0x160U;message.wparam=static_cast<std::uint32_t>(input.hit)|(message.wparam&0xffff0000U);message.lparam=xy(message.point[0],message.point[1]);}
        else {const auto origin=wheel?std::array<std::int64_t,2>{}:gui_client_origin(gui_,message.window);message.lparam=xy(message.point[0]-origin[0],message.point[1]-origin[1]);}
        // 游標位置已在原始輸入抵達時更新；延後派送只使用該筆訊息保存的座標。
        enqueue_gui_message(message,false);
    }
    return finish();
}
bool WindowsServices::gui_move_size_interrupted(std::uint64_t id)const {
    const auto found=gui_.move_sizes.find(id);if(found==gui_.move_sizes.end())return true;
    return !gui_.windows.contains(found->second.window) || gui_.capture!=found->second.window || gui_.capture_generation!=found->second.capture_generation;
}
void WindowsServices::discard_gui_move_size(GuestMemory& memory,const GuestState& state,std::uint64_t id){
    const auto found=gui_.move_sizes.find(id);if(found==gui_.move_sizes.end())return;const auto operation=found->second;gui_.move_sizes.erase(found);
    trace_move_size("discard",id,threads_.current,operation.window,gui_.capture,gui_.capture_generation,operation.capture_generation,static_cast<unsigned>(operation.stage),0);
    if(gui_.capture==operation.window && gui_.capture_generation==operation.capture_generation){gui_.capture=0;++gui_.capture_generation;}
    if(operation.buffer)free_heap(memory,operation.buffer,state);
}
std::optional<std::uint32_t> WindowsServices::invoke_gui_move_size(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall call(state,memory,service);
    if(service.symbol=="ActivateFocus"){
        const auto handle=call(0);const auto window=gui_.windows.find(handle);
        if(window==gui_.windows.end() || gui_.active!=handle || window->second.show_command==2 || gui_root_window(gui_.focus)==handle){
            call.return_to(state,0);return std::nullopt;}
        return invoke_gui_support(state,memory,{"user32.dll","SetFocus",1});
    }
    if(service.symbol=="StateChanged"){
        const auto window=gui_.windows.find(call(0));
        if(window==gui_.windows.end() || window->second.destroying || !window->second.procedure){call.return_to(state,0);return std::nullopt;}
        GuiWindowPosition item;item.window=call(0);item.flags=static_cast<std::uint32_t>(call(1));
        return start_gui_window_pos(state,memory,{item},true);
    }
    if(runtime_.callbacks.empty() || runtime_.callbacks.back().continuation!=Continuation::GuiMoveSize || gui_move_size_interrupted(runtime_.callbacks.back().value)){call.return_to(state,UINT32_MAX);return std::nullopt;}
    return invoke_gui(state,memory,{"user32.dll","GetMessageW",4});
}
std::optional<std::uint32_t> WindowsServices::begin_gui_move_size(GuestState& state,GuestMemory& memory,std::uint64_t handle,std::uint32_t command,std::uint64_t point){
    trace_move_size("begin",gui_.move_sizes.size(),threads_.current,handle,gui_.capture,gui_.capture_generation,0,command,point);
    const auto window=gui_.windows.find(handle);const auto edge=(command&0xfff0U)==0xf000U?((command&15U)?command&15U:8U):0U;
    if(window==gui_.windows.end() || !window->second.enabled || window->second.show_command!=1 || (edge && !(window->second.style&0x40000U)) || edge>8){complete_call(state,memory,0);return std::nullopt;}
    if(std::any_of(gui_.move_sizes.begin(),gui_.move_sizes.end(),[&](const auto& item){return item.second.thread==threads_.current;})){complete_call(state,memory,0);return std::nullopt;}
    const auto buffer=allocate_heap(memory,104);if(!buffer){last_error_=8;complete_call(state,memory,0);return std::nullopt;}
    GuiMoveSize operation;operation.window=handle;operation.thread=threads_.current;operation.buffer=buffer;operation.edge=edge;operation.keyboard=!(command&15U);
    const auto outer=gui_outer_size(window->second);const auto origin=gui_client_origin(gui_,handle);const auto inset=gui_frame_insets(window->second);
    operation.original={static_cast<std::int32_t>(origin[0]-inset.left),static_cast<std::int32_t>(origin[1]-inset.top),static_cast<std::int32_t>(origin[0]-inset.left+outer[0]),static_cast<std::int32_t>(origin[1]-inset.top+outer[1])};
    operation.start=operation.point=point?std::array<std::int32_t,2>{static_cast<std::int16_t>(point),static_cast<std::int16_t>(point>>16)}:gui_.pointer_position;
    operation.capture_generation=gui_.capture_generation+(gui_.capture==handle?0U:1U);
    // MINMAXINFO 與 RECT 均在可重入操作自己的客體記憶體內。
    for(unsigned i=0;i<10;++i)memory.store(GuestAddress{buffer+64+i*4},32,i==6 || i==7?1U:i==8 || i==9?8192U:0U);
    const auto id=gui_.next_object++;gui_.move_sizes.emplace(id,operation);
    trace_move_size("created",id,threads_.current,handle,gui_.capture,gui_.capture_generation,operation.capture_generation,static_cast<unsigned>(operation.stage),0);
    const auto send=resolve("user32.dll",window->second.unicode?"SendMessageW":"SendMessageA").value;
    start_callbacks(state,memory,{{send,{handle,0x24,0,buffer+64}},{resolve("user32.dll","SetCapture").value,{handle}},{send,{handle,0x231,0,0}}},Continuation::GuiMoveSize,id);return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::resume_gui_move_size(GuestState& state,GuestMemory& memory,std::uint64_t id,std::uint64_t value){
    const auto found=gui_.move_sizes.find(id);if(found==gui_.move_sizes.end()){complete_call(state,memory,0);return std::nullopt;}
    auto& operation=found->second;using Stage=GuiMoveSize::Stage;const auto buffer=operation.buffer,handle=operation.window;
    trace_move_size("resume",id,threads_.current,handle,gui_.capture,gui_.capture_generation,operation.capture_generation,static_cast<unsigned>(operation.stage),value);
    const auto send=resolve("user32.dll",gui_.windows.contains(handle) && !gui_.windows.at(handle).unicode?"SendMessageA":"SendMessageW").value;
    const auto callback=[&](Stage stage,std::vector<GuestCallback> calls){operation.stage=stage;start_callbacks(state,memory,std::move(calls),Continuation::GuiMoveSize,id);};
    const auto finish=[&](){const auto quit=operation.quit;const auto code=operation.quit_code;discard_gui_move_size(memory,state,id);if(quit)start_callbacks(state,memory,{{resolve("user32.dll","PostQuitMessage").value,{code}}},Continuation::Return,0);else complete_call(state,memory,0);};
    const auto position=[&](Stage stage,const std::array<std::int32_t,4>& rect){
        const auto parent=gui_.windows.at(handle).parent;const auto origin=parent?gui_client_origin(gui_,parent):std::array<std::int64_t,2>{};
        callback(stage,{{resolve("user32.dll","SetWindowPos").value,{handle,0,static_cast<std::uint32_t>(rect[0]-origin[0]),static_cast<std::uint32_t>(rect[1]-origin[1]),static_cast<std::uint32_t>(rect[2]-rect[0]),static_cast<std::uint32_t>(rect[3]-rect[1]),0x14U|(!operation.edge?1U:0U)}}});
    };
    if(operation.stage==Stage::Exit){finish();return std::nullopt;}
    if(operation.stage==Stage::Release){if(gui_.windows.contains(handle))callback(Stage::Exit,{{send,{handle,0x232,0,0}}});else finish();return std::nullopt;}
    bool end=operation.stage==Stage::Restore || gui_move_size_interrupted(id) || (operation.nested_end && (operation.cancel || operation.quit));
    bool moved=false;
    if(!end && operation.stage!=Stage::Rect){
        if(operation.nested_point){operation.point=*operation.nested_point;operation.nested_point.reset();moved=true;}
        // 同一個巢狀 pump 若取走 MOVE 與 UP，先提交最後座標，再配對退出。
        if(operation.nested_end && !moved)end=true;
    }
    if(operation.stage==Stage::Read && !end){
        const auto message=static_cast<unsigned>(memory.load(GuestAddress{buffer+(x86_?4:8)},32));const auto wp=memory.load(GuestAddress{buffer+(x86_?8:16)},x86_?32:64);
        trace_move_size("message",id,threads_.current,handle,gui_.capture,gui_.capture_generation,operation.capture_generation,message,wp);
        if(static_cast<std::uint32_t>(value)==UINT32_MAX)end=true;
        else if(!value){end=true;operation.quit=true;operation.quit_code=static_cast<std::uint32_t>(wp);}
        else if(message==0x202 || message==0xa2 || message==0x1f || message==0x215)end=true;
        else if(message==0x100 || message==0x104){
            if(wp==27){end=true;operation.cancel=true;}
            else if(wp==13)end=true;
            else if(wp>=37 && wp<=40){const auto step=(threads_.input_queue(threads_.current).keys[17]&0x80U)?1:10;operation.point[wp==37 || wp==39?0:1]+=wp==37 || wp==38?-step:step;moved=true;}
        }else if(message==0x200 || message==0xa0){
            for(unsigned i=0;i<2;++i)operation.point[i]=integer(memory.load(GuestAddress{buffer+(x86_?20:36)+i*4},32));moved=true;
        }else {callback(Stage::Dispatch,{{resolve("user32.dll","TranslateMessage").value,{buffer}},{resolve("user32.dll","DispatchMessageW").value,{buffer}}});return std::nullopt;}
    }
    if(end){
        if(operation.cancel && operation.stage!=Stage::Restore && gui_.windows.contains(handle)){position(Stage::Restore,operation.original);return std::nullopt;}
        if(gui_.capture==handle && gui_.capture_generation==operation.capture_generation)callback(Stage::Release,{{resolve("user32.dll","ReleaseCapture").value,{}}});
        else if(gui_.windows.contains(handle))callback(Stage::Exit,{{send,{handle,0x232,0,0}}});else finish();return std::nullopt;
    }
    if(operation.stage==Stage::Rect){std::array<std::int32_t,4> rect{};for(unsigned i=0;i<4;++i)rect[i]=integer(memory.load(GuestAddress{buffer+48+i*4},32));position(Stage::Position,rect);return std::nullopt;}
    if(moved){
        auto rect=operation.original;const auto dx=std::int64_t{operation.point[0]}-operation.start[0],dy=std::int64_t{operation.point[1]}-operation.start[1];const auto edge=operation.edge;
        const auto change=[&](unsigned index,std::int64_t delta){rect[index]=static_cast<std::int32_t>(std::clamp<std::int64_t>(std::int64_t{rect[index]}+delta,INT32_MIN,INT32_MAX));};
        if(!edge){change(0,dx);change(2,dx);change(1,dy);change(3,dy);}
        else {
            const bool left=edge==1 || edge==4 || edge==7,right=edge==2 || edge==5 || edge==8,top=edge>=3 && edge<=5,bottom=edge>=6;
            if(left)change(0,dx);if(right)change(2,dx);if(top)change(1,dy);if(bottom)change(3,dy);
            for(unsigned axis=0;axis<2;++axis){const auto minimum=std::clamp(integer(memory.load(GuestAddress{buffer+88+axis*4},32)),1,8192),maximum=std::clamp(integer(memory.load(GuestAddress{buffer+96+axis*4},32)),minimum,8192);
                const auto size=std::clamp<std::int64_t>(std::int64_t{rect[axis+2]}-rect[axis],minimum,maximum);if(axis?top:left)rect[axis]=integer(static_cast<std::uint32_t>(rect[axis+2]-size));else rect[axis+2]=integer(static_cast<std::uint32_t>(rect[axis]+size));}
        }
        for(unsigned i=0;i<4;++i)memory.store(GuestAddress{buffer+48+i*4},32,static_cast<std::uint32_t>(rect[i]));
        callback(Stage::Rect,{{send,{handle,edge?0x214U:0x216U,edge,buffer+48}}});return std::nullopt;
    }
    callback(Stage::Read,{{resolve("internal-window-interaction","ReadMessage").value,{buffer,0,0,0}}});return std::nullopt;
}
}
