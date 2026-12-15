// 變更通知的比較快照：鍵 → 列。IP 介面以家族＋LUID、路由以 LUID＋前置＋下一躍點、單播位址以位址＋LUID 為鍵。
std::uint32_t WindowsServices::mib_snapshot(const NetworkConfiguration& config,std::uint32_t kind,std::uint16_t family,std::map<std::vector<std::uint8_t>,std::vector<std::uint8_t>>& result){
    result.clear();
    const auto add=[&](std::span<const std::uint8_t> row,std::initializer_list<std::pair<unsigned,unsigned>> ranges){
        std::vector<std::uint8_t> key;for(const auto& [at,size]:ranges)key.insert(key.end(),row.begin()+at,row.begin()+at+size);
        result.emplace(std::move(key),std::vector<std::uint8_t>(row.begin(),row.end()));};
    const auto journal_rows=[&](const auto& events,unsigned family_at){
        auto& journal=result[{}];journal.resize(8);
        route_put(journal,0,events.empty()?std::uint64_t{0}:events.back().serial);
        for(const auto& event:events){
            if(family && family!=event.row[family_at])continue;
            const auto at=journal.size();journal.resize(at+9+event.row.size());
            std::memcpy(journal.data()+at,&event.serial,8);journal[at+8]=static_cast<std::uint8_t>(event.type-2);
            std::copy(event.row.begin(),event.row.end(),journal.data()+at+9);
        }
    };
    if(kind==0){
        auto effective=config;
        {
            StackDirectory fd{open_network_state_directory("ip-unicast")};UnicastStore unicast;
            if(auto e=unicast.load(fd.fd,config,true))return e;
            unicast.apply(effective);
        }
        IpInterfaceSettings settings;
        if(auto e=settings.snapshot(open_network_state_directory("ip-interfaces")))return e;
        std::vector<IpInterfaceRow> rows;ip_interface_rows(effective,family,rows);
        for(auto& row:rows){
            settings.apply(*neighbor_interface(effective,0,route_field<unsigned>(row,16)),row);
            add(row,{{0,2},{8,8}});
        }
        journal_rows(settings.events,0);
    }else if(kind==1){
        StackDirectory dir{open_network_state_directory("ip-routes")};ForwardStore store;
        if(auto e=store.read(dir.fd,config,false))return e;
        if(auto e=store.merge(config,family))return e;
        for(const auto& [key,row]:store.visible)add(row,{{0,8},{12,60}});
        journal_rows(store.events,12);
    }else{
        StackDirectory dir{open_network_state_directory("ip-unicast")};UnicastStore store;
        if(auto e=store.load(dir.fd,config,true))return e;
        for(const auto& [key,row]:store.visible)if(!family || family==row[0])add(row,{{0,28},{32,8}});
        if(kind==2)journal_rows(store.events,0);
    }
    return 0;
}
// iphlpapi 回呼式變更通知的輪詢與派送（windows_network_config.cpp 尾端引入）：每 500 ms 依（種類, 家族）各取一次快照，與各註冊的基準比較，
// 新增列為 MibAddInstance（1）、消失列為 MibDeleteInstance（2）、穩定欄位改變為 MibParameterNotification（0）。每個註冊同一時間只有一個回呼在工作執行緒上執行，
// 列資料放在 heap，回呼返回後由 finish_mib_notification 釋放；與裝置通知共用 RegisteredWait 派送與 RegisteredWaitCompletion 取消等待。
void WindowsServices::finish_mib_notification(GuestState& state,GuestMemory& memory,std::uint64_t owner){
    const auto found=mib_notifications_.find(owner);if(found==mib_notifications_.end())return;
    auto& n=found->second;if(n.payload && n.kind!=3)(void)free_heap(memory,n.payload,state);n.payload=0;n.work=0;
    if(n.closing && !n.waiter)mib_notifications_.erase(found);
}
void WindowsServices::poll_mib_notifications(GuestMemory& memory){
    const auto saved_error=last_error_;
    const auto now=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    if(runtime_.network.external_io && now>=mib_poll_time_){
        mib_poll_time_=now+500;auto& config=*runtime_.network.configuration;
        if(refresh_configuration(config,true,false)){
            std::map<std::pair<std::uint32_t,std::uint16_t>,std::map<std::vector<std::uint8_t>,std::vector<std::uint8_t>>> snapshots;
            for(auto& [owner,n]:mib_notifications_){
                (void)owner;if(n.closing || n.kind==4)continue;
                auto current=snapshots.find({n.kind,n.family});
                if(current==snapshots.end()){std::map<std::vector<std::uint8_t>,std::vector<std::uint8_t>> rows;if(mib_snapshot(config,n.kind,n.family,rows))continue;current=snapshots.emplace(std::pair{n.kind,n.family},std::move(rows)).first;}
                const auto& rows=current->second;
                if(n.kind==3){
                    const bool stable=std::all_of(rows.begin(),rows.end(),[](const auto& p){return p.second[64]==4;});
                    if(!stable){n.rows.clear();continue;}
                    if(n.work || !n.pending.empty())continue;
                    std::map<std::vector<std::uint8_t>,std::vector<std::uint8_t>> signature;
                    signature[{}]={}; // 區分空的穩定表與尚未穩定。
                    for(const auto& [key,row]:rows)signature.emplace(key,mib_stable(2,row));
                    if(signature!=n.rows){
                        std::vector<std::uint8_t> table(8);route_put(table,0,static_cast<unsigned>(rows.size()));
                        for(const auto& [key,row]:rows)table.insert(table.end(),row.begin(),row.end());
                        n.pending.push_back({0,std::move(table)});n.rows=std::move(signature);
                    }
                    continue;
                }
                {
                    const auto& journal=rows.at({});
                    const auto last=route_field<std::uint64_t>(n.rows.at({}),0);
                    const unsigned stride=n.kind==0?177:n.kind==1?113:89;
                    for(std::size_t at=8;at+stride<=journal.size();at+=stride){
                        std::uint64_t serial;std::memcpy(&serial,journal.data()+at,8);
                        if(serial<=last)continue;
                        const auto type=journal[at+8];const auto* first=journal.data()+at+9;
                        std::vector<std::uint8_t> row(first,first+stride-9),key;
                        if(n.kind==0){key.assign(first,first+2);key.insert(key.end(),first+8,first+16);}
                        else if(n.kind==1){key.assign(first,first+8);key.insert(key.end(),first+12,first+72);}
                        else{key.assign(first,first+28);key.insert(key.end(),first+32,first+40);}
                        n.pending.push_back({type,row});
                        if(type==2)n.rows.erase(key);else n.rows[key]=std::move(row);
                    }
                }
                for(const auto& [key,row]:n.rows)if(!key.empty() && !rows.contains(key))n.pending.push_back({2,row});
                for(const auto& [key,row]:rows){
                    if(key.empty())continue;
                    const auto old=n.rows.find(key);
                    if(old==n.rows.end())n.pending.push_back({1,row});
                    else if(mib_stable(n.kind,old->second)!=mib_stable(n.kind,row))n.pending.push_back({0,row});
                }
                n.rows=rows;n.rows.at({}).resize(8);
                // 回呼長時間未返回時只保留最近的事件，避免無上限累積。
                if(n.pending.size()>256)n.pending.erase(n.pending.begin(),n.pending.end()-256);
            }
        }
    }
    for(auto& [owner,n]:mib_notifications_){
        if(n.closing || n.work || n.pending.empty())continue;
        if(registered_waits_.size()>=64)break;
        const auto& event=n.pending.front();
        if(!event.row.empty()){n.payload=allocate_heap(memory,event.row.size());if(!n.payload)break;memory.write(GuestAddress{n.payload},event.row);}
        const auto worker=acquire_wait_worker(threads_.items.at(threads_.current).context,memory,std::max(UINT64_C(65536),runtime_.image.stack_size));
        if(!worker){if(n.payload)(void)free_heap(memory,n.payload,threads_.items.at(threads_.current).context);n.payload=0;break;}
        RegisteredWait work;work.worker=worker;work.mib_owner=owner;work.armed=false;work.ready=true;work.closing=true;
        if(n.kind==3){
            runtime_.network.addresses.insert(n.payload);
            work.callback_batch={{n.callback,{n.context,n.payload}}};
        }else work.callback_batch={{n.callback,{n.context,n.payload,event.type}}};
        n.work=next_registered_wait_++;
        registered_waits_.emplace(n.work,std::move(work));wait_workers_[worker]=n.work;
        auto& thread=threads_.items.at(worker);thread.status=ThreadStatus::Runnable;thread.wait={};
        n.pending.erase(n.pending.begin());
    }
    last_error_=saved_error;
}
