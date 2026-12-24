                // VMR9 與圖共用一個播放裝置。加入圖仍可設定模式，直到真正連接視訊為止。
                const auto invoke_renderer=[&]()->std::uint32_t{
                    auto& renderer=*filter->renderer;
                    const auto found=ds.graphs.find(filter->graph);
                    auto* graph=found!=ds.graphs.end() && found->second.video_renderer==object?&found->second:nullptr;
                    auto* device=graph?video_device(*graph):nullptr;
                    const auto rebind=[&](){if(device)bind_video(*graph);return s_ok;};
                    const auto read=[&](std::uint32_t value){
                        if(!call(1))return e_pointer;
                        store32(call(1),value);
                        return s_ok;
                    };
                    if(name=="GetRenderingMode")return read(renderer.mode);
                    if(name=="SetRenderingMode"){
                        const auto mode=static_cast<std::uint32_t>(call(1));
                        if(directshow_trace_level()>=2)std::fprintf(stderr,"[dshow] VMR9 mode=%u\n",mode);
                        if(mode!=1 && mode!=2 && mode!=4)return e_invalidarg;
                        if(device || (renderer.mode!=1 && mode!=renderer.mode))return vfw_e_wrong_state;
                        renderer.mode=mode;
                        return s_ok;
                    }
                    if(name=="GetNumberOfStreams")return read(std::max(1U,renderer.streams));
                    if(name=="SetNumberOfStreams"){
                        const auto streams=static_cast<std::uint32_t>(call(1));
                        if(!streams || streams>16)return e_invalidarg;
                        if(renderer.streams || device)return e_fail;
                        renderer.streams=streams;
                        return s_ok;
                    }
                    if(name=="SetImageCompositor"){
                        if(!call(1))return e_pointer;
                        if(device)return e_fail;
                        return renderer.streams?e_notimpl:vfw_e_wrong_state;
                    }
                    if(name=="GetRenderingPrefs")return read(renderer.prefs);
                    if(name=="SetRenderingPrefs"){
                        const auto prefs=static_cast<std::uint32_t>(call(1));
                        if(prefs&~1U)return e_invalidarg;
                        renderer.prefs=prefs;
                        return rebind();
                    }
                    if(name=="GetAspectRatioMode")return read(renderer.aspect);
                    if(name=="SetAspectRatioMode"){
                        const auto mode=static_cast<std::uint32_t>(call(1));
                        if(mode>1)return e_invalidarg;
                        renderer.aspect=mode;
                        return rebind();
                    }
                    if(name=="GetBorderColor")return read(renderer.border);
                    if(name=="SetBorderColor"){
                        renderer.border=static_cast<std::uint32_t>(call(1));
                        return rebind();
                    }
                    if(name=="SetVideoClippingWindow"){
                        if(!gui_.windows.contains(call(1)))return e_invalidarg;
                        renderer.window=call(1);
                        return rebind();
                    }
                    if(name=="DisplayModeChanged")return rebind();
                    const auto window=gui_.windows.find(renderer.window);
                    const auto destination=[&](){
                        if(renderer.target)return *renderer.target;
                        if(window==gui_.windows.end())return GuiRect{};
                        return GuiRect{0,0,static_cast<std::int32_t>(window->second.width),static_cast<std::int32_t>(window->second.height)};
                    };
                    if(name=="SetVideoPosition"){
                        const auto rectangle=[&](std::uint64_t addr){
                            GuiRect rect;
                            for(unsigned i=0;i<4;++i)rect[i]=static_cast<std::int32_t>(m.load(GuestAddress{addr+4*i},32));
                            return rect;
                        };
                        auto src=renderer.source,dst=renderer.target;
                        if(call(1)){
                            src=rectangle(call(1));
                            if(gui_rect_empty(*src) || (*src)[0]<0 || (*src)[1]<0 ||
                               (graph && ((*src)[2]>static_cast<std::int32_t>(graph->video_width) ||
                                          (*src)[3]>static_cast<std::int32_t>(graph->video_height))))return e_invalidarg;
                        }
                        if(call(2)){
                            dst=rectangle(call(2));
                            if(gui_rect_empty(*dst) || std::int64_t((*dst)[2])-(*dst)[0]>INT32_MAX ||
                               std::int64_t((*dst)[3])-(*dst)[1]>INT32_MAX)return e_invalidarg;
                        }
                        renderer.source=src;renderer.target=dst;
                        return rebind();
                    }
                    if(!device)return vfw_e_not_connected;
                    if(name=="GetVideoPosition"){
                        const auto write=[&](std::uint64_t addr,const GuiRect& rect){
                            if(addr)for(unsigned i=0;i<4;++i)store32(addr+4*i,static_cast<std::uint32_t>(rect[i]));
                        };
                        write(call(1),device->source);
                        write(call(2),destination());
                        return s_ok;
                    }
                    if(name=="GetNativeVideoSize"){
                        for(unsigned i=1;i<=4;++i)if(call(i))store32(call(i),i%2?graph->video_width:graph->video_height);
                        return s_ok;
                    }
                    if(name=="GetMinIdealVideoSize" || name=="GetMaxIdealVideoSize"){
                        if(!call(1) || !call(2))return e_pointer;
                        store32(call(1),graph->video_width);store32(call(2),graph->video_height);
                        return s_ok;
                    }
                    if(name=="GetCurrentImage")return current_image(*graph,true);
                    if(name=="RepaintVideo"){
                        const auto dc=call(2);
                        const auto context=gui_.contexts.find(dc);
                        if(window==gui_.windows.end() || call(1)!=renderer.window || context==gui_.contexts.end())return e_invalidarg;
                        if(!device->length())return e_fail;
                        const auto frame=std::min(device->current(runtime_.clock_ticks),device->length()-1);
                        const auto error=device->paint(frame,destination(),[&](RasterSurface* surface,const GuiRect& to,const GuiRect& from,const RasterBlit& options){
                            return blit_raster(m,dc,surface,to,from,context->second,UINT32_MAX,options);
                        });
                        return error?e_fail:s_ok;
                    }
                    return e_nointerface;
                };
                co_return finish(invoke_renderer());
