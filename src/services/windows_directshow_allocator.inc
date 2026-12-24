                if(family=="internal-dshow-vmr9-notify"){
                    auto& r=*filter->renderer;
                    if(r.mode!=4)co_return finish(vfw_e_wrong_state);
                    if(name=="NotifyEvent"){
                        auto graph=ds.graphs.find(filter->graph);
                        if(graph==ds.graphs.end())co_return finish(vfw_e_not_connected);
                        renderer_event(graph->second,static_cast<std::uint32_t>(call(1)),call(2),call(3));
                        co_return finish(s_ok);
                    }
                    if(name=="AdviseSurfaceAllocator"){
                        const auto allocator=call(2),user=call(1);
                        if(!allocator)co_return finish(e_pointer);
                        if(r.allocator || r.advising)co_return finish(vfw_e_wrong_state);
                        const auto block=allocate_heap(m,16+unit);
                        if(!block)co_return finish(e_outofmemory);
                        m.write(GuestAddress{block},iid_vmr_presenter);store_pointer(block+16,0);
                        r.advising=true;
                        ++filter->references;
                        auto status=static_cast<std::uint32_t>(co_await com(allocator,0,{block,block+16}));
                        const auto presenter=m.load(GuestAddress{block+16},bits);
                        (void)free_heap(m,block,s);
                        if(!(status&0x80000000U)){
                            if(!presenter)status=e_nointerface;
                            else{
                                (void)co_await com(allocator,1,{});
                                r.user=user;r.allocator=allocator;r.presenter=presenter;
                            }
                        }
                        r.advising=false;
                        (void)co_await unref(object);
                        co_return finish(status);
                    }
                    if(name=="SetD3DDevice" || name=="ChangeD3DDevice"){
                        const auto device=call(1),monitor=call(2);
                        if(!device)co_return finish(e_pointer);
                        if(name=="SetD3DDevice" && r.device && r.device!=device)co_return finish(vfw_e_wrong_state);
                        ++filter->references;
                        (void)co_await com(device,1,{});
                        const auto old=std::exchange(r.device,device);
                        r.monitor=monitor;
                        if(old)(void)co_await com(old,2,{});
                        (void)co_await unref(object);
                        co_return finish(s_ok);
                    }
                    if(name=="AllocateSurfaceHelper"){
                        const auto info=call(1),count=call(2),out=call(3);
                        if(!info || !count || !out)co_return finish(e_pointer);
                        const auto device=r.device;
                        if(!device)co_return finish(vfw_e_wrong_state);
                        const auto field=[&](unsigned offset){return static_cast<std::uint32_t>(m.load(GuestAddress{info+offset},32));};
                        const auto flags=field(0),width=field(4),height=field(8),format=field(12),pool=field(16),minimum=field(20);
                        const auto requested=static_cast<std::uint32_t>(m.load(GuestAddress{count},32));
                        if(!width || !height || !requested || minimum>requested || (flags&0xe0U))co_return finish(e_invalidarg);
                        if(flags&2)co_return finish(vfw_e_unsupported_stream);
                        if(requested>4096)co_return finish(e_outofmemory);
                        m.check(GuestAddress{out},std::size_t(requested)*unit,Access::Write);
                        m.fill(GuestAddress{out},0,std::size_t(requested)*unit);
                        store32(count,0);
                        const auto texture=allocate_heap(m,unit);
                        if(!texture)co_return finish(e_outofmemory);
                        ++filter->references;
                        (void)co_await com(device,1,{});
                        auto status=s_ok;
                        unsigned created=0;
                        for(;created<requested;++created){
                            const auto dest=out+created*unit;
                            // 由客體實際提供的裝置建立資源。貼圖只保留第零層的表面參考。
                            if(flags&4){
                                store_pointer(texture,0);
                                status=static_cast<std::uint32_t>(co_await com(device,23,{width,height,1,flags&1U,format,pool,texture,0}));
                                if(!(status&0x80000000U)){
                                    const auto handle=m.load(GuestAddress{texture},bits);
                                    if(!handle){status=e_fail;break;}
                                    status=static_cast<std::uint32_t>(co_await com(handle,18,{0,dest}));
                                    (void)co_await com(handle,2,{});
                                }
                            }else if(flags&1)
                                status=static_cast<std::uint32_t>(co_await com(device,28,{width,height,format,0,0,0,dest,0}));
                            else status=static_cast<std::uint32_t>(co_await com(device,36,{width,height,format,pool,dest,0}));
                            if(status&0x80000000U)break;
                            if(!m.load(GuestAddress{dest},bits)){status=e_fail;break;}
                        }
                        (void)free_heap(m,texture,s);
                        if(created>=std::max(1U,minimum))status=s_ok;
                        else while(created){
                            const auto dest=out+(--created)*unit;
                            const auto surface=m.load(GuestAddress{dest},bits);
                            store_pointer(dest,0);(void)co_await com(surface,2,{});
                        }
                        store32(count,created);
                        (void)co_await com(device,2,{});
                        (void)co_await unref(object);
                        co_return finish(status);
                    }
                }
