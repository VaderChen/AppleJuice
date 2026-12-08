GlVolumeLevel MetalGl::make_gl_volume(unsigned width,unsigned height,unsigned depth,unsigned internal,MTLPixelFormat format,
                                     unsigned texel,unsigned levels,bool viewable){
    GlVolumeLevel image{nil,{},0,width,height,depth,internal};
    if(!width || !height || !depth)return image;

    auto descriptor=[MTLTextureDescriptor new];
    descriptor.textureType=MTLTextureType3D;
    descriptor.pixelFormat=format;
    descriptor.width=width;
    descriptor.height=height;
    descriptor.depth=depth;
    descriptor.mipmapLevelCount=levels;
    descriptor.storageMode=MTLStorageModeShared;
    descriptor.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget;
    if(gl_image_format(gl_sized_image_format(internal)))descriptor.usage|=MTLTextureUsageShaderWrite|MTLTextureUsagePixelFormatView;
    descriptor.usage|=gl_native_image_atomic_usage(device_,internal);
    if(viewable)descriptor.usage|=MTLTextureUsagePixelFormatView;
    std::uint64_t allocation=0;
    for(unsigned mip=0;mip<levels;++mip)
        allocation+=std::uint64_t{std::max(1U,width>>mip)}*std::max(1U,height>>mip)*std::max(1U,depth>>mip)*texel;
    image.lease=reserve_gpu_memory(allocation);
    image.native=[device_ newTextureWithDescriptor:descriptor];
    if(!image.native)throw std::bad_alloc{};
    return image;
}

const GlVolumeLevel& MetalGl::gl_volume_fallback(){
    if(!volume_fallback_.native){
        auto image=make_gl_volume(1,1,1,0x1908,MTLPixelFormatRGBA8Unorm,4,1);
        const std::array<std::uint8_t,4> black{0,0,0,255};
        [image.native replaceRegion:MTLRegionMake3D(0,0,0,1,1,1) mipmapLevel:0 slice:0 withBytes:black.data() bytesPerRow:4 bytesPerImage:4];
        volume_fallback_=std::move(image);
    }
    return volume_fallback_;
}

GlVolumeLevel MetalGl::sample_gl_volume(Texture& texture,unsigned min_filter){
    const auto first=texture.effective_base(),last=texture.effective_max();
    if(gl_indexed_image(texture,0x806f,first)){
        const auto image=gl_sample_indexed(texture,0x806f,min_filter);
        return image.native?image:gl_volume_fallback();
    }
    if(const auto compressed=gl_compressed_image(texture,0x806f,first)){
        const auto& image=*compressed;
        auto native=gl_sample_compressed(texture,min_filter,true);
        if(native)return {native,texture.compressed_lease,0,image.width,image.height,image.depth,image.format};
        return gl_volume_fallback();
    }
    const auto found=texture.volume_levels.find(first);
    if(found==texture.volume_levels.end() || !found->second.native)return gl_volume_fallback();
    const auto& base=found->second;
    const auto full=static_cast<unsigned>(std::bit_width(std::max({base.width,base.height,base.depth})));
    const auto count=min_filter<=0x2601?1U:std::min(full,last>=first?last-first+1:0U);
    if(!count)return gl_volume_fallback();
    if(count==1 && base.native.mipmapLevelCount==1)return base;
    auto& cached=texture.volume_mips;
    if(cached.native && cached.level==first && cached.native.mipmapLevelCount==count)return cached;
    bool same_chain=true;
    for(unsigned i=0;i<count;++i){
        const auto level=texture.volume_levels.find(first+i);
        if(level==texture.volume_levels.end())return gl_volume_fallback();
        const auto& image=level->second;
        if(!image.native || image.format!=base.format ||
           image.width!=std::max(1U,base.width>>i) ||
           image.height!=std::max(1U,base.height>>i) ||
           image.depth!=std::max(1U,base.depth>>i))return gl_volume_fallback();
        same_chain&=image.native==base.native && image.level==base.level+i;
    }
    auto image=base;
    if(same_chain){
        if(base.level || count!=base.native.mipmapLevelCount){
            image.native=[base.native newTextureViewWithPixelFormat:base.native.pixelFormat textureType:MTLTextureType3D
                                                            levels:NSMakeRange(base.level,count) slices:NSMakeRange(0,1)];
            if(!image.native)throw std::bad_alloc{};
        }
    }else{
        const auto storage=gl_texture_storage(base.format);
        image=make_gl_volume(base.width,base.height,base.depth,base.format,storage->format,storage->texel_size(),count);
        begin_commands(true,"mips");
        auto encoder=[commands_ blitCommandEncoder];
        MetalEncoderScope scope{encoder};
        for(unsigned i=0;i<count;++i){
            const auto& source=texture.volume_levels.at(first+i);
            [encoder copyFromTexture:source.native sourceSlice:0 sourceLevel:source.level sourceOrigin:MTLOriginMake(0,0,0)
                          sourceSize:MTLSizeMake(source.width,source.height,source.depth) toTexture:image.native
                    destinationSlice:0 destinationLevel:i destinationOrigin:MTLOriginMake(0,0,0)];
            pending_leases_.push_back(source.lease);
        }
        pending_leases_.push_back(image.lease);
    }
    image.level=first;
    cached=image;
    return image;
}

