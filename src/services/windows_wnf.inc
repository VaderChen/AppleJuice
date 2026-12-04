namespace {
constexpr auto wnf_name_key=UINT64_C(0x41c64e6da3bc0074);
constexpr auto wnf_dx_shader_cache_driver_update=UINT64_C(0x41c61629a3bd0875);
constexpr std::uint32_t wnf_invalid=0xc000000dU,wnf_missing=0xc0000034U,wnf_denied=0xc0000022U,
                        wnf_no_memory=0xc0000017U,wnf_unsupported=0xc00000bbU,wnf_bad_type=0xc0000024U,
                        wnf_short_buffer=0xc0000023U,wnf_bad_address=0xc0000005U,wnf_retry=0xc000022dU;
constexpr std::uint32_t wnf_read=1,wnf_write=2,wnf_delete=0x10000U;
constexpr std::array<std::uint32_t,4> wnf_access_mapping{
    0x20000U|wnf_read,0x20000U|wnf_write,0x20000U|wnf_read,0x1f0000U|wnf_read|wnf_write
};

WnfType wnf_type(const GuestMemory& memory,std::uint64_t address){
    WnfType result;
    if(address)memory.read(GuestAddress{address},result.emplace());
    return result;
}

service_callback::Task<std::uint32_t> call_wnf_listener(WindowsServices& services,GuestState& state,
        GuestMemory& memory,bool x86,std::uint64_t name,std::uint64_t callback,
        std::uint64_t context,WnfSnapshot snapshot){
    WindowsServices::GuestScratch scratch(services,memory,state);
    const auto type=snapshot.type?scratch.allocate(snapshot.type->size()):0;
    const auto data=snapshot.data.empty()?0:scratch.allocate(snapshot.data.size());
    if((snapshot.type && !type) || (!snapshot.data.empty() && !data))co_return wnf_no_memory;
    if(type)memory.write(GuestAddress{type},*snapshot.type);
    if(data)memory.write(GuestAddress{data},snapshot.data);
    std::vector<std::uint64_t> arguments;
    if(x86)arguments={name&UINT32_MAX,name>>32};
    else arguments={name};
    arguments.insert(arguments.end(),{snapshot.stamp,type,context,data,snapshot.data.size()});
    co_return co_await service_callback::call(callback,std::move(arguments));
}
}

void WindowsServices::poll_wnf(GuestMemory& memory){
    auto& manager=*threadpool_->wnf;
    const auto current=threads_.items.find(threads_.current);
    if(current==threads_.items.end())return;
    const auto target=resolve("internal-wnf","Deliver").value;
    manager.has_pending=false;
    for(auto& [handle,sub]:manager.subscriptions){
        if(!sub.pending || sub.closed || sub.queued)continue;
        if(sub.running || sub.retry_at>runtime_.clock_ticks || (sub.group && manager.active_groups.contains(sub.group))){
            manager.has_pending=true;
            continue;
        }
        const auto saved_error=last_error_;
        std::uint32_t error=8;
        try {
            if(sub.group)manager.active_groups.insert(sub.group);
            error=queue_pool_callback(current->second.context,memory,{target,{handle}});
        }catch(const std::bad_alloc&){}
        last_error_=saved_error;
        if(error){
            if(sub.group)manager.active_groups.erase(sub.group);
            manager.has_pending=true;
            break;
        }
        sub.queued=true;
    }
}

