Texture* MetalGl::gl_default_texture(unsigned target){
    if(const auto array=gl_texture_array_index(target);array!=3)return &array_defaults_[array];
    switch(target){
    case 0xde0:return &textures_[texture_1d_default];
    case 0xde1:return &textures_[0];
    case 0x806f:return &volume_default_;
    case gl_texture_cube:return &cube_default_;
    case gl_texture_buffer:return &texture_buffer_default_;
    case gl_texture_2d_ms:return &multisample_default_[0];
    case gl_texture_2d_ms_array:return &multisample_default_[1];
    default:return nullptr;
    }
}

Texture* MetalGl::gl_texture_for_command(unsigned selector,unsigned name,unsigned& target,bool level_query,Texture* uncreated){
    const auto binding_target=level_query && gl_is_cube_face(target)?gl_texture_cube:target;
    if(selector==gl_texture_bound || selector==gl_texture_unit){
        const auto unit=selector==gl_texture_unit?name-gl_texture0:gl_.active_texture;
        if(unit<gl_texture_unit_count)if(auto* texture=bound_texture(binding_target,unit))return texture;
        error(0x500);
        return nullptr;
    }
    if(selector==gl_texture_named){
        auto found=textures_.find(name);
        if(!name || name==UINT32_MAX || name==texture_1d_default || found==textures_.end() || !found->second.created){
            error(0x502);
            return nullptr;
        }
        target=found->second.target;
        if(level_query && target==gl_texture_cube)target=gl_cube_positive_x;
        return &found->second;
    }
    auto* default_object=gl_default_texture(binding_target);
    if(!default_object || (level_query && target==gl_texture_cube)){error(0x500);return nullptr;}
    if(!name)return default_object;
    if(name==UINT32_MAX || name==texture_1d_default){error(0x502);return nullptr;}
    if(!textures_.contains(name) && textures_.size()>=4096)throw std::bad_alloc{};
    const auto existing=textures_.find(name);
    if(existing!=textures_.end() && existing->second.target && existing->second.target!=binding_target){
        error(0x502);return nullptr;
    }
    if(uncreated)return existing!=textures_.end() && existing->second.created?&existing->second:uncreated;
    auto& texture=textures_[name];
    texture.created=true;
    texture.target=binding_target;
    return &texture;
}

MetalGl::TextureLevelInfo MetalGl::gl_level_info(unsigned width,unsigned height,unsigned depth,unsigned internal,MTLPixelFormat format){
    TextureLevelInfo info{};
    info.width=width;info.height=height;info.volume_depth=depth;info.format=internal;
    if(gl_compressed_block_bytes(internal)){
        info.bits=gl_compressed_bits(internal);info.compressed=true;
        info.compressed_bytes=gl_compressed_plane_bytes(internal,width,height)*depth;
    }else{
        const auto bits=gl_pixel_format_bits(format);
        std::copy_n(bits.begin(),info.bits.size(),info.bits.begin());
        info.depth=bits[4];
    }
    switch(internal){
    case 0x1906:info.bits={0,0,0,8};break;
    case 0x1909:info.bits={};info.luminance=8;break;
    case 0x190a:info.bits={0,0,0,8};info.luminance=8;break;
    case 0x8049:info.bits={};info.intensity=8;break;
    default:break;
    }
    return info;
}

static NSUInteger gl_native_texture_slices(id<MTLTexture> texture){
    switch(texture.textureType){
    case MTLTextureTypeCube:case MTLTextureTypeCubeArray:return gl_cube_face_count*texture.arrayLength;
    case MTLTextureType2DArray:case MTLTextureType2DMultisampleArray:return texture.arrayLength;
    default:return 1;
    }
}

GlVolumeLevel MetalGl::make_gl_texture_2d(unsigned width,unsigned height,unsigned internal,MTLPixelFormat format,
                                        unsigned texel,unsigned levels,unsigned target,unsigned layers,bool viewable){
    auto descriptor=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:width height:height mipmapped:levels>1];
    if(gl_is_texture_array(target)){
        const bool cube=target==gl_texture_cube_array;
        descriptor.textureType=cube?MTLTextureTypeCubeArray:MTLTextureType2DArray;
        descriptor.arrayLength=cube?layers/gl_cube_face_count:layers;
    }
    descriptor.mipmapLevelCount=levels;
    descriptor.storageMode=MTLStorageModeShared;
    descriptor.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget;
    if(gl_image_format(gl_sized_image_format(internal)))descriptor.usage|=MTLTextureUsageShaderWrite|MTLTextureUsagePixelFormatView;
    if(target!=gl_texture_cube_array)descriptor.usage|=gl_native_image_atomic_usage(device_,internal);
    if(viewable)descriptor.usage|=MTLTextureUsagePixelFormatView;
    std::uint64_t allocation=0;
    for(unsigned mip=0;mip<levels;++mip)
        allocation+=std::uint64_t{std::max(1U,width>>mip)}*std::max(1U,height>>mip)*texel*layers;
    auto lease=reserve_gpu_memory(allocation);
    auto native=[device_ newTextureWithDescriptor:descriptor];
    if(!native)throw std::bad_alloc{};
    return {native,std::move(lease),0,width,height,layers,internal};
}

