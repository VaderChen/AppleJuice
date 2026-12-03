    if(const auto* member=msvcp_legacy_locale::member(msvcp_detail::stream_version(service.family),symbol)){
        using msvcp_legacy_locale::Operation;
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0);
        const auto input=member->arguments?arg(x86_?0:1):0;
        const auto bits=static_cast<std::uint8_t>(x86_?32:64);
        const msvcp_streambuf::HostMemory mem{memory,bits};
        std::uint64_t result=self;
        switch(member->operation){
        case Operation::Name:{
            const auto copy=x86_?"??0" X64ARM_MSVC_STRING_CLASS("D") "QAE@ABV01@@Z":
                                 "??0" X64ARM_MSVC_STRING_CLASS("D") "QEAA@AEBV01@@Z";
            const auto label=mem.pointer(self)+msvcp_legacy_locale::name_offset(bits/8);
            GuestCallback cb{resolve_service(service.family,copy,true,false).value,{input,label}};
            cb.x86_register_arguments=x86_?1:0;
            start_callbacks(state,memory,{std::move(cb)},Continuation::ReturnCallback);return {};
        }
        case Operation::Adopt:
            mem.put_pointer(self,input);
            break;
        case Operation::Deferred:
            break;
        case Operation::Copy:{
            const auto imp=mem.pointer(input);
            mem.put_pointer(self,imp);
            msvcp_streambuf::adjust_legacy_reference(mem,imp,true);
            break;
        }
        case Operation::Equal:
        case Operation::NotEqual:{
            MsvcpStringMemory strings{*this,memory,state,unsigned(bits/8),1,x86_?UINT32_MAX:UINT64_MAX};
            const auto left=mem.pointer(self),right=mem.pointer(input);
            const bool same=service.family=="msvcp60.dll"?msvcp_legacy_locale::equal<true>(strings,left,right):
                                                         msvcp_legacy_locale::equal<false>(strings,left,right);
            result=member->operation==Operation::Equal?same:!same;
            break;
        }
        case Operation::Assign:
        case Operation::Destroy:{
            const bool assign=member->operation==Operation::Assign;
            return nested_continuation(state,memory,"legacy locale release",
                [service,self,input,bits,assign](GuestState& cpu,GuestMemory& memory)->service_callback::Task<std::optional<std::uint32_t>>{
                    const msvcp_streambuf::HostMemory mem{memory,bits};
                    const auto old=mem.pointer(self);
                    if(!assign || old!=mem.pointer(input)){
                        if(old && msvcp_streambuf::adjust_legacy_reference(mem,old,false)){
                            GuestCallback destroy{mem.pointer(mem.pointer(old)),{old,1}};
                            destroy.x86_register_arguments=bits==32?1:0;
                            destroy.exception_policy=GuestExceptionPolicy::NoexceptCpp;
                            (void)co_await service_callback::call_native(std::move(destroy));
                        }
                        if(assign){
                            const auto replacement=mem.pointer(input);
                            mem.put_pointer(self,replacement);
                            msvcp_streambuf::adjust_legacy_reference(mem,replacement,true);
                        }
                    }
                    WindowsCall(cpu,memory,service).return_to(cpu,assign?self:0);
                    co_return std::nullopt;
                });
        }
        }
        arg.return_to(state,result);return {};
    }
