void MetalGl::gl_clear_framebuffer(unsigned framebuffer,unsigned mask,unsigned first_color,unsigned last_color,
                                   unsigned type,const std::array<std::uint32_t,4>& color,double depth,unsigned stencil){
    if(gl_framebuffer_status(framebuffer,false)!=0x8cd5){error(0x506);return;}
    const auto* fb=framebuffer?gl_.framebuffers.at(framebuffer).get():nullptr;
    if(fb && fb->attachments.empty())return;
    const unsigned width=fb?fb->width:width_,height=fb?fb->height:height_;
    const auto stencil_mask=state_.stencil.front.write_mask&255U;
    auto clip=scissor(state_.viewports[0].scissor_enabled,width,height);
    if(!clip.width || !clip.height)return;
    // FBO 的客體下緣對應到 Metal 貼圖的第一列；視窗則沿用 scissor() 的翻轉。
    if(fb)clip.y=height-clip.y-clip.height;
    const auto clamped_depth=std::clamp(depth,0.,1.);
    const auto clear=[&](MTLRenderPassAttachmentDescriptor* target,unsigned buffer,unsigned slot,id<MTLTexture> window,unsigned color_mask=0){
        if(fb){
            const auto found=fb->attachments.find(slot);
            if(found==fb->attachments.end())return;
            const auto& attachment=found->second;
            gl_attachment_written(attachment);
            gl_target_plane(target,attachment,attachment.layer,attachment.layered);
            gl_clear_surface(target,buffer,type,color_mask,color,clamped_depth,stencil,clip,
                             attachment.texture.lease,attachment.layer_count,stencil_mask);
        }else if(window){
            target.texture=gl_window_render_texture(window);
            gl_clear_surface(target,buffer,type,color_mask,color,clamped_depth,stencil,clip,{},1,stencil_mask);
        }
    };
    if(mask&0x4000){
        if(fb){
            for(unsigned i=first_color;i<std::min<std::size_t>(last_color,fb->draw_buffers.size());++i){
                const auto color_mask=state_.draw_buffers[i].color_mask;
                if(fb->draw_buffers[i] && color_mask)
                    clear([MTLRenderPassColorAttachmentDescriptor new],0x1800,fb->draw_buffers[i],nil,color_mask);
            }
        }else{
            for(unsigned i=first_color;i<std::min<std::size_t>(last_color,state_.window_draw_buffers.size());++i){
                const auto selected=state_.window_draw_buffers[i];
                const auto color_mask=state_.draw_buffers[i].color_mask;
                if(!color_mask)continue;
                if(gl_front_color_buffer(selected))clear([MTLRenderPassColorAttachmentDescriptor new],0x1800,0,front_,color_mask);
                if(gl_back_color_buffer(selected))clear([MTLRenderPassColorAttachmentDescriptor new],0x1800,0,color_,color_mask);
            }
        }
    }
    if((mask&0x100) && state_.depth_write)clear([MTLRenderPassDepthAttachmentDescriptor new],0x1801,0x8d00,depth_);
    if((mask&0x400) && (state_.stencil.front.write_mask&255U))
        clear([MTLRenderPassStencilAttachmentDescriptor new],0x1802,0x8d20,depth_);
}

