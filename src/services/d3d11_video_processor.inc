            // ID3D11VideoDevice 的處理器建立、ID3D11VideoProcessorEnumerator、ID3D11VideoProcessor 與
            // ID3D11VideoContext::VideoProcessor*（狀態與繪製在 d3d11_video_processor.hpp）。
            namespace vp=d3d11_video;
            const auto store32=[&](std::uint64_t at,std::uint32_t value){memory.store(GuestAddress{at},32,value);};
            const auto load32=[&](std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));};
            const auto store_float=[&](std::uint64_t at,float value){store32(at,std::bit_cast<std::uint32_t>(value));};
            const auto read_rect=[&](std::uint64_t at){vp::Rect rect;for(unsigned i=0;i<4;++i)rect[i]=std::bit_cast<std::int32_t>(load32(at+4*i));return rect;};
            const auto write_rect=[&](std::uint64_t at,const vp::Rect& rect){for(unsigned i=0;i<4;++i)store32(at+4*i,std::bit_cast<std::uint32_t>(rect[i]));};
            const auto f32=[&](unsigned i){return std::bit_cast<float>(u32(i));};
            // 狀態方法的共同引數：(this, pVideoProcessor, …)；串流方法的第三個引數是串流索引，超出範圍時不動作（與 Windows 相同）。
            const auto settings=[&]{(void)typed(arg(0),Kind::VideoContext);return typed(arg(1),Kind::VideoProcessor)->video_fields->video_processor;};
            const auto stream_of=[&](vp::State& s)->vp::Stream*{return u32(2)<vp::max_streams?&s.streams[u32(2)]:nullptr;};
            // D3D11_VIDEO_PROCESSOR_CONTENT_DESC：InputFrameFormat、InputFrameRate、InputWidth、InputHeight、OutputFrameRate、OutputWidth、OutputHeight、Usage。
            const auto valid_content=[&](const std::vector<std::uint8_t>& d){
                return word(d,0)<=2 && word(d,12) && word(d,12)<=16384 && word(d,16) && word(d,16)<=16384 &&
                    word(d,28) && word(d,28)<=16384 && word(d,32) && word(d,32)<=16384 && word(d,36)<=2;
            };
            if(symbol=="CreateVideoProcessorEnumerator"){
                auto device=typed(arg(0),Kind::VideoDevice);output(2);memory.store(GuestAddress{arg(2)},pointer_bits,0);
                auto desc=read_bytes(memory,arg(1),40);
                if(!valid_content(desc))result=invalid;
                else {auto id=create(Kind::VideoEnumerator,device->root);id->desc=std::move(desc);memory.store(GuestAddress{arg(2)},pointer_bits,id->root);}
            }else if(symbol=="CreateVideoProcessor"){
                auto device=typed(arg(0),Kind::VideoDevice),enumerator=typed(arg(1),Kind::VideoEnumerator);output(3);memory.store(GuestAddress{arg(3)},pointer_bits,0);
                // 只有一組幀率轉換能力（逐行、不轉換幀率）。
                if(enumerator->device!=device->root || u32(2)!=0)result=invalid;
                else {auto id=create(Kind::VideoProcessor,device->root);id->desc=enumerator->desc;id->video_fields->video_processor=std::make_shared<vp::State>();memory.store(GuestAddress{arg(3)},pointer_bits,id->root);}
            }else if(symbol=="CreateVideoProcessorInputView" || symbol=="CreateVideoProcessorOutputView"){
                const bool input=symbol=="CreateVideoProcessorInputView";
                auto device=typed(arg(0),Kind::VideoDevice),texture=typed(arg(1),Kind::Texture),enumerator=typed(arg(2),Kind::VideoEnumerator);
                if(arg(4)){output(4);memory.store(GuestAddress{arg(4)},pointer_bits,0);}
                auto desc=read_bytes(memory,arg(3),16);
                std::uint32_t format=0,levels=1,layers=1,samples=1,bind_flags=0;
                if(texture->resource){const auto& d=texture->resource->desc;format=d.format;levels=d.levels;layers=d.layers;samples=d.samples;bind_flags=d.bind;}
                else {format=texture->texture_desc[4];layers=static_cast<std::uint32_t>(texture->pixels.size());bind_flags=texture->texture_desc[8];}
                std::uint32_t level=0,layer=0;bool usable=texture->device==device->root && enumerator->device==device->root && samples==1;
                if(input){
                    // D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC：FourCC、ViewDimension（1＝TEXTURE2D）、MipSlice、ArraySlice。
                    const auto fourcc=word(desc,0);level=word(desc,8);layer=word(desc,12);
                    usable=usable && word(desc,4)==1 && vp::input_format(format) && (!fourcc || (format==103 && fourcc==0x3231564eU));
                }else{
                    // D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC：ViewDimension（1＝TEXTURE2D、2＝TEXTURE2DARRAY）、MipSlice、FirstArraySlice、ArraySize。
                    const auto dimension=word(desc,0);level=word(desc,4);
                    if(dimension==2){layer=word(desc,8);usable=usable && word(desc,12)>=1 && word(desc,12)<=layers && layer<=layers-word(desc,12);}
                    usable=usable && (dimension==1 || dimension==2) && bool(texture->resource) && (bind_flags&0x20U) && vp::output_format(format);
                }
                usable=usable && level<levels && layer<layers;
                if(!usable)result=invalid;
                else if(!arg(4))result=1; // S_FALSE：只驗證參數。
                else {
                    auto view=create(Kind::View,device->root);view->video_fields->video_role=input?1U:2U;view->texture=arg(1);view->internal_texture=true;retain(arg(1));
                    view->slice=level+layer*levels;view->view_desc=std::move(desc);memory.store(GuestAddress{arg(4)},pointer_bits,view->root);
                }
            }else if(symbol=="GetVideoProcessorContentDesc"){auto id=typed(arg(0),Kind::VideoEnumerator);memory.write(GuestAddress{arg(1)},id->desc);}
            else if(symbol=="CheckVideoProcessorFormat"){(void)typed(arg(0),Kind::VideoEnumerator);store32(arg(2),vp::format_support(u32(1)));}
            else if(symbol=="GetVideoProcessorCaps"){
                (void)typed(arg(0),Kind::VideoEnumerator);
                // DeviceCaps、FeatureCaps、FilterCaps、InputFormatCaps、AutoStreamCaps、StereoCaps、RateConversionCapsCount、MaxInputStreams、MaxStreamStates。
                const std::array<std::uint32_t,9> caps{vp::device_caps,vp::feature_caps,vp::filter_caps,0,0,0,1,vp::max_streams,vp::max_streams};
                memory.check(GuestAddress{arg(1)},36,Access::Write);for(unsigned i=0;i<9;++i)store32(arg(1)+4*i,caps[i]);
            }else if(symbol=="GetVideoProcessorRateConversionCaps"){
                (void)typed(arg(0),Kind::VideoEnumerator);
                // PastFrames、FutureFrames、ProcessorCaps、ITelecineCaps、CustomRateCount：逐行輸入、不需要參考畫面。
                if(u32(1)!=0)result=invalid;else memory.write(GuestAddress{arg(2)},std::vector<std::uint8_t>(20));
            }else if(symbol=="GetVideoProcessorCustomRate"){(void)typed(arg(0),Kind::VideoEnumerator);memory.check(GuestAddress{arg(3)},16,Access::Write);result=invalid;} // 沒有自訂幀率。
            else if(symbol=="GetVideoProcessorFilterRange"){(void)typed(arg(0),Kind::VideoEnumerator);memory.check(GuestAddress{arg(2)},16,Access::Write);result=invalid;} // FilterCaps 為 0。
            else if(symbol=="VideoProcessorGetContentDesc"){auto id=typed(arg(0),Kind::VideoProcessor);memory.write(GuestAddress{arg(1)},id->desc);}
            else if(symbol=="VideoProcessorGetRateConversionCaps"){(void)typed(arg(0),Kind::VideoProcessor);memory.write(GuestAddress{arg(1)},std::vector<std::uint8_t>(20));}
            // 輸出狀態。
            else if(symbol=="VideoProcessorSetOutputTargetRect"){auto s=settings();s->target_enabled=u32(2)!=0;if(s->target_enabled && arg(3))s->target=read_rect(arg(3));}
            else if(symbol=="VideoProcessorGetOutputTargetRect"){auto s=settings();store32(arg(2),s->target_enabled);write_rect(arg(3),s->target);}
            else if(symbol=="VideoProcessorSetOutputBackgroundColor"){auto s=settings();s->background_ycbcr=u32(2)!=0;for(unsigned i=0;i<4;++i)s->background[i]=std::bit_cast<float>(load32(arg(3)+4*i));}
            else if(symbol=="VideoProcessorGetOutputBackgroundColor"){auto s=settings();store32(arg(2),s->background_ycbcr);for(unsigned i=0;i<4;++i)store_float(arg(3)+4*i,s->background[i]);}
            else if(symbol=="VideoProcessorSetOutputColorSpace"){auto s=settings();s->color_space=load32(arg(2));}
            else if(symbol=="VideoProcessorGetOutputColorSpace"){auto s=settings();store32(arg(2),s->color_space);}
            else if(symbol=="VideoProcessorSetOutputAlphaFillMode"){auto s=settings();if(u32(2)<=3){s->alpha_fill_mode=u32(2);s->alpha_fill_stream=u32(3);}}
            else if(symbol=="VideoProcessorGetOutputAlphaFillMode"){auto s=settings();store32(arg(2),s->alpha_fill_mode);store32(arg(3),s->alpha_fill_stream);}
            else if(symbol=="VideoProcessorSetOutputConstriction"){
                // SIZE 以值傳遞：x64 在一個暫存器、x86 佔兩個堆疊格（描述表標為 64 位元引數）。
                auto s=settings();s->constriction_enabled=u32(2)!=0;
                s->constriction={std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(3))),std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(3)>>32))};
            }else if(symbol=="VideoProcessorGetOutputConstriction"){auto s=settings();store32(arg(2),s->constriction_enabled);for(unsigned i=0;i<2;++i)store32(arg(3)+4*i,std::bit_cast<std::uint32_t>(s->constriction[i]));}
            else if(symbol=="VideoProcessorSetOutputStereoMode"){auto s=settings();s->stereo_enabled=u32(2)!=0;}
            else if(symbol=="VideoProcessorGetOutputStereoMode"){auto s=settings();store32(arg(2),s->stereo_enabled);}
            // 廠商私有擴充：沒有任何已知的擴充 GUID。
            else if(symbol=="VideoProcessorSetOutputExtension" || symbol=="VideoProcessorGetOutputExtension" ||
                    symbol=="VideoProcessorSetStreamExtension" || symbol=="VideoProcessorGetStreamExtension"){(void)settings();result=invalid;}
            // 串流狀態。
            else if(symbol=="VideoProcessorSetStreamFrameFormat"){auto s=settings();if(auto* t=stream_of(*s);t && u32(3)<=2)t->frame_format=u32(3);}
            else if(symbol=="VideoProcessorGetStreamFrameFormat"){auto s=settings();if(auto* t=stream_of(*s))store32(arg(3),t->frame_format);}
            else if(symbol=="VideoProcessorSetStreamColorSpace"){auto s=settings();if(auto* t=stream_of(*s))t->color_space=load32(arg(3));}
            else if(symbol=="VideoProcessorGetStreamColorSpace"){auto s=settings();if(auto* t=stream_of(*s))store32(arg(3),t->color_space);}
            else if(symbol=="VideoProcessorSetStreamOutputRate"){
                auto s=settings();
                if(auto* t=stream_of(*s);t && u32(3)<=2){t->output_rate=u32(3);t->repeat_frame=u32(4)!=0;if(u32(3)==2 && arg(5))t->custom_rate={load32(arg(5)),load32(arg(5)+4)};}
            }else if(symbol=="VideoProcessorGetStreamOutputRate"){
                auto s=settings();
                if(auto* t=stream_of(*s)){store32(arg(3),t->output_rate);store32(arg(4),t->repeat_frame);store32(arg(5),t->custom_rate[0]);store32(arg(5)+4,t->custom_rate[1]);}
            }else if(symbol=="VideoProcessorSetStreamSourceRect" || symbol=="VideoProcessorSetStreamDestRect"){
                auto s=settings();
                if(auto* t=stream_of(*s)){
                    const bool source=symbol=="VideoProcessorSetStreamSourceRect";auto& enabled=source?t->source_enabled:t->destination_enabled;
                    enabled=u32(3)!=0;if(enabled && arg(4))(source?t->source:t->destination)=read_rect(arg(4));
                }
            }else if(symbol=="VideoProcessorGetStreamSourceRect" || symbol=="VideoProcessorGetStreamDestRect"){
                auto s=settings();
                if(auto* t=stream_of(*s)){const bool source=symbol=="VideoProcessorGetStreamSourceRect";store32(arg(3),source?t->source_enabled:t->destination_enabled);write_rect(arg(4),source?t->source:t->destination);}
            }else if(symbol=="VideoProcessorSetStreamAlpha"){
                auto s=settings();
                if(auto* t=stream_of(*s)){const auto alpha=f32(4);if(alpha>=0.0F && alpha<=1.0F){t->alpha_enabled=u32(3)!=0;t->alpha=alpha;}}
            }else if(symbol=="VideoProcessorGetStreamAlpha"){auto s=settings();if(auto* t=stream_of(*s)){store32(arg(3),t->alpha_enabled);store_float(arg(4),t->alpha);}}
            else if(symbol=="VideoProcessorSetStreamPalette"){
                auto s=settings();
                if(auto* t=stream_of(*s);t && u32(3)<=256){std::vector<std::uint32_t> palette(u32(3));for(unsigned i=0;i<palette.size();++i)palette[i]=load32(arg(4)+4*i);t->palette=std::move(palette);}
            }else if(symbol=="VideoProcessorGetStreamPalette"){
                auto s=settings();
                if(auto* t=stream_of(*s))for(unsigned i=0;i<u32(3);++i)store32(arg(4)+4*i,i<t->palette.size()?t->palette[i]:0);
            }else if(symbol=="VideoProcessorSetStreamPixelAspectRatio"){
                auto s=settings();
                if(auto* t=stream_of(*s)){
                    t->aspect_enabled=u32(3)!=0;
                    if(t->aspect_enabled && arg(4))t->source_aspect={load32(arg(4)),load32(arg(4)+4)};
                    if(t->aspect_enabled && arg(5))t->destination_aspect={load32(arg(5)),load32(arg(5)+4)};
                }
            }else if(symbol=="VideoProcessorGetStreamPixelAspectRatio"){
                auto s=settings();
                if(auto* t=stream_of(*s)){store32(arg(3),t->aspect_enabled);for(unsigned i=0;i<2;++i){store32(arg(4)+4*i,t->source_aspect[i]);store32(arg(5)+4*i,t->destination_aspect[i]);}}
            }else if(symbol=="VideoProcessorSetStreamLumaKey"){auto s=settings();if(auto* t=stream_of(*s)){t->luma_key_enabled=u32(3)!=0;t->luma_lower=f32(4);t->luma_upper=f32(5);}}
            else if(symbol=="VideoProcessorGetStreamLumaKey"){auto s=settings();if(auto* t=stream_of(*s)){store32(arg(3),t->luma_key_enabled);store_float(arg(4),t->luma_lower);store_float(arg(5),t->luma_upper);}}
            else if(symbol=="VideoProcessorSetStreamStereoFormat"){
                auto s=settings();
                if(auto* t=stream_of(*s)){t->stereo_enabled=u32(3)!=0;t->stereo_format=u32(4);t->left_view_frame0=u32(5)!=0;t->base_view_frame0=u32(6)!=0;t->flip_mode=u32(7);t->mono_offset=std::bit_cast<std::int32_t>(u32(8));}
            }else if(symbol=="VideoProcessorGetStreamStereoFormat"){
                auto s=settings();
                if(auto* t=stream_of(*s)){store32(arg(3),t->stereo_enabled);store32(arg(4),t->stereo_format);store32(arg(5),t->left_view_frame0);store32(arg(6),t->base_view_frame0);store32(arg(7),t->flip_mode);store32(arg(8),std::bit_cast<std::uint32_t>(t->mono_offset));}
            }else if(symbol=="VideoProcessorSetStreamAutoProcessingMode"){auto s=settings();if(auto* t=stream_of(*s))t->auto_processing=u32(3)!=0;}
            else if(symbol=="VideoProcessorGetStreamAutoProcessingMode"){auto s=settings();if(auto* t=stream_of(*s))store32(arg(3),t->auto_processing);}
            else if(symbol=="VideoProcessorSetStreamFilter"){auto s=settings();if(auto* t=stream_of(*s);t && u32(3)<vp::filter_count){t->filter_enabled[u32(3)]=u32(4)!=0;t->filter_level[u32(3)]=std::bit_cast<std::int32_t>(u32(5));}}
            else if(symbol=="VideoProcessorGetStreamFilter"){auto s=settings();if(auto* t=stream_of(*s);t && u32(3)<vp::filter_count){store32(arg(4),t->filter_enabled[u32(3)]);store32(arg(5),std::bit_cast<std::uint32_t>(t->filter_level[u32(3)]));}}
            else if(symbol=="VideoProcessorSetStreamRotation"){auto s=settings();if(auto* t=stream_of(*s);t && u32(4)<=3){t->rotation_enabled=u32(3)!=0;t->rotation=u32(4);}}
            else if(symbol=="VideoProcessorGetStreamRotation"){auto s=settings();if(auto* t=stream_of(*s)){store32(arg(3),t->rotation_enabled);store32(arg(4),t->rotation);}}
            else if(symbol=="VideoProcessorBlt"){
                auto context=typed(arg(0),Kind::VideoContext),processor=typed(arg(1),Kind::VideoProcessor),view=typed(arg(2),Kind::View);const auto count=u32(4);
                if(context->device!=processor->device || view->device!=processor->device || view->video_fields->video_role!=2 || count>vp::max_streams || (count && !arg(5)))result=invalid;
                else {
                    auto target=object(view->texture).identity;const auto& d=target->resource->desc;
                    const auto level=view->slice%d.levels,layer=view->slice/d.levels;
                    const auto width=std::max(1U,d.width>>level),height=std::max(1U,d.height>>level);
                    auto& s=*processor->video_fields->video_processor;
                    const vp::Rect bounds{0,0,static_cast<std::int32_t>(width),static_cast<std::int32_t>(height)};
                    const auto region=s.target_enabled?vp::intersect(s.target,bounds):bounds;
                    const auto to_float=[](const vp::Rect& rect){return std::array<float,4>{static_cast<float>(rect[0]),static_cast<float>(rect[1]),static_cast<float>(rect[2]),static_cast<float>(rect[3])};};
                    const auto background=vp::background_rgba(s);
                    const std::uint32_t output_mode=vp::rgb_limited(s.color_space)?vp::mode_output_limited:0U;
                    // 輸出 alpha 的來源：不透明、背景、保留輸出原值，或指定串流（其他串流不改變 alpha）。
                    const auto alpha_action=[&](bool first,bool has_stream,unsigned index){
                        switch(s.alpha_fill_mode){
                        case 1:return 1.0F;
                        case 2:return 2.0F;
                        case 3:return has_stream && index==s.alpha_fill_stream?3.0F:first?0.0F:2.0F;
                        default:return 0.0F;
                        }
                    };
                    std::vector<vp::Pass> passes;bool valid=true;
                    // D3D11_VIDEO_PROCESSOR_STREAM：Enable、OutputIndex、InputFrameOrField、PastFrames、FutureFrames、ppPastSurfaces、pInputSurface…
                    const unsigned unit=x86_?44U:72U,surface_at=x86_?24U:32U;
                    for(unsigned i=0;i<count && vp::nonempty(region);++i){
                        const auto at=arg(5)+std::uint64_t{unit}*i;if(!load32(at))continue;
                        const auto input=memory.load(GuestAddress{at+surface_at},pointer_bits);
                        if(!input){valid=false;break;}
                        auto source_view=typed(input,Kind::View);
                        if(source_view->video_fields->video_role!=1 || source_view->device!=processor->device || source_view->texture==view->texture){valid=false;break;}
                        // 來源像素經共用的媒體表面存取取得：解碼器保留的原生影格在這裡轉成緊密 NV12，圖形貼圖則讀回。
                        const auto surface=media_graphics_surface(source_view->texture,source_view->slice);
                        const auto format=surface?vp::unpack_format(surface->format):UINT32_MAX;
                        if(format==UINT32_MAX){valid=false;break;}
                        const bool yuv=surface->format==103;const auto source_width=yuv?surface->row_pitch:surface->row_pitch/4U,source_height=surface->height;
                        const auto& t=s.streams[i];
                        const vp::Rect full{0,0,static_cast<std::int32_t>(source_width),static_cast<std::int32_t>(source_height)};
                        const auto source=t.source_enabled?vp::intersect(t.source,full):full;
                        const auto destination=t.destination_enabled?t.destination:bounds;
                        const bool first=passes.empty();
                        vp::Pass pass;pass.stream=i;auto& p=pass.parameters;
                        p.target=to_float(region);p.background=background;p.destination=to_float(destination);p.source=to_float(source);
                        std::uint32_t mode=(first?vp::mode_first:0U)|output_mode;
                        const bool visible=vp::nonempty(source) && vp::nonempty(destination);
                        if(visible){
                            pass.bytes=surface->read();
                            if(pass.bytes.size()!=surface->size){valid=false;break;}
                            const auto flags=yuv?(vp::ycbcr_full(t.color_space)?2U:0U)|(vp::bt709(t.color_space)?4U:0U):0U;
                            if(!yuv && vp::rgb_limited(t.color_space))mode|=vp::mode_source_limited;
                            p.pixels={source_width,source_height,surface->row_pitch,format};
                            p.options={flags,source_height,mode,t.rotation_enabled?t.rotation:0U};
                        }else if(first)p.options={0,0,mode|vp::mode_fill,0};
                        else continue; // 看不到的串流不改變已合成的內容。
                        p.blend={t.alpha_enabled?t.alpha:1.0F,alpha_action(first,visible,i),0,0};
                        passes.push_back(std::move(pass));
                    }
                    if(!valid)result=invalid;
                    else if(vp::nonempty(region)){
                        if(passes.empty()){
                            vp::Pass pass;auto& p=pass.parameters;p.target=to_float(region);p.background=background;
                            p.options={0,0,vp::mode_first|vp::mode_fill|output_mode,0};p.blend={1.0F,alpha_action(true,false,0),0,0};
                            passes.push_back(std::move(pass));
                        }
                        const bool keep_previous=region!=bounds || passes.front().parameters.blend[1]==2.0F;
                        auto owner=object(processor->device).identity;
                        if(!owner->video_fields->video_shader)owner->video_fields->video_shader=std::make_shared<std::shared_ptr<GraphicsShader>>();
                        target->pristine=false;
                        const auto layers=static_cast<std::uint32_t>(passes.size());
                        submit(context,{vp::blit_command(processor->video_fields->video_processor,owner->video_fields->video_shader,GraphicsView{target->resource,d.format,level,1,layer,1},
                            width,height,std::move(passes),keep_previous),0,layers},false);
                    }
                }
            }else throw HostCallFault("尚未實作的 D3D11 影片處理器服務："+std::string(symbol));
