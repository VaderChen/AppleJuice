// 由 EVR 的 D3D9 配置器取得客體提供的裝置。整批樣本備妥後才發布，失敗時舊池仍可用。
if(service.symbol=="SA_SetDirectXManager" || service.symbol=="SA_InitializeSampleAllocator"){
    const WindowsCall probe(state,memory,service);
    const auto owner=bridge.objects.find(probe(0));
    const bool replay=service_callback::completed(this,threads_.current,service.symbol,state);
    if(replay || (owner!=bridge.objects.end() && owner->second.object->pool && owner->second.object->pool->legacy)){
        return nested_continuation(state,memory,service.symbol,[this,service](GuestState& s,GuestMemory& m)
            -> service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto finish=[&](std::uint32_t hr){call.return_to(s,hr);return std::optional<std::uint32_t>{};};
            auto& platform=*media_foundation_;
            const auto self=call(0);
            auto pool=platform.objects.at(self).object->pool;
            if(pool->configuring)co_return finish(0xc00d36b2U);
            struct Busy {bool& flag;~Busy(){flag=false;}} busy{pool->configuring};pool->configuring=true;
            const std::uint8_t bits=x86_?32:64;const unsigned unit=bits/8;
            GuestScratch scratch(*this,m,s);const auto tmp=scratch.allocate(48);
            if(!tmp)co_return finish(0x8007000eU);
            const auto slot=tmp+32;
            const auto invoke=[&](std::uint64_t p,unsigned index,std::vector<std::uint64_t> args){
                const auto table=m.load(GuestAddress{p},bits);
                args.insert(args.begin(),p);
                return service_callback::call(m.load(GuestAddress{table+index*unit},bits),std::move(args));
            };
            const auto receive=[&](std::uint32_t hr,std::uint64_t& p){
                if(!hr){p=m.load(GuestAddress{slot},bits);if(!p)return pointer_error;}return hr;
            };
            if(service.symbol=="SA_SetDirectXManager"){
                std::uint64_t next=0;
                if(call(1)){
                    m.write(GuestAddress{tmp},mf::iid_D3D9DeviceManager);
                    const auto hr=receive(co_await invoke(call(1),0,{tmp,slot}),next);
                    if(hr)co_return finish(hr);
                }
                if(pool->manager==next){if(next)(void)co_await invoke(next,2,{});co_return finish(0);}
                auto [idle,type]=platform.retire_sample_pool(*pool);
                const auto old=std::exchange(pool->manager,next);
                for(const auto p:idle)(void)co_await invoke(p,2,{});
                if(type)(void)co_await invoke(type,2,{});
                if(old)(void)co_await invoke(old,2,{});
                co_return finish(0);
            }
            const auto type=call(2);if(!type)co_return finish(pointer_error);
            const auto count=std::max(1U,static_cast<std::uint32_t>(call(1)));
            if(count>4096)co_return finish(invalid);
            m.write(GuestAddress{tmp},mf::MF_MT_MAJOR_TYPE);Guid id{};
            if(co_await invoke(type,10,{tmp,tmp+16}))co_return finish(no_interface);
            m.read(GuestAddress{tmp+16},id);if(id!=mf::MFMediaType_Video)co_return finish(no_interface);
            m.write(GuestAddress{tmp},mf::MF_MT_SUBTYPE);
            if(co_await invoke(type,10,{tmp,tmp+16}))co_return finish(0xc00d36b4U);
            m.read(GuestAddress{tmp+16},id);const auto format=mf_image_guid_format(id.data());
            m.write(GuestAddress{tmp},mf::MF_MT_FRAME_SIZE);
            if(co_await invoke(type,8,{tmp,tmp+16}))co_return finish(0xc00d36b4U);
            const auto size=m.load(GuestAddress{tmp+16},64);
            const auto width=static_cast<std::uint32_t>(size>>32),height=static_cast<std::uint32_t>(size);
            if(!width || !height || !format)co_return finish(0xc00d36b4U);
            m.write(GuestAddress{tmp},mf::MF_MT_DEFAULT_STRIDE);
            const auto stride_hr=co_await invoke(type,7,{tmp,tmp+16});
            const bool bottom=!stride_hr && (m.load(GuestAddress{tmp+16},32)&0x80000000U);
            std::vector<std::uint64_t> samples;samples.reserve(count);
            std::set<std::uint64_t> owned;
            std::uint64_t handle=0,device=0,surface=0,buffer=0;
            std::exception_ptr error;std::uint32_t hr=0;
            try{
                if(pool->manager){
                    hr=receive(co_await invoke(pool->manager,4,{slot}),handle);
                    if(!hr)hr=receive(co_await invoke(pool->manager,7,{handle,slot,1}),device);
                }
                for(unsigned i=0;!hr && i<count;++i){
                    if(device){
                        // 優先使用裝置的可繪製表面；不支援該格式的裝置可提供離屏表面。
                        hr=receive(co_await invoke(device,28,{width,height,format,0,0,0,slot,0}),surface);
                        if(hr==0x8876086cU || hr==0x8876086aU)
                            hr=receive(co_await invoke(device,36,{width,height,format,0,slot,0}),surface);
                        if(hr)break;
                        m.write(GuestAddress{tmp},mf::iid_D3D9Surface);
                        hr=receive(co_await service_callback::call(resolve("mfplat.dll","MFCreateDXSurfaceBuffer").value,
                            {tmp,surface,bottom,slot}),buffer);
                        (void)co_await invoke(surface,2,{});surface=0;
                    }else{
                        hr=receive(co_await service_callback::call(resolve("mfplat.dll","MFCreate2DMediaBuffer").value,
                            {width,height,format,bottom,slot}),buffer);
                        if(!hr)platform.objects.at(buffer).object->evr_memory_buffer=true;
                    }
                    if(hr)break;
                    std::uint64_t sample=0;
                    hr=receive(co_await service_callback::call(resolve("evr.dll","MFCreateVideoSampleFromSurface").value,{0,slot}),sample);
                    if(hr)break;
                    samples.push_back(sample);owned.insert(sample);
                    platform.objects.at(sample).object->children.push_back(buffer);buffer=0;
                }
            }catch(...){error=std::current_exception();}
            if(buffer)(void)co_await invoke(buffer,2,{});
            if(surface)(void)co_await invoke(surface,2,{});
            if(device){
                const auto unlock=co_await invoke(pool->manager,8,{handle,0});if(!hr)hr=unlock;
                (void)co_await invoke(device,2,{});
            }
            if(handle){const auto close=co_await invoke(pool->manager,5,{handle});if(!hr)hr=close;}
            if(hr || error){
                for(const auto p:samples)(void)co_await invoke(p,2,{});
                if(error)std::rethrow_exception(error);
                co_return finish(hr);
            }
            (void)co_await invoke(type,1,{});
            auto [old,old_type]=platform.retire_sample_pool(*pool);
            pool->type=type;pool->maximum=count;pool->free=std::move(samples);pool->owned=std::move(owned);
            for(const auto p:pool->free){auto& sample=*platform.objects.at(p).object;sample.pool_owner=self;sample.refs=0;}
            pool->initialized=true;
            for(const auto p:old)(void)co_await invoke(p,2,{});
            if(old_type)(void)co_await invoke(old_type,2,{});
            co_return finish(0);
        });
    }
}
