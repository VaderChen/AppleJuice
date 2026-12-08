bool MetalGl::gl_multisample_array_supported()const{
    return [device_ supportsFamily:MTLGPUFamilyApple7] || [device_ supportsFamily:MTLGPUFamilyMac2];
}

Texture MetalGl::gl_multisample_texture(MTLPixelFormat format,unsigned width,unsigned height,
                                       unsigned layers,unsigned samples,bool array,unsigned bytes){
    auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:width height:height mipmapped:NO];
    desc.textureType=array?MTLTextureType2DMultisampleArray:MTLTextureType2DMultisample;
    desc.arrayLength=layers;
    desc.sampleCount=samples;
    desc.storageMode=MTLStorageModePrivate;
    desc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead|MTLTextureUsagePixelFormatView;
    Texture texture;
    texture.lease=reserve_gpu_memory(std::uint64_t{width}*height*layers*samples*bytes);
    texture.native=[device_ newTextureWithDescriptor:desc];
    if(!texture.native)throw std::bad_alloc{};
    return texture;
}

void MetalGl::gl_multisample_storage(std::span<const std::uint64_t> args){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto flags=u(0),name=u(1),samples=u(3),internal=u(4),width=u(5),height=u(6),layers=u(7);
    const bool immutable=flags&gl_ms_immutable,named=flags&gl_ms_named,has_target=flags&gl_ms_named_target,array=flags&gl_ms_array;
    const auto expected=array?gl_texture_2d_ms_array:gl_texture_2d_ms;
    const auto proxy_target=array?gl_proxy_2d_ms_array:gl_proxy_2d_ms;
    const bool proxy=!named && u(2)==proxy_target;
    if((!named || has_target) && u(2)!=expected && !proxy){error(0x500);return;}
    auto* object=proxy || named?nullptr:bound_texture(expected);
    if(named){
        const auto found=textures_.find(name);
        if(!name || found==textures_.end() || (!has_target && !found->second.created) ||
           (found->second.target && found->second.target!=expected)){error(0x502);return;}
        object=&found->second;
    }
    if(!samples || samples>INT32_MAX || width>INT32_MAX || height>INT32_MAX || layers>INT32_MAX ||
       (immutable && (!width || !height || !layers))){error(0x501);return;}
    if(object && (object->multisample.immutable || (immutable && object==&multisample_default_[array]))){error(0x502);return;}
    const auto format=gl_multisample_format(internal);
    if(!format || (immutable && (internal==0x1907 || internal==0x1908 || internal==0x1902 || internal==0x84f9))){error(0x500);return;}
    const auto actual=!array || gl_multisample_array_supported()?gl_format_samples(*format,samples):0;
    const auto bits=format->bits;
    if(width>16384 || height>16384 || layers>2048 || !actual){
        if(proxy)multisample_proxy_[array]={};
        else error(width>16384 || height>16384 || layers>2048?0x501:0x502);
        return;
    }
    const bool fixed=u(8)!=0;
    if(proxy){
        auto& info=multisample_proxy_[array];
        info.width=width;info.height=height;info.volume_depth=layers;info.format=internal;
        std::copy_n(bits.begin(),info.bits.size(),info.bits.begin());info.depth=bits[4];
        info.samples=actual;info.fixed_samples=fixed;
        return;
    }
    Texture image;
    if(width && height && layers)image=gl_multisample_texture(format->format,width,height,layers,actual,array,format->bytes);
    object->formats[0]=internal;
    object->native=image.native;object->lease=std::move(image.lease);
    object->target=expected;object->created=true;
    object->multisample={width,height,layers,actual,fixed,immutable};
}

const Texture& MetalGl::gl_multisample_sampler(const GlslSampler& sampler,unsigned unit){
    const bool array=sampler.multisample_array();
    const auto target=array?gl_texture_2d_ms_array:gl_texture_2d_ms;
    auto& bound=*bound_texture(target,unit);
    if(bound.native)return bound;
    auto& fallback=multisample_fallback_[sampler.type-0x9108];
    if(!fallback.native){
        const auto scalar=(sampler.type-0x9108)%3;
        const auto format=scalar==1?MTLPixelFormatRGBA8Sint:scalar==2?MTLPixelFormatRGBA8Uint:MTLPixelFormatRGBA8Unorm;
        const auto samples=gl_max_samples();
        if(!samples || (array && !gl_multisample_array_supported()))throw std::invalid_argument("Metal 不支援 GLSL 多重取樣貼圖目標");
        auto texture=gl_multisample_texture(format,1,1,1,samples,array,4);
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];auto attachment=pass.colorAttachments[0];
        attachment.texture=texture.native;attachment.loadAction=MTLLoadActionClear;attachment.storeAction=MTLStoreActionStore;
        attachment.clearColor=MTLClearColorMake(0,0,0,1);
        begin_commands(true,"gl_multisample_default");
        end_open_render("gl_multisample_default");
        auto encoder=[commands_ renderCommandEncoderWithDescriptor:pass];
        if(!encoder)throw std::runtime_error("Metal 多重取樣預設貼圖初始化失敗");
        [encoder endEncoding];
        fallback=std::move(texture);
    }
    return fallback;
}
