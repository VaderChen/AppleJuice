namespace {
unsigned pixel_format_error(unsigned format,unsigned type);
std::optional<MTLTextureType> gl_native_view_type(unsigned target);
unsigned gl_compressed_dxgi(unsigned format){
    if(gl_s3tc_block_bytes(format)){
        constexpr unsigned formats[]{71,71,74,77};
        return formats[gl_s3tc_index(format)];
    }
    if(gl_bptc_format(format)){
        // 以 UNORM 的編碼保留 sRGB 分量，取樣時由 Metal 依貼圖色域轉換。
        constexpr unsigned formats[]{98,98,96,95};
        return formats[format-0x8e8c];
    }
    return format;
}
bool gl_compressed_float(unsigned format){return format==0x8e8e || format==0x8e8f;}
MTLPixelFormat gl_compressed_metal_format(unsigned format){
    if(gl_s3tc_block_bytes(format)){
        constexpr MTLPixelFormat formats[]{
            MTLPixelFormatBC1_RGBA,MTLPixelFormatBC1_RGBA,MTLPixelFormatBC2_RGBA,MTLPixelFormatBC3_RGBA,
            MTLPixelFormatBC1_RGBA_sRGB,MTLPixelFormatBC1_RGBA_sRGB,MTLPixelFormatBC2_RGBA_sRGB,MTLPixelFormatBC3_RGBA_sRGB};
        return formats[gl_s3tc_index(format)+(gl_compressed_srgb(format)?4U:0U)];
    }
    if(gl_bptc_format(format)){
        constexpr MTLPixelFormat formats[]{MTLPixelFormatBC7_RGBAUnorm,MTLPixelFormatBC7_RGBAUnorm_sRGB,MTLPixelFormatBC6H_RGBFloat,MTLPixelFormatBC6H_RGBUfloat};
        return formats[format-0x8e8c];
    }
    return MTLPixelFormatInvalid;
}
MTLPixelFormat gl_compressed_decoded_format(unsigned format){
    if(gl_compressed_float(format))return MTLPixelFormatRGBA16Float;
    return gl_compressed_srgb(format)?MTLPixelFormatRGBA8Unorm_sRGB:MTLPixelFormatRGBA8Unorm;
}
std::array<unsigned,4> gl_compressed_bits(unsigned format){
    if(gl_bptc_format(format))return gl_compressed_float(format)?std::array{16U,16U,16U,0U}:std::array{8U,8U,8U,8U};
    constexpr unsigned alpha[]{0,1,4,8};
    return {5,6,5,alpha[gl_s3tc_index(format)]};
}
bool gl_compressed_region(const GlCompressedImage& image,unsigned x,unsigned y,unsigned width,unsigned height){
    return !(x%4 || y%4) && (!(width%4) || x+width==image.width) && (!(height%4) || y+height==image.height);
}

std::vector<std::uint8_t> gl_convert_texture_blocks(std::span<const std::uint8_t> data,unsigned source,
    std::array<unsigned,3> size,std::array<unsigned,6> box,unsigned target,std::array<unsigned,3> extent,unsigned filter){
    try{
        if(gl_s3tc_rgb(source)){
            const std::array cropped{box[3]-box[0],box[4]-box[1],box[5]-box[2]};
            auto rgba=texture_image::transform(data,gl_compressed_dxgi(source),size,box,28,cropped,1);
            for(std::size_t i=3;i<rgba.size();i+=4)rgba[i]=255;
            if(target==28 && cropped==extent)return rgba;
            return texture_image::transform(rgba,28,cropped,{0,0,0,cropped[0],cropped[1],cropped[2]},gl_compressed_dxgi(target),extent,filter);
        }
        return texture_image::transform(data,gl_compressed_dxgi(source),size,box,gl_compressed_dxgi(target),extent,filter);
    }catch(const texture_image::Error& e){
        if(e.hresult==0x8007000eU)throw std::bad_alloc{};
        throw std::invalid_argument("壓縮紋理轉換失敗");
    }
}
}

std::vector<std::uint8_t> MetalGl::gl_convert_blocks(std::span<const std::uint8_t> data,unsigned source,unsigned width,unsigned height,
    unsigned target,unsigned out_width,unsigned out_height,unsigned filter){
    return gl_convert_texture_blocks(data,source,{width,height,1},{0,0,0,width,height,1},target,{out_width,out_height,1},filter);
}

