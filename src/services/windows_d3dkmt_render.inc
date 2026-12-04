        if(name=="D3DKMTRender" || name=="NtGdiDdDDIRender"){
            const unsigned command_at=x86_?20:24,allocation_at=x86_?28:40,patch_at=x86_?36:56;
            const unsigned flags_at=x86_?44:68,broadcast_at=x86_?56:80,queued_at=x86_?316:340;
            const unsigned gpu_at=queued_at+4;
            const auto word=[&](unsigned at){return static_cast<std::uint32_t>(memory.load(GuestAddress{p+at},32));};
            const auto handle=word(0);
            auto* primary=find_kmt_render_buffers(dxcore_,handle);
            if(!primary)return finish(kmt_invalid);
            auto device=std::find_if(gui_.kmt_devices.begin(),gui_.kmt_devices.end(),[&](const auto& entry){
                return entry.second.contexts.contains(handle);
            });
            if(device==gui_.kmt_devices.end())return finish(kmt_invalid);
            auto& context=device->second.contexts.at(handle);
            const auto flags=word(flags_at);
            const auto command_offset=word(4),command_length=word(8),allocations=word(12),patches=word(16);
            auto next=primary->layout;
            if(flags&1U)if(const auto size=word(command_at+unit))next.command_bytes=size;
            if(flags&2U)if(const auto size=word(allocation_at+unit))next.allocations=size;
            if(flags&4U)if(const auto size=word(patch_at+unit))next.patches=size;
            const auto count=word(broadcast_at);
            for(const auto at:{command_at,allocation_at,patch_at})memory.check(GuestAddress{p+at},unit+4,Access::Write);
            memory.check(GuestAddress{p+queued_at},12,Access::Write);
            kmt_wake_waiters();
            const auto reply=[&](std::uint32_t status){
                const auto& layout=primary->layout;
                const auto base=context.mapping;
                std::erase_if(primary->queued,[](const auto& packet){return packet.expired();});
                memory.store(GuestAddress{p+command_at},bits,base);
                memory.store(GuestAddress{p+command_at+unit},32,layout.command_bytes);
                memory.store(GuestAddress{p+allocation_at},bits,base+layout.allocation_offset());
                memory.store(GuestAddress{p+allocation_at+unit},32,layout.allocations);
                memory.store(GuestAddress{p+patch_at},bits,base+layout.patch_offset());
                memory.store(GuestAddress{p+patch_at+unit},32,layout.patches);
                memory.store(GuestAddress{p+queued_at},32,primary->queued.size());
                memory.store(GuestAddress{p+gpu_at},64,primary->gpu_address);
                return finish(status);
            };
            auto& failure=device->second.gpu_failed;
            if(failure && failure->load(std::memory_order_acquire))return reply(0xc00002b6U);
            if((flags&~0x7fU) || count>64)return reply(kmt_invalid);
            constexpr unsigned null_rendering=8,render_km=32;
            const bool kernel_draw=(flags&render_km)!=0;
            if((flags&(16U|64U)) || memory.load(GuestAddress{p+flags_at+4},64) || word(gpu_at+8+unit) ||
               (command_length && !(flags&(null_rendering|render_km))) ||
               (kernel_draw && (!command_length || patches)))return reply(kmt_not_supported);
            const auto& layout=primary->layout;
            if(command_offset>command_length || command_length>layout.command_bytes ||
               allocations>layout.allocations || patches>layout.patches)return reply(kmt_invalid);
            const auto list=kernel_draw?memory.load(GuestAddress{p+allocation_at},bits):context.mapping+layout.allocation_offset();
            if(allocations && !list)return reply(kmt_invalid);
            if(allocations)memory.check(GuestAddress{list},std::uint64_t{allocations}*layout.allocation_stride,Access::Read);
            std::vector<std::uint32_t> handles;
            if(kernel_draw)handles.reserve(allocations);
            for(std::uint32_t i=0;i<allocations;++i){
                const auto allocation=static_cast<std::uint32_t>(memory.load(GuestAddress{list+std::uint64_t{i}*layout.allocation_stride},32));
                const auto found=gui_.kmt_allocations.find(allocation);
                if(found==gui_.kmt_allocations.end() || found->second.device!=device->first)return reply(kmt_invalid);
                if(kernel_draw)handles.push_back(allocation);
            }
            const auto patch_list=context.mapping+layout.patch_offset();
            for(std::uint32_t i=0;i<patches;++i){
                const auto index=memory.load(GuestAddress{patch_list+std::uint64_t{i}*layout.patch_stride},32);
                if(index>=allocations)return reply(kmt_invalid);
            }
            std::shared_ptr<KmtRenderKmBatch> batch;
            if(kernel_draw && !(flags&null_rendering)){
                auto commands=memory.load(GuestAddress{p+command_at},bits);
                if(!commands){
                    if(memory.load(GuestAddress{p+gpu_at},64)!=primary->gpu_address)return reply(kmt_not_supported);
                    commands=context.mapping;
                }
                if(commands>UINT64_MAX-command_length || command_length==command_offset)return reply(kmt_invalid);
                batch=std::make_shared<KmtRenderKmBatch>();
                if(const auto status=batch->capture(memory,gui_,handles,commands+command_offset,command_length-command_offset,x86_))
                    return reply(status);
            }
            const auto priority=gpu_scheduling_classes_.find(process_id());
            const auto process_class=priority==gpu_scheduling_classes_.end()?2U:priority->second;
            GuiState::KmtWaiter submission;
            submission.queues.reserve(count+1);
            std::array<KmtRenderBuffers*,65> buffers{};
            std::array<std::shared_ptr<void>,65> queues;
            std::array<int,65> ranks;
            for(unsigned i=0;i<=count;++i){
                const auto id=i?word(broadcast_at+i*4):handle;
                const auto found=device->second.contexts.find(id);
                if(found==device->second.contexts.end() ||
                   std::find(submission.queues.begin(),submission.queues.end(),id)!=submission.queues.end())
                    return reply(kmt_invalid);
                auto* target=find_kmt_render_buffers(dxcore_,id);
                if(!target)return reply(kmt_invalid);
                buffers[i]=target;
                queues[i]=found->second.native;
                ranks[i]=kmt_submission_rank(found->second.scheduling_priority,found->second.in_process_priority,process_class);
                submission.queues.push_back(id);
            }
            for(auto* buffer:std::span(buffers).first(count+1)){
                std::erase_if(buffer->queued,[](const auto& packet){return packet.expired();});
                buffer->queued.reserve(buffer->queued.size()+1);
            }
            if(!failure)failure=std::make_shared<std::atomic<bool>>(false);
            submission.gpu_failed=failure;
            if(!batch)gui_.kmt_waiters.reserve(gui_.kmt_waiters.size()+1);
            submission.packet=enqueue_kmt_barrier(std::span(queues).first(count+1),false,std::span(ranks).first(count+1));
            if(!submission.packet.gate)return reply(kmt_not_supported);
            const auto order=UINT64_C(0x8000000000000000)|gui_.next_kmt_object++;
            const auto& packet=submission.packet;
            if(batch){
                queue_gpu_signal(memory,packet.reached,order,[this,packet,batch,failure,device_id=device->first,
                                 contexts=std::move(submission.queues)](GuestMemory&){
                    const auto current=gui_.kmt_devices.find(device_id);
                    if(current==gui_.kmt_devices.end() || !std::all_of(contexts.begin(),contexts.end(),[&](auto id){
                        return current->second.contexts.contains(id);
                    }))return;
                    if(packet.failed->load(std::memory_order_acquire))failure->store(true,std::memory_order_release);
                    if(!failure->load(std::memory_order_acquire))try{batch->execute();}
                    catch(const std::exception&){failure->store(true,std::memory_order_release);}
                    // 下一筆 WDDM 命令須等 Metal 繪圖與客體記憶體回寫完成。
                    packet.gate->open();
                    kmt_wake_waiters();
                },false);
            }else queue_gpu_signal(memory,packet.reached,order,[this](GuestMemory&){kmt_wake_waiters();},false);
            for(auto* buffer:std::span(buffers).first(count+1))buffer->queued.emplace_back(packet.gate);
            if(!batch)gui_.kmt_waiters.push_back(std::move(submission));

            // 尺寸是請求值。新映射不足時仍回傳目前的三個緩衝區，剛提交的工作維持原佇列順序。
            if(next!=layout && next.bytes()<=memory.remaining_capacity())try{
                auto storage=make_kmt_fence_storage(next.bytes());
                if(storage.owner){
                    const auto mapping=map_host_memory(memory,std::move(storage.owner),storage.memory);
                    if(mapping){
                        memory.unmap(GuestAddress{context.mapping},context.mapping_size);
                        context.mapping=mapping;
                        context.mapping_size=storage.memory.size();
                        primary->layout=next;
                        primary->gpu_address=storage.gpu_address;
                    }
                }
            }catch(const std::bad_alloc&){}
            kmt_wake_waiters();
            return reply(kmt_ok);
        }
