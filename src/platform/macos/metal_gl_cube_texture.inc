GlVolumeLevel MetalGl::make_gl_cube(unsigned size,unsigned internal,unsigned levels){
    const auto storage=*gl_image_texture_storage(internal);
    auto descriptor=[MTLTextureDescriptor textureCubeDescriptorWithPixelFormat:storage.format
        size:size mipmapped:levels>1];
    descriptor.mipmapLevelCount=levels;
    descriptor.storageMode=MTLStorageModeShared;
    descriptor.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget|MTLTextureUsagePixelFormatView;
    if(gl_image_format(gl_sized_image_format(internal)))descriptor.usage|=MTLTextureUsageShaderWrite;
    std::uint64_t allocation=0;
    for(unsigned mip=0;mip<levels;++mip){
        const auto edge=std::max(1U,size>>mip);
        allocation+=std::uint64_t{edge}*edge*gl_cube_face_count*storage.texel_size();
    }
    auto lease=reserve_gpu_memory(allocation);
    auto native=[device_ newTextureWithDescriptor:descriptor];
    if(!native)throw std::bad_alloc{};
    return {native,std::move(lease),0,size,size,gl_cube_face_count,internal};
}

GlCubeLevel MetalGl::gl_cube_views(const GlVolumeLevel& cube,unsigned mip){
    GlCubeLevel level{};
    const auto range=NSMakeRange(mip,1);
    level.cube=cube;
    level.cube.level=mip;
    level.cube.width=level.cube.height=std::max(1U,cube.width>>mip);
    level.layered_view=[cube.native newTextureViewWithPixelFormat:cube.native.pixelFormat
        textureType:MTLTextureType2DArray levels:range slices:NSMakeRange(0,gl_cube_face_count)];
    if(!level.layered_view)throw std::bad_alloc{};
    for(unsigned face=0;face<gl_cube_face_count;++face){
        auto view=[cube.native newTextureViewWithPixelFormat:cube.native.pixelFormat
            textureType:MTLTextureType2D levels:range slices:NSMakeRange(face,1)];
        if(!view)throw std::bad_alloc{};
        level.faces[face]={view,cube.lease,0,level.cube.width,level.cube.height,1,cube.format};
    }
    return level;
}

