// MF 與 RTWorkQ 共用同一個程序平台，各自配對啟停。只有完整的 MF 啟動會持有網路參照。
if(name=="MFGetPrivateWorkqueues"){
    require(arg(0)!=0);
    put(arg(0),bridge.legacy_private_work_queues);
}else if(name=="MFStartup" || name=="MFShutdown" || name=="RtwqStartup" || name=="RtwqShutdown" ||
   name=="RtwqRegisterPlatformEvents" || name=="RtwqUnregisterPlatformEvents" ||
   name=="PlatformEvent" || name=="PlatformEventDone" || name=="PlatformDrain" || name=="PlatformStop"){
    const auto notify=[&](unsigned slot){
        if(bridge.platform_listeners.empty())return;
        const auto dispatch=resolve("internal-mf","PlatformEvent").value;
        for(const auto& [id,listener]:bridge.platform_listeners)
            if(listener.registered)callbacks.push_back({dispatch,{id,slot}});
    };
    const auto finish_shutdown=[&]{
        // 計時器與等待可能已有回呼在途。先撤下索引，晚到的 TimedFire 即可安全退出。
        if(bridge.platform_unlock_event){
            (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{bridge.platform_unlock_event});
            bridge.platform_unlock_event=0;
        }
        decltype(bridge.timed) timed;
        timed.swap(bridge.timed);
        for(const auto& [key,job]:timed){
            (void)key;
            if(job.waiting)(void)nested_service(state,memory,"kernel32.dll","UnregisterWait",{job.handle});
            else (void)nested_service(state,memory,"kernel32.dll","DeleteTimerQueueTimer",{0,job.handle,0});
            release(job.periodic?job.context:job.result);
        }
        while(!bridge.work_items.empty()){
            const auto pending=bridge.work_items.front().result;
            bridge.work_items.pop_front();
            release(pending);
        }
        bridge.joins.clear();
        if(bridge.legacy_io_port){
            (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{bridge.legacy_io_port});
            bridge.legacy_io_port=0;
        }
        bridge.deadlines.clear();
        refresh_work_deadlines();
        bridge.long_running_queues.clear();
        bridge.blocked_work_items.clear();
        bridge.shared_queues.clear();
        bridge.queues.clear();
        bridge.platform={};
        bridge.platform_stopping=false;
        notify(5); // IRtwqPlatformEvents::ShutdownComplete
    };

    if(name=="RtwqRegisterPlatformEvents" || name=="RtwqUnregisterPlatformEvents"){
        const auto sink=arg(0);
        require(sink!=0,pointer_error);
        auto found=std::find_if(bridge.platform_listeners.begin(),bridge.platform_listeners.end(),
            [&](const auto& entry){return entry.second.registered && entry.second.object==sink;});
        if(name=="RtwqRegisterPlatformEvents"){
            if(found==bridge.platform_listeners.end()){
                require(bridge.next_listener!=0,0x8007000eU);
                const auto id=bridge.next_listener++;
                bridge.platform_listeners.emplace(id,MediaFoundationState::PlatformListener{sink});
                try{hold(sink);}catch(...){bridge.platform_listeners.erase(id);throw;}
            }
        }else{
            require(found!=bridge.platform_listeners.end(),0xc00d36d5U);
            found->second.registered=false;
            if(!found->second.invoking){
                bridge.platform_listeners.erase(found);
                release(sink);
            }
        }
    }else if(name=="PlatformEvent" || name=="PlatformEventDone"){
        // 使用登錄代號，讓回呼內撤銷又重新登錄的同一個指標不會收到舊通知。
        auto found=bridge.platform_listeners.find(d(0));
        if(found!=bridge.platform_listeners.end()){
            auto& listener=found->second;
            if(name=="PlatformEvent" && listener.registered){
                require(d(1)>=3 && d(1)<=5);
                const auto method=foreign_method(listener.object,d(1));
                const auto done=resolve("internal-mf","PlatformEventDone").value;
                callbacks.reserve(callbacks.size()+2);
                callbacks.push_back({method,{listener.object}});
                callbacks.push_back({done,{d(0)}});
                ++listener.invoking;
            }else if(name=="PlatformEventDone" && listener.invoking){
                if(!--listener.invoking && !listener.registered){
                    const auto sink=listener.object;
                    bridge.platform_listeners.erase(found);
                    release(sink);
                }
            }
        }
    }else if(name=="PlatformDrain"){
        if(bridge.platform_stopping){
            // 最後一次關閉給已派送的客體工作時間來釋放鎖；等待只阻塞目前的客體執行緒。
            if(bridge.work_platform_locked())
                bridge.platform_unlock_event=nested_service(state,memory,"kernel32.dll","CreateEventW",{0,1,0,0});
            if(bridge.platform_unlock_event){
                callbacks.push_back({resolve("kernel32.dll","WaitForSingleObject").value,{bridge.platform_unlock_event,2000}});
                callbacks.push_back({resolve("internal-mf","PlatformStop").value,{}});
            }else finish_shutdown();
        }
    }else if(name=="PlatformStop"){
        if(bridge.platform_stopping)finish_shutdown();
    }else if(name=="RtwqStartup" || name=="MFStartup"){
        require(!bridge.platform_stopping,shutdown);
        const bool first=!bridge.work_platform_active();
        if(name=="MFStartup"){
            require(d(0)==0x20070U || d(0)==0x10070U,0xc00d36e3U);
            require(d(1)<=1);
            require(bridge.startups.size()<65536 && (d(1) || runtime_.network.startups<UINT32_MAX),0x8007000eU);
            // RT\AssignQueues 在成功啟動後鎖定為真，媒體平台關閉後也保留程序的設定。
            const auto assign_queues=[&]{
                auto& registry=runtime_.registry;
                const auto file=runtime_.network.external_io?registry_file_:std::filesystem::path{};
                RegistryTransaction transaction(registry,file,&registry_store_cache_,true);
                if(transaction.error)return false;
                try{
                    const auto machine=registry_security_handle(0x80000002U,0x20019U).first;
                    const auto path=registry_view_path(machine+u"\\software\\microsoft\\windows media foundation\\rt",registry_view(0,x86_));
                    const auto key=registry.keys.find(path);
                    if(key==registry.keys.end())return false;
                    (void)registry_security_access(path,0x20019U);
                    const auto value=key->second.find(u"assignqueues");
                    return value!=key->second.end() && value->second.type==4 && value->second.bytes.size()==4 &&
                        std::ranges::any_of(value->second.bytes,[](auto byte){return byte!=0;});
                }catch(const SecurityDescriptorError&){return false;}
            };
            const bool private_queues=bridge.legacy_private_work_queues || assign_queues();
            bridge.startups.push_back(d(1));
            bridge.startup_version=d(0);
            bridge.legacy_private_work_queues=private_queues;
            if(!d(1))++runtime_.network.startups;
        }else{
            require(bridge.rt_startups<UINT32_MAX,0x8007000eU);
            ++bridge.rt_startups;
        }
        if(first)notify(3); // IRtwqPlatformEvents::InitializationComplete
    }else{
        const bool active=bridge.work_platform_active();
        if(name=="MFShutdown"){
            require(!bridge.startups.empty(),not_initialized);
            const auto flags=bridge.startups.back();
            bridge.startups.pop_back();
            if(!flags && runtime_.network.startups)--runtime_.network.startups;
        }else if(bridge.rt_startups)--bridge.rt_startups;
        if(active && !bridge.work_platform_active()){
            bridge.platform_stopping=true;
            notify(4); // IRtwqPlatformEvents::ShutdownStart
            if(callbacks.empty() && !bridge.work_platform_locked())finish_shutdown();
            else callbacks.push_back({resolve("internal-mf","PlatformDrain").value,{}});
        }
    }
}
