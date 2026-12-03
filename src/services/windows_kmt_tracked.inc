    if(symbol.find("TrackedWorkload")!=symbol.npos)try{
        namespace tracked=kmt_tracked;
        const auto p=arg(0);
        if(!p)return finish(tracked::invalid);
        const auto word=[&](unsigned offset){return static_cast<std::uint32_t>(memory.load(GuestAddress{p+offset},32));};
        const auto wide=[&](unsigned offset){return memory.load(GuestAddress{p+offset},64);};
        const auto size=word(0);
        if(symbol.ends_with("CreateTrackedWorkload")){
            const unsigned base=8+pointer_size;
            if(size!=base+32)return finish(tracked::invalid);
            const auto count=word(4),type=word(base),flags=word(base+8),policy=word(base+12);
            const auto instances=word(base+16),pairs=word(base+20),resource=word(base+24);
            const auto contexts=memory.load(GuestAddress{p+8},bits);
            if(!count || count>4096 || !contexts || !instances || pairs<instances || pairs>tracked::max_pairs ||
               type>1 || (flags&~3U) || policy>2)return finish(tracked::invalid);
            memory.check(GuestAddress{p+base+28},4,Access::Write);
            memory.check(GuestAddress{contexts},count*4,Access::Read);
            tracked::Workload workload;
            for(unsigned i=0;i<count;++i){
                const auto handle=static_cast<std::uint32_t>(memory.load(GuestAddress{contexts+4*i},32));
                if(!workload.contexts.insert(handle).second)return finish(tracked::invalid);
                if(!i){
                    const auto owner=std::find_if(gui_.kmt_devices.begin(),gui_.kmt_devices.end(),
                        [&](const auto& item){return item.second.contexts.contains(handle);});
                    if(owner==gui_.kmt_devices.end())return finish(tracked::invalid);
                    workload.device=owner->first;
                }
                const auto& device=gui_.kmt_devices.at(workload.device);
                const auto context=device.contexts.find(handle);
                if(context==device.contexts.end())return finish(tracked::invalid);
                if(device.gpu_failed && device.gpu_failed->load(std::memory_order_acquire))return finish(tracked::removed);
                if(!context->second.native)return finish(tracked::unsupported);
            }
            // 宿主可取成對 GPU／CPU 時戳。沒有逐輸出的硬體 vblank 時戳或強制 GPU 電源策略。
            if(type || policy || !adapter_clock_calibration())return finish(tracked::unsupported);
            workload.model.max_instances=instances;
            workload.model.max_instance_pairs=pairs;
            if(resource){
                const auto local=gui_.kmt_resource_handles.find(resource);
                if(local==gui_.kmt_resource_handles.end() || local->second.device!=workload.device)return finish(tracked::invalid);
                const auto& object=gui_.kmt_resources.at(local->second.object);
                if(object.allocation_ids.size()!=1 || object.backings.empty())return finish(tracked::unsupported);
                const auto& storage=*object.backings.begin()->second;
                const auto bytes=16*pairs;
                if(storage.decommitted || storage.repurposed || storage.size<bytes)return finish(tracked::invalid);
                auto base_address=storage.address;
                if(storage.section){
                    const auto saved=last_error_;
                    base_address=map_file_view(memory,*storage.section,4U,0,bytes,0,true);
                    const auto error=last_error_;
                    last_error_=saved;
                    if(!base_address)return finish(error==8?tracked::no_memory:tracked::invalid);
                }
                try{workload.pages=memory.pin_data_pages(GuestAddress{base_address},bytes,Access::Read);}
                catch(...){if(storage.section)(void)unmap_file_view(memory,base_address,true);throw;}
                if(storage.section)(void)unmap_file_view(memory,base_address,true);
            }
            if(!dxcore_)dxcore_=std::make_shared<DXCoreState>();
            if(dxcore_->tracked_workloads.size()>=4096)return finish(tracked::no_memory);
            const auto handle=gui_.next_kmt_sync+=4;
            dxcore_->tracked_workloads.emplace(handle,std::move(workload));
            try{memory.store(GuestAddress{p+base+28},32,handle);}
            catch(...){dxcore_->tracked_workloads.erase(handle);throw;}
            return finish(0);
        }
        const auto destroy=symbol.ends_with("DestroyTrackedWorkload"),reset=symbol.ends_with("ResetTrackedWorkloadStatistics");
        const auto index=symbol.ends_with("GetAvailableTrackedWorkloadIndex"),update=symbol.ends_with("UpdateTrackedWorkload");
        if(size!=(destroy || reset?8U:index?536U:update?600U:592U) || !dxcore_)return finish(tracked::invalid);
        const auto item=dxcore_->tracked_workloads.find(word(4));
        if(item==dxcore_->tracked_workloads.end())return finish(tracked::invalid);
        if(destroy){dxcore_->tracked_workloads.erase(item);return finish(0);}
        auto& workload=item->second;
        const auto& device=gui_.kmt_devices.at(workload.device);
        if(device.gpu_failed && device.gpu_failed->load(std::memory_order_acquire))return finish(tracked::removed);
        if(reset){workload.model.stats={};return finish(0);}
        const unsigned output=update?592U:528U;
        memory.check(GuestAddress{p+output},update?4U:index?8U:60U,Access::Write);
        const auto completed=wide(update?48:8);
        auto model=workload.model;
        bool read_array=false;
        tracked::Timestamps ticks{};
        const auto retire=[&]()->std::uint32_t{
            if(std::none_of(model.pending.begin(),model.pending.end(),
                            [&](const auto& pair){return pair.fence<=completed;}))return 0;
            if(!read_array){
                const auto bytes=model.max_instance_pairs*16;
                std::span buffer{reinterpret_cast<std::uint8_t*>(ticks.data()),bytes};
                if(workload.pages.empty())memory.read(GuestAddress{p+(update?80U:16U)},buffer);
                else if(!read_kmt_pinned_bytes(workload.pages,buffer))return tracked::fault;
                read_array=true;
            }
            return model.retire(completed,ticks);
        };
        if(const auto status=retire())return finish(status);
        if(update){
            const tracked::Pair pair{word(16),word(20),word(24)!=0,word(28)!=0,wide(32),wide(40),wide(8),wide(56),wide(64),wide(72)};
            if(const auto status=model.submit(pair))return finish(status);
            if(const auto status=retire())return finish(status);
        }else if(index){
            const auto slot=model.reserve_slot();
            if(!slot)return finish(tracked::busy);
            memory.store(GuestAddress{p+528},32,*slot);
        }else{
            const auto& stats=model.stats;
            const auto put=[&](unsigned offset,auto value){memory.store(GuestAddress{p+offset},64,static_cast<std::uint64_t>(value));};
            put(536,stats.count?static_cast<std::int64_t>(stats.sum/stats.count):0);
            put(544,stats.minimum);put(552,stats.maximum);put(560,stats.variance());
            put(568,stats.count);put(576,stats.missed);
            memory.store(GuestAddress{p+584},32,(!stats.count?2U:0U)|(stats.saturated?1U:0U));
        }
        memory.store(GuestAddress{p+(index?532U:output)},32,read_array && workload.pages.empty());
        workload.model=std::move(model);
        return finish(0);
    }catch(const MemoryFault&){return finish(kmt_tracked::fault);}
     catch(const std::bad_alloc&){return finish(kmt_tracked::no_memory);}