GlCubeLevel* MetalGl::gl_complete_cube_level(Texture& texture,unsigned mip){
    if(!texture.cube)return nullptr;
    const auto found=texture.cube->levels.find(mip);
    if(found==texture.cube->levels.end())return nullptr;
    auto& level=found->second;
    if(level.cube.native)return &level;
    const auto& base=level.faces[0];
    for(const auto& face:level.faces)
        if(!face.native || face.width!=base.width || face.height!=base.height || face.format!=base.format)return nullptr;

    // 各面可以獨立定義。六面齊全後以 GPU 搬移資料，之後單面與分層附件共用同一份儲存。
    auto complete=gl_cube_views(make_gl_cube(base.width,base.format,1),0);
    begin_commands(true,"cube_faces");
    auto encoder=[commands_ blitCommandEncoder];
    MetalEncoderScope scope{encoder};
    for(unsigned face=0;face<gl_cube_face_count;++face){
        const auto& source=level.faces[face];
        [encoder copyFromTexture:source.native sourceSlice:0 sourceLevel:source.level sourceOrigin:MTLOriginMake(0,0,0)
                      sourceSize:MTLSizeMake(source.width,source.height,1) toTexture:complete.cube.native
                destinationSlice:face destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
        pending_leases_.push_back(source.lease);
    }
    pending_leases_.push_back(complete.cube.lease);
    level=std::move(complete);
    return &level;
}

static const GlCompressedImage* gl_complete_compressed_cube(const GlCubeStorage& cube,unsigned mip){
    const auto level=cube.levels.find(mip);
    if(level==cube.levels.end())return nullptr;
    const auto& faces=level->second.compressed;
    const auto* base=faces.front().get();
    if(!base || !base->width || base->width!=base->height)return nullptr;
    for(const auto& face:faces)
        if(!face || face->width!=base->width || face->height!=base->height || face->format!=base->format)return nullptr;
    return base;
}

GlVolumeLevel MetalGl::sample_gl_compressed_cube(Texture& texture,unsigned min_filter){
    auto& cube=*texture.cube;
    const auto first=texture.effective_base();
    const auto* base=gl_complete_compressed_cube(cube,first);
    if(!base)return {};
    const auto count=min_filter<=0x2601?1U:std::min(static_cast<unsigned>(std::bit_width(base->width)),texture.effective_max()-first+1);
    auto& cached=cube.mip_chain;
    if(cached.native && cached.level==first && cached.native.mipmapLevelCount==count)return cached;
    const bool hardware=device_.supportsBCTextureCompression;
    const auto texel=gl_compressed_float(base->format)?8U:4U;
    std::uint64_t bytes=0;
    for(unsigned i=0;i<count;++i){
        const auto* face=gl_complete_compressed_cube(cube,first+i);
        if(!face || face->format!=base->format || face->width!=std::max(1U,base->width>>i))return {};
        bytes+=gl_cube_face_count*(hardware?face->bytes.size():std::uint64_t{face->width}*face->height*texel);
    }
    auto descriptor=[MTLTextureDescriptor textureCubeDescriptorWithPixelFormat:
        hardware?gl_compressed_metal_format(base->format):gl_compressed_decoded_format(base->format)
        size:base->width mipmapped:count>1];
    descriptor.mipmapLevelCount=count;
    descriptor.storageMode=MTLStorageModeShared;
    descriptor.usage=MTLTextureUsageShaderRead;
    if(hardware && gl_s3tc_rgb(base->format))
        descriptor.swizzle=MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed,MTLTextureSwizzleGreen,MTLTextureSwizzleBlue,MTLTextureSwizzleOne);
    auto lease=reserve_gpu_memory(bytes);
    auto native=[device_ newTextureWithDescriptor:descriptor];
    if(!native)throw std::bad_alloc{};
    for(unsigned mip=0;mip<count;++mip){
        const auto& faces=cube.levels.at(first+mip).compressed;
        for(unsigned face=0;face<gl_cube_face_count;++face)gl_upload_compressed(native,*faces[face],mip,face);
    }
    if(hardware)++gl_native_bc_uploads_;else ++gl_decoded_bc_uploads_;
    cached={native,std::move(lease),first,base->width,base->height,gl_cube_face_count,base->format};
    return cached;
}

