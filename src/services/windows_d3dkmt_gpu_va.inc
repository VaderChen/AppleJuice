    if(name=="D3DKMTMapGpuVirtualAddress" || name=="D3DKMTUpdateGpuVirtualAddress"){
        constexpr std::uint32_t removed=0xc00002b6U;
        const auto binding_for=[this](std::uint32_t device,std::uint32_t handle,std::uint64_t offset,
                                   std::uint64_t extent,std::uint64_t protection,std::uint64_t driver,
                                   GpuVaBinding& binding){
            if((protection&~15ULL) || (protection&12U)==12U)return false;
            binding.protection=protection;binding.driver_protection=driver;
            if(protection&12U)return !handle && !offset;
            const auto it=gui_.kmt_allocations.find(handle);
            if(it==gui_.kmt_allocations.end() || it->second.device!=device)return false;
            const auto& storage=it->second.backing;
            if(!storage || storage->decommitted || offset>=storage->size)return false;
            // 配置的最後一頁可以包含不滿頁的資料。
            if(!extent || (extent-1)/4096>(storage->size-offset-1)/4096)return false;
            if(!storage->gpu_va_allocation)storage->gpu_va_allocation=std::make_shared<GpuVaAllocation>(it->second.entry);
            binding.storage=storage;binding.allocation=storage->gpu_va_allocation;
            binding.offset=offset;
            return true;
        };
        if(name=="D3DKMTMapGpuVirtualAddress"){
            const WindowsCall call(state,memory,service);
            const auto finish=[&](std::uint32_t status){call.return_to(state,status);return std::optional<std::uint32_t>{};};
            const std::lock_guard graphics_lock(graphics_mutex());
            try{
                const auto p=call(0);
                if(!p)return finish(kmt_invalid);
                const auto u32=[&](std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));};
                const auto u64=[&](std::uint64_t at){return memory.load(GuestAddress{at},64);};
                const auto queue=gui_.kmt_paging_queues.find(u32(p));
                if(queue==gui_.kmt_paging_queues.end() || u32(p+72) || u64(p+80))return finish(kmt_invalid);
                const auto& device=gui_.kmt_devices.at(queue->second.device);
                if(device.gpu_failed && device.gpu_failed->load(std::memory_order_acquire))return finish(removed);
                const auto offset=u64(p+40),pages=u64(p+48);
                if(offset>UINT64_MAX/4096 || !pages || pages>UINT64_MAX/4096)return finish(kmt_invalid);
                GpuVaBinding binding;
                if(!binding_for(queue->second.device,u32(p+32),offset*4096,pages*4096,u64(p+56),u64(p+64),binding))
                    return finish(kmt_invalid);
                memory.check(GuestAddress{p+88},16,Access::Write);
                std::uint64_t address{};
                const auto status=map_gpu_virtual_address(u64(p+8),u64(p+16),u64(p+24),pages*4096,binding,address);
                if(status)return finish(status);
                const std::array<std::uint64_t,2> output{address,0};
                memory.write(GuestAddress{p+88},std::span(reinterpret_cast<const std::uint8_t*>(output.data()),sizeof(output)));
                return finish(kmt_ok);
            }catch(const MemoryFault&){return finish(0xc0000005U);}
             catch(const std::bad_alloc&){return finish(kmt_no_memory);}
        }
        return nested_continuation(state,memory,"D3DKMT 分頁更新",
            [this,service,unit,bits,binding_for](GuestState& state,GuestMemory& memory)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(state,memory,service);
                const auto finish=[&](std::uint32_t status){call.return_to(state,status);return std::optional<std::uint32_t>{};};
                const auto p=call(0);
                if(!p)co_return finish(kmt_invalid);
                std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex());
                try{
                    const auto u32=[&](std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));};
                    const auto u64=[&](std::uint64_t at){return memory.load(GuestAddress{at},64);};
                    const auto device=u32(p),context=u32(p+4),fence=u32(p+8),count=u32(p+12);
                    auto owner=gui_.kmt_devices.find(device);
                    const auto handle=gui_.kmt_sync_handles.find(fence);
                    // Windows 的 D3DKMT_SIZE_T 與指標同寬；WOW64 由相容層轉換。
                    const auto reserved1=p+16+2*unit;
                    const auto list=memory.load(GuestAddress{p+16},bits),value=u64(reserved1+8);
                    const auto flags=u32(reserved1+16);
                    if(owner==gui_.kmt_devices.end() || !owner->second.contexts.contains(context) ||
                       handle==gui_.kmt_sync_handles.end() || !list || !count || value==UINT64_MAX ||
                       memory.load(GuestAddress{p+16+unit},bits) || u64(reserved1) || flags>1)co_return finish(kmt_invalid);
                    auto& sync=gui_.kmt_sync_objects.at(handle->second);
                    const auto local=sync.handle_device(fence);
                    if(sync.type!=5 || (local && local!=device) || sync.queue_owned)co_return finish(kmt_invalid);
                    if(!owner->second.gpu_failed)owner->second.gpu_failed=std::make_shared<std::atomic<bool>>(false);
                    const auto failed=owner->second.gpu_failed;
                    const auto object=handle->second;
                    if(failed->load(std::memory_order_acquire))co_return finish(removed);
                    memory.check(GuestAddress{list},std::uint64_t{count}*64,Access::Read);
                    auto gate=std::make_shared<KmtGpuVaUpdate>();
                    gate->batch.operations.reserve(count);
                    for(std::uint32_t i=0;i<count;++i){
                        const auto at=list+std::uint64_t{i}*64;
                        const auto kind=u32(at);
                        if(kind>GpuVaOperation::MapProtect)co_return finish(kmt_invalid);
                        GpuVaOperation op;op.kind=static_cast<GpuVaOperation::Kind>(kind);
                        op.destination=u64(at+8);op.size=u64(at+16);
                        if(op.kind==GpuVaOperation::Copy){
                            op.source=op.destination;op.destination=u64(at+24);
                        }else if(op.kind==GpuVaOperation::Unmap){
                            op.binding.protection=u64(at+24);
                            if(op.binding.protection!=4 && op.binding.protection!=8)co_return finish(kmt_invalid);
                        }else{
                            const auto offset=u64(at+32),tile=u64(at+40);
                            if((offset%4096) || (tile && (tile%4096 || tile>op.size || op.size%tile)))co_return finish(kmt_invalid);
                            const bool protect=op.kind==GpuVaOperation::MapProtect;
                            if(!binding_for(device,u32(at+24),offset,tile?tile:op.size,
                                            protect?u64(at+48):1,protect?u64(at+56):0,op.binding))co_return finish(kmt_invalid);
                            op.binding.tile=tile;
                        }
                        gate->batch.operations.push_back(std::move(op));
                    }
                    if(const auto status=prepare_gpu_virtual_update(gate->batch))co_return finish(status);
                    // 每個渲染內容有獨立分頁佇列。額滿時只掛起呼叫執行緒，讓其他內容與 GPU 繼續前進。
                    for(;;){
                        std::shared_ptr<KmtGpuVaUpdate> oldest;
                        std::size_t pending=0;
                        for(const auto& waiter:gui_.kmt_waiters){
                            if(!waiter.paging_update || waiter.queues.front()!=context)continue;
                            auto queued=std::static_pointer_cast<KmtGpuVaUpdate>(waiter.packet.gate);
                            if(!oldest)oldest=queued;
                            ++pending;
                            gate->previous=queued;
                        }
                        if(pending<128)break;
                        oldest->space_waiters.reserve(oldest->space_waiters.size()+1);
                        const auto event=nested_service(state,memory,"kernel32.dll","CreateEventW",{0,1,0,0});
                        if(!event)co_return finish(kmt_no_memory);
                        try{
                            InheritedHandle transfer;
                            if(export_transfer_handle(event,transfer)){
                                (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{event});
                                co_return finish(kmt_no_memory);
                            }
                            oldest->space_waiters.push_back(runtime_.wait_objects.at(event).shared_event);
                        }catch(...){
                            (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{event});
                            throw;
                        }
                        graphics_lock.unlock();
                        const auto wait=co_await service_callback::call(resolve("kernel32.dll","WaitForSingleObject").value,{event,UINT32_MAX});
                        (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{event});
                        graphics_lock.lock();
                        if(wait || failed->load(std::memory_order_acquire) || !gui_.kmt_devices.contains(device))co_return finish(removed);
                        const auto current=gui_.kmt_sync_handles.find(fence);
                        if(!gui_.kmt_devices.at(device).contexts.contains(context) || current==gui_.kmt_sync_handles.end() ||
                           current->second!=object)co_return finish(kmt_invalid);
                    }
                    gate->completion_value=value+1;
                    GuiState::KmtWaiter waiter;
                    waiter.queues={context};waiter.targets={{object,flags?0:value}};
                    waiter.paging_update=true;waiter.packet.gate=std::move(gate);waiter.gpu_failed=failed;
                    gui_.kmt_waiters.push_back(std::move(waiter));++gui_.kmt_sync_objects.at(object).gpu_refs;
                    kmt_wake_waiters();
                    co_return finish(failed->load(std::memory_order_acquire)?removed:kmt_ok);
                }catch(const MemoryFault&){co_return finish(0xc0000005U);}
                 catch(const std::bad_alloc&){co_return finish(kmt_no_memory);}
            });
    }