std::shared_ptr<const GlCompressedImage> MetalGl::gl_make_compressed(unsigned format,unsigned width,unsigned height,
    std::span<const std::uint8_t> data,unsigned depth){
    auto image=std::make_shared<GlCompressedImage>();
    image->format=format;
    image->width=width;
    image->height=height;
    image->depth=depth;
    const auto size=gl_compressed_plane_bytes(format,width,height)*depth;
    auto blocks=std::make_shared<GlCompressedBlocks>();
    if(size)blocks->lease=reserve_gpu_memory(size);
    if(data.empty())blocks->bytes.resize(size);
    else blocks->bytes.assign(data.begin(),data.end());
    image->bytes=blocks->bytes;
    image->blocks=std::move(blocks);
    return image;
}

void MetalGl::gl_store_compressed(Texture& texture,unsigned level,unsigned format,unsigned width,unsigned height,
    std::span<const std::uint8_t> data,unsigned depth){
    texture.compressed.insert_or_assign(level,gl_make_compressed(format,width,height,data,depth));
    if(!texture.indexed.empty())gl_clear_indexed_image(texture,texture.indexed.begin()->first.first,level);
    texture.formats.erase(level);
    texture.volume_levels.erase(level);
    texture.volume_mips={};
    texture.compressed_texture=nil;
    texture.compressed_lease.reset();
}

std::shared_ptr<const GlCompressedImage> MetalGl::gl_patch_compressed(const GlCompressedImage& old,
    const GlTextureRegion& region,std::span<const std::uint8_t> data){
    auto blocks=std::make_shared<GlCompressedBlocks>();
    blocks->lease=reserve_gpu_memory(old.bytes.size());
    blocks->bytes.assign(old.bytes.begin(),old.bytes.end());
    const auto row=gl_compressed_row_bytes(old.format,region.width),image_row=gl_compressed_row_bytes(old.format,old.width);
    const auto plane=gl_compressed_plane_bytes(old.format,region.width,region.height);
    const auto image_plane=gl_compressed_plane_bytes(old.format,old.width,old.height);
    const auto start=region.z*image_plane+(region.y/4)*image_row+(region.x/4)*gl_compressed_block_bytes(old.format);
    for(unsigned slice=0;slice<region.depth;++slice)for(unsigned i=0;i<(region.height+3)/4;++i)
        std::memcpy(blocks->bytes.data()+start+slice*image_plane+i*image_row,data.data()+slice*plane+i*row,row);
    const std::span<const std::uint8_t> bytes=blocks->bytes;
    return std::make_shared<GlCompressedImage>(GlCompressedImage{old.width,old.height,old.depth,old.format,std::move(blocks),bytes});
}

void MetalGl::gl_update_compressed(Texture& texture,unsigned level,unsigned x,unsigned y,unsigned width,unsigned height,
    std::span<const std::uint8_t> data,unsigned z,unsigned depth){
    if(auto& storage=texture.compressed_storage){
        auto& image=storage->levels[texture.view.first_level+level];
        image=gl_patch_compressed(*image,{level,x,y,texture.view.first_layer+z,width,height,depth},data);
        ++storage->revision;
    }else{
        auto& image=texture.compressed.at(level);
        image=gl_patch_compressed(*image,{level,x,y,z,width,height,depth},data);
    }
    texture.compressed_texture=nil;
    texture.compressed_lease.reset();
}

void MetalGl::gl_update_compressed_cube(Texture& texture,const GlTextureRegion& region,std::span<const std::uint8_t> bytes){
    if(texture.compressed_storage){
        gl_update_compressed(texture,region.level,region.x,region.y,region.width,region.height,bytes,region.z,region.depth);
        return;
    }
    auto& mip=texture.cube->levels.at(region.level);
    const auto plane=gl_compressed_plane_bytes(mip.compressed[region.z]->format,region.width,region.height);
    std::array<std::shared_ptr<const GlCompressedImage>,gl_cube_face_count> updated;
    auto face_region=region;
    face_region.z=0;face_region.depth=1;
    for(unsigned i=0;i<region.depth;++i)
        updated[i]=gl_patch_compressed(*mip.compressed[region.z+i],face_region,bytes.subspan(i*plane,plane));
    for(unsigned i=0;i<region.depth;++i)gl_set_compressed_cube_face(mip,region.z+i,std::move(updated[i]));
    texture.cube->mip_chain={};
}

