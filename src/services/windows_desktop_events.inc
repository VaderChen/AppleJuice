// 桌面層級的視窗事件與可見性。SetWinEventHook 可收取所有程序的視窗事件；本程序的物件事件由 NotifyWinEvent 直接派送，
// 其他程序的事件在訊息輪詢時由共用視窗表的狀態差異產生（建立、銷毀、顯示、隱藏、移動、最小化、前景與遮蔽）。
// 前景、最小化與遮蔽由宿主改變，沒有經過客體 API，因此本程序的視窗也在這裡通知。
// 其他程序以 NotifyWinEvent 發出的自訂事件沒有對應的視窗狀態，不在此傳遞。
// 診斷：X64ARM_TRACE_WINDOW_EVENTS=1 列出產生的視窗事件，不影響快速路徑。
static bool trace_window_events() {
    static const bool enabled=std::getenv("X64ARM_TRACE_WINDOW_EVENTS")!=nullptr;return enabled;
}
bool WindowsServices::window_cloaked(std::uint64_t handle) {
    if(!shared_windows_ || !shared_windows_->desktop || (native_gui_ && native_gui_->renders_while_hidden()))return false;
    for(unsigned depth=0;depth<64;++depth){
        const auto local=gui_.windows.find(handle);
        if(local==gui_.windows.end() || !local->second.parent || local->second.parent==gui_message_parent)break;
        handle=local->second.parent;
    }
    const auto tagged=__atomic_load_n(&shared_windows_->desktop->cloaked[handle%window_slots],__ATOMIC_ACQUIRE);
    return (tagged>>1)==handle && (tagged&1U);
}
void WindowsServices::poll_window_events() {
    if(!shared_windows_ || !shared_windows_->desktop)return;
    auto& shared=*shared_windows_;
    // X64ARM_WINDOW_CLOAKING=0 關閉可見性回報（供對照）。
    static const bool cloaking=[]{const auto* value=std::getenv("X64ARM_WINDOW_CLOAKING");return !value || std::string_view(value)!="0";}();
    if(cloaking && native_gui_)if(const auto cloaked=native_gui_->cloaked_windows()){
        bool changed=false;
        for(const auto& [handle,window]:gui_.windows){
            if(window.parent || !shared.allocated.contains(handle))continue;
            const auto next=(static_cast<std::uint32_t>(handle)<<1) | static_cast<unsigned>(std::find(cloaked->begin(),cloaked->end(),handle)!=cloaked->end());
            changed=__atomic_exchange_n(&shared.desktop->cloaked[handle%window_slots],next,__ATOMIC_ACQ_REL)!=next || changed;
        }
        if(changed)shared.changed();
    }
    auto& tracking=gui_.event_tracking;
    constexpr std::uint32_t foreground_event=3,minimize_start=0x16,minimize_end=0x17,object_create=0x8000,object_destroy=0x8001,
        object_show=0x8002,object_hide=0x8003,object_location=0x800b,object_cloaked=0x8017,object_uncloaked=0x8018;
    const bool wanted=std::any_of(gui_.event_hooks.begin(),gui_.event_hooks.end(),[&](const auto& item){
        const auto& hook=item.second;const auto covers=[&](std::uint32_t event){return hook.minimum<=event && event<=hook.maximum;};
        return !(hook.flags&4U) && (hook.process!=process_id() || covers(foreground_event) || covers(minimize_start) || covers(minimize_end) ||
                                    covers(object_cloaked) || covers(object_uncloaked));
    });
    if(!wanted){if(tracking.primed)tracking={};return;}
    // 變更計數與前景都沒有改變時不掃描；程序被強制結束不會留下計數，因此每秒仍核對一次。
    const auto changes=__atomic_load_n(&shared.desktop->changes,__ATOMIC_ACQUIRE);
    const auto process=foreground_share_?foreground_share_->active():0U;
    const auto now=detail::monotonic_ticks();
    if(tracking.primed && changes==tracking.changes && process==tracking.foreground_process && now<tracking.deadline)return;
    tracking.changes=changes;tracking.foreground_process=process;tracking.deadline=now+UINT64_C(10000000);
    std::map<std::uint64_t,GuiEventWindow> current;std::uint64_t foreground=0,successor=0;
    for(const auto handle:snapshot_window_order(&shared,{})){
        const auto info=shared_gui_window(handle,false);
        if(!info || (info->process!=process_id() && !allowed_gui_window(*info)))continue;
        // 隱藏或最小化後不再是前景；程序內的作用中標記可能仍保留在該視窗。
        const bool shown=info->visible && info->show!=2;
        if(shown && info->active && info->process==(process?process:process_id()))foreground=handle;
        // 前景視窗消失時的接手者：疊放順序最上層、可見、可啟用且未最小化的視窗。
        if(!successor && shown && info->enabled && !(info->ex_style&0x08000000U) && info->outer_width && info->outer_height)successor=handle;
        current.emplace(handle,GuiEventWindow{info->thread,info->process,info->visible!=0,info->show==2,window_cloaked(handle),
            {info->x,info->y,static_cast<std::int32_t>(info->outer_width),static_cast<std::int32_t>(info->outer_height)},static_cast<unsigned>(current.size())});
    }
    const auto time=static_cast<std::uint32_t>(runtime_.clock_ticks/10000);
    const auto emit=[&](std::uint32_t event,std::uint64_t window,const GuiEventWindow& source){
        const bool own=source.process==process_id();
        for(const auto& [handle,hook]:gui_.event_hooks){
            if((hook.flags&4U) || event<hook.minimum || event>hook.maximum || (hook.process && hook.process!=source.process) ||
               (hook.thread && (!own || hook.thread!=source.thread)) || (own && ((hook.flags&2U) || ((hook.flags&1U) && hook.owner==source.thread))))continue;
            if(gui_.event_queue.size()>=10000)return;
            if(trace_window_events())std::fprintf(stderr,"[win_event] t=%u pid=%u 產生 hook=%llx event=%x hwnd=%llx 來源=%u\n",time,process_id(),static_cast<unsigned long long>(handle),event,static_cast<unsigned long long>(window),source.process);
            gui_.event_queue.push_back({handle,window,own?thread_identifier(source.thread):shared.thread_identifier(window,static_cast<std::uint32_t>(source.thread)),event,0,0,time});
        }
    };
    if(tracking.primed){
        // 前景視窗上方的其他程序視窗消失：前景沒有改變，但瀏覽器核心仍要重算遮蔽，見下方的前景通知。
        const auto anchor=tracking.windows.find(tracking.foreground);bool uncovered=false;
        const auto covering=[&](const GuiEventWindow& item){return anchor!=tracking.windows.end() && item.process!=process_id() && item.visible && !item.minimized && !item.cloaked && item.order<anchor->second.order;};
        for(const auto& [handle,old]:tracking.windows){
            const auto next=current.find(handle);
            if(old.process==process_id() || (next!=current.end() && next->second.process==old.process))continue;
            if(old.visible)emit(object_hide,handle,old);
            uncovered=uncovered || covering(old);
            emit(object_destroy,handle,old);
        }
        for(const auto& [handle,item]:current){
            const auto found=tracking.windows.find(handle);
            const bool known=found!=tracking.windows.end() && found->second.process==item.process;
            const auto before=known?found->second:GuiEventWindow{item.thread,item.process,false,false,false,item.bounds};
            if(item.process!=process_id()){
                if(!known)emit(object_create,handle,item);
                if(before.bounds!=item.bounds)emit(object_location,handle,item);
                if(before.visible!=item.visible)emit(item.visible?object_show:object_hide,handle,item);
                uncovered=uncovered || (!item.visible && covering(before));
            }
            if(before.minimized!=item.minimized)emit(item.minimized?minimize_start:minimize_end,handle,item);
            if(before.cloaked!=item.cloaked)emit(item.cloaked?object_cloaked:object_uncloaked,handle,item);
        }
        // 前景視窗被銷毀、隱藏或最小化（包含整個程序結束）而沒有其他客體視窗取得宿主前景時，Windows 會啟用下一個視窗並發出前景事件。
        // 瀏覽器核心不理會其他程式的顯示與隱藏事件，只在前景改變時重算遮蔽；少了這個通知，遊戲結束後網頁會一直停在不可見。
        if(!foreground && tracking.foreground){
            const auto last=current.find(tracking.foreground);
            if(last==current.end() || !last->second.visible || last->second.minimized)foreground=successor;
        }
        if(foreground && (foreground!=tracking.foreground || uncovered))emit(foreground_event,foreground,current.at(foreground));
    }
    if(foreground)tracking.foreground=foreground;
    tracking.windows=std::move(current);tracking.primed=true;
}