bool MetalGl::generate_gl_volume_mips(Texture& texture,bool automatic){
    const auto first=texture.effective_base();
    if(gl_generate_compressed_mips(texture,first,automatic))return true;
    const auto last=automatic?(texture.immutable_levels?texture.immutable_levels-1:UINT32_MAX):texture.effective_max();
    const auto found=texture.volume_levels.find(first);
    if(found==texture.volume_levels.end() || !found->second.native || last<first)return false;
    const auto base=found->second;
    const auto full=static_cast<unsigned>(std::bit_width(std::max({base.width,base.height,base.depth})));
    const auto count=std::min(full-1,last-first)+1;
    if(count==1)return true;
    if(texture.immutable_levels)return gl_generate_native_mips(base,count,1,"mips");
    const auto storage=gl_texture_storage(base.format);
    auto image=make_gl_volume(base.width,base.height,base.depth,base.format,storage->format,storage->texel_size(),count);
    auto levels=texture.volume_levels;
    for(unsigned i=0;i<count;++i){
        levels.insert_or_assign(first+i,GlVolumeLevel{
            image.native,image.lease,i,std::max(1U,base.width>>i),std::max(1U,base.height>>i),std::max(1U,base.depth>>i),base.format});
    }
    begin_commands(true,"mips");
    auto encoder=[commands_ blitCommandEncoder];
    MetalEncoderScope scope{encoder};
    [encoder copyFromTexture:base.native sourceSlice:0 sourceLevel:base.level sourceOrigin:MTLOriginMake(0,0,0)
                  sourceSize:MTLSizeMake(base.width,base.height,base.depth) toTexture:image.native
            destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
    [encoder generateMipmapsForTexture:image.native];
    pending_leases_.push_back(base.lease);
    pending_leases_.push_back(image.lease);
    texture.volume_levels.swap(levels);
    for(unsigned mip=1;mip<count;++mip)gl_clear_indexed_image(texture,0x806f,first+mip);
    image.level=first;
    texture.volume_mips=std::move(image);
    return true;
}

void MetalGl::gl_volume_texture(GlOperation op,std::span<const std::uint64_t> args,std::span<const std::uint8_t> data,
                               Texture* object,bool probe,unsigned convolution_dimensions){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const bool define=op==GlOperation::TexImage3D;
    const bool proxy=define && u(0)==0x8070;
    const bool array=!define && object && (u(0)==gl_texture_2d_array || u(0)==gl_texture_cube_array);
    if(u(0)!=0x806f && !proxy && !array){error(0x500);return;}
    const auto maximum=array?16384U:max_volume_size;
    const auto level=u(1),depth=u(define?5:7);
    const GlConvolutionExtent source{u(define?3:5),u(define?4:6)};
    const auto border=define?u(6):0U;
    if(level>=static_cast<unsigned>(std::bit_width(maximum)) || source.width>INT32_MAX ||
       source.height>INT32_MAX || depth>INT32_MAX || border>1){error(0x501);return;}
    auto& texture=object?*object:volume_at_unit(gl_.active_texture);
    if(define && !proxy && texture.immutable_levels){error(0x502);return;}
    const auto* indexed=define?nullptr:gl_indexed_image(texture,u(0),level);
    const auto index_format=define?u(2):indexed?indexed->format:0U;
    if(gl_index_bits(index_format) || index_format==0x1900){
        gl_index_texture(texture,u(0),index_format,{level,define?0U:u(2),define?0U:u(3),define?0U:u(4),
            source.width,source.height,depth},u(define?7:8),u(define?8:9),data,define,probe,border);
        return;
    }
    const auto previous=texture.volume_levels.find(level);
    const auto compressed=gl_compressed_image(texture,u(0),level);
    if(!define && previous==texture.volume_levels.end() && !compressed && !(probe && compiling_ && !replaying_)){
        error(0x502);return;
    }
    const auto internal=define?u(2):compressed?compressed->format:
        previous!=texture.volume_levels.end()?previous->second.format:0x8058U;
    const bool blocks=define?gl_bptc_format(internal):compressed!=nullptr;
    const auto encoding=gl_compressed_float(internal)?10U:28U;
    const auto storage=gl_texture_storage(blocks?(encoding==10?0x881a:0x8058U):internal);
    if(!storage){error(0x501);return;}
    const auto format=u(define?7:8),type=u(define?8:9);
    if(const auto invalid=pixel_format_error(format,type)){error(invalid);return;}
    if(format==0x1902 || format==0x1901 || storage->format==MTLPixelFormatDepth32Float){error(0x502);return;}
    const auto [width,height]=convolution_extent(source,active_convolution(convolution_dimensions));
    const auto limit=max_volume_size>>level;
    const bool fits=!border && width<=limit && height<=limit && depth<=limit;
    if(proxy){
        if(probe)return;
        TextureLevelInfo info{};
        if(fits){
            info=gl_level_info(width,height,depth,internal,storage->format);
        }
        proxy_levels_[level+32]=info;
        return;
    }
    if(define && !fits){error(border?0x502:0x501);return;}
    const auto x=define?0U:u(2),y=define?0U:u(3),z=define?0U:u(4);
    if(probe && !define && compiling_ && !replaying_)return;
    GlVolumeLevel image;
    if(!define){
        if(blocks){
            const auto& blocks_image=*compressed;
            image={nil,{},level,blocks_image.width,blocks_image.height,blocks_image.depth,blocks_image.format};
        }else image=previous->second;
        if(x>image.width || width>image.width-x || y>image.height || height>image.height-y ||
           z>image.depth || depth>image.depth-z){error(0x501);return;}
        if(!width || !height || !depth)return;
        if(blocks && (x || y) && !gl_compressed_region(*compressed,x,y,width,height)){error(0x502);return;}
        if(!probe && data.empty()){error(0x502);return;}
    }
    if(probe)return;

    const auto texel=storage->texel_size();
    const auto row=static_cast<std::size_t>(width)*texel;
    const auto plane=row*height;
    bool discarded=false;
    std::vector<std::uint8_t> pixels;
    if(!data.empty() && width && height && depth){
        const auto [stride,first]=volume_pixel_layout(false,source.width,source.height,format,type);
        if(first>data.size() || (depth>1 && stride>(data.size()-first)/(depth-1))){error(0x501);return;}
        if(!pixel_statistics_sink()){
            if(plane*depth>256U*1024U*1024U)throw std::bad_alloc{};
            pixels.resize(plane*depth);
        }
        for(unsigned slice=0;slice<depth;++slice){
            const auto decoded=unpack_image(source.width,source.height,format,type,data.subspan(first+slice*stride),
                                            false,false,true,convolution_dimensions);
            if(!decoded)return;
            discarded|=decoded->discarded;
            if(decoded->discarded)continue;
            for(std::size_t i=0;i<decoded->values.size()/4;++i){
                std::array<float,4> rgba;
                std::copy_n(decoded->values.data()+i*4,4,rgba.begin());
                if(gl_s3tc_rgb(internal))rgba[3]=1;
                gl_store_texture_pixel(*storage,internal,rgba,pixels.data()+slice*plane+i*texel);
            }
        }
    }
    if(discarded){
        if(!define)return;
        pixels.clear();
    }
    if(blocks){
        if(define){
            std::vector<std::uint8_t> encoded;
            if(!pixels.empty())encoded=gl_convert_texture_blocks(pixels,encoding,{width,height,depth},
                {0,0,0,width,height,depth},internal,{width,height,depth},1);
            gl_store_compressed(texture,level,internal,width,height,encoded,depth);
        }else gl_update_compressed_pixels(texture,{level,x,y,z,width,height,depth},pixels,encoding,texel);
        if(!discarded && level==texture.effective_base() && texture.generate_mipmap)gl_generate_compressed_mips(texture,level,true);
        return;
    }
    if(define)image=make_gl_volume(width,height,depth,internal,storage->format,texel,1);
    if(!pixels.empty()){
        if(!define)flush(true);
        [image.native replaceRegion:MTLRegionMake3D(x,y,z,width,height,depth) mipmapLevel:image.level slice:0
                          withBytes:pixels.data() bytesPerRow:row bytesPerImage:plane];
    }
    if(define){
        texture.volume_levels.insert_or_assign(level,std::move(image));
        gl_clear_indexed_image(texture,u(0),level);
        texture.compressed.erase(level);
        texture.compressed_texture=nil;
        texture.compressed_lease.reset();
    }
    texture.volume_mips={};
    if(!discarded && level==texture.effective_base() && texture.generate_mipmap)generate_gl_volume_mips(texture,true);
}
