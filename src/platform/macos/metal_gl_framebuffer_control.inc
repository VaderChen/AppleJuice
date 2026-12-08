namespace {
constexpr unsigned gl_color_attachment0=0x8ce0,gl_depth_attachment=0x8d00,gl_stencil_attachment=0x8d20;
constexpr unsigned gl_framebuffer_default_width=0x9310,gl_framebuffer_default_fixed_locations=0x9314;

bool gl_color_attachment_enum(unsigned value){
    return value>=gl_color_attachment0 && value<gl_color_attachment0+32;
}
bool gl_framebuffer_target(unsigned value){
    return value==0x8d40 || value==0x8ca8 || value==0x8ca9;
}
}

unsigned MetalGl::gl_framebuffer_limit(unsigned pname)const{
    if(pname==gl_max_framebuffer_samples)return gl_max_samples();
    return pname==gl_max_framebuffer_layers?2048U:16384U;
}

std::uint64_t MetalGl::gl_framebuffer_control(GlOperation op,std::span<const std::uint64_t> args,
                                            std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto selector=u(0),reference=u(1),argument=u(2);
    const bool selection=op==GlOperation::ReadBuffer || op==GlOperation::DrawBuffer || op==GlOperation::DrawBuffers;
    const bool named=selector!=gl_framebuffer_bound,query=op==GlOperation::GetFramebufferParameter;
    const bool parameters=query || op==GlOperation::FramebufferParameter;
    unsigned id=reference;
    if(!named){
        if((!selection && !gl_framebuffer_target(reference)) ||
           (op==GlOperation::InvalidateFramebuffer && argument==2 && reference!=0x8d40)){
            error(0x500);return 0;
        }
        id=(op==GlOperation::ReadBuffer || reference==0x8ca8)?gl_.read_framebuffer:gl_.draw_framebuffer;
    }
    if(!id && (op==GlOperation::FramebufferRenderbuffer || op==GlOperation::FramebufferParameter ||
               selector==gl_framebuffer_parameter_ext)){
        error(selector==gl_framebuffer_parameter_ext?0x501:0x502);return 0;
    }
    auto found=gl_.framebuffers.find(id);
    if(id && selector==gl_framebuffer_named &&
       (found==gl_.framebuffers.end() || !found->second->bound)){error(0x502);return 0;}
    if(selector==gl_framebuffer_parameter_ext && found==gl_.framebuffers.end()){
        error(0x501);return 0;
    }
    auto* fb=id && found!=gl_.framebuffers.end()?found->second.get():nullptr;
    const auto object=[&]() -> GlFramebuffer& {
        if(!fb)fb=gl_.framebuffers.emplace(id,std::make_shared<GlFramebuffer>()).first->second.get();
        fb->bound=true;
        return *fb;
    };

    if(parameters){
        const bool default_parameter=argument>=gl_framebuffer_default_width && argument<=gl_framebuffer_default_fixed_locations;
        const unsigned index=argument-gl_framebuffer_default_width;
        if(query){
            if(output.size()<sizeof(unsigned))return 0;
            unsigned value=0;
            if(id && default_parameter)value=object().defaults[index];
            else{
                if(selector==gl_framebuffer_parameter_ext){error(0x500);return 0;}
                switch(argument){
                case 0xc32:value=!id;break; // GL_DOUBLEBUFFER
                case 0xc33:break; // GL_STEREO
                case 0x8b9a:value=0x1401;break; // GL_IMPLEMENTATION_COLOR_READ_TYPE
                case 0x8b9b:value=0x1908;break; // GL_IMPLEMENTATION_COLOR_READ_FORMAT
                case 0x80a8:case 0x80a9:{
                    const auto samples=!id?window_samples_:
                        gl_framebuffer_status(id,reference==0x8ca8 && !named)==0x8cd5?fb->samples:1U;
                    if(samples>1)value=argument==0x80a8?1:samples;
                    break;
                }
                default:error(id?0x500:0x502);return 0;
                }
            }
            std::memcpy(output.data(),&value,sizeof(value));
            return 1;
        }
        if(!default_parameter){error(0x500);return 0;}
        if(index<4 && u(3)>gl_framebuffer_limit(gl_max_framebuffer_width+index)){error(0x501);return 0;}
        object().defaults[index]=index==4?unsigned(u(3)!=0):u(3);
        return 0;
    }
    if(op==GlOperation::InvalidateFramebuffer){
        gl_invalidate_framebuffer(fb,args,data);
        return 0;
    }
    if(op==GlOperation::FramebufferRenderbuffer){
        if(u(3)!=0x8d41 ||
           (!gl_color_attachment_enum(argument) && argument!=gl_depth_attachment &&
             argument!=gl_stencil_attachment && argument!=0x821a)){error(0x500);return 0;}
        if(gl_color_attachment_enum(argument) && argument>=gl_color_attachment0+gl_draw_buffer_count){
            error(0x502);return 0;
        }
        const auto name=u(4);
        std::shared_ptr<GlRenderbuffer> renderbuffer;
        if(name){
            const auto rb=gl_.renderbuffers.find(name);
            if(rb==gl_.renderbuffers.end() || !rb->second || !rb->second->bound){error(0x502);return 0;}
            renderbuffer=rb->second;
        }
        auto& attachments=object().attachments;
        const auto set=[&](unsigned slot){
            if(!renderbuffer)attachments.erase(slot);
            else attachments.insert_or_assign(slot,GlAttachment{name,0,renderbuffer->texture,renderbuffer,0x8d41});
        };
        if(argument==0x821a){set(gl_depth_attachment);set(gl_stencil_attachment);}
        else set(argument);
        return 0;
    }

    const bool multiple=op==GlOperation::DrawBuffers;
    std::array<unsigned,gl_draw_buffer_count> targets{};
    const unsigned count=multiple?argument:1;
    if(count>targets.size() || (multiple && data.size()<count*sizeof(unsigned))){error(0x501);return 0;}
    if(multiple && count)std::memcpy(targets.data(),data.data(),count*sizeof(unsigned));
    if(!multiple)targets[0]=argument;
    const auto selected=std::span(targets).first(count);
    unsigned seen=0;
    for(unsigned target:selected){
        if(!target)continue;
        const bool attachment=gl_color_attachment_enum(target);
        const bool window=(target>=0x400 && target<=0x40c);
        if(!attachment && !window){error(0x500);return 0;}
        if(id){
            if(!attachment || target>=gl_color_attachment0+gl_draw_buffer_count){error(0x502);return 0;}
            const auto bit=1U<<(target-gl_color_attachment0);
            if(seen&bit){error(0x502);return 0;}
            seen|=bit;
        }else{
            if((multiple && target>=0x404 && target<=0x408) ||
               (op==GlOperation::ReadBuffer && target==0x408)){error(0x500);return 0;}
            if(attachment || target==0x401 || target==0x403 || target==0x407 || target>=0x409){
                error(0x502);return 0;
            }
            const unsigned mask=(gl_front_color_buffer(target)?1U:0U)|(gl_back_color_buffer(target)?2U:0U);
            if(seen&mask){error(0x502);return 0;}
            seen|=mask;
        }
    }
    if(id){
        auto& framebuffer=object();
        if(op==GlOperation::ReadBuffer)framebuffer.read_buffer=targets[0];
        else framebuffer.draw_buffers.assign(selected.begin(),selected.end());
    }else if(op==GlOperation::ReadBuffer)state_.read_buffer=targets[0];
    else state_.window_draw_buffers=targets;
    return 0;
}

