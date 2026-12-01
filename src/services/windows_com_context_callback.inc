// IContextCallback 的第二個介面共用 IObjContext 的識別與引用。跨 STA 沿用 COM 信箱；
// 接收端在真正開始執行前再次確認公寓，並在巢狀回呼結束時還原原內容。
return service_callback::invoke<std::optional<std::uint32_t>>(
    this,threads_.current,state,memory,"IContextCallback",
    [this](GuestState& cpu,GuestMemory& mem,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){
        start_callbacks(cpu,mem,{{target,std::move(args)}},Continuation::NestedResult,id);
    },
    [this,service](GuestState& cpu,GuestMemory& mem)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(cpu,mem,service);
        const auto finish=[&](std::uint32_t result){call.return_to(cpu,result);return std::optional<std::uint32_t>{};};
        constexpr std::uint32_t disconnected=0x80010108U;
        auto& bridge=runtime_.com_contexts;
        try{
            ComContextOperation op;
            op.kind=ComContextOperationKind::Invoke;
            const bool receiving=service.symbol=="Enter";
            if(receiving){
                const auto parent=bridge.operations.find(call(0));
                if(parent==bridge.operations.end() || parent->second.kind!=op.kind ||
                   parent->second.callback.executing_thread)co_return finish(disconnected);
                op.context=parent->second.context;
                op.callback=parent->second.callback;
            }else{
                const unsigned unit=x86_?4:8;
                if(!call(1) || !call(2) || !call(3) || call(5) || static_cast<std::int32_t>(call(4))<3)
                    co_return finish(context_invalid);
                WindowsGuid iid{};
                mem.read(GuestAddress{call(3)},iid);
                if(iid==context_iid(0))co_return finish(context_invalid);
                if(!handles(GuestAddress{call(1)}))mem.check(GuestAddress{call(1)},1,Access::Execute);
                mem.check(GuestAddress{call(2)},8+unit,Access::Read);
                op.context=call(0)-unit;
                op.callback.address=call(1);
                op.callback.data=call(2);
            }
            const auto* context=bridge.contexts.find(op.context);
            if(!context || !context->active)co_return finish(disconnected);
            const auto current=threads_.current;
            const auto apartment=com_apartment(current);
            if(!apartment && !mta_alive())co_return finish(0x800401f0U);
            auto receiver=current;
            if(context->owner && context->owner!=neutral_context_owner)receiver=context->owner;
            else if(!context->owner && apartment && *apartment!=0){
                const auto mta=com_agile_owner(op.context,0);
                if(mta)receiver=mta;
            }
            if(receiving && receiver!=current)co_return finish(disconnected);
            const bool local=receiver==current;
            if(local)op.callback.executing_thread=current;
            const auto token=begin_context_operation(op);
            struct Scope {
                WindowsServices& self;GuestState& cpu;GuestMemory& mem;std::uint64_t token;
                ~Scope(){if(token)self.discard_com_context(cpu,mem,token);}
            } scope{*this,cpu,mem,token};
            const auto status=local?
                co_await service_callback::call(op.callback.address,{op.callback.data}):
                co_await service_callback::call(resolve("internal-com-proxy","CallAt").value,
                    {receiver,resolve("internal-com-context-callback","Enter").value,token});
            bridge.operations.erase(token);
            scope.token=0;
            for(auto release:release_com_context(cpu,mem,op.context))
                (void)co_await service_callback::call(release.target,std::move(release.arguments));
            co_return finish(status);
        }catch(const MemoryFault&){co_return finish(context_pointer_error);}
        catch(const std::bad_alloc&){co_return finish(context_no_memory);}
    });
