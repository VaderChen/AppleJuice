OpenGlSyncResult MetalGl::GlSync::status()const{
    const bool signaled=event.signaledValue>=1;
    if(completion->load(std::memory_order_acquire) && completion->result==OpenGlSyncResult::WaitFailed)
        return OpenGlSyncResult::WaitFailed;
    return signaled?OpenGlSyncResult::AlreadySignaled:OpenGlSyncResult::TimeoutExpired;
}

std::uint64_t MetalGl::gl_sync(GlOperation op,std::span<const std::uint64_t> args,std::span<std::uint8_t> output){
    constexpr unsigned gpu_commands_complete=0x9117;
    const auto fail=[&](unsigned code){error(code);return 0U;};
    if(op==GlOperation::FenceSync){
        if(static_cast<std::uint32_t>(args[0])!=gpu_commands_complete)return fail(0x500);
        if(static_cast<std::uint32_t>(args[1]))return fail(0x501);
        // 名稱是客體可攜的 opaque handle，範圍同時適用於 x86 和 x64。
        static std::atomic<std::uint64_t> next_name{1};
        const auto name=next_name.fetch_add(1,std::memory_order_relaxed);
        if(name>UINT32_MAX)return fail(0x505);
        auto sync=std::make_shared<GlSync>();
        sync->event=[device_ newSharedEvent];
        if(!sync->event)return fail(0x505);
        materialize_clears();
        end_open_render("gl_fence_sync");
        ensure_commands(true);
        gl_syncs_.emplace(name,sync);
        [commands_ encodeSignalEvent:sync->event value:1];
        [commands_ addCompletedHandler:^(id<MTLCommandBuffer> command){
            auto& outcome=*sync->completion;
            const bool failed=command.status==MTLCommandBufferStatusError;
            outcome.result=failed?OpenGlSyncResult::WaitFailed:OpenGlSyncResult::ConditionSatisfied;
            outcome.completed_ns=gl_sync_now_ns();
            outcome.store(true,std::memory_order_release);
            // GPU 執行失敗也釋放在途的 server wait，客體 client wait 仍可取得失敗狀態。
            if(failed)sync->event.signaledValue=1;
            if(auto wake=std::atomic_load_explicit(&sync->wake,std::memory_order_acquire))wake->notify();
        }];
        try{
            // 共用 context 用同一個佇列，先提交發出訊號的批次，後續跨 context 等待才不會堵住訊號。
            flush(false,"gl_fence_sync");
        }catch(...){
            gl_syncs_.erase(name);
            throw;
        }
        return name;
    }

    const auto name=args[0];
    const auto entry=gl_syncs_.find(name);
    if(op==GlOperation::IsSync)return entry!=gl_syncs_.end();
    if(op==GlOperation::DeleteSync){
        if(entry!=gl_syncs_.end())gl_syncs_.erase(entry);
        else if(name)return fail(0x501);
        return 0;
    }
    if(entry==gl_syncs_.end())return fail(0x501);
    const auto& sync=entry->second;
    if(op==GlOperation::WaitSync){
        if(static_cast<std::uint32_t>(args[1]) || args[2]!=UINT64_MAX)return fail(0x501);
        const auto status=sync->status();
        if(status==OpenGlSyncResult::WaitFailed)return fail(0x502);
        if(status==OpenGlSyncResult::TimeoutExpired){
            materialize_clears();
            end_open_render("gl_wait_sync");
            ensure_commands(true);
            [commands_ encodeWaitForEvent:sync->event value:1];
        }
        return 0;
    }
    if(op==GlOperation::GetSynciv){
        const auto count=static_cast<std::int32_t>(args[2]);
        if(count<0)return fail(0x501);
        std::uint32_t value{};
        switch(static_cast<std::uint32_t>(args[1])){
        case 0x9112:value=0x9116;break; // GL_OBJECT_TYPE
        case 0x9113:value=gpu_commands_complete;break;
        case 0x9114:value=sync->status()==OpenGlSyncResult::AlreadySignaled?0x9119:0x9118;break;
        case 0x9115:value=0;break;
        default:return fail(0x500);
        }
        if(count)std::memcpy(output.data(),&value,sizeof(value));
        return 1;
    }
    return 0;
}

OpenGlClientWait MetalGl::client_wait_sync(std::uint64_t name,std::uint32_t flags,std::uint64_t timeout,
                                          std::shared_ptr<SharedWake> wake){@autoreleasepool{
    const auto entry=gl_syncs_.find(name);
    if(begun_){error(0x502);return {};}
    if(entry==gl_syncs_.end() || (flags&~1U)){error(0x501);return {};}
    const auto sync=entry->second;
    const auto status=sync->status();
    if(status==OpenGlSyncResult::WaitFailed){error(0x502);return {};}
    if(status==OpenGlSyncResult::AlreadySignaled)return {status,{}};
    if(flags&1U)flush(false,"gl_client_wait_sync");
    if(!timeout)return {OpenGlSyncResult::TimeoutExpired,{}};
    if(wake)std::atomic_store_explicit(&sync->wake,std::move(wake),std::memory_order_release);
    return {OpenGlSyncResult::TimeoutExpired,sync->completion};
}}
