if(name.ends_with("GetPresentHistory") || name.ends_with("GetPresentQueueEvent") || name.ends_with("PresentRedirected")){
    constexpr std::uint32_t invalid=0xc000000dU,removed=0xc00002b6U,no_memory=0xc0000017U;
    const unsigned unit=x86_?4U:8U;
    const auto bits=static_cast<std::uint8_t>(unit*8);
    const std::lock_guard lock(graphics_mutex());
    try{
        const auto p=arg(0);
        if(!p)return finish(invalid);
        const auto word=[&](unsigned offset){return static_cast<std::uint32_t>(memory.load(GuestAddress{p+offset},32));};
        if(name.ends_with("GetPresentQueueEvent")){
            const auto output=GuestAddress{arg(1)};
            if(!output.value || !gui_.kmt_adapters.contains(static_cast<std::uint32_t>(p)))return finish(invalid);
            memory.check(output,unit,Access::Write);
            if(runtime_.wait_objects.size()>=process_handle_limit)return finish(no_memory);
            auto& history=kmt_present_data::ensure_history(dxcore_);
            if(!history.event){
                const auto original=nested_service(state,memory,"kernel32.dll","CreateEventW",{0,1,!history.ready.empty(),0});
                if(!original)return finish(no_memory);
                struct CloseEvent {
                    WindowsServices& self;GuestState& s;GuestMemory& m;std::uint64_t handle;
                    ~CloseEvent(){(void)self.nested_service(s,m,"kernel32.dll","CloseHandle",{handle});}
                } cleanup{*this,state,memory,original};
                InheritedHandle transfer;
                if(export_transfer_handle(original,transfer))return finish(no_memory);
                history.event=runtime_.wait_objects.at(original).shared_event;
                if(!history.event)return finish(no_memory);
            }
            const auto id=runtime_.allocate_wait_handle();
            WaitObject event;
            event.kind=WaitObject::Kind::Event;
            event.manual_reset=true;
            event.maximum=1;
            event.access=0x100000U;
            event.shared_event=history.event;
            runtime_.wait_objects.emplace(id,std::move(event));
            memory.store(output,bits,id);
            return finish(0);
        }
        if(name.ends_with("GetPresentHistory")){
            if(!gui_.kmt_adapters.contains(word(0)))return finish(invalid);
            const auto capacity=word(4);
            const auto buffer=memory.load(GuestAddress{p+(x86_?12U:16U)},bits);
            if(capacity && !buffer)return finish(invalid);
            const GuestAddress written{p+8},count{p+(x86_?16U:24U)};
            memory.check(written,4,Access::Write);
            memory.check(count,4,Access::Write);
            kmt_wake_waiters();
            auto* history=kmt_present_data::history(dxcore_);
            if(!history || history->ready.empty()){
                memory.store(written,32,0);
                memory.store(count,32,0);
                return finish(0);
            }
            auto next=history->ready.begin();
            unsigned bytes=0,returned=0;
            for(;next!=history->ready.end();++next){
                const auto size=static_cast<unsigned>(next->bytes.size());
                if(size>capacity-bytes)break;
                bytes+=size;
                ++returned;
            }
            if(!returned){
                memory.store(written,32,history->ready.front().bytes.size());
                memory.store(count,32,0);
                return finish(0xc0000023U);
            }
            memory.check(GuestAddress{buffer},bytes,Access::Write);
            auto at=buffer;
            for(auto token=history->ready.begin();token!=next;++token){
                memory.write(GuestAddress{at},token->bytes);
                at+=token->bytes.size();
            }
            memory.store(written,32,bytes);
            memory.store(count,32,returned);
            history->ready.erase(history->ready.begin(),next);
            if(history->ready.empty() && history->event)history->event->set(false);
            return finish(0);
        }

        // REDIRECTED 與 PRESENT 使用同一個 1080 位元組歷程結構，位置固定於 offset 16。
        const auto device_id=word(4),source=word(1100);
        const auto device=gui_.kmt_devices.find(device_id);
        if(device==gui_.kmt_devices.end() || word(1096))return finish(invalid);
        if(device->second.gpu_failed && device->second.gpu_failed->load(std::memory_order_acquire))return finish(removed);
        auto token=read_present_history_token(memory,p+16);
        if(token.bytes.empty())return finish(invalid);
        const auto sync_handle=word(0);
        const auto target=memory.load(GuestAddress{p+8},64);
        kmt_present_data::RedirectedPresent submission;
        submission.target=target;
        if(sync_handle){
            const auto found=gui_.kmt_sync_handles.find(sync_handle);
            if(found==gui_.kmt_sync_handles.end())return finish(invalid);
            const auto& sync=gui_.kmt_sync_objects.at(found->second);
            const auto owner=sync.handle_device(sync_handle);
            if((owner && owner!=device_id) || (sync.type!=3 && !kmt_monitored_fence(sync)))return finish(invalid);
            if(!kmt_fence_access(sync,sync_handle,KmtNativeFence::wait))return finish(0xc0000022U);
            submission.fence=found->second;
        }else if(target)return finish(invalid);
        if(source){
            const auto allocation=gui_.kmt_allocations.find(source);
            if(allocation==gui_.kmt_allocations.end() || allocation->second.device!=device_id)return finish(invalid);
            submission.resource=allocation->second.resource;
            if(const auto& backing=allocation->second.backing){
                if(backing->decommitted || backing->repurposed)return finish(invalid);
                struct Pixels {
                    std::shared_ptr<const GuiState::KmtBacking> allocation;
                    std::vector<GuestMemory::PinnedSlice> pages;
                };
                auto retain=std::make_shared<Pixels>();
                retain->allocation=backing;
                if(backing->address && backing->size)
                    retain->pages=memory.pin_data_pages(GuestAddress{backing->address},backing->size,Access::Read);
                token.pixels=std::move(retain);
            }
        }else if(word(16)!=5)return finish(invalid);
        const auto size=word(1104);
        if(size>kmt_present_data::maximum_size || (size && !submission.resource))return finish(invalid);
        if(size){
            const auto pointer=memory.load(GuestAddress{p+(x86_?1108U:1112U)},bits);
            if(!pointer)return finish(invalid);
            submission.private_data.resize(size);
            memory.read(GuestAddress{pointer},submission.private_data);
            kmt_present_data::ensure(dxcore_,submission.resource);
        }
        auto& history=kmt_present_data::ensure_history(dxcore_);
        if(history.pending_count>=kmt_present_data::history_limit)return finish(no_memory);
        const auto binding=memory.load(GuestAddress{p+24},64),fence=submission.fence;
        submission.tokens.push_back(std::move(token));
        history.pending[{device_id,binding}].push_back(std::move(submission));
        ++history.pending_count;
        if(fence)++gui_.kmt_sync_objects.at(fence).gpu_refs;
        kmt_advance_present_history();
        publish_gpu_signal_count();
        return finish(0);
    }catch(const MemoryFault&){return finish(0xc0000005U);}
     catch(const std::invalid_argument&){return finish(invalid);}
     catch(const std::bad_alloc&){return finish(no_memory);}
}