std::shared_ptr<const GlCompressedImage> MetalGl::gl_patch_compressed_pixels(const GlCompressedImage& image,const GlTextureRegion& region,
    std::span<const std::uint8_t> pixels,unsigned format,unsigned texel){
    const auto width=std::min((region.width+3U)&~3U,image.width-region.x);
    const auto height=std::min((region.height+3U)&~3U,image.height-region.y);
    const std::array size{width,height,region.depth};
    std::vector<std::uint8_t> blocks;
    if(width!=region.width || height!=region.height){
        // 未到邊緣的尾端區塊先解碼，僅覆寫要求的像素，再重壓縮這批受影響的區塊。
        const std::array box{region.x,region.y,region.z,region.x+width,region.y+height,region.z+region.depth};
        blocks=gl_convert_texture_blocks(image.bytes,image.format,{image.width,image.height,image.depth},box,format,size,1);
        const auto row=std::size_t{region.width}*texel,destination_row=std::size_t{width}*texel;
        for(unsigned z=0;z<region.depth;++z)for(unsigned y=0;y<region.height;++y)
            std::memcpy(blocks.data()+(z*height+y)*destination_row,pixels.data()+(z*region.height+y)*row,row);
        pixels=blocks;
    }
    auto encoded=gl_convert_texture_blocks(pixels,format,size,{0,0,0,width,height,region.depth},image.format,size,1);
    return gl_patch_compressed(image,{region.level,region.x,region.y,region.z,width,height,region.depth},encoded);
}

void MetalGl::gl_update_compressed_pixels(Texture& texture,const GlTextureRegion& region,
    std::span<const std::uint8_t> pixels,unsigned format,unsigned texel){
    if(auto& storage=texture.compressed_storage){
        auto& image=storage->levels[texture.view.first_level+region.level];
        auto physical=region;
        physical.z+=texture.view.first_layer;
        auto encoding=*image;
        encoding.format=texture.compressed_format;
        auto patched=gl_patch_compressed_pixels(encoding,physical,pixels,format,texel);
        auto result=*patched;
        result.format=image->format;
        image=std::make_shared<GlCompressedImage>(std::move(result));
        ++storage->revision;
    }else{
        auto& image=texture.compressed.at(region.level);
        image=gl_patch_compressed_pixels(*image,region,pixels,format,texel);
    }
    texture.compressed_texture=nil;
    texture.compressed_lease.reset();
}

std::vector<std::shared_ptr<const GlCompressedImage>> MetalGl::gl_compressed_mips(const GlCompressedImage& image,unsigned count,bool shrink_depth){
    std::vector<std::shared_ptr<const GlCompressedImage>> generated;
    if(!count)return generated;
    generated.reserve(count);
    const auto working=gl_compressed_float(image.format)?10U:28U;
    std::array extent{image.width,image.height,image.depth};
    auto rgba=gl_convert_texture_blocks(image.bytes,image.format,extent,{0,0,0,extent[0],extent[1],extent[2]},working,extent,1);
    for(unsigned level=0;level<count;++level){
        const std::array size{std::max(1U,extent[0]/2),std::max(1U,extent[1]/2),shrink_depth?std::max(1U,extent[2]/2):extent[2]};
        const auto filter=gl_compressed_srgb(image.format)?0x600005U:5U;
        auto next=gl_convert_texture_blocks(rgba,working,extent,{0,0,0,extent[0],extent[1],extent[2]},working,size,filter);
        const auto encoded=gl_convert_texture_blocks(next,working,size,{0,0,0,size[0],size[1],size[2]},image.format,size,1);
        generated.push_back(gl_make_compressed(image.format,size[0],size[1],encoded,size[2]));
        rgba=std::move(next);
        extent=size;
    }
    return generated;
}