void MetalGl::gl_invalidate_framebuffer(GlFramebuffer* fb,std::span<const std::uint64_t> args,
                                        std::span<const std::uint8_t> data){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto n=[&](unsigned i){return std::int64_t{std::bit_cast<int>(u(i))};};
    const bool partial=u(2)==1,discard=u(2)==2;
    // 先驗證整份清單，再提交 Metal 命令，避免無效列舉值破壞前面的附件。
    std::set<unsigned> slots;
    for(std::size_t i=0;i+sizeof(unsigned)<=data.size();i+=sizeof(unsigned)){
        unsigned slot=0;
        std::memcpy(&slot,data.data()+i,sizeof(slot));
        if(fb){
            if(slot!=gl_depth_attachment && slot!=gl_stencil_attachment &&
               !(discard?slot==gl_color_attachment0:gl_color_attachment_enum(slot))){error(0x500);return;}
            if(gl_color_attachment_enum(slot) && slot>=gl_color_attachment0+gl_draw_buffer_count){
                error(0x502);return;
            }
        }else{
            if(slot==0x1800)slot=0x402; // 雙緩衝視窗的 GL_COLOR 指向後方左色彩平面。
            else if(slot==0x1801)slot=gl_depth_attachment;
            else if(slot==0x1802)slot=gl_stencil_attachment;
            else if(discard || !((slot>=0x400 && slot<=0x403) || slot==0x1803 ||
                                 (slot>=0x409 && slot<=0x40c))){error(0x500);return;}
        }
        slots.insert(slot);
    }
    const auto region=[&](NSUInteger width,NSUInteger height){
        if(!partial)return MTLScissorRect{0,0,width,height};
        const auto x0=std::clamp(n(3),std::int64_t{0},static_cast<std::int64_t>(width));
        const auto y0=std::clamp(n(4),std::int64_t{0},static_cast<std::int64_t>(height));
        const auto x1=std::clamp(n(3)+n(5),x0,static_cast<std::int64_t>(width));
        const auto y1=std::clamp(n(4)+n(6),y0,static_cast<std::int64_t>(height));
        return MTLScissorRect{static_cast<NSUInteger>(x0),fb?static_cast<NSUInteger>(y0):height-static_cast<NSUInteger>(y1),
                              static_cast<NSUInteger>(x1-x0),static_cast<NSUInteger>(y1-y0)};
    };
    for(const auto slot:slots){
        GlAttachment* attachment=nullptr;
        if(fb){
            const auto found=fb->attachments.find(slot);
            if(found==fb->attachments.end() || !gl_refresh_attachment(found->second))continue;
            attachment=&found->second;
        }else if(slot==0x1803){
            if(accum_){const auto clip=region(width_,height_);if(clip.width && clip.height)accum_dispatch(0,0,{},clip);}
            continue;
        }else if(slot!=0x400 && slot!=0x402 && slot!=gl_depth_attachment && slot!=gl_stencil_attachment)continue;
        const bool depth=slot==gl_depth_attachment,stencil=slot==gl_stencil_attachment;
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
        MTLRenderPassAttachmentDescriptor* plane;
        if(depth)plane=pass.depthAttachment;
        else if(stencil)plane=pass.stencilAttachment;
        else plane=pass.colorAttachments[0];
        if(attachment)gl_target_plane(plane,*attachment,attachment->layer,attachment->layered);
        else plane.texture=gl_window_render_texture(depth || stencil?depth_:slot==0x400?front_:color_);
        const auto texture=plane.texture;
        if(!texture)continue;
        if(depth && texture.pixelFormat!=MTLPixelFormatDepth32Float && texture.pixelFormat!=MTLPixelFormatDepth32Float_Stencil8)continue;
        if(stencil && texture.pixelFormat!=MTLPixelFormatStencil8 && texture.pixelFormat!=MTLPixelFormatDepth32Float_Stencil8)continue;
        if(!depth && !stencil && (texture.pixelFormat==MTLPixelFormatDepth32Float ||
           texture.pixelFormat==MTLPixelFormatDepth32Float_Stencil8 || texture.pixelFormat==MTLPixelFormatStencil8))continue;
        const auto width=std::max<NSUInteger>(1,texture.width>>plane.level);
        const auto height=std::max<NSUInteger>(1,texture.height>>plane.level);
        const auto clip=region(width,height);
        if(!clip.width || !clip.height)continue;
        const unsigned layers=attachment?attachment->layer_count:1;
        const auto lease=attachment?attachment->texture.lease:std::shared_ptr<GpuMemoryReservation>{};
        if(attachment)gl_attachment_written(*attachment);
        if(clip.width==width && clip.height==height){
            plane.loadAction=MTLLoadActionDontCare;
            plane.storeAction=MTLStoreActionDontCare;
            if(layers>1)pass.renderTargetArrayLength=layers;
            begin_commands(true,"framebuffer_invalidate");
            if(lease)pending_leases_.push_back(lease);
            MetalEncoderScope scope{[commands_ renderCommandEncoderWithDescriptor:pass]};
        }else{
            // Metal 只提供整個平面的 DontCare。以範圍清除保留範圍外的內容，並略過 GL 寫入遮罩。
            const auto* integer=gl_integer_color(texture.pixelFormat);
            const auto type=integer?(integer->signed_values?0x1404U:0x1405U):0x1406U;
            gl_clear_surface(plane,depth?0x1801U:stencil?0x1802U:0x1800U,type,15,{},0,0,clip,lease,layers);
        }
    }
}