void MetalGl::gl_immutable_texture_storage(std::span<const std::uint64_t> args){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto selector=u(0),name=u(1),dimensions=u(3),levels=u(4),internal=u(5);
    const auto width=u(6),height=u(7),depth=u(8);
    unsigned target=u(2);
    Texture* texture=nullptr;
    if(selector==gl_texture_named){
        texture=gl_texture_for_command(selector,name,target);
        if(!texture)return;
    }
    unsigned proxy_index=UINT32_MAX;
    if(selector==gl_texture_bound)switch(target){
    case 0x8063:target=0xde0;proxy_index=16;break;
    case 0x8064:target=0xde1;proxy_index=0;break;
    case 0x8070:target=0x806f;proxy_index=32;break;
    case gl_proxy_cube:target=gl_texture_cube;proxy_index=48;break;
    default:break;
    }
    const bool proxy=proxy_index!=UINT32_MAX;
    const bool volume=target==0x806f,cube=target==gl_texture_cube,one_d_array=target==gl_texture_1d_array;
    const bool cube_array=target==gl_texture_cube_array,array=gl_is_texture_array(target);
    if(dimensions==1?target!=0xde0:dimensions==2?target!=0xde1 && !cube && !one_d_array:!volume && !(array && !one_d_array)){
        error(selector==gl_texture_named?0x502:0x500);return;
    }
    if(selector==gl_texture_named_ext){
        if(!name){error(0x501);return;}
        if(name==UINT32_MAX || name==texture_1d_default){error(0x502);return;}
        if(const auto found=textures_.find(name);found!=textures_.end()){
            texture=&found->second;
            if(texture->target && texture->target!=target){error(0x502);return;}
        }else if(textures_.size()>=4096)throw std::bad_alloc{};
    }else if(!proxy && selector==gl_texture_bound){
        texture=bound_texture(target);
        if(texture==gl_default_texture(target)){error(0x502);return;}
    }
    if(texture && texture->immutable_levels){error(0x502);return;}
    if(!levels || levels>INT32_MAX || !width || !height || !depth || width>INT32_MAX || height>INT32_MAX || depth>INT32_MAX ||
       ((cube || cube_array) && width!=height) || (cube_array && depth%gl_cube_face_count)){error(0x501);return;}
    const auto image_height=one_d_array?1U:height;
    const auto layers=array?(one_d_array?height:depth):cube?gl_cube_face_count:1U;
    if(levels>static_cast<unsigned>(std::bit_width(std::max({width,image_height,volume?depth:1U})))){error(0x502);return;}
    const bool compressed=((target==0xde1 || cube || (array && !one_d_array)) && gl_compressed_block_bytes(internal)) || (volume && gl_bptc_format(internal));
    const auto storage=gl_image_texture_storage(internal);
    const bool unsized=internal<5 || (internal>=0x1900 && internal<=0x190a) || internal==0x8049;
    if(!compressed && (!storage || unsized || (volume && storage->format==MTLPixelFormatDepth32Float))){error(0x500);return;}
    const auto max_size=volume?max_volume_size:16384U;
    const bool fits=width<=max_size && image_height<=max_size && (!volume || depth<=max_size) && layers<=gl_texture_array_layers;
    if(proxy){
        for(unsigned mip=0;mip<std::min(levels,15U);++mip){
            const auto format=storage?storage->format:MTLPixelFormatInvalid;
            proxy_levels_[proxy_index+mip]=fits?gl_level_info(std::max(1U,width>>mip),
                std::max(1U,height>>mip),std::max(1U,depth>>mip),internal,format):TextureLevelInfo{};
        }
        return;
    }
    if(!fits){error(0x501);return;}

    // 所有層級一併配置成功後才替換舊影像，保留物件參數與目前綁定。
    Texture image;
    if(compressed){
        image.compressed_storage=std::make_shared<GlCompressedStorage>();
        for(unsigned mip=0;mip<levels;++mip){
            const auto planes=volume?std::max(1U,depth>>mip):layers;
            image.compressed_storage->levels.push_back(
                gl_make_compressed(internal,std::max(1U,width>>mip),std::max(1U,image_height>>mip),{},planes));
        }
    }else if(volume){
        const auto chain=make_gl_volume(width,height,depth,internal,storage->format,storage->texel_size(),levels,true);
        for(unsigned mip=0;mip<levels;++mip)
            image.volume_levels.emplace(mip,GlVolumeLevel{chain.native,chain.lease,mip,
                std::max(1U,width>>mip),std::max(1U,height>>mip),std::max(1U,depth>>mip),internal});
    }else if(cube){
        image.cube=std::make_shared<GlCubeStorage>();
        const auto chain=make_gl_cube(width,internal,levels);
        for(unsigned mip=0;mip<levels;++mip)image.cube->levels.emplace(mip,gl_cube_views(chain,mip));
    }else{
        auto chain=make_gl_texture_2d(width,image_height,internal,storage->format,storage->texel_size(),levels,target,layers,true);
        image.native=chain.native;
        image.lease=std::move(chain.lease);
        for(unsigned mip=0;mip<levels;++mip)image.formats.emplace(mip,internal);
    }
    if(!texture)texture=&textures_[name];
    texture->native=image.native;texture->lease=std::move(image.lease);
    texture->formats.swap(image.formats);
    texture->indexed.clear();
    texture->indexed_sample={};
    texture->sampled_palette.reset();
    texture->volume_levels.swap(image.volume_levels);
    texture->volume_mips={};
    texture->cube=std::move(image.cube);
    texture->compressed.clear();
    texture->compressed_storage=std::move(image.compressed_storage);
    texture->compressed_format=compressed?internal:0;
    texture->compressed_texture=nil;
    texture->compressed_lease.reset();
    texture->immutable_levels=levels;
    texture->view={0,levels,0,layers};
    texture->target=target;
    texture->created=true;
}

