// 不持有登錄交易進入排程器。每個要求記錄登記當下的世代，之後可反覆用同一 handle 登記。
std::uint32_t WindowsServices::load_provider_generation(std::uint64_t& generation){
    if(!registry_file_.empty() && !runtime_.network.external_io)
        throw HostCallFault("比較模式不讀取持久 Winsock 提供者世代");
    try{
        RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
        if(transaction.error)return 10050;
        generation=socket_namespace::provider_generation(runtime_.registry);return 0;
    }catch(const std::invalid_argument&){return 10050;}
    catch(const std::bad_alloc&){return 8;}
}

std::optional<std::uint32_t> WindowsServices::invoke_provider_change(
        GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    const auto unit=x86_?4U:8U;
    const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint32_t error){
        if(error)last_error_=error;
        arg.return_to(state,error?UINT32_MAX:0);
        return std::optional<std::uint32_t>{};
    };
    auto& thread=threads_.items.at(threads_.current);
    if(thread.wait.kind==ThreadWaitKind::FileIo){
        const auto resumed=std::find_if(pending_file_io_.begin(),pending_file_io_.end(),[&](const auto& item){
            return item.kind==PendingFileIo::Kind::ProviderChange && item.blocking && item.thread==threads_.current;
        });
        if(resumed!=pending_file_io_.end() && resumed->done){
            const auto error=resumed->result.error;
            pending_file_io_.erase(resumed);thread.wait={};
            return finish(error);
        }
    }
    if(!runtime_.network.startups)return finish(10093);
    try{
        if(!arg(0))return finish(10014);
        const auto handle=memory.load(GuestAddress{arg(0)},bits);
        if(!handle){
            memory.check(GuestAddress{arg(0)},unit,Access::Write);
            if(!file_table_has_room(files_.size()))return finish(8);
            FileHandle file;
            file.key=socket_namespace::provider_change_file_key;
            file.access=0x100080;file.mode=0;file.io_signaled=false;
            file.bytes=std::make_shared<const std::vector<std::uint8_t>>();
            const auto id=runtime_.allocate_wait_handle();file.object=id;
            files_.emplace(id,std::move(file));
            try{
                runtime_.win_file_positions[id]=0;
                memory.store(GuestAddress{arg(0)},bits,id);
            }catch(...){runtime_.win_file_positions.erase(id);files_.erase(id);throw;}
            return finish(0);
        }
        const auto file=files_.find(handle);
        if(file==files_.end() || file->second.key!=socket_namespace::provider_change_file_key)return finish(6);
        if(!arg(1) && arg(2))return finish(10022);
        PendingFileIo io;
        io.kind=PendingFileIo::Kind::ProviderChange;io.thread=threads_.current;io.handle=handle;
        io.overlapped=arg(1);io.routine=arg(2);io.blocking=!io.overlapped;io.notify=!io.blocking;
        if(io.overlapped){
            memory.check(GuestAddress{io.overlapped},x86_?20:32,Access::Read);
            memory.check(GuestAddress{io.overlapped},2*unit,Access::Write);
            if(!io.routine)io.event=memory.load(GuestAddress{io.overlapped+(x86_?16:24)},bits);
            if(io.event){
                const auto event=runtime_.wait_objects.find(io.event&~UINT64_C(1));
                if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)return finish(6);
                if(!(event->second.access&2U))return finish(10013);
            }
        }
        if(const auto error=load_provider_generation(io.provider_generation))return finish(error);
        io.attempted=true;io.result.pending=true;
        pending_file_io_.push_back(io);
        if(io.overlapped){
            memory.store(GuestAddress{io.overlapped+unit},bits,0);
            memory.store(GuestAddress{io.overlapped},bits,0x103U);
            if(io.event)runtime_.wait_state(runtime_.wait_objects.at(io.event&~UINT64_C(1))).set_signal(false);
        }
        set_file_io_signaled(handle,false);
        if(io.overlapped)return finish(997);
        thread.wait={};thread.wait.kind=ThreadWaitKind::FileIo;thread.wait.handles={handle};
        thread.status=ThreadStatus::Waiting;schedule(state,memory);return {};
    }catch(const MemoryFault&){return finish(10014);}
    catch(const std::bad_alloc&){return finish(8);}
}
