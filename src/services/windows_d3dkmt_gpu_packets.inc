        const bool legacy_wait=name=="D3DKMTWaitForSynchronizationObject" || name=="D3DKMTWaitForSynchronizationObject2";
        const bool legacy_signal=name=="D3DKMTSignalSynchronizationObject" || name=="D3DKMTSignalSynchronizationObject2";
        const bool legacy=legacy_wait || legacy_signal;
        if(legacy || name=="D3DKMTWaitForSynchronizationObjectFromGpu" || name=="D3DKMTSignalSynchronizationObjectFromGpu" ||
           name=="D3DKMTSignalSynchronizationObjectFromGpu2" || name=="D3DKMTSubmitWaitForSyncObjectsToHwQueue" ||
           name=="D3DKMTSubmitSignalSyncObjectsToHwQueue"){
            const bool hardware=name.ends_with("HwQueue"),broadcast=name.ends_with("Gpu2");
            const bool extended=legacy && name.ends_with('2');
            const bool signal=legacy_signal || name=="D3DKMTSignalSynchronizationObjectFromGpu" || broadcast || name=="D3DKMTSubmitSignalSyncObjectsToHwQueue";
            const auto word=[&](std::uint64_t address){return static_cast<std::uint32_t>(memory.load(GuestAddress{address},32));};
            const auto pointer=[&](std::uint64_t address){return memory.load(GuestAddress{address},bits);};
            std::uint64_t objects{},values{},context_list{},payload{};
            std::uint32_t count{},flags{},queue_count=1;
            if(legacy){
                count=word(p+4);if(count>32)return finish(kmt_invalid);
                objects=p+8;context_list=p;
                if(legacy_signal)flags=word(p+136);
                if(extended){
                    payload=p+(legacy_signal?400:136);
                    if(legacy_signal){
                        const auto additional=word(p+140);if(additional>64)return finish(kmt_invalid);
                        queue_count+=additional;
                        if(additional)memory.check(GuestAddress{p+144},additional*4,Access::Read);
                    }
                }
            }else if(hardware && signal){
                flags=word(p);queue_count=word(p+4);context_list=pointer(p+8);
                count=word(p+8+unit);objects=pointer(p+(x86_?16:24));values=pointer(p+(x86_?20:32));
            }else if(broadcast){
                count=word(p);objects=pointer(p+unit);flags=word(p+2*unit);queue_count=word(p+2*unit+4);
                context_list=pointer(p+2*unit+8);payload=p+(x86_?24:32);
            }else{
                count=word(p+4);objects=pointer(p+8);context_list=p;
                if(hardware)values=pointer(p+8+unit);else payload=p+16;
            }
            const bool cpu_event=(broadcast || (legacy_signal && extended)) && (flags&2U);
            const unsigned allowed_flags=(broadcast || (extended && signal))?7U:legacy?1U:5U;
            if((flags&~allowed_flags) || !context_list || !queue_count || (!legacy && queue_count>64) ||
               (cpu_event?(count || (flags&4U)):(!count || count>4096 || !objects)))return finish(kmt_invalid);
            if(count)memory.check(GuestAddress{objects},std::uint64_t{count}*4,Access::Read);
            memory.check(GuestAddress{context_list},legacy?4:std::uint64_t{queue_count}*4,Access::Read);
            GuiState::KmtWaiter command;command.signal=signal;command.rewind=(flags&4U)!=0;
            std::vector<std::shared_ptr<void>> queues;queues.reserve(queue_count);command.queues.reserve(queue_count);
            std::vector<int> ranks;ranks.reserve(queue_count);
            const auto process_priority=gpu_scheduling_classes_.find(process_id());
            const auto process_class=process_priority==gpu_scheduling_classes_.end()?2U:process_priority->second;
            std::uint32_t device_id=0;
            for(std::uint32_t i=0;i<queue_count;++i){
                const auto endpoint=word(legacy && i?p+144+(i-1)*4:context_list+i*4);
                if(std::find(command.queues.begin(),command.queues.end(),endpoint)!=command.queues.end())return finish(kmt_invalid);
                std::shared_ptr<void> queue;
                for(auto& [device_handle,device]:gui_.kmt_devices){
                    if(device_id && device_handle!=device_id)continue;
                    for(auto& [context_handle,context]:device.contexts){
                        if(hardware){
                            const auto found=context.queues.find(endpoint);
                            if(found==context.queues.end())continue;
                            queue=found->second.native;
                        }else{
                            if(context_handle!=endpoint || context.hardware)continue;
                            queue=context.native;
                        }
                        ranks.push_back(kmt_submission_rank(context.scheduling_priority,context.in_process_priority,process_class));
                        device_id=device_handle;break;
                    }
                    if(queue)break;
                }
                if(!queue)return finish(kmt_invalid);
                command.queues.push_back(endpoint);queues.push_back(std::move(queue));
            }
            auto& failed=gui_.kmt_devices.at(device_id).gpu_failed;
            if(!failed)failed=std::make_shared<std::atomic<bool>>(false);
            if(failed->load(std::memory_order_acquire))return finish(0xc00002b6U);
            command.gpu_failed=failed;
            if(cpu_event){
                const auto event=pointer(payload);
                if(const auto status=event_status(runtime_,event))return finish(status);
                command.notification=retain_event(event);
                if(!command.notification)return finish(kmt_no_memory);
            }
            command.targets.reserve(count);
            bool monitored=false,ordinary_fence=false;
            for(std::uint32_t i=0;i<count;++i){
                const auto handle=gui_.kmt_sync_handles.find(word(objects+i*4));
                if(handle==gui_.kmt_sync_handles.end())return finish(kmt_invalid);
                const auto& sync=gui_.kmt_sync_objects.at(handle->second);
                const auto owner=sync.handle_device(handle->first);
                if(owner && owner!=device_id)return finish(kmt_invalid);
                if(legacy && (kmt_monitored_fence(sync) || (!extended && sync.type==3)))return finish(kmt_invalid);
                if((hardware || (signal && !broadcast && !legacy)) && !kmt_monitored_fence(sync))return finish(kmt_invalid);
                if(!kmt_fence_access(sync,handle->first,signal?KmtNativeFence::signal:KmtNativeFence::wait))return finish(0xc0000022U);
                if(sync.type==4 && !signal)return finish(kmt_invalid);
                if(signal && sync.queue_owned && !sync.mapped_value)return finish(kmt_invalid);
                if(sync.type==3)ordinary_fence=true;
                if(kmt_monitored_fence(sync))monitored=true;
                // 舊 fence 與 monitored fence 的值共用 union，不能同時以兩種格式解讀。
                if(ordinary_fence && monitored)return finish(kmt_invalid);
                if(sync.type<=2 && std::any_of(command.targets.begin(),command.targets.end(),
                    [&](const auto& target){return target.first==handle->second;}))return finish(kmt_invalid);
                command.targets.emplace_back(handle->second,1);
            }
            if(monitored){
                if(!hardware)values=pointer(payload);
                if(!values)return finish(kmt_invalid);
                memory.check(GuestAddress{values},std::uint64_t{count}*8,Access::Read);
            }
            const auto single=ordinary_fence?memory.load(GuestAddress{payload},64):0;
            for(std::uint32_t i=0;i<count;++i){
                auto& [object,value]=command.targets[i];
                const auto& sync=gui_.kmt_sync_objects.at(object);
                if(sync.type==3)value=single;
                if(kmt_monitored_fence(sync))value=memory.load(GuestAddress{values+i*8},64);
            }
            gui_.kmt_waiters.reserve(gui_.kmt_waiters.size()+1);
            command.packet=enqueue_kmt_barrier(queues,(flags&1U)!=0,ranks);
            if(!command.packet.gate)return finish(kmt_not_supported);
            // Metal 已保證同一佇列的順序。獨立佇列的完成通知不可被前面未達到的等待擋住。
            const auto order=UINT64_C(0x8000000000000000)|gui_.next_kmt_object++;
            queue_gpu_signal(memory,command.packet.reached,order,[this](GuestMemory&){kmt_wake_waiters();},false);
            for(const auto& [object,value]:command.targets)++gui_.kmt_sync_objects.at(object).gpu_refs;
            gui_.kmt_waiters.push_back(std::move(command));
            kmt_wake_waiters();
            return finish(kmt_ok);
        }