bool MetalGl::gl_generate_compressed_mips(Texture& texture,unsigned base,bool automatic){
    const auto compressed=gl_compressed_image(texture,texture.target,base);
    if(!compressed)return false;
    const auto& image=*compressed;
    const auto last=automatic?(texture.visible_levels()?texture.visible_levels()-1:UINT32_MAX):texture.effective_max();
    if(!image.width || !image.height || !image.depth || last<base){error(0x502);return true;}
    const bool volume=texture.target==0x806f;
    const auto count=std::min(last-base,static_cast<unsigned>(std::bit_width(std::max({image.width,image.height,volume?image.depth:1U})))-1);
    if(count){
        auto generated=gl_compressed_mips(image,count,volume);
        if(auto& storage=texture.compressed_storage){
            const auto first=texture.view.first_level+base+1;
            for(unsigned i=0;i<count;++i){
                const auto& previous=*storage->levels[first+i];
                const auto& mip=*generated[i];
                generated[i]=gl_patch_compressed(previous,{i,0,0,texture.view.first_layer,mip.width,mip.height,mip.depth},mip.bytes);
            }
            std::move(generated.begin(),generated.end(),storage->levels.begin()+first);
            ++storage->revision;
            return true;
        }
        std::map<unsigned,std::shared_ptr<const GlCompressedImage>> levels;
        for(unsigned i=0;i<count;++i)levels.emplace(base+i+1,std::move(generated[i]));
        for(unsigned i=0;i<count;++i){
            texture.compressed.erase(base+i+1);
            texture.formats.erase(base+i+1);
            texture.volume_levels.erase(base+i+1);
            if(!texture.indexed.empty())gl_clear_indexed_image(texture,texture.indexed.begin()->first.first,base+i+1);
        }
        texture.compressed.merge(levels);
        texture.compressed_texture=nil;
        texture.compressed_lease.reset();
    }
    return true;
}

std::uint64_t MetalGl::gl_compressed_command(GlOperation op,std::span<const std::uint64_t> args,
    std::span<const std::uint8_t> data){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    auto target=u(0);
    const auto level=u(1);
    const auto finish_error=[&](unsigned code){error(code);return std::uint64_t{0};};
    const bool sub=op==GlOperation::CompressedTexSubImage,probe=(u(12)&2)!=0,has_data=(u(12)&1)!=0;
    const auto selector=args.size()>14?u(13):0U;
    const bool proxy=!sub && gl_texture_image_proxy(target);
    if(proxy && selector==gl_texture_named_ext && u(14))return finish_error(0x502);
    if(selector==gl_texture_unit && u(14)-gl_texture0>=gl_texture_unit_count)return finish_error(0x500);
    Texture uncreated;
    auto* object=selector && !proxy?gl_texture_for_command(selector,u(14),target,gl_is_cube_face(target),probe?&uncreated:nullptr):nullptr;
    if(selector && !object && !proxy)return 0;
    const auto dimensions=u(11),format=u(2),width=u(3),height=u(4),depth=u(5),border=u(6),x=u(7),y=u(8),z=u(9);
    const bool volume=target==0x806f || target==0x8070;
    const bool face=gl_is_cube_face(target),named_cube=selector==gl_texture_named && target==gl_texture_cube && sub;
    const bool cube=face || named_cube || target==gl_proxy_cube;
    const bool array=target==gl_texture_2d_array || target==gl_texture_cube_array;
    const bool valid=dimensions==1?target==0xde0 || (proxy && target==0x8063):
        dimensions==2?target==0xde1 || face || (proxy && (target==0x8064 || target==gl_proxy_cube)):
        named_cube || (array && sub) || (volume && (target==0x806f || proxy));
    if(!valid)return finish_error(selector==gl_texture_named?0x502:0x500);
    if(dimensions==1 || (volume?!gl_bptc_format(format):!gl_compressed_block_bytes(format)))return finish_error(0x500);
    const auto max_extent=volume?max_volume_size:16384U;
    if(level>=static_cast<unsigned>(std::bit_width(max_extent)) || std::max({width,height,depth,x,y,z})>INT32_MAX || border>1)
        return finish_error(0x501);
    if(cube && ((!sub && width!=height) || (named_cube && (z>gl_cube_face_count || depth>gl_cube_face_count-z))))
        return finish_error(0x501);
    if(border)return finish_error(0x502);
    const auto limit=sub?max_extent:max_extent>>level;
    const bool fits=std::max({width,height,depth})<=limit;
    if(proxy){
        if(!probe){
            proxy_levels_[level+(cube?48U:volume?32U:0U)]=fits?gl_level_info(width,height,depth,format,MTLPixelFormatInvalid):TextureLevelInfo{};
        }
        return 1;
    }
    if(!fits)return finish_error(0x501);
    const auto size=gl_compressed_plane_bytes(format,width,height)*depth;
    if(size!=u(10))return finish_error(0x501);
    auto& texture=object?*object:*bound_texture(face?gl_texture_cube:target);
    if(!sub && texture.immutable_levels && !(probe && compiling_ && !replaying_))return finish_error(0x502);
    const auto first_face=face?target-gl_cube_positive_x:z;
    if(sub && !(probe && compiling_ && !replaying_)){
        if(named_cube && !gl_cube_complete(texture,texture.effective_base()))return finish_error(0x502);
        if(!depth && named_cube)return 1;
        for(unsigned i=0;i<(cube?depth:1U);++i){
            const auto old=gl_compressed_image(texture,cube?gl_cube_positive_x+first_face+i:target,level);
            if(!old || old->format!=format)return finish_error(0x502);
            if(x>old->width || y>old->height || width>old->width-x || height>old->height-y ||
               (!cube && (z>old->depth || depth>old->depth-z)))return finish_error(0x501);
            if(!gl_compressed_region(*old,x,y,width,height) || (size && !has_data))return finish_error(0x502);
        }
    }
    if(probe)return 1;
    if(has_data && size!=data.size())return finish_error(0x501);
    if(sub){
        if(!size)return 1;
        if(cube)gl_update_compressed_cube(texture,{level,x,y,first_face,width,height,depth},data);
        else gl_update_compressed(texture,level,x,y,width,height,data,z,depth);
    }else if(cube){
        auto image=gl_make_compressed(format,width,height,data);
        if(!texture.cube)texture.cube=std::make_shared<GlCubeStorage>();
        gl_set_compressed_cube_face(texture.cube->levels[level],first_face,std::move(image));
        gl_clear_indexed_image(texture,gl_cube_positive_x+first_face,level);
        texture.cube->mip_chain={};
    }else gl_store_compressed(texture,level,format,width,height,data,depth);
    if(level==texture.effective_base() && texture.generate_mipmap && width && height && depth){
        if(cube)generate_gl_cube_mips(texture,true);
        else gl_generate_compressed_mips(texture,level,true);
    }
    return 1;
}