std::optional<std::uint32_t> WindowsServices::invoke_wnf(GuestState& state,GuestMemory& memory,
        const WindowsServiceDescriptor& service){
    if(service.symbol=="RtlUnsubscribeWnfStateChangeNotification" || service.symbol=="RtlUnsubscribeWnfNotificationWaitForCompletion"){
        const WindowsCall call(state,memory,service);
        const auto handle=call(0);
        const auto finish=[&](std::uint32_t status){call.return_to(state,status);return std::optional<std::uint32_t>{};};
        auto& caller=threads_.items.at(threads_.current);
        // 客體執行緒等待現有 worker 完成，醒來後在同一入口取回結果。
        if(caller.wait.kind==ThreadWaitKind::ThreadpoolCompletion && caller.wait.handles.size()==1 && caller.wait.handles.front()==handle){
            if(!threadpool_callbacks_pending(handle)){caller.wait={};return finish(0);}
        }else {
            if(!threadpool_ || !threadpool_->wnf)return finish(0xc0000008U);
            auto& manager=*threadpool_->wnf;
            const auto found=manager.subscriptions.find(handle);
            if(found==manager.subscriptions.end() || found->second.closed)return finish(0xc0000008U);
            auto& sub=found->second;
            if(!sub.running){
                if(sub.queued && sub.group)manager.active_groups.erase(sub.group);
                manager.subscriptions.erase(found);
                return finish(0);
            }
            sub.closed=true;
            sub.pending=false;
            if(sub.running==threads_.current)return finish(0);
        }
        caller.status=ThreadStatus::Waiting;
        caller.wait={};
        caller.wait.kind=ThreadWaitKind::ThreadpoolCompletion;
        caller.wait.handles={handle};
        schedule(state,memory);
        return std::nullopt;
    }
    return nested_continuation(state,memory,"WNF 狀態通知",
        [this,service](GuestState& state,GuestMemory& memory)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(state,memory,service);
        auto symbol=service.symbol;
        const bool native=symbol.starts_with("Nt") || symbol.starts_with("Zw");
        if(native)symbol.remove_prefix(2);
        const auto bits=static_cast<std::uint8_t>(x86_?32:64);
        const auto d=[&](unsigned i){return static_cast<std::uint32_t>(call(i));};
        const auto saved_error=last_error_;
        const auto finish=[&](std::uint32_t status){
            if(native)threads_.items.at(threads_.current).last_native_status=status;
            last_error_=saved_error;
            call.return_to(state,status);
            return std::optional<std::uint32_t>{};
        };
        try{
            if(!threadpool_)threadpool_=std::make_shared<ThreadpoolState>();
            if(!threadpool_->wnf){
                WnfManager manager;
                // Shader Cache Installer 監看系統圖形驅動更新。程序使用沙盒啟動時選定的 Metal
                // 驅動，這個系統通知狀態從未變更；客體不能自行發布或刪除。
                WnfName notification;
                notification.system_owned=true;
                manager.names.emplace(wnf_dx_shader_cache_driver_update,std::move(notification));
                threadpool_->wnf.emplace(std::move(manager));
            }
            auto& manager=*threadpool_->wnf;
            if(symbol=="Deliver"){
                const auto found=manager.subscriptions.find(call(0));
                if(found==manager.subscriptions.end())co_return finish(0);
                auto& sub=found->second;
                sub.queued=false;
                sub.pending=false;
                sub.retry_at=0;
                const auto name=sub.name,callback=sub.callback,context=sub.context;
                const auto group=sub.group;
                sub.running=threads_.current;
                // 複本只在本次客體回呼中有效。關閉訂閱先禁止後續派送，最後由此處釋放序列化群組。
                struct DeliveryComplete {
                    WnfManager& manager;
                    std::uint64_t handle;
                    std::uint32_t group;
                    ~DeliveryComplete(){
                        if(group)manager.active_groups.erase(group);
                        const auto item=manager.subscriptions.find(handle);
                        if(item==manager.subscriptions.end())return;
                        auto& sub=item->second;
                        sub.running=0;
                        if(sub.closed)manager.subscriptions.erase(item);
                    }
                } completion{manager,call(0),group};
                WnfSnapshot value;
                if(const auto stamped=manager.names.find(name);stamped!=manager.names.end())value=stamped->second.value;
                const auto status=co_await call_wnf_listener(*this,state,memory,x86_,name,callback,context,std::move(value));
                if((status==wnf_retry || status==wnf_no_memory) && !sub.closed && !sub.pending){
                    // 客體回呼可要求稍後再交付；等待由既有排程器處理，期間若有新資料則交付最新版本。
                    sub.pending=true;
                    sub.retry_at=add_ticks(runtime_.clock_ticks,100000);
                    manager.has_pending=true;
                }
                co_return finish(0);
            }
            if(symbol=="RtlAllocateWnfSerializationGroup"){
                co_return finish(manager.next_group?manager.next_group++:0);
            }
            if(symbol=="CreateWnfStateName"){
                // 程序範圍的暫時名稱隨程序釋放。其他範圍需要共用命名空間，保留原生不支援狀態。
                constexpr std::uint32_t temporary=3,process_scope=3,max_size=0x1000;
                if(d(1)>temporary || d(2)>5 || (d(3)&0xffU)>1 || d(5)>max_size)co_return finish(wnf_invalid);
                if(d(1)!=temporary || d(2)!=process_scope || (d(3)&0xffU))co_return finish(wnf_unsupported);
                if(!call(6))co_return finish(0xc0000079U);
                if(manager.names.size()>=4096 || manager.next_name>=0x200000U)co_return finish(wnf_no_memory);
                memory.check(GuestAddress{call(0)},8,Access::Write);
                WnfName name;
                name.maximum=d(5);
                name.value.type=wnf_type(memory,call(4));
                name.security=security::relative_descriptor(security::read_descriptor(memory,call(6),x86_,true));
                const auto sequence=(manager.next_name++ + process_id()*UINT32_C(2654435761))&0x1fffffU;
                const auto raw=(static_cast<std::uint64_t>(sequence)<<11)|(process_scope<<6)|(temporary<<4)|1U;
                const auto handle=raw^wnf_name_key;
                manager.names.emplace(handle,std::move(name));
                memory.store(GuestAddress{call(0)},64,handle);
                co_return finish(0);
            }

            const bool info=symbol=="QueryWnfStateNameInformation";
            const bool subscribe=symbol=="RtlSubscribeWnfStateChangeNotification";
            const bool query=symbol=="RtlQueryWnfStateData" || symbol=="RtlQueryWnfStateDataWithExplicitScope";
            const bool explicit_query=symbol=="RtlQueryWnfStateDataWithExplicitScope";
            const bool test_publish=symbol=="RtlTestAndPublishWnfStateData";
            const bool publish=test_publish || symbol=="RtlPublishWnfStateData";
            const auto state_name=native?memory.load(GuestAddress{call(0)},64):call(subscribe || query?1:0);
            const auto found=manager.names.find(state_name);
            const auto scope=info || symbol=="QueryWnfStateData"?call(2):symbol=="UpdateWnfStateData" || publish?call(4):
                symbol=="DeleteWnfStateData"?call(1):explicit_query?call(2):0;
            if(info && (d(1)>2 || (!d(1) && scope)))co_return finish(wnf_invalid);
            if(scope && !current_process_handle(scope,0x1000U))co_return finish(wnf_unsupported);
            if(found==manager.names.end()){
                if(info && !d(1) && d(4)>=4){memory.store(GuestAddress{call(3)},32,0);co_return finish(0);}
                co_return finish(info && d(4)<4?wnf_short_buffer:wnf_missing);
            }
            auto& name=found->second;
            const bool remove=symbol=="DeleteWnfStateName";
            const bool update=publish || symbol=="UpdateWnfStateData";
            const bool clear=symbol=="DeleteWnfStateData";
            const auto requested=remove?wnf_delete:update || clear?wnf_write:wnf_read;
            if(name.system_owned){
                if(requested!=wnf_read)co_return finish(wnf_denied);
            }else if((object_security_access(name.security,requested,wnf_access_mapping)&requested)!=requested)co_return finish(wnf_denied);

            if(info){
                if(d(4)<4)co_return finish(wnf_short_buffer);
                const auto selected=d(1);
                const auto matches=[&](const auto& row){
                    const auto& sub=row.second;
                    if(sub.name!=state_name)return false;
                    return selected==1?!sub.closed:sub.pending || sub.queued || sub.running;
                };
                const auto present=selected?std::ranges::any_of(manager.subscriptions,matches):false;
                memory.store(GuestAddress{call(3)},32,selected==0 || (selected==1?present:!present));
                co_return finish(0);
            }
            if(remove || clear || update){
                if(update){
                    const auto type=wnf_type(memory,call(publish?1:3));
                    if(name.value.type!=type)co_return finish(wnf_bad_type);
                    const auto size=d(publish?3:2);
                    if(size>name.maximum)co_return finish(wnf_invalid);
                    const bool check=test_publish || (!publish && d(6));
                    if(check && d(5)!=name.value.stamp)co_return finish(0xc0000001U);
                    std::vector<std::uint8_t> bytes(size);
                    if(size)memory.read(GuestAddress{call(publish?2:1)},bytes);
                    name.value.data=std::move(bytes);
                }
                if(remove)manager.names.erase(found);
                else {
                    if(clear)name.value.data.clear();
                    if(!++name.value.stamp)++name.value.stamp;
                }
                for(auto& [handle,sub]:manager.subscriptions){
                    (void)handle;
                    if(sub.name==state_name && !sub.closed){
                        sub.pending=true;
                        sub.retry_at=0;
                        manager.has_pending=true;
                    }
                }
                if(manager.has_pending)poll_wnf(memory);
                co_return finish(0);
            }
            const unsigned type_index=subscribe?5U:query?(explicit_query?5U:4U):1U;
            if(name.value.type!=wnf_type(memory,call(type_index)))co_return finish(wnf_bad_type);
            if(symbol=="QueryWnfStateData"){
                const auto capacity=memory.load(GuestAddress{call(5)},32);
                const auto size=name.value.data.size();
                memory.check(GuestAddress{call(3)},4,Access::Write);
                memory.check(GuestAddress{call(5)},4,Access::Write);
                if(capacity>=size && size)memory.check(GuestAddress{call(4)},size,Access::Write);
                memory.store(GuestAddress{call(3)},32,name.value.stamp);
                memory.store(GuestAddress{call(5)},32,size);
                if(capacity<size)co_return finish(wnf_short_buffer);
                if(size)memory.write(GuestAddress{call(4)},name.value.data);
                co_return finish(0);
            }
            if(!subscribe && !query)co_return finish(wnf_invalid);
            const auto callback=call(query && !explicit_query?2:3);
            const auto context=call(query && !explicit_query?3:4);
            if(!callback)co_return finish(wnf_invalid);
            if(!handles(GuestAddress{callback}))memory.check(GuestAddress{callback},1,Access::Execute);
            if(query){
                memory.store(GuestAddress{call(0)},32,name.value.stamp);
                const auto status=co_await call_wnf_listener(*this,state,memory,x86_,state_name,callback,context,name.value);
                co_return finish(status);
            }
            if(d(7))co_return finish(wnf_unsupported);
            if(manager.subscriptions.size()>=4096)co_return finish(wnf_no_memory);
            memory.check(GuestAddress{call(0)},bits/8,Access::Write);
            const auto handle=threadpool_->next_object++;
            WnfSubscription sub;
            sub.name=state_name;
            sub.callback=callback;
            sub.context=context;
            sub.group=d(6);
            sub.pending=name.value.stamp && name.value.stamp!=d(2);
            manager.has_pending|=sub.pending;
            manager.subscriptions.emplace(handle,sub);
            memory.store(GuestAddress{call(0)},bits,handle);
            if(manager.has_pending)poll_wnf(memory);
            co_return finish(0);
        }catch(const MemoryFault&){co_return finish(wnf_bad_address);}
        catch(const SecurityDescriptorError& error){co_return finish(registry_native_status(error.code));}
        catch(const std::bad_alloc&){co_return finish(wnf_no_memory);}
    });
}