GlVolumeLevel MetalGl::sample_gl_cube(Texture& texture,unsigned min_filter){
    const auto fallback=[&]() -> GlVolumeLevel {
        if(!cube_fallback_.native){
            auto image=make_gl_cube(1,0x8058,1);
            const std::array<std::uint8_t,4> black{0,0,0,255};
            for(unsigned face=0;face<gl_cube_face_count;++face)
                [image.native replaceRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0 slice:face
                    withBytes:black.data() bytesPerRow:4 bytesPerImage:4];
            cube_fallback_=std::move(image);
        }
        return cube_fallback_;
    };
    const auto first=texture.effective_base(),last=texture.effective_max();
    if(last<first)return fallback();
    if(gl_indexed_image(texture,gl_cube_positive_x,first)){
        const auto image=gl_sample_indexed(texture,gl_texture_cube,min_filter);
        return image.native?image:fallback();
    }
    if(texture.compressed_storage){
        const auto image=gl_compressed_image(texture,gl_cube_positive_x,first);
        if(const auto native=gl_sample_compressed(texture,min_filter);image && native)
            return {native,texture.compressed_lease,0,image->width,image->height,gl_cube_face_count,image->format};
        return fallback();
    }
    if(gl_compressed_image(texture,gl_cube_positive_x,first)){
        auto compressed=sample_gl_compressed_cube(texture,min_filter);
        return compressed.native?compressed:fallback();
    }
    const auto* base=gl_complete_cube_level(texture,first);
    if(!base)return fallback();
    const auto count=min_filter<=0x2601?1U:
        std::min(static_cast<unsigned>(std::bit_width(base->cube.width)),last-first+1);
    auto& cached=texture.cube->mip_chain;
    if(cached.native && cached.level==first && cached.native.mipmapLevelCount==count)return cached;
    bool contiguous=true;
    for(unsigned mip=1;mip<count;++mip){
        const auto* image=gl_complete_cube_level(texture,first+mip);
        if(!image || image->cube.width!=std::max(1U,base->cube.width>>mip) || image->cube.format!=base->cube.format)
            return fallback();
        contiguous&=image->cube.native==base->cube.native && image->cube.level==base->cube.level+mip;
    }
    auto sampled=base->cube;
    if(contiguous){
        if(sampled.level || count!=sampled.native.mipmapLevelCount){
            sampled.native=[sampled.native newTextureViewWithPixelFormat:sampled.native.pixelFormat
                textureType:MTLTextureTypeCube levels:NSMakeRange(sampled.level,count) slices:NSMakeRange(0,gl_cube_face_count)];
            if(!sampled.native)throw std::bad_alloc{};
        }
    }else{
        sampled=make_gl_cube(base->cube.width,base->cube.format,count);
        begin_commands(true,"cube_mips");
        auto encoder=[commands_ blitCommandEncoder];
        MetalEncoderScope scope{encoder};
        for(unsigned mip=0;mip<count;++mip){
            const auto& source=texture.cube->levels.at(first+mip).cube;
            for(unsigned face=0;face<gl_cube_face_count;++face)
                [encoder copyFromTexture:source.native sourceSlice:face sourceLevel:source.level sourceOrigin:MTLOriginMake(0,0,0)
                              sourceSize:MTLSizeMake(source.width,source.height,1) toTexture:sampled.native
                        destinationSlice:face destinationLevel:mip destinationOrigin:MTLOriginMake(0,0,0)];
            pending_leases_.push_back(source.lease);
        }
        pending_leases_.push_back(sampled.lease);
    }
    sampled.level=first;
    cached=sampled;
    return sampled;
}