void MetalGl::gl_clear_surface(MTLRenderPassAttachmentDescriptor* target,unsigned buffer,unsigned type,unsigned color_mask,
                               const std::array<std::uint32_t,4>& color,double depth,unsigned stencil,MTLScissorRect clip,
                               const std::shared_ptr<GpuMemoryReservation>& lease,unsigned layers,unsigned stencil_mask,
                               std::span<const MTLScissorRect> more){
    // more：同一個 pass 內除 clip 外另外要清除的剪裁範圍（D3D12 的清除矩形清單）。
    const auto texture=target.texture;
    const auto width=std::max(1U,static_cast<unsigned>(texture.width>>target.level));
    const auto height=std::max(1U,static_cast<unsigned>(texture.height>>target.level));
    const bool color_plane=buffer==0x1800,depth_plane=buffer==0x1801;
    const auto* integer=color_plane?gl_integer_color(texture.pixelFormat):nullptr;
    if(color_plane && type!=(integer?(integer->signed_values?0x1404U:0x1405U):0x1406U))return;
    // 清除色依附件的表示法轉換，與片段著色的色彩箝位分開。
    auto color_words=color;
    // 有號正規化附件的範圍是 -1～1，由附件格式自行箝位。
    if(color_plane && !integer && !gl_float_color(texture.pixelFormat) && !gl_snorm_color(texture.pixelFormat))
        color_words=std::bit_cast<std::array<std::uint32_t,4>>(clamp_rgba(std::bit_cast<Vec>(color)));
    const bool full_write=clip.width==width && clip.height==height &&
        (color_plane?color_mask==15 && !integer:depth_plane || stencil_mask==255);
    if(layers>1 && !full_write){
        // 遮罩或剪裁需要 shader 寫入；每次沿用同一原生清除管線，只切換附件的圖層。
        for(unsigned layer=0;layer<layers;++layer){
            if(texture.textureType==MTLTextureType3D)target.depthPlane=layer;
            else target.slice=layer;
            gl_clear_surface(target,buffer,type,color_mask,color,depth,stencil,clip,lease,1,stencil_mask,more);
        }
        return;
    }
    target.loadAction=full_write?MTLLoadActionClear:MTLLoadActionLoad;
    target.storeAction=MTLStoreActionStore;
    gl_window_resolve_attachment(target);
    auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
    if(layers>1)pass.renderTargetArrayLength=layers;
    if(color_plane){
        auto attachment=static_cast<MTLRenderPassColorAttachmentDescriptor*>(target);
        const auto rgba=std::bit_cast<Vec>(color_words);
        attachment.clearColor=MTLClearColorMake(rgba[0],rgba[1],rgba[2],rgba[3]);
        [pass.colorAttachments setObject:attachment atIndexedSubscript:0];
    }else if(depth_plane){
        auto attachment=static_cast<MTLRenderPassDepthAttachmentDescriptor*>(target);
        attachment.clearDepth=depth;
        pass.depthAttachment=attachment;
    }else{
        auto attachment=static_cast<MTLRenderPassStencilAttachmentDescriptor*>(target);
        attachment.clearStencil=stencil&255U;
        pass.stencilAttachment=attachment;
    }
    begin_commands(true,"clear");
    if(lease)pending_leases_.push_back(lease);
    auto encoder=[commands_ renderCommandEncoderWithDescriptor:pass];
    MetalEncoderScope scope{encoder};
    if(full_write)return;

    const auto key="clear:"+std::to_string(buffer)+":"+std::to_string(texture.pixelFormat)+":"+
                   std::to_string(texture.sampleCount)+":"+std::to_string(color_mask);
    id<MTLRenderPipelineState> pipeline=nil;
    if(const auto cached=gl_pipelines_.get(key))pipeline=*cached;
    else{
        auto descriptor=[MTLRenderPipelineDescriptor new];
        descriptor.vertexFunction=[library_ newFunctionWithName:@"blit_vertex"];
        descriptor.rasterSampleCount=texture.sampleCount;
        if(color_plane){
            NSString* function=integer?(integer->signed_values?@"gl_clear_sint":@"gl_clear_uint"):@"gl_clear_float";
            descriptor.fragmentFunction=[library_ newFunctionWithName:function];
            descriptor.colorAttachments[0].pixelFormat=texture.pixelFormat;
            descriptor.colorAttachments[0].writeMask=gl_color_write_mask(color_mask);
        }else if(depth_plane){
            descriptor.depthAttachmentPixelFormat=texture.pixelFormat;
            descriptor.fragmentFunction=[library_ newFunctionWithName:@"gl_clear_depth"];
        }else descriptor.stencilAttachmentPixelFormat=texture.pixelFormat;
        NSError* failure=nil;
        pipeline=[device_ newRenderPipelineStateWithDescriptor:descriptor error:&failure];
        if(!pipeline)throw std::runtime_error(std::string("OpenGL framebuffer 清除 pipeline：")+failure.localizedDescription.UTF8String);
        gl_pipelines_.put(key,pipeline);
    }
    [encoder setRenderPipelineState:pipeline];
    if(color_plane){
        // 整數輸出直接使用 GPU 的整數附件格式，保留 32 位元的每一位。
        [encoder setFragmentBytes:color_words.data() length:sizeof(color_words) atIndex:0];
    }else{
        auto descriptor=[MTLDepthStencilDescriptor new];
        descriptor.depthCompareFunction=MTLCompareFunctionAlways;
        if(depth_plane){
            descriptor.depthWriteEnabled=YES;
            const auto value=static_cast<float>(depth);
            [encoder setFragmentBytes:&value length:sizeof(value) atIndex:0];
        }else{
            auto face=[MTLStencilDescriptor new];
            face.stencilCompareFunction=MTLCompareFunctionAlways;
            face.depthStencilPassOperation=MTLStencilOperationReplace;
            face.writeMask=stencil_mask;
            descriptor.frontFaceStencil=descriptor.backFaceStencil=face;
            [encoder setStencilReferenceValue:stencil&255U];
        }
        [encoder setDepthStencilState:cached_depth_state(descriptor)];
    }
    [encoder setScissorRect:clip];
    [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    for(const auto& rect:more){[encoder setScissorRect:rect];[encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];}
}
