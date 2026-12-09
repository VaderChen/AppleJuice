// Wait Chain Traversal（advapi32）：OpenThreadWaitChainSession(Flags, callback)、GetThreadWaitChain(WctHandle, Context, Flags, ThreadId,
// NodeCount*, NodeInfoArray, IsCycle*)、CloseThreadWaitChainSession(WctHandle)、RegisterWaitChainCOMCallback(CallState, ActivationState)。
// 從指定執行緒出發，依「等待的鎖 → 鎖的擁有者」走訪：互斥鎖、臨界區段、等待執行緒／程序 handle、SendMessage；回到已出現的執行緒即為循環（死結）。
// WAITCHAIN_NODE_INFO（0x118 位元組）：+0 ObjectType、+4 ObjectStatus、+8 union｛LockObject：ObjectName[128]、+0x108 Timeout、+0x110 Alertable；
// ThreadObject：ProcessId、ThreadId、WaitTime、ContextSwitches｝。範圍是本程序的執行緒；其他程序的執行緒回 ERROR_ACCESS_DENIED，
// WaitTime／ContextSwitches 沒有計量來源，填 0。
if(service.symbol=="OpenThreadWaitChainSession" || service.symbol=="GetThreadWaitChain" || service.symbol=="CloseThreadWaitChainSession" || service.symbol=="RegisterWaitChainCOMCallback"){
    struct WaitChainSessions {std::mutex lock;std::map<std::uint64_t,std::uint64_t> callbacks;std::uint64_t com_call{},com_activation{};};
    static WaitChainSessions sessions;
    const WindowsCall wct(state,memory,service);const auto wct_name=service.symbol;
    const auto wct_done=[&](std::uint64_t value,std::uint32_t error=0){if(error)last_error_=error;wct.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(wct_name=="RegisterWaitChainCOMCallback"){
            // COM 的跨 apartment 呼叫狀態由這兩個回呼提供；登記後供走訪使用（目前的鏈不含 COM 節點）。
            const std::lock_guard guard(sessions.lock);sessions.com_call=wct(0);sessions.com_activation=wct(1);return wct_done(0);
        }
        if(wct_name=="OpenThreadWaitChainSession"){
            const auto flags=static_cast<std::uint32_t>(wct(0));
            if((flags&~1U) || ((flags&1U) && !wct(1)))return wct_done(0,87);
            const auto handle=allocate_heap(memory,16);if(!handle)return wct_done(0,8);
            const std::lock_guard guard(sessions.lock);sessions.callbacks[handle]=(flags&1U)?wct(1):0;return wct_done(handle);
        }
        if(wct_name=="CloseThreadWaitChainSession"){
            bool known=false;{const std::lock_guard guard(sessions.lock);known=sessions.callbacks.erase(wct(0))!=0;}
            if(known)(void)free_heap(memory,wct(0),state);
            return wct_done(0);
        }
        std::uint64_t callback=0;
        {const std::lock_guard guard(sessions.lock);const auto found=sessions.callbacks.find(wct(0));if(found==sessions.callbacks.end())return wct_done(0,6);callback=found->second;}
        const auto flags=static_cast<std::uint32_t>(wct(2));const auto thread_id=static_cast<std::uint32_t>(wct(3));
        if((flags&~7U) || !wct(4) || !wct(5) || !wct(6))return wct_done(0,87);
        const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{wct(4)},32));
        if(!capacity || capacity>16)return wct_done(0,87);
        constexpr std::size_t node_size=0x118;
        memory.check(GuestAddress{wct(5)},capacity*node_size,Access::Write);memory.check(GuestAddress{wct(6)},4,Access::Write);memory.check(GuestAddress{wct(4)},4,Access::Write);
        const auto internal_of=[&](std::uint32_t public_id)->std::uint64_t{
            for(const auto& [id,thread]:threads_.items)if(thread.status!=ThreadStatus::Exited && thread_identifier(id)==public_id)return id;return 0;};
        auto current=internal_of(thread_id);
        if(!current){
            // 沙盒內其他程序的執行緒不在本程序的走訪範圍。
            const bool elsewhere=processes_ && std::any_of(processes_->handles.begin(),processes_->handles.end(),[&](const auto& item){return item.second.thread && item.second.record && item.second.record->thread_identifier()==thread_id;});
            return wct_done(0,elsewhere?5U:87U);
        }
        struct Node {std::uint32_t type{},status{};std::u16string name;bool alertable{};std::uint32_t thread{};};
        std::vector<Node> chain;std::vector<std::uint64_t> visited;bool cycle=false;
        while(chain.size()<16){
            const auto& thread=threads_.items.at(current);
            visited.push_back(current);
            Node node;node.type=8;node.status=thread.status==ThreadStatus::Waiting?3U:2U;node.thread=thread_identifier(current);chain.push_back(node);
            if(thread.status!=ThreadStatus::Waiting || chain.size()>=16)break;
            const auto& wait=thread.wait;std::uint64_t owner=0;Node lock;lock.alertable=wait.alertable;
            if(wait.kind==ThreadWaitKind::Objects){
                for(const auto handle:wait.handles){
                    if(const auto object=runtime_.wait_objects.find(handle);object!=runtime_.wait_objects.end()){
                        if(object->second.kind!=WaitObject::Kind::Mutex)continue;
                        const auto mutex=runtime_.mutex_objects.find(object->second.mutex);if(mutex==runtime_.mutex_objects.end())continue;
                        // 跨程序共用的互斥鎖只知道被占用，擁有者在其他程序。
                        lock.type=3;lock.name=mutex->second.name.substr(0,127);
                        lock.status=mutex->second.abandoned?8U:mutex->second.shared || mutex->second.owner?6U:7U;
                        owner=mutex->second.shared?0:mutex->second.owner;break;
                    }
                    if(processes_)if(const auto item=processes_->handles.find(handle);item!=processes_->handles.end()){
                        lock.type=item->second.thread?6U:7U;lock.status=3;
                        if(item->second.thread && item->second.record)owner=internal_of(item->second.record->thread_identifier());
                        break;
                    }
                }
            }else if(wait.kind==ThreadWaitKind::Critical || wait.kind==ThreadWaitKind::CriticalRetry){
                if((flags&4U) && !wait.handles.empty()){ // WCT_GETINFO_ALL_FLAGS 的臨界區段位元
                    lock.type=1;const auto owning=memory.load(GuestAddress{wait.handles[0]+(x86_?0xcU:0x10U)},x86_?32:64);
                    lock.status=owning?6U:7U;owner=owning?internal_of(static_cast<std::uint32_t>(owning)):0;
                }
            }else if(wait.kind==ThreadWaitKind::GuiSend){lock.type=2;lock.status=3;}
            if(!lock.type)break;
            chain.push_back(lock);
            if(!owner)break;
            if(std::find(visited.begin(),visited.end(),owner)!=visited.end()){cycle=true;break;}
            current=owner;
        }
        const auto total=static_cast<std::uint32_t>(chain.size());const auto written=std::min(total,capacity);
        std::vector<std::uint8_t> bytes(written*node_size);
        const auto put=[&](std::size_t at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
        for(std::uint32_t i=0;i<written;++i){
            const auto base=i*node_size;const auto& node=chain[i];put(base,node.type,4);put(base+4,node.status,4);
            if(node.type==8){put(base+8,process_id(),4);put(base+12,node.thread,4);}
            else{for(std::size_t c=0;c<node.name.size();++c)put(base+8+c*2,node.name[c],2);put(base+0x110,node.alertable?1U:0U,4);}
        }
        memory.write(GuestAddress{wct(5)},bytes);memory.store(GuestAddress{wct(4)},32,total);memory.store(GuestAddress{wct(6)},32,cycle?1U:0U);
        const std::uint32_t result=total>capacity?234U:0U; // ERROR_MORE_DATA
        if(!callback)return wct_done(result?0U:1U,result);
        // 非同步工作階段：結果透過回呼交付（WctHandle, Context, CallbackStatus, NodeCount, NodeInfoArray, IsCycle），呼叫本身回 ERROR_IO_PENDING。
        const auto handle=wct(0),context=wct(1),count_at=wct(4),nodes_at=wct(5),cycle_at=wct(6);
        return nested_continuation(state,memory,"等待鏈回呼",[this,service,callback,handle,context,count_at,nodes_at,cycle_at,result](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            (void)co_await service_callback::call(callback,{handle,context,result,count_at,nodes_at,cycle_at});
            last_error_=997;WindowsCall(s,m,service).return_to(s,0);co_return std::nullopt;
        });
    }catch(const MemoryFault&){return wct_done(0,998);}catch(const std::bad_alloc&){return wct_done(0,8);}
}
