MetalGl::GlAttachmentRoots MetalGl::gl_attachment_roots(const GlDrawAttachments& attachments){
    GlAttachmentRoots roots{};
    for(unsigned i=0;i<attachments.size();++i){
        if(const auto* image=attachments[i])roots[i]=gl_image_root(image->texture.native);
    }
    return roots;
}

void MetalGl::gl_snapshot_feedback(GlDrawTexture& binding,const GlAttachmentRoots& roots,
                                   std::vector<GlTextureSnapshot>& copies){
    // 預設 framebuffer 的色彩與深度由後端持有，不會成為客體紋理。
    if(!gl_.draw_framebuffer)return;
    const auto source=binding.native;
    if(!source || std::ranges::find(roots,gl_image_root(source))==roots.end())return;
    if(const auto found=std::ranges::find(copies,source,&GlTextureSnapshot::source);found!=copies.end()){
        binding.native=found->native;
        binding.lease=found->lease;
        return;
    }

    // Apple GPU 不能同時把附件綁成取樣資源。保留取樣 view 的所有 mip、切片和樣本，
    // 讓片段讀到該次繪製前的內容，也保留不重疊讀寫及逐 texel 的讀改寫語義。
    auto descriptor=[MTLTextureDescriptor new];
    descriptor.textureType=source.textureType;
    descriptor.pixelFormat=source.pixelFormat;
    descriptor.width=source.width;
    descriptor.height=source.height;
    descriptor.depth=source.depth;
    descriptor.mipmapLevelCount=source.mipmapLevelCount;
    descriptor.arrayLength=source.arrayLength;
    descriptor.sampleCount=source.sampleCount;
    descriptor.storageMode=MTLStorageModePrivate;
    descriptor.hazardTrackingMode=MTLHazardTrackingModeTracked;
    descriptor.usage=MTLTextureUsageShaderRead|MTLTextureUsagePixelFormatView|(source.usage&MTLTextureUsageRenderTarget);
    const auto allocation=[device_ heapTextureSizeAndAlignWithDescriptor:descriptor];
    if(!allocation.size)throw std::bad_alloc{};
    auto lease=reserve_gpu_memory(allocation.size);
    auto copy=[device_ newTextureWithDescriptor:descriptor];
    if(!copy)throw std::bad_alloc{};

    const NSUInteger slices=gl_native_texture_slices(source),levels=source.mipmapLevelCount;
    const auto swizzle=source.swizzle;
    id<MTLTexture> raw=source,sampled=copy;
    if(swizzle.red!=MTLTextureSwizzleRed || swizzle.green!=MTLTextureSwizzleGreen ||
       swizzle.blue!=MTLTextureSwizzleBlue || swizzle.alpha!=MTLTextureSwizzleAlpha){
        const auto mips=NSMakeRange(0,levels),layers=NSMakeRange(0,slices);
        raw=[source newTextureViewWithPixelFormat:source.pixelFormat textureType:source.textureType
            levels:mips slices:layers swizzle:MTLTextureSwizzleChannelsDefault];
        sampled=[copy newTextureViewWithPixelFormat:copy.pixelFormat textureType:copy.textureType
            levels:mips slices:layers swizzle:swizzle];
        if(!raw || !sampled)throw std::bad_alloc{};
    }
    copies.push_back({source,sampled,lease});
    begin_commands(true,"copy");
    pending_leases_.push_back(binding.lease);
    pending_leases_.push_back(lease);
    auto blit=blit_encoder();
    MetalEncoderScope scope{blit};
    [blit copyFromTexture:raw sourceSlice:0 sourceLevel:0 toTexture:copy destinationSlice:0
         destinationLevel:0 sliceCount:slices levelCount:levels];
    binding.native=sampled;
    binding.lease=std::move(lease);
}

bool MetalGl::gl_prepare_draw_texture(GlDrawTexture& binding,const GlslSampler& sampler,unsigned unit,
                                     const GlAttachmentRoots& roots,std::vector<GlTextureSnapshot>& copies){
    if(sampler.buffer()){
        auto& texture=*bound_texture(gl_texture_buffer,unit);
        const auto& source=texture.buffer_texture.source;
        if(source && source->mapping.blocks_use()){error(0x502);return false;}
        const auto view=sample_gl_texture_buffer(texture,sampler.type);
        binding.native=view.native;
        binding.buffer=view.resource;
        return true;
    }
    if(sampler.multisample()){
        const auto& image=gl_multisample_sampler(sampler,unit);
        auto& texture=*bound_texture(sampler.multisample_array()?gl_texture_2d_ms_array:gl_texture_2d_ms,unit);
        binding.native=image.native;
        binding.lease=image.lease;
        if(texture.native)binding.native=gl_swizzled_texture(texture,binding.native);
        gl_snapshot_feedback(binding,roots,copies);
        return true;
    }
    const auto array_target=sampler.texture_array_target();
    auto& fallback=textures_.at(UINT32_MAX);
    const auto ordinary=textures_.find(gl_.texture_units[unit]);
    auto& texture=sampler.volume()?volume_at_unit(unit):sampler.cube()?*bound_texture(gl_texture_cube,unit):
        array_target?*bound_texture(array_target,unit):sampler.one_d()?*bound_texture(0xde0,unit):
        ordinary!=textures_.end()?ordinary->second:fallback;
    const auto& sampling=gl_sampling_state(texture,unit);
    if(sampler.volume()){
        const auto image=sample_gl_volume(texture,sampling.min);
        binding.native=image.native;
        binding.lease=image.lease;
    }else if(sampler.cube()){
        const auto image=sample_gl_cube(texture,sampling.min);
        binding.native=image.native;
        binding.lease=image.lease;
    }else if(gl_compressed_image(texture,texture.target,texture.effective_base())){
        binding.native=gl_sample_compressed(texture,sampling.min);
        binding.lease=texture.compressed_lease;
    }else{
        const auto image=sample_gl_texture_2d(texture,sampling.min);
        binding.native=image.native;
        binding.lease=image.lease;
    }
    const bool complete=binding.native && binding.native!=volume_fallback_.native &&
        binding.native!=cube_fallback_.native && binding.native!=fallback.native;
    if(!binding.native){
        binding.native=array_target?gl_texture_array_fallback(array_target):fallback.native;
        binding.lease=fallback.lease;
    }
    if(complete){
        binding.native=gl_swizzled_texture(texture,binding.native);
        gl_snapshot_feedback(binding,roots,copies);
    }
    auto descriptor=gl_sampler_descriptor(complete?sampling:static_cast<const GlSamplerParameters&>(fallback),binding.native);
    descriptor.supportArgumentBuffers=YES;
    binding.sampler=cached_sampler(descriptor);
    return true;
}
