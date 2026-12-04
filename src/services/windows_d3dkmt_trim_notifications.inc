    if(service.family=="internal-kmt-trim")
        return nested_continuation(state,memory,"D3DKMT 駐留裁減回呼",[this,service,bits](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto finish=[&]{call.return_to(s,0);return std::optional<std::uint32_t>{};};
            std::shared_ptr<kmt_trim::Registration> entry;
            GuestCallback callback;
            {
                const std::lock_guard lock(graphics_mutex());
                const auto* registrations=kmt_trim::get(dxcore_);
                if(!registrations)co_return finish();
                const auto found=registrations->find(call(0));
                if(found==registrations->end())co_return finish();
                entry=found->second;
                entry->queued=false;
                const auto mapping=m.query(GuestAddress{entry->callback});
                if(entry->active_thread || !entry->bytes || !mapping || !(mapping->permissions&permission(Access::Execute)))co_return finish();
                callback.target=entry->callback;
                callback.arguments={0};
                const unsigned value_at=x86_?8U:16U;
                callback.argument_bytes.resize(value_at+8);
                for(unsigned i=0;i<bits/8;++i)callback.argument_bytes[i]=static_cast<std::uint8_t>(entry->context>>(i*8));
                callback.argument_bytes[bits/8]=4; // D3DDDI_TRIMRESIDENCYSET_FLAGS.TrimToBudget
                for(unsigned i=0;i<8;++i)callback.argument_bytes[value_at+i]=static_cast<std::uint8_t>(entry->bytes>>(i*8));
                entry->bytes=0;
                entry->active_thread=threads_.current;
            }
            struct Delivery {
                WindowsServices& service;
                kmt_trim::Registration& entry;
                ~Delivery(){
                    const std::lock_guard lock(service.graphics_mutex());
                    entry.active_thread=0;
                    if(entry.completion && --entry.completion->pending==0){
                        const auto event=service.runtime_.wait_objects.find(entry.completion->event);
                        if(event!=service.runtime_.wait_objects.end())event->second.set_signal(true);
                    }
                }
            } delivery{*this,*entry};
            (void)co_await service_callback::call_native(std::move(callback));
            co_return finish();
        });
    if(name=="D3DKMTRegisterTrimNotification"){
        const WindowsCall call(state,memory,service);
        const auto finish=[&](std::uint32_t status){call.return_to(state,status);return std::optional<std::uint32_t>{};};
        try{
            const auto p=call(0);
            if(!p || memory.load(GuestAddress{p},64)!=display_identity::adapter_luid)return finish(kmt_invalid);
            const auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p+8},32));
            const unsigned callback_at=x86_?12U:16U;
            const auto callback=memory.load(GuestAddress{p+callback_at},bits);
            const auto context=memory.load(GuestAddress{p+callback_at+unit},bits);
            const GuestAddress out{p+callback_at+2*unit};
            const auto mapping=memory.query(GuestAddress{callback});
            if(!callback || !mapping || !(mapping->permissions&permission(Access::Execute)))return finish(kmt_invalid);
            memory.check(out,unit,Access::Write);
            const std::lock_guard lock(graphics_mutex());
            const auto owner=gui_.kmt_devices.find(device);
            if(owner==gui_.kmt_devices.end())return finish(kmt_invalid);
            if(owner->second.gpu_failed && owner->second.gpu_failed->load(std::memory_order_acquire))return finish(0xc00002b6U);
            auto& registrations=kmt_trim::ensure(dxcore_);
            if(registrations.size()>=256)return finish(kmt_no_memory);
            const auto handle=runtime_.allocate_wait_handle();
            auto entry=std::make_shared<kmt_trim::Registration>();
            entry->device=device;entry->callback=callback;entry->context=context;
            registrations.emplace(handle,std::move(entry));
            try{memory.store(out,bits,handle);}
            catch(...){registrations.erase(handle);throw;}
            return finish(kmt_ok);
        }catch(const MemoryFault&){return finish(0xc0000005U);}
         catch(const std::bad_alloc&){return finish(kmt_no_memory);}
    }
    if(name=="D3DKMTUnregisterTrimNotification")
        return nested_continuation(state,memory,"D3DKMT 取消駐留裁減通知",[this,service,unit,bits](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto finish=[&](std::uint32_t status){call.return_to(s,status);return std::optional<std::uint32_t>{};};
            try{
                const auto p=call(0);if(!p)co_return finish(kmt_invalid);
                const auto handle=m.load(GuestAddress{p},bits);
                const auto callback=handle?0:m.load(GuestAddress{p+unit},bits);
                if(!handle && !callback)co_return finish(kmt_invalid);
                struct WaitEvent {
                    WindowsServices& service;
                    std::uint64_t handle{};
                    ~WaitEvent(){if(handle)service.runtime_.wait_objects.erase(handle);}
                } wait{*this};
                {
                    const std::lock_guard lock(graphics_mutex());
                    auto* registrations=kmt_trim::get(dxcore_);
                    if(handle && (!registrations || !registrations->contains(handle)))co_return finish(kmt_invalid);
                    if(!registrations)co_return finish(kmt_ok);
                    const auto match=[&](const auto& item){return handle?item.first==handle:item.second->callback==callback;};
                    const auto running_elsewhere=[&](const auto& entry){return entry.active_thread && entry.active_thread!=threads_.current;};
                    unsigned active=0;
                    for(const auto& item:*registrations)if(match(item) && running_elsewhere(*item.second))++active;
                    std::shared_ptr<kmt_trim::Completion> completion;
                    if(active){
                        completion=std::make_shared<kmt_trim::Completion>();
                        WaitObject event;event.kind=WaitObject::Kind::Event;event.manual_reset=true;event.maximum=1;event.access=0x1f0003U;
                        const auto signal=runtime_.allocate_wait_handle();
                        runtime_.wait_objects.emplace(signal,std::move(event));
                        wait.handle=completion->event=signal;completion->pending=active;
                    }
                    std::erase_if(*registrations,[&](const auto& item){
                        if(!match(item))return false;
                        if(running_elsewhere(*item.second))item.second->completion=completion;
                        return true;
                    });
                }
                if(wait.handle && co_await service_callback::call(resolve("kernel32.dll","WaitForSingleObject").value,{wait.handle,UINT32_MAX}))
                    co_return finish(kmt_invalid);
                co_return finish(kmt_ok);
            }catch(const MemoryFault&){co_return finish(0xc0000005U);}
             catch(const std::bad_alloc&){co_return finish(kmt_no_memory);}
        });
    const auto queue_trim_notifications=[&](std::uint64_t bytes){
        auto* registrations=kmt_trim::get(dxcore_);
        if(!registrations || registrations->empty())return;
        for(auto& [handle,entry]:*registrations){
            if(entry->active_thread)continue;
            entry->bytes=std::max(entry->bytes,bytes);
            if(entry->queued)continue;
            try{
                pending_work_items_.push_back({resolve("internal-kmt-trim","Deliver").value,{handle}});
                entry->queued=true;
            }catch(const std::bad_alloc&){return;}
        }
    };