void MetalGl::gl_upload_compressed(id<MTLTexture> native,const GlCompressedImage& image,unsigned mip,unsigned slice){
    const bool hardware=native.pixelFormat==gl_compressed_metal_format(image.format);
    const auto texel=gl_compressed_float(image.format)?8U:4U;
    const auto row=hardware?gl_compressed_row_bytes(image.format,image.width):std::size_t{image.width}*texel;
    const auto plane=hardware?gl_compressed_plane_bytes(image.format,image.width,image.height):row*image.height;
    std::vector<std::uint8_t> rgba;
    if(!hardware)rgba=gl_decompress_region(image,{mip,0,0,0,image.width,image.height,image.depth});
    const auto* bytes=hardware?image.bytes.data():rgba.data();
    if(native.textureType==MTLTextureType2D)
        [native replaceRegion:MTLRegionMake2D(0,0,image.width,image.height) mipmapLevel:mip withBytes:bytes bytesPerRow:row];
    else [native replaceRegion:MTLRegionMake3D(0,0,0,image.width,image.height,image.depth) mipmapLevel:mip slice:slice
                     withBytes:bytes bytesPerRow:row bytesPerImage:plane];
}

id<MTLTexture> MetalGl::gl_sample_compressed(Texture& texture,unsigned min_filter,bool volume){
    const auto base=texture.effective_base(),last=texture.effective_max();
    const auto first=gl_compressed_image(texture,texture.target,base);
    if(!first || !first->width || !first->height || !first->depth || base>last)return nil;
    const auto& image=*first;
    const auto max_count=static_cast<unsigned>(std::bit_width(std::max({image.width,image.height,volume?image.depth:1U})));
    const auto count=min_filter<=0x2601?1U:std::min(last-base+1,max_count);
    const auto revision=texture.compressed_storage?texture.compressed_storage->revision:0;
    if(texture.compressed_texture && texture.compressed_base==base &&
       texture.compressed_texture.mipmapLevelCount==count && texture.compressed_revision==revision)
        return texture.compressed_texture;

    const auto type=gl_native_view_type(texture.target).value_or(MTLTextureType2D);
    const bool hardware=device_.supportsBCTextureCompression && (!volume || [device_ supportsFamily:MTLGPUFamilyApple3]);
    const auto swizzle=MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed,MTLTextureSwizzleGreen,
        MTLTextureSwizzleBlue,hardware && gl_s3tc_rgb(image.format)?MTLTextureSwizzleOne:MTLTextureSwizzleAlpha);
    const auto descriptor_for=[&](const GlCompressedImage& level,MTLTextureType layout,unsigned mips){
        auto descriptor=[MTLTextureDescriptor new];
        descriptor.textureType=layout;
        descriptor.pixelFormat=hardware?gl_compressed_metal_format(level.format):gl_compressed_decoded_format(level.format);
        descriptor.width=level.width;descriptor.height=level.height;
        descriptor.depth=layout==MTLTextureType3D?level.depth:1;
        if(layout==MTLTextureType2DArray)descriptor.arrayLength=level.depth;
        if(layout==MTLTextureTypeCubeArray)descriptor.arrayLength=level.depth/gl_cube_face_count;
        descriptor.mipmapLevelCount=mips;
        descriptor.storageMode=MTLStorageModeShared;
        descriptor.usage=MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView;
        return descriptor;
    };
    const auto upload=[&](id<MTLTexture> native,const GlCompressedImage& level,unsigned mip){
        if(native.textureType==MTLTextureType3D || native.textureType==MTLTextureType2D){
            gl_upload_compressed(native,level,mip,0);
        }else for(unsigned layer=0;layer<level.depth;++layer)
            gl_upload_compressed(native,gl_compressed_window(level,level.format,layer,1),mip,layer);
    };
    const auto remember=[&](id<MTLTexture> native,std::shared_ptr<GpuMemoryReservation> lease){
        texture.compressed_base=base;
        texture.compressed_revision=revision;
        texture.compressed_texture=native;
        texture.compressed_lease=std::move(lease);
        return native;
    };
    if(auto& storage=texture.compressed_storage;storage && hardware && !volume){
        // 由同一份 Metal BC 儲存建立實體位元配置相容的檢視。仍在執行的命令保留上一版資源。
        if(storage->native_revision!=revision){
            const auto& root=*storage->levels.front();
            auto descriptor=descriptor_for(root,MTLTextureType2DArray,static_cast<unsigned>(storage->levels.size()));
            std::size_t bytes=0;
            for(const auto& mip:storage->levels)bytes+=mip->bytes.size();
            auto lease=reserve_gpu_memory(bytes);
            auto native=[device_ newTextureWithDescriptor:descriptor];
            if(native){
                for(unsigned i=0;i<storage->levels.size();++i)upload(native,*storage->levels[i],i);
                storage->native=native;
                storage->lease=std::move(lease);
                storage->native_revision=revision;
                ++gl_native_bc_uploads_;
            }
        }
        if(storage->native_revision==revision){
            auto view=[storage->native newTextureViewWithPixelFormat:gl_compressed_metal_format(image.format)
                textureType:type levels:NSMakeRange(texture.view.first_level+base,count)
                slices:NSMakeRange(texture.view.first_layer,texture.view.layers) swizzle:swizzle];
            if(view)return remember(view,storage->lease);
        }
    }
    const auto texel=gl_compressed_float(image.format)?8U:4U;
    std::size_t bytes=0;
    std::vector<std::shared_ptr<const GlCompressedImage>> levels;
    levels.reserve(count);
    for(unsigned i=0;i<count;++i){
        const auto next=gl_compressed_image(texture,texture.target,base+i);
        if(!next || next->format!=image.format ||
           next->width!=std::max(1U,image.width>>i) || next->height!=std::max(1U,image.height>>i) ||
           next->depth!=(volume?std::max(1U,image.depth>>i):image.depth))return nil;
        bytes+=hardware?next->bytes.size():static_cast<std::size_t>(next->width)*next->height*next->depth*texel;
        levels.push_back(next);
    }
    auto descriptor=descriptor_for(image,type,count);
    descriptor.swizzle=swizzle;
    auto lease=reserve_gpu_memory(bytes);
    auto native=[device_ newTextureWithDescriptor:descriptor];
    if(!native)throw std::bad_alloc{};
    for(unsigned i=0;i<count;++i)upload(native,*levels[i],i);
    if(hardware)++gl_native_bc_uploads_;else ++gl_decoded_bc_uploads_;
    return remember(native,std::move(lease));
}

std::vector<std::uint8_t> MetalGl::gl_decompress_region(const GlCompressedImage& image,const GlTextureRegion& region){
    const std::array size{image.width,image.height,image.depth},extent{region.width,region.height,region.depth};
    const std::array box{region.x,region.y,region.z,region.x+region.width,region.y+region.height,region.z+region.depth};
    const auto target=gl_compressed_float(image.format)?10U:28U;
    return gl_convert_texture_blocks(image.bytes,image.format,size,box,target,extent,1);
}
