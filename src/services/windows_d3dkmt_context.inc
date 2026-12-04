        const auto close_hw_queue=[&](const GuiState::KmtHardwareQueue& queue){
            memory.unmap(GuestAddress{queue.mapping},GuestMemory::guest_page_size);
            const auto fence=gui_.kmt_sync_handles.find(queue.progress);
            auto& sync=gui_.kmt_sync_objects.at(fence->second);
            sync.closed=true;
            if(!sync.gpu_refs)gui_.kmt_sync_objects.erase(fence->second);
            gui_.kmt_sync_handles.erase(fence);
        };
        const auto close_context=[&](std::uint32_t handle,const GuiState::KmtContext& context){
            release_kmt_context_workloads(dxcore_,handle);
            forget_kmt_render_buffers(dxcore_,handle);
            for(const auto& [id,queue]:context.queues){kmt_cancel_queue(id);close_hw_queue(queue);}
            if(!context.queues.empty())kmt_wake_waiters();
            if(context.mapping)memory.unmap(GuestAddress{context.mapping},context.mapping_size);
        };
        if(name.ends_with("SchedulingPriority"))try{
            const auto handle=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            const bool local=name.find("InProcess")!=name.npos;
            for(auto& [device_id,device]:gui_.kmt_devices){
                const auto found=device.contexts.find(handle);
                if(found==device.contexts.end())continue;
                auto& context=found->second;
                if(name.starts_with("D3DKMTGet")){
                    const auto value=local?static_cast<int>(context.in_process_priority):context.scheduling_priority;
                    memory.store(GuestAddress{p+4},32,static_cast<std::uint32_t>(value));
                }else{
                    const auto value=static_cast<std::int32_t>(memory.load(GuestAddress{p+4},32));
                    if(local){
                        if(value!=0 && value!=1)return finish(kmt_invalid);
                        context.in_process_priority=value!=0;
                    }else{
                        if(!valid_kmt_priority(value))return finish(kmt_invalid);
                        if(value>=kmt_absolute_priority+16){
                            initialize_tokens();
                            if(!runtime_.token_objects.at(effective_token_id()).has_privilege(14,true))
                                return finish(0xc0000061U);
                        }
                        context.scheduling_priority=value;
                    }
                }
                return finish(kmt_ok);
            }
            return finish(kmt_invalid);
        }catch(const MemoryFault&){return finish(0xc0000005U);}
        if(name=="D3DKMTCreateHwQueue" || name=="D3DKMTDestroyHwQueue")try{
            const auto id=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            const bool create=name=="D3DKMTCreateHwQueue";
            for(auto& [device_id,device]:gui_.kmt_devices){
                if(!create){
                    for(auto& [context_id,context]:device.contexts){
                        const auto queue=context.queues.find(id);
                        if(queue==context.queues.end())continue;
                        kmt_cancel_queue(id);close_hw_queue(queue->second);
                        context.queues.erase(queue);
                        kmt_wake_waiters();
                        return finish(kmt_ok);
                    }
                    continue;
                }
                const auto context=device.contexts.find(id);
                if(context==device.contexts.end())continue;
                if(!context->second.hardware)return finish(kmt_invalid);
                const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{p+4},32));
                if(flags&~0x7fU)return finish(kmt_invalid);
                // 本配接器不公布停用 GPU 逾時、直接使用者模式提交及原生測試佇列能力。
                if(flags&0x71U)return finish(kmt_not_supported);
                const unsigned pointer_offset=x86_?12U:16U, output=pointer_offset+unit;
                const unsigned gpu_offset=x86_?32U:40U;
                const auto bytes=memory.load(GuestAddress{p+8},32);
                const auto data=memory.load(GuestAddress{p+pointer_offset},bits);
                if(bytes){
                    if(!data)return finish(kmt_invalid);
                    memory.check(GuestAddress{data},bytes,Access::Read);
                    memory.check(GuestAddress{data},bytes,Access::Write);
                }
                memory.check(GuestAddress{p+output},gpu_offset+8-output,Access::Write);
                auto& queues=context->second.queues;
                if(queues.size()>=4096 || gui_.kmt_sync_handles.size()>=4096)return finish(kmt_no_memory);
                auto native=make_kmt_command_context(GuestMemory::guest_page_size);
                if(!native.owner)return finish(kmt_not_supported);
                auto* word=std::construct_at(reinterpret_cast<std::uint64_t*>(native.memory.data()),0);
                const auto mapping=map_host_memory(memory,native.owner,native.memory);
                if(!mapping)return finish(kmt_no_memory);
                const auto queue=new_handle(),progress=new_handle();
                const auto object=gui_.next_kmt_object++;
                try{
                    memory.protect(GuestAddress{mapping},native.memory.size(),permission(Access::Read));
                    GuiState::KmtSync sync;sync.type=5;sync.device=device_id;sync.cpu_address=mapping;sync.queue_owned=true;
                    sync.backing=native.owner;sync.gpu_address=native.gpu_address;
                    sync.mapped_value=word;
                    gui_.kmt_sync_objects.emplace(object,sync);
                    gui_.kmt_sync_handles.emplace(progress,object);
                    queues.emplace(queue,GuiState::KmtHardwareQueue{std::move(native.owner),mapping,progress,flags});
                    memory.store(GuestAddress{p+output},32,queue);
                    memory.store(GuestAddress{p+output+4},32,progress);
                    memory.store(GuestAddress{p+output+8},bits,mapping);
                    memory.store(GuestAddress{p+gpu_offset},64,native.gpu_address);
                }catch(...){
                    queues.erase(queue);gui_.kmt_sync_handles.erase(progress);gui_.kmt_sync_objects.erase(object);
                    memory.unmap(GuestAddress{mapping},GuestMemory::guest_page_size);
                    throw;
                }
                return finish(kmt_ok);
            }
            return finish(kmt_invalid);
        }catch(const MemoryFault&){return finish(0xc0000005U);}
         catch(const std::bad_alloc&){return finish(kmt_no_memory);}
        if(name=="D3DKMTCreateContext" || name=="D3DKMTCreateContextVirtual" || name=="D3DKMTCreateHwContext"){
            const bool hardware=name=="D3DKMTCreateHwContext",legacy=name=="D3DKMTCreateContext";
            const auto word=[&](unsigned offset){return static_cast<std::uint32_t>(memory.load(GuestAddress{p+offset},32));};
            const unsigned handle_offset=hardware?(x86_?24:32):24+unit;
            const unsigned gpu_offset=x86_?56:88;
            try{
                const auto device=gui_.kmt_devices.find(word(0));
                const auto flags=word(12);
                // 此配接器公布一個節點與一個引擎。接受預設 affinity 及該引擎的 bit。
                if(device==gui_.kmt_devices.end() || word(4)!=0 || word(8)>1 ||
                   (hardware?flags!=0:(flags&~0x7fU)!=0))return finish(kmt_invalid);
                const auto private_size=word(hardware?16:16+unit);
                const auto private_data=memory.load(GuestAddress{p+(hardware?(x86_?20:24):16)},bits);
                if(private_size){
                    if(!private_data)return finish(kmt_invalid);
                    memory.check(GuestAddress{private_data},private_size,Access::Read);
                    if(hardware)memory.check(GuestAddress{private_data},private_size,Access::Write);
                }
                memory.check(GuestAddress{p+handle_offset},legacy?gpu_offset+8-handle_offset:4,Access::Write);
                auto& contexts=device->second.contexts;
                if(contexts.size()>=4096)return finish(kmt_no_memory);
                // 一次映射命令、配置表與修補表。後兩者的欄位回傳元素數，前者回傳位元組數。
                const KmtRenderLayout layout;
                const bool needs_buffers=legacy && !(flags&8u);
                auto native=make_kmt_command_context(0);
                if(!native.owner)return finish(kmt_not_supported);
                const auto handle=new_handle();
                auto [it,inserted]=contexts.try_emplace(handle);
                if(!inserted)return finish(kmt_no_memory);
                auto& context=it->second;
                context.hardware=hardware;
                context.native=std::move(native.owner);
                try{
                    std::uint64_t gpu_address=0;
                    if(needs_buffers){
                        // 緩衝區可更換，Metal 佇列及其既有同步工作保留。
                        auto buffers=make_kmt_fence_storage(layout.bytes());
                        if(!buffers.owner){contexts.erase(it);return finish(kmt_not_supported);}
                        context.mapping=map_host_memory(memory,std::move(buffers.owner),buffers.memory);
                        if(!context.mapping){contexts.erase(it);return finish(kmt_no_memory);}
                        context.mapping_size=buffers.memory.size();
                        gpu_address=buffers.gpu_address;
                        remember_kmt_render_buffers(dxcore_,handle,gpu_address);
                    }
                    if(legacy){
                        const auto base=context.mapping;
                        const unsigned command_offset=x86_?32:40,allocation_slot=x86_?40:56,patch_slot=x86_?48:72;
                        memory.store(GuestAddress{p+command_offset},bits,base);
                        memory.store(GuestAddress{p+command_offset+unit},32,base?layout.command_bytes:0);
                        memory.store(GuestAddress{p+allocation_slot},bits,base?base+layout.allocation_offset():0);
                        memory.store(GuestAddress{p+allocation_slot+unit},32,base?layout.allocations:0);
                        memory.store(GuestAddress{p+patch_slot},bits,base?base+layout.patch_offset():0);
                        memory.store(GuestAddress{p+patch_slot+unit},32,base?layout.patches:0);
                        memory.store(GuestAddress{p+gpu_offset},64,gpu_address);
                    }
                    memory.store(GuestAddress{p+handle_offset},32,handle);
                }catch(...){
                    close_context(handle,context);
                    contexts.erase(it);
                    throw;
                }
                return finish(kmt_ok);
            }catch(const MemoryFault&){return finish(0xc0000005U);}
             catch(const std::bad_alloc&){return finish(kmt_no_memory);}
        }
        if(name=="D3DKMTDestroyContext" || name=="D3DKMTDestroyHwContext"){
            try{
                const auto handle=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
                for(auto& [device_id,device]:gui_.kmt_devices){
                    const auto found=device.contexts.find(handle);
                    if(found==device.contexts.end())continue;
                    if(found->second.hardware!=(name=="D3DKMTDestroyHwContext"))return finish(kmt_invalid);
                    kmt_cancel_queue(handle);
                    close_context(handle,found->second);
                    device.contexts.erase(found);
                    return finish(kmt_ok);
                }
                return finish(kmt_invalid);
            }catch(const MemoryFault&){return finish(0xc0000005U);}
        }
