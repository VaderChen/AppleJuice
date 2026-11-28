{
    namespace fb=msvcp_facet_base;
    const bool cleanup=service.family==fb::cleanup;
    const auto dll=cleanup?service.symbol:service.family;
    const unsigned ver=msvcp_detail::stream_version(dll);
    const auto* entry=fb::find(ver,service.symbol,x86_);
    if(entry || cleanup){
        if(entry){
            const auto routine=fb::routine(ver,entry->op);
            if(!routine.empty()){
                const auto base=msvcp_collate::image_address(x86_);
                state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(routine)};
                return {};
            }
        }
        auto& pending=msvcp100_->classic[msvcp_classic::row(ver)].registered_facets;
        if(cleanup){
            // 先取出本輪登錄，再執行客體解構子；解構期間新增的登錄有獨立的 onexit 回呼。
            return nested_continuation(state,memory,"locale facet cleanup",
                [this,service,items=std::exchange(pending,{})](GuestState& cpu,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                    const msvcp_streambuf::HostMemory mem{m,static_cast<std::uint8_t>(x86_?32:64)};
                    for(auto it=items.rbegin();it!=items.rend();++it){
                        if(!msvcp_streambuf::adjust_legacy_reference(mem,*it,false))continue;
                        GuestCallback cb{mem.pointer(mem.pointer(*it)),{*it,1}};
                        cb.x86_register_arguments=x86_?1:0;cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
                        (void)co_await service_callback::call_native(std::move(cb));
                    }
                    WindowsCall(cpu,m,service).return_to(cpu,0);
                    co_return std::nullopt;
                });
        }
        const auto object=entry->stat || !x86_?call(0):state.reg(Gpr::Rcx)&UINT32_MAX;
        try{
            pending.push_back(object);
            if(pending.size()==1){
                try{
                    const auto exit=legacy_crt_exit_state(state,memory,crt_time::runtime(ver));
                    if(nested_service(state,memory,"crt","_register_onexit_function",{exit.value,resolve(fb::cleanup,dll).value}))throw std::bad_alloc{};
                }catch(...){pending.pop_back();throw;}
            }
        }catch(const std::bad_alloc&){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
        call.return_to(state,0);return {};
    }
}
