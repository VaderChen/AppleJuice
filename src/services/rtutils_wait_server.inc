// rtutils.dll 的等待伺服器（rtutils.h：WT_EVENT_ENTRY、WT_WORK_ITEM／WT_EVENT_BINDING、WT_TIMER_ENTRY）與工作佇列。由
// windows_compatibility.cpp 的 invoke_compatibility 在 misc_small_entries.inc（其餘 rtutils 入口）之前引入。引數個數依公開標頭 rtutils.h。
// - 事件項目、繫結與計時器配置在客體行程堆積，欄位版面依公開標頭（x86／x64 各自對齊）。伺服器內部欄位：eeP_wte／teP_wte 保存等待或
//   計時器的 handle、ee_EventId／te_TimerId 為識別碼、ee_ArrayIndex 為 -1、te_Status 為 TIMER_ACTIVE（4）／TIMER_INACTIVE（3）、
//   te_ServerId 在登記後為 1。宿主另記錄本程序建立的物件（rtutils_wait_），不是由這裡建立或已釋放的指標回 ERROR_WT_EVENT_ALREADY_DELETED（2）。
// - 事件等待沿用 kernel32 RegisterWaitForSingleObject（執行緒池），觸發時由 internal-rtutils-wait!EventSignaled 依登記順序派送繫結：
//   bRunInServerContext 為 TRUE 的在等待回呼執行緒直接呼叫，其餘以 QueueUserWorkItem 交給工作執行緒（排入失敗時直接呼叫）。計時器沿用
//   計時器佇列（create_queue_timer，一次性），到期由 TimerFired 依同一規則呼叫並轉為 TIMER_INACTIVE。執行緒池無法登記等待或計時器時回
//   ERROR_WAIT_THREAD_UNAVAILABLE（1）。
// - dwContextSz 非 0 時複製 pContext 指向的 dwContextSz 位元組，回呼收到複本，物件釋放時一併釋放。
// - 繫結屬於建立時的事件項目：WTFreeEvent 停止等待並釋放事件項目、它的全部繫結與內容複本，bDeleteEvent（事件由 CreateWaitEvent 建立）時
//   關閉事件 handle；WTFreeTimer 停止計時器並釋放。DeRegister* 只停止等待或計時器並移出登記，不釋放物件；最後一個繫結移出時事件停止等待。
//   非 Self 版（DeRegisterWaitEventBinding、DeRegisterWaitEventsTimers）與伺服器執行緒同步：其他執行緒上正在派送同一事件或計時器的
//   EventSignaled／TimerFired 結束後才返回（呼叫端以內部手動重設事件停駐，喚醒後回 NO_ERROR），之後可以安全地 WTFree*；從該回呼自己的
//   執行緒呼叫時不等待。*Self 版供回呼內呼叫，不等待。工作執行緒上的回呼（bRunInServerContext 為 FALSE）不在同步範圍內，與 Windows 相同。
// - CreateWaitEvent 只有一個匯出版本，名稱以 UTF-16 讀取（系統元件以 Unicode 建置）。
// - UpdateWaitTimer 的時間沿用 NT 慣例（100 奈秒）：負值為相對時間、正值為絕對系統時間，0 停止計時器。
// - QueueWorkItem → QueueUserWorkItem（可警示時 WT_EXECUTEINIOTHREAD；Vista 之後不區分 I/O 工作執行緒，共用實作接受並忽略此旗標）、
//   SetIoCompletionProc → BindIoCompletionCallback，回傳 Win32 錯誤碼。
// - DebugPrintWaitWorkerThreads 以 OutputDebugStringA 輸出事件、繫結與計時器的狀態；DEBUGPRINT_FILTER_NONCLIENT_EVENTS（2，沒有登記繫結的
//   事件）、FILTER_EVENTS（4，有繫結的事件）、FILTER_TIMERS（8）選擇類別，0 為全部。
if(service.family=="internal-rtutils-wait" || (service.family=="rtutils.dll" && (
   service.symbol=="CreateWaitEvent" || service.symbol=="CreateWaitEventBinding" || service.symbol=="CreateWaitTimer" || service.symbol=="RegisterWaitEventBinding" ||
   service.symbol=="RegisterWaitEventsTimers" || service.symbol=="DeRegisterWaitEventBinding" || service.symbol=="DeRegisterWaitEventBindingSelf" ||
   service.symbol=="DeRegisterWaitEventsTimers" || service.symbol=="DeRegisterWaitEventsTimersSelf" || service.symbol=="UpdateWaitTimer" ||
   service.symbol=="WTFreeEvent" || service.symbol=="WTFreeTimer" || service.symbol=="DebugPrintWaitWorkerThreads" || service.symbol=="QueueWorkItem" ||
   service.symbol=="SetIoCompletionProc"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    auto& server=rtutils_wait_;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    struct RtWaitError {std::uint32_t code;};
    // 欄位位移：WT_EVENT_ENTRY、WT_WORK_ITEM、WT_TIMER_ENTRY（x64／x86）。
    struct EventLayout {std::uint32_t manual,initial,remove,status,high,bindings,single,owner,index,server,wait,server_links,links,references,flag,id,size;};
    constexpr EventLayout event64{8,12,16,20,24,32,48,52,56,60,64,72,88,104,108,112,120},event32{4,8,12,16,20,24,32,36,40,44,48,52,60,68,72,76,80};
    struct BindingLayout {std::uint32_t context,size,server,event,server_links,links,total;};
    constexpr BindingLayout binding64{8,16,20,24,32,48,64},binding32{4,8,12,16,20,28,36};
    struct TimerLayout {std::uint32_t function,context,size,server,status,server_id,wait,server_links,links,flag,id,total;};
    constexpr TimerLayout timer64{8,16,24,28,32,36,40,48,64,80,84,88},timer32{8,12,16,20,24,28,32,36,44,52,56,64};
    const auto& ev=x86_?event32:event64;const auto& wi=x86_?binding32:binding64;const auto& te=x86_?timer32:timer64;
    constexpr std::uint32_t already_deleted=2,unavailable=1,timer_inactive=3,timer_active=4;
    const auto load=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto store=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},bits,value);};
    const auto load32=[&](std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));};
    const auto store32=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},32,value);};
    const auto flag=[&](unsigned index){return (arg(index)&UINT32_MAX)!=0;};
    // LIST_ENTRY {Flink, Blink}。
    const auto list_init=[&](std::uint64_t at){store(at,at);store(at+unit,at);};
    const auto list_insert=[&](std::uint64_t head,std::uint64_t entry){const auto last=load(head+unit);store(entry,head);store(entry+unit,last);store(last,entry);store(head+unit,entry);};
    const auto list_remove=[&](std::uint64_t entry){const auto next=load(entry),previous=load(entry+unit);if(next && previous){store(previous,next);store(next+unit,previous);}list_init(entry);};
    // 呼叫端的清單（以 ee_Links／te_Links 串接）：回傳項目位址，不修改清單；上限 4096 筆，循環或斷鏈為參數錯誤。
    const auto list_items=[&](std::uint64_t head,std::uint32_t link)->std::vector<std::uint64_t>{
        std::vector<std::uint64_t> items;if(!head)return items;
        for(auto at=load(head);at!=head;at=load(at)){if(!at || items.size()>=4096)throw RtWaitError{87};items.push_back(at-link);}
        return items;};
    const auto allocate=[&](std::uint32_t size)->std::uint64_t{
        const auto at=allocate_heap(memory,size);if(!at)throw RtWaitError{8};memory.write(GuestAddress{at},std::vector<std::uint8_t>(size));return at;};
    const auto copy_context=[&](std::uint64_t context,std::uint32_t size)->std::uint64_t{
        if(!size || !context)return context;if(size>16*1024*1024)throw RtWaitError{87};
        std::vector<std::uint8_t> bytes(size);memory.read(GuestAddress{context},bytes);const auto copy=allocate(size);memory.write(GuestAddress{copy},bytes);return copy;};
    const auto free_context=[&](std::uint64_t at,std::uint32_t context,std::uint32_t size){if(load32(at+size))if(const auto copy=load(at+context))(void)free_heap(memory,copy,state);};
    const auto make_binding=[&](std::uint64_t event,std::uint64_t function,std::uint64_t context,std::uint32_t size,bool run_in_server){
        if(!function)throw RtWaitError{87};
        const auto binding=allocate(wi.total);
        try{store(binding+wi.context,copy_context(context,size));}catch(...){(void)free_heap(memory,binding,state);throw;}
        store(binding,function);store32(binding+wi.size,context?size:0);store32(binding+wi.server,run_in_server?1:0);store(binding+wi.event,event);
        list_init(binding+wi.server_links);list_init(binding+wi.links);
        server.binding_owner[binding]=event;server.bindings[event].push_back(binding);return binding;};
    const auto is_registered=[&](std::uint64_t event,std::uint64_t binding){
        const auto found=server.registered.find(event);return found!=server.registered.end() && std::find(found->second.begin(),found->second.end(),binding)!=found->second.end();};
    // 事件等待：等待鍵對應（事件項目, handle），停止等待後舊鍵失效，遲到的回呼不再派送。
    const auto start_wait=[&](std::uint64_t event)->std::uint32_t{
        if(server.wait_of.contains(event))return 0;
        const auto key=server.next_key++;GuestScratch scratch(*this,memory,state);const auto slot=scratch.allocate(8);if(!slot)throw RtWaitError{8};
        if(!(nested_service(state,memory,"kernel32.dll","RegisterWaitForSingleObject",{slot,load(event),resolve("internal-rtutils-wait","EventSignaled").value,key,UINT32_MAX,0})&UINT32_MAX))
            return unavailable;
        const auto handle=load(slot);server.waits[key]={event,handle};server.wait_of[event]=key;store(event+ev.wait,handle);return 0;};
    const auto stop_wait=[&](std::uint64_t event){
        const auto found=server.wait_of.find(event);if(found==server.wait_of.end())return;
        const auto key=found->second;const auto handle=server.waits.at(key).second;server.wait_of.erase(found);server.waits.erase(key);store(event+ev.wait,0);
        (void)nested_service(state,memory,"kernel32.dll","UnregisterWaitEx",{handle,0});};
    const auto disarm=[&](std::uint64_t timer){
        if(const auto found=server.armed_of.find(timer);found!=server.armed_of.end()){
            const auto key=found->second;const auto handle=server.armed.at(key).second;server.armed_of.erase(found);server.armed.erase(key);
            (void)nested_service(state,memory,"kernel32.dll","DeleteTimerQueueTimer",{0,handle,0});
        }
        store(timer+te.wait,0);store32(timer+te.status,timer_inactive);};
    const auto unbind=[&](std::uint64_t event,std::uint64_t binding){
        const auto found=server.registered.find(event);if(found==server.registered.end())return;
        const auto at=std::find(found->second.begin(),found->second.end(),binding);if(at==found->second.end())return;
        found->second.erase(at);list_remove(binding+wi.links);if(found->second.empty())stop_wait(event);};
    // 回呼：在登記的執行緒（等待或計時器回呼）直接呼叫，或交給工作執行緒。
    const auto dispatch=[&](std::uint64_t function,std::uint64_t context,bool run_in_server){
        if(!function)return;
        if(!run_in_server && (nested_service(state,memory,"kernel32.dll","QueueUserWorkItem",{function,context,0})&UINT32_MAX))return;
        (void)call_guest_nested(state,memory,function,{context});};
    // 派送紀錄：EventSignaled／TimerFired 整段期間登記，結束時喚醒等待中的非 Self 註銷；等待用的內部事件此時才交給排程器回收（之前不會被關閉或重用）。
    const auto begin_run=[&](std::uint64_t object){const auto id=server.next_key++;server.running[id]={object,threads_.current,0};return id;};
    const auto end_run=[&](std::uint64_t id){
        const auto found=server.running.find(id);if(found==server.running.end())return;
        if(const auto done=found->second.done){
            if(const auto event=runtime_.wait_objects.find(done);event!=runtime_.wait_objects.end())event->second.set_signal(true);
            threads_.retained_wait_handles.push_back(done);
        }
        server.running.erase(found);};
    // 非 Self 註銷：其他執行緒正在派送 objects 中的物件時，以內部手動重設事件（全部）停駐呼叫端，回呼結束後由 end_run 喚醒並回 0。
    const auto drain=[&](const std::vector<std::uint64_t>& objects)->bool{
        std::vector<std::uint64_t> handles;
        for(auto& [id,run]:server.running){
            (void)id;if(run.thread==threads_.current || std::find(objects.begin(),objects.end(),run.object)==objects.end())continue;
            if(!run.done){
                if(runtime_.wait_objects.size()>=process_handle_limit)throw RtWaitError{8};
                const auto handle=runtime_.allocate_wait_handle();WaitObject event;event.kind=WaitObject::Kind::Event;event.maximum=1;event.manual_reset=true;
                runtime_.wait_objects.emplace(handle,std::move(event));run.done=handle;
            }
            if(std::find(handles.begin(),handles.end(),run.done)==handles.end())handles.push_back(run.done);
        }
        if(handles.empty())return false;
        auto& thread=threads_.items.at(threads_.current);thread.wait={};thread.wait.kind=ThreadWaitKind::Objects;thread.wait.handles=std::move(handles);
        thread.wait.all=true;thread.wait.deadline=UINT64_MAX;thread.wait.order=++object_wait_order_;thread.status=ThreadStatus::Waiting;
        schedule(state,memory);return true;};
    const auto event_live=[&](std::uint64_t event){return event && server.bindings.contains(event);};
    const auto timer_live=[&](std::uint64_t timer){return timer && server.timers.contains(timer);};
    try{
        if(symbol=="EventSignaled"){
            // WAITORTIMERCALLBACK (Context＝等待鍵, TimerOrWaitFired)：依登記順序派送；前一個回呼可能已停止等待或移出、釋放繫結，每次重新確認。
            const auto key=arg(0);const auto found=server.waits.find(key);if(found==server.waits.end())return finish(0);
            const auto event=found->second.first;const auto registered=server.registered.find(event);if(registered==server.registered.end())return finish(0);
            const auto snapshot=registered->second;const auto run=begin_run(event);
            try{
                for(const auto binding:snapshot){
                    if(!server.waits.contains(key))break;if(!is_registered(event,binding))continue;
                    dispatch(load(binding),load(binding+wi.context),load32(binding+wi.server)!=0);
                }
            }catch(...){end_run(run);throw;}
            end_run(run);return finish(0);
        }
        if(symbol=="TimerFired"){
            const auto key=arg(0);const auto found=server.armed.find(key);if(found==server.armed.end())return finish(0);
            const auto timer=found->second.first;disarm(timer);const auto run=begin_run(timer);
            try{dispatch(load(timer+te.function),load(timer+te.context),load32(timer+te.server)!=0);}catch(...){end_run(run);throw;}
            end_run(run);return finish(0);
        }
        if(symbol=="QueueWorkItem"){ // (functionptr, context, serviceinalertablethread)
            if(!arg(0))return finish(87);
            if(!(nested_service(state,memory,"kernel32.dll","QueueUserWorkItem",{arg(0),arg(1),flag(2)?1U:0U})&UINT32_MAX))return finish(last_error_?last_error_:8U);
            return finish(0);
        }
        if(symbol=="SetIoCompletionProc"){ // (FileHandle, CompletionProc)
            if(!(nested_service(state,memory,"kernel32.dll","BindIoCompletionCallback",{arg(0),arg(1),0})&UINT32_MAX))return finish(last_error_?last_error_:87U);
            return finish(0);
        }
        if(symbol=="CreateWaitEvent"){
            // (pEvent, lpEventAttributes, bManualReset, bInitialState, lpName, bHighPriority, pFunction, pContext, dwContextSz, bRunInServerContext)
            const auto entry=allocate(ev.size);std::uint64_t handle=arg(0);bool created=false;
            try{
                if(!handle){
                    handle=nested_service(state,memory,"kernel32.dll","CreateEventW",{arg(1),flag(2)?1U:0U,flag(3)?1U:0U,arg(4)});if(x86_)handle&=UINT32_MAX;
                    if(!handle)throw RtWaitError{last_error_?last_error_:8U};created=true;
                }
                store(entry,handle);store32(entry+ev.manual,flag(2)?1:0);store32(entry+ev.initial,flag(3)?1:0);store32(entry+ev.remove,created?1:0);
                store32(entry+ev.high,flag(5)?1:0);store32(entry+ev.index,0xffffffffU);store32(entry+ev.references,1);store32(entry+ev.id,server.next_id++);
                list_init(entry+ev.bindings);list_init(entry+ev.server_links);list_init(entry+ev.links);
                server.bindings[entry];server.registered[entry];
                if(arg(6)){
                    const auto binding=make_binding(entry,arg(6),arg(7),static_cast<std::uint32_t>(arg(8)),flag(9));
                    server.registered[entry].push_back(binding);list_insert(entry+ev.bindings,binding+wi.links);
                }
            }catch(...){
                if(const auto found=server.bindings.find(entry);found!=server.bindings.end()){
                    for(const auto binding:found->second){free_context(binding,wi.context,wi.size);server.binding_owner.erase(binding);(void)free_heap(memory,binding,state);}
                    server.bindings.erase(found);
                }
                server.registered.erase(entry);
                if(created)(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{handle});
                (void)free_heap(memory,entry,state);throw;
            }
            return finish(entry);
        }
        if(symbol=="CreateWaitEventBinding"){ // (pee, pFunction, pContext, dwContextSz, bRunInServerContext)：建立但不登記。
            if(!event_live(arg(0)))throw RtWaitError{already_deleted};
            return finish(make_binding(arg(0),arg(1),arg(2),static_cast<std::uint32_t>(arg(3)),flag(4)));
        }
        if(symbol=="CreateWaitTimer"){ // (pFunction, pContext, dwContextSz, bRunInServerContext)
            if(!arg(0))throw RtWaitError{87};
            const auto timer=allocate(te.total);
            try{store(timer+te.context,copy_context(arg(1),static_cast<std::uint32_t>(arg(2))));}catch(...){(void)free_heap(memory,timer,state);throw;}
            store(timer+te.function,arg(0));store32(timer+te.size,arg(1)?static_cast<std::uint32_t>(arg(2)):0U);store32(timer+te.server,flag(3)?1:0);
            store32(timer+te.status,timer_inactive);store32(timer+te.id,server.next_id++);list_init(timer+te.server_links);list_init(timer+te.links);
            server.timers[timer]=0;return finish(timer);
        }
        if(symbol=="RegisterWaitEventsTimers"){
            // (pLEventsToAdd, pLTimersToAdd)：事件開始等待（已登記的繫結會被派送），計時器登記後由 UpdateWaitTimer 啟動。
            const auto events=list_items(arg(0),ev.links),timers=list_items(arg(1),te.links);
            for(const auto event:events)if(!event_live(event))return finish(already_deleted);
            for(const auto timer:timers)if(!timer_live(timer))return finish(already_deleted);
            for(const auto event:events)if(const auto error=start_wait(event))return finish(error);
            for(const auto timer:timers){server.timers[timer]=1;store32(timer+te.server_id,1);}
            return finish(0);
        }
        if(symbol=="RegisterWaitEventBinding"){ // (pwiWorkItem)：加入所屬事件的登記並確保事件在等待中。
            const auto owner=server.binding_owner.find(arg(0));if(!arg(0) || owner==server.binding_owner.end())return finish(already_deleted);
            const auto event=owner->second;
            if(!is_registered(event,arg(0))){server.registered[event].push_back(arg(0));list_insert(event+ev.bindings,arg(0)+wi.links);}
            return finish(start_wait(event));
        }
        if(symbol=="DeRegisterWaitEventBinding" || symbol=="DeRegisterWaitEventBindingSelf"){
            const auto owner=server.binding_owner.find(arg(0));if(!arg(0) || owner==server.binding_owner.end())return finish(already_deleted);
            const auto event=owner->second;unbind(event,arg(0));
            if(symbol=="DeRegisterWaitEventBinding" && drain({event}))return std::nullopt;
            return finish(0);
        }
        if(symbol=="DeRegisterWaitEventsTimers" || symbol=="DeRegisterWaitEventsTimersSelf"){ // (pLEvents, pLTimers)
            const auto events=list_items(arg(0),ev.links),timers=list_items(arg(1),te.links);
            for(const auto event:events)if(!event_live(event))return finish(already_deleted);
            for(const auto timer:timers)if(!timer_live(timer))return finish(already_deleted);
            for(const auto event:events)stop_wait(event);
            for(const auto timer:timers){disarm(timer);server.timers[timer]=0;store32(timer+te.server_id,0);}
            if(symbol=="DeRegisterWaitEventsTimers"){auto objects=events;objects.insert(objects.end(),timers.begin(),timers.end());if(drain(objects))return std::nullopt;}
            return finish(0);
        }
        if(symbol=="UpdateWaitTimer"){ // (pte, LONGLONG* time)
            if(!timer_live(arg(0)))return finish(already_deleted);if(!arg(1))return finish(87);
            const auto timer=arg(0);const auto value=static_cast<std::int64_t>(memory.load(GuestAddress{arg(1)},64));
            disarm(timer);memory.store(GuestAddress{timer},64,static_cast<std::uint64_t>(value));
            if(!value)return finish(0);
            std::uint64_t deadline=0;
            if(value<0){const auto base=runtime_.clock_ticks;const auto delta=static_cast<std::uint64_t>(0)-static_cast<std::uint64_t>(value);deadline=delta>UINT64_MAX-base?UINT64_MAX:base+delta;}
            else deadline=runtime_.system_deadline(static_cast<std::uint64_t>(value));
            const auto key=server.next_key++;
            QueueTimer queued;queued.callback=resolve("internal-rtutils-wait","TimerFired").value;queued.parameter=key;queued.deadline=deadline;queued.period=0;queued.flags=8;
            const auto handle=create_queue_timer(queued);if(!handle)return finish(unavailable);
            server.armed[key]={timer,handle};server.armed_of[timer]=key;store(timer+te.wait,handle);store32(timer+te.status,timer_active);
            return finish(0);
        }
        if(symbol=="WTFreeEvent"){
            const auto event=arg(0);const auto found=server.bindings.find(event);if(!event || found==server.bindings.end())return finish(0);
            stop_wait(event);
            const auto bindings=found->second;server.bindings.erase(found);server.registered.erase(event);
            for(const auto binding:bindings){free_context(binding,wi.context,wi.size);server.binding_owner.erase(binding);(void)free_heap(memory,binding,state);}
            if(load32(event+ev.remove))if(const auto handle=load(event))(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{handle});
            (void)free_heap(memory,event,state);return finish(0);
        }
        if(symbol=="WTFreeTimer"){
            const auto timer=arg(0);if(!timer_live(timer))return finish(0);
            disarm(timer);server.timers.erase(timer);free_context(timer,te.context,te.size);(void)free_heap(memory,timer,state);return finish(0);
        }
        // DebugPrintWaitWorkerThreads (dwDebugLevel)
        const auto filter=static_cast<std::uint32_t>(arg(0));const auto show=[&](std::uint32_t bit){return !(filter&0xeU) || (filter&bit);};
        std::string text="rtutils wait server: "+std::to_string(server.bindings.size())+" events, "+std::to_string(server.waits.size())+" waiting, "+
            std::to_string(server.binding_owner.size())+" bindings, "+std::to_string(server.timers.size())+" timers, "+std::to_string(server.armed.size())+" active\n";
        const auto hex=[](std::uint64_t value){char buffer[24];std::snprintf(buffer,sizeof(buffer),"0x%llx",static_cast<unsigned long long>(value));return std::string(buffer);};
        for(const auto& [event,owned]:server.bindings){
            const auto registered=server.registered.find(event);const auto count=registered==server.registered.end()?std::size_t{0}:registered->second.size();
            if(!show(count?4U:2U))continue;
            text+="  event "+hex(event)+" handle "+hex(load(event))+" bindings "+std::to_string(count)+"/"+std::to_string(owned.size())+(server.wait_of.contains(event)?" waiting\n":" idle\n");
        }
        if(show(8U))for(const auto& [timer,registered]:server.timers)
            text+="  timer "+hex(timer)+(server.armed_of.contains(timer)?" active":" inactive")+(registered?" registered":"")+" timeout "+
                  std::to_string(static_cast<std::int64_t>(memory.load(GuestAddress{timer},64)))+"\n";
        GuestScratch scratch(*this,memory,state);const auto buffer=scratch.allocate(text.size()+1);
        if(buffer){memory.write(GuestAddress{buffer},std::span(reinterpret_cast<const std::uint8_t*>(text.c_str()),text.size()+1));(void)nested_service(state,memory,"kernel32.dll","OutputDebugStringA",{buffer});}
        return finish(0);
    }catch(const RtWaitError& error){
        // 建立類失敗回 NULL 並設定 LastError，其餘回傳錯誤碼；DebugPrint 與 WTFree* 沒有回傳值。
        if(symbol.starts_with("Create")){last_error_=error.code;return finish(0);}
        return finish(error.code);
    }
}
