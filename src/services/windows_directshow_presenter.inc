        // 由 DirectShow 時鐘排程，客體回呼仍交給原來的服務排程器。每個裝置最多排一張待繪影格。
        const auto renderer_event=[&](DirectShowGraph& graph,std::uint32_t code,std::uint64_t first,std::uint64_t second){
            if(code==1 || code==2 || code==3){
                graph.completed=true;graph.completion_code=code;
                if(graph.completion_handle)if(auto it=runtime_.wait_objects.find(graph.completion_handle);it!=runtime_.wait_objects.end())it->second.set_signal(true);
                if(code!=1)if(auto* video=video_device(graph))video->stop(runtime_.clock_ticks);
            }
            if(graph.notify_flags&1U)return;
            if(graph.events.size()<256)graph.events.push_back({code,first,second});
            if(graph.event_handle)if(auto it=runtime_.wait_objects.find(graph.event_handle);it!=runtime_.wait_objects.end())it->second.set_signal(true);
            if(graph.notify_window && graph.notify_message)
                wave_callbacks_.push_back({resolve("user32.dll","PostMessageW").value,{graph.notify_window,graph.notify_message,0,graph.notify_instance}});
        };
        const auto end_presentation=[&](std::uint64_t handle,bool terminate)->Task<std::uint32_t>{
            auto* filter=filter_of(handle);
            if(!filter || !filter->renderer)co_return s_ok;
            auto& r=*filter->renderer;
            ++filter->references;
            auto status=s_ok;
            if(std::exchange(r.presenting,false))status=static_cast<std::uint32_t>(co_await com(r.presenter,4,{r.user}));
            if(terminate && std::exchange(r.buffers,0U)){
                const auto result=static_cast<std::uint32_t>(co_await com(r.allocator,4,{r.user}));
                if(!(status&0x80000000U))status=result;
            }
            (void)co_await unref(handle);
            co_return status;
        };
        const auto start_presentation=[&](DirectShowGraph& graph,bool play)->Task<std::uint32_t>{
            auto* r=renderer_for(graph);
            if(!r || r->mode!=4 || r->presenting)co_return s_ok;
            if(!r->allocator || !r->presenter)co_return vfw_e_wrong_state;
            const auto handle=graph.video_renderer;
            const auto width=graph.video_width,height=graph.video_height;
            const auto video_id=graph.video;
            ++ds.filters.at(handle).references;
            auto status=s_ok;
            if(!r->buffers){
                // VMR9AllocationInfo 的欄位全部為 32 位元。預設採單緩衝的 X8R8G8B8 離屏表面，
                // 配置器可改用貼圖或增加所需的緩衝數。只有客體要求時才配置額外表面。
                const auto block=allocate_heap(m,48);
                if(!block)status=e_outofmemory;
                else{
                    const std::array<std::uint32_t,11> fields{8,width,height,22,0,1,width,height,width,height,1};
                    for(unsigned i=0;i<fields.size();++i)store32(block+4*i,fields[i]);
                    status=static_cast<std::uint32_t>(co_await com(r->allocator,3,{r->user,block,block+40}));
                    const auto count=static_cast<std::uint32_t>(m.load(GuestAddress{block+40},32));
                    (void)free_heap(m,block,s);
                    if(!(status&0x80000000U)){
                        if(!count || !mci_state().videos.contains(video_id)){
                            (void)co_await com(r->allocator,4,{r->user});status=e_fail;
                        }else{r->buffers=count;r->next=0;}
                    }
                }
            }
            if(play && !(status&0x80000000U)){
                status=static_cast<std::uint32_t>(co_await com(r->presenter,3,{r->user}));
                if(!(status&0x80000000U))r->presenting=true;
            }
            (void)co_await unref(handle);
            co_return status;
        };
        // 優先就地轉為 D3D9 的排列，沿用 Media Foundation 的表面寫入、髒旗標及 Metal 上傳。
        const auto upload_frame=[&](std::uint64_t pointer,mci::AviDevice& video,std::uint64_t frame)->std::uint32_t{
            try{
                const auto surface=media_d3d9_surface(pointer);
                if(!surface || !surface->write)return e_nointerface;
                const bool bgra=surface->format==21 || surface->format==22;
                if(!bgra && surface->format!=32 && surface->format!=33)return vfw_e_unsupported_stream;
                auto bitmap=video.clip->at(frame);
                if(!bitmap || !bitmap->width || !bitmap->height || bitmap->pixels.size()!=std::size_t(bitmap->width)*bitmap->height)return e_fail;
                const auto pitch=std::size_t(bitmap->width)*4;
                if(surface->row_pitch<pitch || surface->height<bitmap->height)return e_invalidarg;
                if(bgra)for(auto& pixel:bitmap->pixels)pixel=(pixel&0xff00ff00U)|((pixel&255)<<16)|((pixel>>16)&255);
                const auto* data=reinterpret_cast<const std::uint8_t*>(bitmap->pixels.data());
                if(surface->row_pitch==pitch && surface->height==bitmap->height)surface->write({data,surface->size});
                else{
                    std::vector<std::uint8_t> padded(surface->size);
                    for(unsigned y=0;y<bitmap->height;++y)
                        std::memcpy(padded.data()+std::size_t(y)*surface->row_pitch,data+y*pitch,pitch);
                    surface->write(padded);
                }
                return s_ok;
            }catch(const std::bad_alloc&){return e_outofmemory;}
            catch(const std::exception&){return e_fail;}
        };
        const auto present_frame=[&](DirectShowGraph& graph)->Task<std::uint32_t>{
            auto* r=renderer_for(graph);
            if(!r || !r->presenting || !r->buffers || !video_device(graph))co_return vfw_e_wrong_state;
            // 保留裝置和濾鏡至回呼完成，客體可以在 PresentImage 內要求停止或移除濾鏡。
            const auto video=mci_state().videos.at(graph.video);
            if(!video->length())co_return e_fail;
            const auto frame=std::min(video->current(runtime_.clock_ticks),video->length()-1);
            const auto block=allocate_heap(m,96);
            if(!block)co_return e_outofmemory;
            m.fill(GuestAddress{block},0,96);
            const auto handle=graph.video_renderer;
            ++ds.filters.at(handle).references;
            const auto index=r->next;
            r->next=(index+1)%r->buffers;
            auto status=static_cast<std::uint32_t>(co_await com(r->allocator,5,{r->user,index,0,block+unit}));
            const auto surface=m.load(GuestAddress{block+unit},bits);
            if(!(status&0x80000000U)){
                if(!surface)status=e_fail;
                else{
                    status=r->presenting?upload_frame(surface,*video,frame):s_false;
                    if(status==s_ok){
                        // VMR9PresentationInfo 的參考時間在介面指標之後，兩種 ABI 皆為 8 位元組對齊。
                        const auto time=block+2*unit;
                        const auto width=video->clip->width(),height=video->clip->height();
                        const bool discontinuity=video->presented_frame==UINT64_MAX || video->presented_frame+1!=frame;
                        store32(block,0x19U|(discontinuity?4U:0U));
                        store64(time,video->clip->time_at(frame));store64(time+8,video->clip->time_at(frame+1));
                        store32(time+16,width);store32(time+20,height);
                        for(unsigned offset:{32U,48U}){store32(time+offset,width);store32(time+offset+4,height);}
                        status=static_cast<std::uint32_t>(co_await com(r->presenter,5,{r->user,block}));
                        if(!(status&0x80000000U))video->presented_frame=frame;
                    }
                    (void)co_await com(surface,2,{});
                }
            }
            if(directshow_trace_level()>=2)std::fprintf(stderr,"[dshow] VMR9 frame=%llu slot=%u status=%x\n",
                static_cast<unsigned long long>(frame),index,status);
            (void)free_heap(m,block,s);
            (void)co_await unref(handle);
            co_return status;
        };
        if(family=="internal-dshow-render"){
            const auto graph=ds.graphs.find(self);
            if(graph==ds.graphs.end() || !video_device(graph->second))co_return finish(0);
            const auto video=mci_state().videos.at(graph->second.video);
            if(video->presentation!=call(1))co_return finish(0);
            const auto status=graph->second.state==2 && !graph->second.completed?co_await present_frame(graph->second):s_false;
            video->paint_pending=false;
            if(status&0x80000000U){
                auto current=ds.graphs.find(self);
                if(current!=ds.graphs.end() && video_device(current->second)==video.get() && current->second.state==2)
                    renderer_event(current->second,3,status,0);
            }
            co_return finish(0);
        }
