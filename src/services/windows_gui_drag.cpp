#include "x64arm/windows_services.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <bit>

namespace x64arm {
std::span<const WindowsServiceDescriptor> gui_drag_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        // POINT 是值參數：Win32 佔兩個 DWORD，Win64 佔一個 64 位元暫存器。
        {"user32.dll","DragDetect",2,2},{"win32u.dll","NtUserDragDetect",3,0,0,0x6},
        // DragObject(hwndParent, hwndFrom, fmt, data, hcur)：舊式物件拖放（DROPSTRUCT 與 WM_QUERYDROPOBJECT 系列訊息）。
        {"user32.dll","DragObject",5,0,0,0x4},{"win32u.dll","NtUserDragObject",5,0,0,0x4},
        {"internal-gui-drag","ReadMessage",4}};
    return table;
}
bool WindowsServices::gui_drag_interrupted(std::uint64_t id) const {
    const auto found=gui_.drag_detections.find(id);if(found==gui_.drag_detections.end())return true;
    const auto& operation=found->second;
    if(!gui_.windows.contains(operation.window) || gui_.capture!=operation.window || gui_.capture_generation!=operation.capture_generation)return true;
    // 先處理已排入的輸入快照；不能以較晚的實體 button-up 取消較早的有效移動。
    const bool queued_mouse=std::any_of(gui_.mouse_inputs.begin(),gui_.mouse_inputs.end(),[&](const auto& item){return item.second.thread==operation.thread && !item.second.native_activation;}) || std::any_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& message){
        return message.message>=0x200 && message.message<=0x20e && gui_message_matches(message,operation.thread);
    });
    return !queued_mouse && !(gui_.async_keyboard[1]&0x80U);
}
void WindowsServices::discard_gui_drag(GuestMemory& memory,const GuestState& state,std::uint64_t id){
    const auto found=gui_.drag_detections.find(id);if(found==gui_.drag_detections.end())return;
    const auto operation=found->second;gui_.drag_detections.erase(found);
    if(gui_.capture==operation.window && gui_.capture_generation==operation.capture_generation){gui_.capture=0;++gui_.capture_generation;}
    if(operation.message_buffer)free_heap(memory,operation.message_buffer,state);
}
std::optional<std::uint32_t> WindowsServices::invoke_gui_drag(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.symbol=="DragObject" || service.symbol=="NtUserDragObject"){
        // 擷取滑鼠追蹤到左鍵放開：每個位置以 WM_QUERYDROPOBJECT（0x22B，wParam 為是否在非工作區）由游標下的視窗往上詢問到 hwndParent，
        // 第一個回非零者成為接收端；游標換成 hcur（沒有接收端時為 IDC_NO）；來源收到 WM_DRAGLOOP（0x22D，wParam 為是否有接收端），
        // 接收端改變時舊的收到 WM_DRAGSELECT(FALSE)、新的收到 WM_DRAGSELECT(TRUE)（0x22E），未改變時收到 WM_DRAGMOVE（0x22F）。
        // 放開時對接收端送 WM_DROPOBJECT（0x22A，wParam 為來源視窗）並回傳其結果；Esc、WM_CANCELMODE 或失去擷取時取消並回 0。
        // lParam 都是 DROPSTRUCT｛hwndSource, hwndSink, wFmt, dwData, ptDrop（接收端工作區座標）, dwControlData｝。其他訊息照常分派。
        return nested_continuation(state,memory,service.symbol,[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
            const auto parent=call(0),source=call(1),format=call(2),data=call(3),cursor=call(4);
            if(!gui_.windows.contains(source) || (parent && !gui_.windows.contains(parent))){last_error_=1400;co_return finish(0);}
            const auto user=[&](std::string_view api,std::vector<std::uint64_t> args)->service_callback::Task<std::uint64_t>{
                co_return co_await service_callback::call_value(resolve("user32.dll",api).value,std::move(args));};
            GuestScratch scratch(*this,m,s);
            const unsigned drop_size=x86_?28:48,message_size=x86_?28:48;
            const auto drop=scratch.allocate(drop_size),previous=scratch.allocate(drop_size),message=scratch.allocate(message_size),point=scratch.allocate(8),rect=scratch.allocate(16);
            if(!drop || !previous || !message || !point || !rect){last_error_=8;co_return finish(0);}
            m.fill(GuestAddress{drop},0,drop_size);
            const unsigned sink_at=unit,format_at=2*unit,data_at=3*unit,point_at=4*unit;
            m.store(GuestAddress{drop},bits,source);m.store(GuestAddress{drop+format_at},32,format);m.store(GuestAddress{drop+data_at},bits,data);
            const auto refuse=co_await user("LoadCursorW",{0,32648}); // IDC_NO
            const auto original=co_await user("GetCursor",{});const auto accepted=cursor?cursor:original;
            (void)co_await user("SetCapture",{source});
            // WM_CAPTURECHANGED／WM_CANCELMODE 是送出（sent）訊息，在取訊息時直接派送、不會成為取回的 MSG；所以每輪主動核對擷取仍屬本次拖曳
            //（擷取世代與 DragDetect、comctl 讀取模式相同），並以有限等候取訊息，讓擷取在等候期間被撤銷時也能結束。
            const auto generation=gui_.capture_generation;
            const auto captured=[this,source,generation]{return gui_.capture==source && gui_.capture_generation==generation && gui_.windows.contains(source);};
            std::uint64_t current=0,result=0;bool dropped=false,quit=false;std::uint64_t quit_code=0;
            for(;;){
                if(!captured())break; // 擷取被撤銷或來源視窗已銷毀：取消，回 0
                if(!(co_await user("PeekMessageW",{message,0,0,0,1})&UINT32_MAX)){ // PM_REMOVE
                    if((co_await user("MsgWaitForMultipleObjectsEx",{0,0,50,0x4ffU,4})&UINT32_MAX)==UINT32_MAX)break; // QS_ALLINPUT、MWMO_INPUTAVAILABLE
                    continue;
                }
                const auto code=static_cast<std::uint32_t>(m.load(GuestAddress{message+unit},32));const auto key=m.load(GuestAddress{message+2*unit},bits);
                if(code==0x12){quit=true;quit_code=key;break;} // WM_QUIT：結束拖曳後重新張貼
                // 0x1f／0x215 的 MSG 只在客體自行張貼時出現，同樣取消。
                if(((code==0x100 || code==0x104) && key==27) || code==0x1f || (code==0x215 && m.load(GuestAddress{message},bits)==source))break;
                if(code<0x200 || code>0x20e){(void)co_await user("TranslateMessage",{message});(void)co_await user("DispatchMessageW",{message});continue;}
                // MSG.pt（螢幕座標）。
                const auto x=static_cast<std::int32_t>(m.load(GuestAddress{message+(x86_?20:36)},32)),y=static_cast<std::int32_t>(m.load(GuestAddress{message+(x86_?24:40)},32));
                m.write(GuestAddress{previous},[&]{std::vector<std::uint8_t> bytes(drop_size);m.read(GuestAddress{drop},bytes);return bytes;}());
                std::uint64_t sink=0;
                m.store(GuestAddress{point},32,static_cast<std::uint32_t>(x));m.store(GuestAddress{point+4},32,static_cast<std::uint32_t>(y));
                auto window=co_await user("WindowFromPoint",{x86_?static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)):(static_cast<std::uint64_t>(static_cast<std::uint32_t>(y))<<32|static_cast<std::uint32_t>(x)),
                    static_cast<std::uint64_t>(static_cast<std::uint32_t>(y))});
                if(x86_)window&=UINT32_MAX;
                // 只在 hwndParent（為 0 時不限）之內詢問，由內往外。
                bool inside=!parent || window==parent || (window && (co_await user("IsChild",{parent,window})&UINT32_MAX));
                for(int depth=0;inside && window && depth<64;++depth){
                    m.store(GuestAddress{point},32,static_cast<std::uint32_t>(x));m.store(GuestAddress{point+4},32,static_cast<std::uint32_t>(y));
                    (void)co_await user("ScreenToClient",{window,point});
                    const auto cx=static_cast<std::int32_t>(m.load(GuestAddress{point},32)),cy=static_cast<std::int32_t>(m.load(GuestAddress{point+4},32));
                    (void)co_await user("GetClientRect",{window,rect});
                    const bool client=cx>=static_cast<std::int32_t>(m.load(GuestAddress{rect},32)) && cy>=static_cast<std::int32_t>(m.load(GuestAddress{rect+4},32)) &&
                        cx<static_cast<std::int32_t>(m.load(GuestAddress{rect+8},32)) && cy<static_cast<std::int32_t>(m.load(GuestAddress{rect+12},32));
                    m.store(GuestAddress{drop+sink_at},bits,window);m.store(GuestAddress{drop+point_at},32,static_cast<std::uint32_t>(cx));m.store(GuestAddress{drop+point_at+4},32,static_cast<std::uint32_t>(cy));
                    if(co_await user("SendMessageW",{window,0x22b,client?0U:1U,drop})){sink=window;break;}
                    if(window==parent)break;
                    window=co_await user("GetParent",{window});if(x86_)window&=UINT32_MAX;
                }
                if(!sink){m.store(GuestAddress{drop+sink_at},bits,0);m.store(GuestAddress{drop+point_at},32,static_cast<std::uint32_t>(x));m.store(GuestAddress{drop+point_at+4},32,static_cast<std::uint32_t>(y));}
                (void)co_await user("SetCursor",{sink?accepted:refuse});
                (void)co_await user("SendMessageW",{source,0x22d,sink?1U:0U,drop});
                if(sink!=current){
                    if(current)(void)co_await user("SendMessageW",{current,0x22e,0,previous});
                    current=sink;if(current)(void)co_await user("SendMessageW",{current,0x22e,1,drop});
                }else if(current)(void)co_await user("SendMessageW",{current,0x22f,0,drop});
                if(code==0x202){dropped=current!=0;break;}
            }
            if(captured())(void)co_await user("ReleaseCapture",{}); // 只釋放仍屬本次拖曳的擷取
            (void)co_await user("SetCursor",{original});
            if(dropped)result=co_await user("SendMessageW",{current,0x22a,source,drop});
            else if(current)(void)co_await user("SendMessageW",{current,0x22e,0,drop});
            if(quit)(void)co_await user("PostQuitMessage",{quit_code});
            co_return finish(result&UINT32_MAX);
        });
    }
    WindowsCall arg(state,memory,service);const auto fail=[&](std::uint32_t error){last_error_=error;arg.return_to(state,0);};
    if(service.family=="internal-gui-drag"){
        if(runtime_.callbacks.empty() || runtime_.callbacks.back().continuation!=Continuation::GuiDragDetection){last_error_=87;arg.return_to(state,UINT32_MAX);return std::nullopt;}
        const auto id=runtime_.callbacks.back().value;const auto found=gui_.drag_detections.find(id);
        if(found==gui_.drag_detections.end() || found->second.thread!=threads_.current || found->second.stage!=GuiDragDetection::Stage::Read || gui_drag_interrupted(id)){
            arg.return_to(state,UINT32_MAX);return std::nullopt;
        }
        // 保留共用 GetMessage 的 sent-message、輸入快照、hook、排程與客體 callback 契約。
        return invoke_gui(state,memory,{"user32.dll","GetMessageW",4});
    }
    const auto window=gui_.windows.find(arg(0));
    if(window==gui_.windows.end()){fail(1400);return std::nullopt;}
    if(window->second.thread!=threads_.current){fail(5);return std::nullopt;}
    if(!(threads_.input_queue(threads_.current).keys[1]&0x80U)){arg.return_to(state,0);return std::nullopt;}
    if(gui_.drag_detections.size()>=4096){fail(1816);return std::nullopt;}
    const auto buffer=allocate_heap(memory,x86_?28:48);if(!buffer){fail(8);return std::nullopt;}
    GuiDragDetection operation;operation.window=arg(0);operation.thread=threads_.current;operation.message_buffer=buffer;
    const auto point=arg(1);
    operation.client_coordinates=service.symbol=="NtUserDragDetect";
    const auto y=operation.client_coordinates?arg(2):point>>32;
    operation.detection=mouse_drag::Detection{{std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(point)),std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(y))},gui_.mouse_drag_width,gui_.mouse_drag_height};
    operation.capture_generation=gui_.capture_generation+(gui_.capture==operation.window?0U:1U);
    const auto id=gui_.next_object++;gui_.drag_detections.emplace(id,operation);
    start_callbacks(state,memory,{{resolve("user32.dll","SetCapture").value,{operation.window}}},Continuation::GuiDragDetection,id);
    return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::resume_gui_drag(GuestState& state,GuestMemory& memory,std::uint64_t id,std::uint64_t value){
    const auto found=gui_.drag_detections.find(id);
    if(found==gui_.drag_detections.end()){complete_call(state,memory,0);return std::nullopt;}
    auto& operation=found->second;using Stage=GuiDragDetection::Stage;using Result=mouse_drag::Detection::Result;
    const auto callback=[&](Stage stage,std::vector<GuestCallback> calls){operation.stage=stage;start_callbacks(state,memory,std::move(calls),Continuation::GuiDragDetection,id);};
    const auto finish=[&](){const auto result=operation.detection.result==Result::Dragged?1U:0U;const auto buffer=operation.message_buffer;gui_.drag_detections.erase(id);free_heap(memory,buffer,state);complete_call(state,memory,result);};
    if(operation.stage==Stage::RepostQuit){finish();return std::nullopt;}
    if(operation.stage==Stage::Release){
        if(operation.quit)callback(Stage::RepostQuit,{{resolve("user32.dll","PostQuitMessage").value,{operation.quit_code}}});
        else finish();
        return std::nullopt;
    }
    if(operation.stage==Stage::Read){
        if(static_cast<std::uint32_t>(value)==UINT32_MAX)operation.detection.cancel();
        else {
            const auto buffer=operation.message_buffer;const std::uint8_t bits=x86_?32:64;
            const auto message=memory.load(GuestAddress{buffer+(x86_?4:8)},32),key=memory.load(GuestAddress{buffer+(x86_?8:16)},bits);
            if(!value){operation.quit=true;operation.quit_code=static_cast<std::uint32_t>(key);operation.detection.cancel();}
            else if(message==0x200){
                if(operation.client_coordinates){
                    // NT 入口以工作區座標追蹤；WM_MOUSEMOVE 的 LPARAM 包含兩個帶正負號的 WORD。
                    const auto packed=memory.load(GuestAddress{buffer+(x86_?12:24)},32);
                    const auto x=std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(packed));
                    const auto y=std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(packed>>16));
                    operation.detection.move({x,y},true);
                }else{
                    const auto offset=x86_?20U:36U;
                    operation.detection.move({std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{buffer+offset},32))),std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{buffer+offset+4},32)))},key&1U);
                }
            }else if(message==0x202 || ((message==0x100 || message==0x104) && key==27) || ((message==0x1f || message==0x215) && memory.load(GuestAddress{buffer},bits)==operation.window))operation.detection.cancel();
            else {
                callback(Stage::Dispatch,{{resolve("user32.dll","TranslateMessage").value,{buffer}},{resolve("user32.dll","DispatchMessageW").value,{buffer}}});
                return std::nullopt;
            }
        }
    }
    if(operation.detection.result==Result::Tracking && gui_drag_interrupted(id))operation.detection.cancel();
    if(operation.detection.result==Result::Tracking){
        callback(Stage::Read,{{resolve("internal-gui-drag","ReadMessage").value,{operation.message_buffer,0,0,0}}});
    }else if(gui_.capture==operation.window && gui_.capture_generation==operation.capture_generation){
        callback(Stage::Release,{{resolve("user32.dll","ReleaseCapture").value,{}}});
    }else if(operation.quit){
        callback(Stage::RepostQuit,{{resolve("user32.dll","PostQuitMessage").value,{operation.quit_code}}});
    }else finish();
    return std::nullopt;
}
}