GlVolumeLevel MetalGl::sample_gl_texture_2d(Texture& texture,unsigned min_filter){
    const auto base=texture.effective_base(),max=texture.effective_max();
    if(!texture.indexed.empty()){
        const auto target=texture.indexed.begin()->first.first;
        if(gl_indexed_image(texture,target,base))return gl_sample_indexed(texture,target,min_filter);
    }
    const auto level=texture.formats.find(base);
    if(!texture.native || level==texture.formats.end() || base>=texture.native.mipmapLevelCount || max<base)return {};
    const auto levels=static_cast<unsigned>(texture.native.mipmapLevelCount);
    const auto last=min_filter<=0x2601?base:std::min(max,levels-1);
    const auto format=level->second;
    if(!texture.immutable_levels)for(unsigned mip=base+1;mip<=last;++mip){
        const auto next=texture.formats.find(mip);
        if(next==texture.formats.end() || next->second!=format)return {};
    }
    auto native=texture.native;
    if(base || (last+1<levels && min_filter>0x2601)){
        native=[native newTextureViewWithPixelFormat:native.pixelFormat textureType:native.textureType
            levels:NSMakeRange(base,last-base+1) slices:NSMakeRange(0,gl_native_texture_slices(native))];
        if(!native)throw std::bad_alloc{};
    }
    return {native,texture.lease,0,static_cast<unsigned>(native.width),static_cast<unsigned>(native.height),1,format};
}

bool MetalGl::gl_generate_native_mips(const GlVolumeLevel& image,unsigned count,unsigned slices,const char* label){
    if(count<=1)return true;
    if(image.native.pixelFormat==MTLPixelFormatDepth32Float)return false;
    auto native=image.native;
    if(image.level || count!=native.mipmapLevelCount){
        native=[native newTextureViewWithPixelFormat:native.pixelFormat textureType:native.textureType
            levels:NSMakeRange(image.level,count) slices:NSMakeRange(0,slices)];
        if(!native)throw std::bad_alloc{};
    }
    begin_commands(true,label);
    auto encoder=[commands_ blitCommandEncoder];
    MetalEncoderScope scope{encoder};
    [encoder generateMipmapsForTexture:native];
    pending_leases_.push_back(image.lease);
    return true;
}

bool MetalGl::gl_generate_texture_2d_mips(Texture& texture,bool automatic){
    const auto base=texture.effective_base();
    const auto level=texture.formats.find(base);
    if(!texture.native || level==texture.formats.end() || base>=texture.native.mipmapLevelCount)return false;
    const auto last=std::min(automatic?UINT32_MAX:texture.effective_max(),static_cast<unsigned>(texture.native.mipmapLevelCount)-1);
    if(last<base)return true;
    const GlVolumeLevel image{texture.native,texture.lease,base,0,0,1,level->second};
    if(!gl_generate_native_mips(image,last-base+1,static_cast<unsigned>(gl_native_texture_slices(texture.native)),"mips"))return false;
    bool cleared_compressed=false;
    for(unsigned mip=base+1;mip<=last;++mip){
        texture.formats.insert_or_assign(mip,image.format);
        cleared_compressed|=texture.compressed.erase(mip)!=0;
        if(!texture.indexed.empty())gl_clear_indexed_image(texture,texture.indexed.begin()->first.first,mip);
    }
    if(cleared_compressed){texture.compressed_texture=nil;texture.compressed_lease.reset();}
    return true;
}
