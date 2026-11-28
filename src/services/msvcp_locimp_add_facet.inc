    if(const auto* attachment=msvcp_locimp::attachment(abi_version,symbol)){
        const bool thiscall=x86_ && attachment->member;
        const auto imp=thiscall?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0);
        const auto facet=arg(thiscall?0:1),index=arg(thiscall?1:2);
        const auto lock=resolve("crt","_lock_locales").value,unlock=resolve("crt","_unlock_locales").value;
        const unsigned width=x86_?4U:8U;
        return nested_continuation(state,memory,"locale attach facet",
            [this,service,imp,facet,index,lock,unlock,width,abi_version](GuestState& cpu,GuestMemory& guest)
            ->service_callback::Task<std::optional<std::uint32_t>>{
                const msvcp_streambuf::HostMemory mem{guest,static_cast<std::uint8_t>(8*width)};
                const auto virtual_member=[&](std::uint64_t self,unsigned slot,bool deleting=false){
                    GuestCallback cb{mem.pointer(mem.pointer(self)+slot*width),{self}};
                    cb.x86_register_arguments=width==4?1:0;
                    cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
                    if(deleting)cb.arguments.push_back(1);
                    return service_callback::call_native(std::move(cb));
                };
                (void)co_await service_callback::call_value(lock,{});
                bool allocation_failed=false;
                std::exception_ptr fault;
                try{
                    const auto vec=imp+2*width;
                    const auto count_at=vec+width;
                    const auto count=mem.pointer(count_at);
                    if(index>=count){
                        guest.check(GuestAddress{vec},2*width,Access::Write);
                        const auto maximum=width==4?std::uint64_t{UINT32_MAX}:UINT64_MAX;
                        if(index>=maximum/width)throw std::bad_alloc{};
                        const auto capacity=std::max<std::uint64_t>(40,index+1);
                        const auto array=mem.pointer(vec);
                        if(count)guest.check(GuestAddress{array},static_cast<std::size_t>(count*width),Access::Read);
                        // classic 的初始陣列位於 CRT 常駐區。成長後只有先前由客體 heap 配置的陣列需要釋放。
                        const auto resized=allocate_heap(guest,capacity*width);
                        if(!resized)throw std::bad_alloc{};
                        try{
                            if(count)guest.move(GuestAddress{resized},GuestAddress{array},static_cast<std::size_t>(count*width));
                        }catch(...){(void)free_heap(guest,resized,cpu);throw;}
                        mem.put_pointer(vec,resized);
                        mem.put_pointer(count_at,capacity);
                        if(array && allocations_.contains(array))(void)free_heap(guest,array,cpu);
                    }
                    // VC11 起保留與釋放參考均可被覆寫；舊版 facet 直接更新 size_t 計數。
                    if(abi_version>=110)(void)co_await virtual_member(facet,1);
                    else (void)msvcp_streambuf::adjust_legacy_reference(mem,facet,true);
                    const auto old=mem.pointer(mem.pointer(vec)+index*width);
                    if(old){
                        std::uint64_t retired=0;
                        if(abi_version>=110)retired=co_await virtual_member(old,2);
                        else if(msvcp_streambuf::adjust_legacy_reference(mem,old,false))retired=old;
                        if(retired)(void)co_await virtual_member(retired,0,true);
                    }
                    // 解構子可重入並擴充陣列，交回控制後才取最後的欄位位址。
                    mem.put_pointer(mem.pointer(vec)+index*width,facet);
                }catch(const std::bad_alloc&){allocation_failed=true;}
                catch(...){fault=std::current_exception();}
                (void)co_await service_callback::call_value(unlock,{});
                if(fault)std::rethrow_exception(fault);
                if(allocation_failed)throw_msvc_exception(cpu,guest,service,MsvcExceptionKind::BadAlloc);
                else WindowsCall(cpu,guest,service).return_to(cpu,0);
                co_return std::nullopt;
            });
    }