bool MetalGl::generate_gl_cube_mips(Texture& texture,bool automatic){
    const auto first=texture.effective_base();
    if(texture.compressed_storage)return gl_generate_compressed_mips(texture,first,automatic);
    const auto last=automatic?(texture.immutable_levels?texture.immutable_levels-1:UINT32_MAX):texture.effective_max();
    if(last<first)return false;
    if(gl_compressed_image(texture,gl_cube_positive_x,first)){
        auto& cube=*texture.cube;
        const auto* compressed=gl_complete_compressed_cube(cube,first);
        if(!compressed)return false;
        const auto count=std::min(static_cast<unsigned>(std::bit_width(compressed->width))-1,last-first);
        if(!count)return true;
        auto levels=cube.levels;
        const auto& faces=cube.levels.at(first).compressed;
        for(unsigned face=0;face<gl_cube_face_count;++face){
            auto chain=gl_compressed_mips(*faces[face],count);
            for(unsigned mip=0;mip<count;++mip)
                gl_set_compressed_cube_face(levels[first+mip+1],face,std::move(chain[mip]));
        }
        cube.levels.swap(levels);
        for(unsigned mip=1;mip<=count;++mip)for(unsigned face=0;face<gl_cube_face_count;++face)
            gl_clear_indexed_image(texture,gl_cube_positive_x+face,first+mip);
        cube.mip_chain={};
        return true;
    }
    const auto* base=gl_complete_cube_level(texture,first);
    if(!base)return false;
    const auto source=base->cube;
    const auto count=std::min(static_cast<unsigned>(std::bit_width(source.width))-1,last-first)+1;
    if(count==1)return true;
    if(texture.immutable_levels)return gl_generate_native_mips(source,count,gl_cube_face_count,"cube_generate_mips");
    if(source.native.pixelFormat==MTLPixelFormatDepth32Float)return false;
    auto image=make_gl_cube(source.width,source.format,count);
    auto levels=texture.cube->levels;
    for(unsigned mip=0;mip<count;++mip)
        levels.insert_or_assign(first+mip,gl_cube_views(image,mip));
    begin_commands(true,"cube_generate_mips");
    auto encoder=[commands_ blitCommandEncoder];
    MetalEncoderScope scope{encoder};
    for(unsigned face=0;face<gl_cube_face_count;++face)
        [encoder copyFromTexture:source.native sourceSlice:face sourceLevel:source.level sourceOrigin:MTLOriginMake(0,0,0)
                      sourceSize:MTLSizeMake(source.width,source.height,1) toTexture:image.native
                destinationSlice:face destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
    [encoder generateMipmapsForTexture:image.native];
    pending_leases_.push_back(source.lease);
    pending_leases_.push_back(image.lease);
    texture.cube->levels.swap(levels);
    for(unsigned mip=1;mip<count;++mip)for(unsigned face=0;face<gl_cube_face_count;++face)
        gl_clear_indexed_image(texture,gl_cube_positive_x+face,first+mip);
    image.level=first;
    texture.cube->mip_chain=std::move(image);
    return true;
}

void MetalGl::gl_cube_texture(std::span<const std::uint64_t> args,std::span<const std::uint8_t> data,bool subimage,
                              Texture* object,bool regenerate,bool probe,unsigned convolution_dimensions){
    const auto u=[&](unsigned index){return static_cast<unsigned>(args[index]);};
    const auto level=u(1);
    const GlConvolutionExtent source{u(subimage?4:3),u(subimage?5:4)};
    const auto format=u(6),type=u(7);
    const bool proxy=u(0)==gl_proxy_cube;
    if(proxy && subimage){error(0x500);return;}
    if(level>14 || source.width>INT32_MAX || source.height>INT32_MAX || (!subimage && u(5))){error(0x501);return;}
    auto& texture=object?*object:*bound_texture(gl_texture_cube);
    if(!subimage && !proxy && texture.immutable_levels){error(0x502);return;}
    const auto* indexed=subimage?gl_indexed_image(texture,u(0),level):nullptr;
    const auto index_format=subimage?(indexed?indexed->format:0U):u(2);
    if(gl_index_bits(index_format) || index_format==0x1900){
        gl_index_texture(texture,u(0),index_format,{level,subimage?u(2):0U,subimage?u(3):0U,0,
            source.width,source.height,1},format,type,data,!subimage,probe);
        return;
    }
    if(const auto invalid=pixel_format_error(format,type)){error(invalid);return;}
    const auto filter=gl_convolution_color_format(format)?active_convolution(convolution_dimensions):-1;
    const auto [width,height]=probe && compiling_ && !replaying_ && !proxy?source:convolution_extent(source,filter);
    if(!subimage && width!=height){error(0x501);return;}
    const auto face=proxy?0U:u(0)-gl_cube_positive_x;
    const auto* previous=gl_cube_face(texture.cube.get(),level,face);
    const auto encoded=gl_compressed_image(texture,u(0),level);
    if(subimage && !encoded && (!previous || !previous->native)){error(0x502);return;}
    const auto internal=subimage?(encoded?encoded->format:previous->format):u(2);
    const bool compressed=gl_compressed_block_bytes(internal)!=0;
    const auto storage=gl_texture_storage(internal);
    if(!storage && !compressed){error(0x501);return;}
    const bool depth=storage && storage->format==MTLPixelFormatDepth32Float;
    if(format==0x1900 || format==0x1901 || depth!=(format==0x1902)){error(0x502);return;}
    const auto x=subimage?u(2):0U,y=subimage?u(3):0U;
    const auto fits=width<=(16384U>>level);
    if(proxy){
        if(probe)return;
        TextureLevelInfo info{};
        if(fits)info=gl_level_info(width,height,1,internal,storage?storage->format:MTLPixelFormatInvalid);
        proxy_levels_[level+48]=info;
        return;
    }
    if(subimage){
        const auto old_width=encoded?encoded->width:previous->width,old_height=encoded?encoded->height:previous->height;
        if(x>old_width || y>old_height || width>old_width-x || height>old_height-y){error(0x501);return;}
        if(!width || !height)return;
        if(encoded && (x || y) && !gl_compressed_region(*encoded,x,y,width,height)){error(0x502);return;}
        if(!probe && data.empty()){error(0x502);return;}
    }else if(!fits){error(0x501);return;}
    if(probe)return;

    if(compressed){
        std::shared_ptr<const GlCompressedImage> image;
        bool discarded=false;
        if(width && height && !data.empty()){
            if(std::uint64_t{source.width}*source.height>32U*1024U*1024U)throw std::bad_alloc{};
            auto decoded=unpack_image(source.width,source.height,format,type,data,false,false,true,convolution_dimensions);
            if(!decoded || decoded->kind!=1)return;
            discarded=decoded->discarded;
            if(discarded && subimage)return;
            if(gl_s3tc_rgb(internal))for(std::size_t i=3;i<decoded->values.size();i+=4)decoded->values[i]=1;
            const std::span pixels(reinterpret_cast<const std::uint8_t*>(decoded->values.data()),decoded->values.size()*sizeof(float));
            if(subimage && texture.compressed_storage){
                gl_update_compressed_pixels(texture,{level,x,y,face,width,height,1},pixels,2,16);
                if(regenerate && level==texture.effective_base() && texture.generate_mipmap)generate_gl_cube_mips(texture,true);
                return;
            }
            if(discarded)image=gl_make_compressed(internal,width,height,{});
            else if(subimage)image=gl_patch_compressed_pixels(*encoded,{level,x,y,0,width,height,1},pixels,2,16);
            else image=gl_make_compressed(internal,width,height,gl_convert_blocks(pixels,2,width,height,internal,width,height,1));
        }else image=gl_make_compressed(internal,width,height,{});
        if(!texture.cube)texture.cube=std::make_shared<GlCubeStorage>();
        gl_set_compressed_cube_face(texture.cube->levels[level],face,std::move(image));
        if(!subimage)gl_clear_indexed_image(texture,u(0),level);
        texture.cube->mip_chain={};
        if(!discarded && regenerate && level==texture.effective_base() && texture.generate_mipmap)generate_gl_cube_mips(texture,true);
        return;
    }

    const auto texel=storage->texel_size();
    const auto row=std::size_t{width}*texel;
    std::vector<std::uint8_t> pixels;
    bool discarded=false;
    if(width && height && !data.empty()){
        if(std::uint64_t{source.width}*source.height>32U*1024U*1024U)throw std::bad_alloc{};
        const auto decoded=unpack_image(source.width,source.height,format,type,data,false,false,true,convolution_dimensions);
        if(!decoded)return;
        discarded=decoded->discarded;
        if(discarded && subimage)return;
        if(!discarded)pixels.resize(row*height);
        if(depth)std::memcpy(pixels.data(),decoded->values.data(),pixels.size());
        else for(std::size_t i=0;i<pixels.size()/texel;++i){
            std::array<float,4> rgba;
            std::copy_n(decoded->values.data()+i*4,4,rgba.begin());
            gl_store_texture_pixel(*storage,internal,rgba,pixels.data()+i*texel);
        }
    }
    GlVolumeLevel image{nil,{},0,width,height,1,internal};
    if(subimage)image=*previous;
    else if(width && height){
        auto descriptor=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:storage->format
            width:width height:height mipmapped:NO];
        descriptor.storageMode=MTLStorageModeShared;
        descriptor.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget;
        image.lease=reserve_gpu_memory(row*height);
        image.native=[device_ newTextureWithDescriptor:descriptor];
        if(!image.native)throw std::bad_alloc{};
    }
    if(!pixels.empty()){
        if(subimage)flush(true);
        [image.native replaceRegion:MTLRegionMake2D(x,y,width,height) mipmapLevel:image.level
            withBytes:pixels.data() bytesPerRow:row];
    }
    if(!texture.cube)texture.cube=std::make_shared<GlCubeStorage>();
    if(!subimage){
        auto& mip=texture.cube->levels[level];
        mip.faces[face]=std::move(image);
        mip.compressed[face].reset();
        mip.cube={};
        mip.layered_view=nil;
        gl_clear_indexed_image(texture,u(0),level);
    }
    texture.cube->mip_chain={};
    if(!discarded && regenerate && level==texture.effective_base() && texture.generate_mipmap)generate_gl_cube_mips(texture,true);
}
