        constexpr std::uint32_t invalid=0xc000000dU,short_buffer=0xc0000023U;
        constexpr std::uint32_t process_query_information=0x400U;
        const auto finish=[&](std::uint32_t status){call.return_to(state,status);return std::optional<std::uint32_t>{};};
        const auto request=call(0);
        const bool handles_requested=symbol=="D3DKMTGetProcessList";
        const unsigned unit=x86_?4U:8U;
        const auto pointer_bits=static_cast<std::uint8_t>(unit*8);
        const std::uint8_t count_bits=handles_requested?32U:pointer_bits;
        const GuestAddress count{request+(handles_requested?12U:8U+unit)};
        struct PreserveLastError {
            std::uint32_t& error;
            std::uint32_t saved;
            ~PreserveLastError(){error=saved;}
        } last_error{last_error_,last_error_};
        try{
            if(!request || memory.load(GuestAddress{request},64)!=display_identity::adapter_luid)return finish(invalid);
            if(handles_requested && memory.load(GuestAddress{request+8},32)!=process_query_information)return finish(invalid);
            const auto output=memory.load(GuestAddress{request+(handles_requested?16U:8U)},pointer_bits);
            const auto capacity=memory.load(count,count_bits);
            if(!handles_requested && capacity>0x3fffffffU)return finish(invalid);
            memory.check(count,count_bits/8,Access::Write);

            std::vector<std::uint32_t> pids;
            if(const auto error=session_process_ids(pids))return finish(error==8?0xc0000017U:0xc0000022U);
            std::vector<ProcessIdentity> active;
            active.reserve(pids.size());
            for(const auto pid:pids){
                if(pid==process_id()){
                    const std::lock_guard lock(graphics_mutex());
                    if(!gui_.kmt_devices.empty())active.push_back({pid,process_identity_birth()});
                    continue;
                }
#if !defined(_WIN32)
                const auto record=ProcessRecord::open(mapping_session(),pid,false);
                if(record && std::atomic_ref(record->data->kmt_adapter_active).load(std::memory_order_acquire) && record->alive())
                    active.push_back({pid,record->data->birth});
#endif
            }
            if(!output || capacity<active.size()){
                memory.store(count,count_bits,active.size());
                return finish(short_buffer);
            }
            const unsigned stride=handles_requested?unit:4U;
            if(!active.empty())memory.check(GuestAddress{output},active.size()*stride,Access::Write);
            if(!handles_requested){
                for(std::size_t i=0;i<active.size();++i)memory.store(GuestAddress{output+i*4},32,active[i].pid);
                memory.store(count,count_bits,active.size());
                return finish(0);
            }

            std::vector<std::uint64_t> handles;
            handles.reserve(active.size());
            const auto close=[&](std::uint64_t handle){
                (void)close_process(handle);
                runtime_.handle_flags.erase(handle);
            };
            try{
                for(const auto identity:active){
                    // OpenProcess 使用客體程序的安全描述元。確認 handle 仍指向快照中的出生身分。
                    const auto handle=nested_service(state,memory,"kernel32.dll","OpenProcess",{process_query_information,0,identity.pid});
                    if(!handle)continue;
#if !defined(_WIN32)
                    if(identity.pid!=process_id()){
                        const auto entry=processes_->handles.find(handle);
                        if(entry==processes_->handles.end() || !entry->second.record ||
                           entry->second.record->data->birth!=identity.birth || !entry->second.record->alive()){
                            close(handle);
                            continue;
                        }
                    }
#endif
                    handles.push_back(handle);
                }
                for(std::size_t i=0;i<handles.size();++i)memory.store(GuestAddress{output+i*unit},pointer_bits,handles[i]);
                memory.store(count,count_bits,handles.size());
            }catch(...){
                for(const auto handle:handles)close(handle);
                throw;
            }
            return finish(0);
        }catch(const MemoryFault&){return finish(0xc0000005U);}
         catch(const std::bad_alloc&){return finish(0xc0000017U);}
