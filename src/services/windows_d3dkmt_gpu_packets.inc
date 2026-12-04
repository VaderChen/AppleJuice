        const bool legacy_wait=name=="D3DKMTWaitForSynchronizationObject" || name=="D3DKMTWaitForSynchronizationObject2";
        const bool legacy_signal=name=="D3DKMTSignalSynchronizationObject" || name=="D3DKMTSignalSynchronizationObject2";
        const bool legacy=legacy_wait || legacy_signal;
        const bool submit_hw=name.ends_with("SubmitCommandToHwQueue");
        const bool submit=submit_hw || name.ends_with("SubmitCommand");
        if(submit || legacy || name=="D3DKMTWaitForSynchronizationObjectFromGpu" || name=="D3DKMTSignalSynchronizationObjectFromGpu" ||
           name=="D3DKMTSignalSynchronizationObjectFromGpu2" || name=="D3DKMTSubmitWaitForSyncObjectsToHwQueue" ||
           name=="D3DKMTSubmitSignalSyncObjectsToHwQueue"){
            const bool hardware=name.ends_with("HwQueue"),broadcast=name.ends_with("Gpu2");
            const bool extended=legacy && name.ends_with('2');
            const bool signal=submit_hw || legacy_signal || name=="D3DKMTSignalSynchronizationObjectFromGpu" || broadcast ||
                              name=="D3DKMTSubmitSignalSyncObjectsToHwQueue";
            const auto word=[&](std::uint64_t address){return static_cast<std::uint32_t>(memory.load(GuestAddress{address},32));};
            const auto pointer=[&](std::uint64_t address){return memory.load(GuestAddress{address},bits);};
            std::uint64_t objects{},values{},context_list{},payload{},progress_value{};
            std::uint32_t count{},flags{},queue_count=1;
            if(submit){
                const auto command=memory.load(GuestAddress{p+(submit_hw?16U:0U)},64);
                const auto length=word(p+(submit_hw?24U:8U));
                if(length && (!command || command>UINT64_MAX-(length-1U)))return finish(kmt_invalid);
                if(submit_hw){
                    context_list=p;
                    progress_value=memory.load(GuestAddress{p+8},64);
                    const auto driver_bytes=word(p+28),primaries=word(p+32+unit);
                    if((driver_bytes && !pointer(p+32)) || primaries>16 ||
                       (primaries && !pointer(p+(x86_?40U:48U))))return finish(kmt_invalid);
                    if(length || driver_bytes || primaries)return finish(kmt_not_supported);
                }else{
                    constexpr unsigned null_rendering=1,redirected=2,no_kmd_access=4;
                    const auto submission_flags=word(p+12);
                    if(submission_flags&~(null_rendering|redirected|no_kmd_access))return finish(kmt_invalid);
                    queue_count=word(p+24);
                    context_list=p+28; // 固定 64 個 D3DKMT_HANDLE，接著才是按客體指標大小對齊的欄位。
                    const unsigned private_at=x86_?284:288;
                    const auto driver_bytes=word(p+private_at+unit),primaries=word(p+private_at+unit+4);
                    if(!queue_count || queue_count>64 || primaries>16 || (driver_bytes && !pointer(p+private_at)))return finish(kmt_invalid);
                    if((length && !(submission_flags&null_rendering)) || (submission_flags&redirected) ||
                       memory.load(GuestAddress{p+16},64) || driver_bytes || primaries || word(p+private_at+unit+72))
                        return finish(kmt_not_supported);
                }
                // 空提交與 NullRendering 不讀取 DMA 內容，仍在各 Metal 佇列上排入完成界線。
            }else if(legacy){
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
               (!submit && (cpu_event?(count || (flags&4U)):(!count || count>4096 || !objects))))return finish(kmt_invalid);
            if(count)memory.check(GuestAddress{objects},std::uint64_t{count}*4,Access::Read);
            memory.check(GuestAddress{context_list},legacy?4:std::uint64_t{queue_count}*4,Access::Read);
            GuiState::KmtWaiter command;command.signal=signal;command.rewind=(flags&4U)!=0;
            std::vector<std::shared_ptr<void>> queues;queues.reserve(queue_count);command.queues.reserve(queue_count);
            std::vector<int> ranks;ranks.reserve(queue_count);
            const auto process_priority=gpu_scheduling_classes_.find(process_id());
            const auto process_class=process_priority==gpu_scheduling_classes_.end()?2U:process_priority->second;
            std::uint32_t device_id=0,progress_handle=0;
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
                            if(submit_hw)progress_handle=found->second.progress;
                        }else{
                            if(context_handle!=endpoint || context.hardware)continue;
                            if(submit && context.mapping)continue; // 有傳統修補清單的 context 使用 Render。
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
            if(submit_hw){
                const auto fence=gui_.kmt_sync_handles.find(progress_handle);
                if(fence==gui_.kmt_sync_handles.end())return finish(kmt_invalid);
                command.targets.emplace_back(fence->second,progress_value);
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
            command.targets.reserve(command.targets.size()+count);
            std::vector<KmtFenceLogPoint> log_points;
            if(hardware && std::any_of(queues.begin(),queues.end(),kmt_fence_log_enabled))log_points.resize(count);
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
                if(!log_points.empty() && native_fence(sync))log_points[i].handle=handle->first;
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
                if(!log_points.empty())log_points[i].value=value;
            }
            std::erase_if(log_points,[](const auto& point){return !point.handle;});
            gui_.kmt_waiters.reserve(gui_.kmt_waiters.size()+1);
            command.packet=enqueue_kmt_fence_barrier(queues,(flags&1U)!=0,ranks,signal,log_points);
            if(!command.packet.gate)return finish(kmt_not_supported);
            // Metal 已保證同一佇列的順序。獨立佇列的完成通知不可被前面未達到的等待擋住。
            const auto order=UINT64_C(0x8000000000000000)|gui_.next_kmt_object++;
            queue_gpu_signal(memory,command.packet.reached,order,[this](GuestMemory&){kmt_wake_waiters();},false);
            for(const auto& [object,value]:command.targets)++gui_.kmt_sync_objects.at(object).gpu_refs;
            gui_.kmt_waiters.push_back(std::move(command));
            kmt_wake_waiters();
            return finish(kmt_ok);
        }
