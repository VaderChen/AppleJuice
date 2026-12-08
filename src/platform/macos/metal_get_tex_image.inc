namespace {
unsigned gl_readback_texel_bytes(MTLPixelFormat pixel_format){
    switch(pixel_format){
    case MTLPixelFormatR8Unorm:return 1;case MTLPixelFormatRG8Unorm:case MTLPixelFormatR16Unorm:case MTLPixelFormatR16Float:return 2;
    case MTLPixelFormatRGBA8Unorm:case MTLPixelFormatRGBA8Unorm_sRGB:case MTLPixelFormatRG16Unorm:
    case MTLPixelFormatRG11B10Float:case MTLPixelFormatR32Float:case MTLPixelFormatRG16Float:case MTLPixelFormatDepth32Float:return 4;
    case MTLPixelFormatRGBA16Unorm:case MTLPixelFormatRG32Float:case MTLPixelFormatRGBA16Float:return 8;case MTLPixelFormatRGBA32Float:return 16;
    default:return 0;}
}

std::array<float,4> gl_decode_readback(MTLPixelFormat pixel_format,const std::uint8_t* p){
    std::array<float,4> value{0,0,0,1};
    const auto u16=[&](unsigned i){std::uint16_t x;std::memcpy(&x,p+i*2,2);return x/65535.F;};
    const auto f16=[&](unsigned i){__fp16 x;std::memcpy(&x,p+i*2,2);return static_cast<float>(x);};
    const auto f32=[&](unsigned i){float x;std::memcpy(&x,p+i*4,4);return x;};
    switch(pixel_format){
    case MTLPixelFormatRGBA8Unorm:case MTLPixelFormatRGBA8Unorm_sRGB:
        for(unsigned c=0;c<4;++c)value[c]=p[c]/255.F;break;
    case MTLPixelFormatR8Unorm:value[0]=p[0]/255.F;break;
    case MTLPixelFormatRG8Unorm:value[0]=p[0]/255.F;value[1]=p[1]/255.F;break;
    case MTLPixelFormatR16Unorm:value[0]=u16(0);break;
    case MTLPixelFormatRG16Unorm:value[0]=u16(0);value[1]=u16(1);break;
    case MTLPixelFormatRGBA16Unorm:for(unsigned c=0;c<4;++c)value[c]=u16(c);break;
    case MTLPixelFormatRG11B10Float:{
        std::uint32_t word;
        std::memcpy(&word,p,4);
        for(unsigned c=0;c<3;++c)value[c]=unpack_rg11b10(word,c);
        break;
    }
    case MTLPixelFormatR16Float:value[0]=f16(0);break;
    case MTLPixelFormatRG16Float:value[0]=f16(0);value[1]=f16(1);break;
    case MTLPixelFormatRGBA16Float:for(unsigned c=0;c<4;++c)value[c]=f16(c);break;
    case MTLPixelFormatR32Float:case MTLPixelFormatDepth32Float:value[0]=f32(0);break;
    case MTLPixelFormatRG32Float:value[0]=f32(0);value[1]=f32(1);break;
    case MTLPixelFormatRGBA32Float:for(unsigned c=0;c<4;++c)value[c]=f32(c);break;
    default:break;
    }
    return value;
}
}

std::uint64_t MetalGl::gl_texture_readback(std::span<const std::uint64_t> args,std::span<std::uint8_t> output){
    const auto u=[&](unsigned index){return static_cast<unsigned>(args[index]);};
    const auto fail=[&](unsigned code){error(code);return std::uint64_t{0};};
    const auto selector=u(0),source=u(1),level=u(3),format=u(11),type=u(12);
    const bool blocks=u(4)&gl_texture_read_compressed,subimage=u(4)&gl_texture_read_region;
    auto target=u(2);
    if(selector!=gl_texture_named && target!=0xde0 && target!=0xde1 && target!=0x806f &&
       !gl_is_cube_face(target) && !gl_is_texture_array(target))
        return fail(0x500);
    Texture* object=nullptr;
    if(selector==gl_texture_unit){
        if(source-gl_texture0>=gl_texture_unit_count)return fail(0x500);
        object=bound_texture(gl_is_cube_face(target)?gl_texture_cube:target,source-gl_texture0);
    }else object=gl_texture_for_command(selector,source,target,selector!=gl_texture_named);
    if(!object)return 0;
    const bool volume=target==0x806f,cube=target==gl_texture_cube,face=gl_is_cube_face(target);
    const bool array=gl_is_texture_array(target),one_d_array=target==gl_texture_1d_array;
    const bool layered=volume || cube || array;
    if(!layered && !face && target!=0xde0 && target!=0xde1)return fail(0x502);
    if(level>(volume?static_cast<unsigned>(std::bit_width(max_volume_size)-1):14U))return fail(0x501);
    if(!blocks){
        if(format==0x1901 || type==0x1a00)return fail(0x500);
        if(const auto code=pixel_format_error(format,type))return fail(code);
    }
    GlTextureRegion region{level,u(5),u(6),u(7),u(8),u(9),u(10)};
    if(subimage && one_d_array){
        if(region.z || region.depth!=1)return fail(0x501);
        region.z=region.y;region.depth=region.height;region.y=0;region.height=1;
    }
    if(subimage && (region.x>INT32_MAX || region.y>INT32_MAX || region.z>INT32_MAX ||
       region.width>INT32_MAX || region.height>INT32_MAX || region.depth>INT32_MAX ||
       (target==0xde0 && (region.y || region.height!=1)) ||
       (!layered && (region.z || region.depth!=1))))return fail(0x501);

    if(cube && (region.z>gl_cube_face_count || region.depth>gl_cube_face_count-region.z))return fail(0x501);
    const auto plane_target=[&](unsigned index){return cube?gl_cube_positive_x+region.z+index:target;};
    const auto first=cube && region.z==gl_cube_face_count?gl_cube_positive_x:plane_target(0);
    const auto image=gl_compressed_image(*object,first,level);
    const auto* indexed=gl_indexed_image(*object,first,level);
    if(cube && !indexed && !gl_cube_complete(*object,object->effective_base()))return fail(0x502);
    if(blocks && !image)return fail(0x502);
    if(!blocks && format==0x1900 && (!indexed || (!gl_index_input_type(type) && type!=0x1406)))return fail(0x500);
    auto surface=gl_texture_image(*object,first,level).value_or(GlVolumeLevel{});
    if(cube)surface.depth=gl_cube_face_count;
    if(!subimage){region.width=surface.width;region.height=surface.height;region.depth=surface.depth;}
    if(region.x>surface.width || region.y>surface.height || region.z>surface.depth ||
       region.width>surface.width-region.x || region.height>surface.height-region.y || region.depth>surface.depth-region.z)
        return fail(0x501);
    if(!region.width || !region.height || !region.depth)return 0;
    if(cube){
        for(unsigned i=0;i<region.depth;++i){
            const auto slice=gl_texture_image(*object,plane_target(i),level);
            if(!slice || slice->width!=surface.width || slice->height!=surface.height || slice->format!=surface.format ||
               slice->native.pixelFormat!=surface.native.pixelFormat)return fail(0x502);
        }
    }

    if(blocks){
        // 壓縮資料的每個切片以 4×4 區塊儲存，末端不完整的區塊只能隨完整維度讀回。
        if(region.x%4 || region.y%4 || (region.width%4 && (region.x || region.width!=image->width)) ||
           (region.height%4 && (region.y || region.height!=image->height)))return fail(0x501);
        const auto block_bytes=gl_compressed_block_bytes(image->format);
        const auto row=gl_compressed_row_bytes(image->format,region.width),source_row=gl_compressed_row_bytes(image->format,image->width);
        const auto plane=gl_compressed_plane_bytes(image->format,region.width,region.height);
        const auto source_plane=gl_compressed_plane_bytes(image->format,image->width,image->height);
        const auto rows=(region.height+3U)/4U;
        const auto required=plane*region.depth;
        if(required>args[14])return fail(0x505);
        if(output.empty())return required;
        if(output.size()<required)return fail(0x502);
        const auto start=region.y/4U*source_row+region.x/4U*block_bytes;
        for(unsigned z=0;z<region.depth;++z){
            const auto slice=cube?gl_compressed_image(*object,plane_target(z),level):image;
            const auto slice_offset=cube?0:(region.z+z)*source_plane;
            for(unsigned y=0;y<rows;++y)
                std::memcpy(output.data()+z*plane+y*row,slice->bytes.data()+slice_offset+start+y*source_row,row);
        }
        return required;
    }

    if(!indexed && !image && !surface.native)return 0;
    const auto native_format=indexed?MTLPixelFormatRGBA16Unorm:
        image?(gl_compressed_float(image->format)?MTLPixelFormatRGBA16Float:MTLPixelFormatRGBA8Unorm):surface.native.pixelFormat;
    if((format==0x1902)!=(native_format==MTLPixelFormatDepth32Float))return fail(0x502);
    const auto texel=gl_readback_texel_bytes(native_format);
    if(!texel)return fail(0x502);
    const auto store=pixel_store(true,region.width,false);
    const auto geometry=pixel_geometry(store,format,type);
    if(args[13]%geometry.element)return fail(0x502);
    const auto parameter=[&](unsigned pname){
        const auto it=pixel_.find(pname);
        return it==pixel_.end()?std::size_t{}:static_cast<std::size_t>(it->second);
    };
    const auto skip_images=layered && !one_d_array?parameter(0x806b):0U;
    const auto image_rows=layered && !one_d_array && parameter(0x806c)?parameter(0x806c):region.height;
    const auto last_row=(skip_images+region.depth-1U)*image_rows+store.skip_rows+region.height-1U;
    const auto last_bytes=(store.skip_pixels+region.width)*geometry.group;
    if(last_bytes>args[14] || last_row>(args[14]-last_bytes)/geometry.stride)return fail(0x505);
    const auto required=last_row*geometry.stride+last_bytes;
    if(output.empty())return required;
    if(output.size()<required)return fail(0x502);

    if(indexed){
        const auto& palette=gl_active_palette(*object);
        const auto channels=format==0x1900?1U:4U;
        std::vector<float> pixels(std::size_t{region.width}*region.height*channels);
        for(unsigned i=0;i<region.depth;++i){
            const auto& indices=cube?*gl_indexed_image(*object,plane_target(i),level):*indexed;
            for(unsigned y=0;y<region.height;++y){
                const auto start=((volume?std::size_t{region.z+i}:0U)*indices.height+region.y+y)*indices.width+region.x;
                for(unsigned x=0;x<region.width;++x){
                    const auto index=indices.indices[start+x];
                    auto* destination=pixels.data()+(std::size_t{y}*region.width+x)*channels;
                    if(channels==1)*destination=index;
                    else{
                        const auto color=gl_palette_color(palette.get(),index,false);
                        std::copy(color.begin(),color.end(),destination);
                    }
                }
            }
            const auto offset=(skip_images+i)*image_rows*geometry.stride;
            pack_pixels(pixels,channels,region.width,region.height,format,type,false,output.subspan(offset));
        }
        return required;
    }

    const auto row=std::size_t{region.width}*texel;
    const auto plane=row*region.height;
    const bool copy_bytes=type==0x1401 && ((format==0x1908 &&
        (native_format==MTLPixelFormatRGBA8Unorm || native_format==MTLPixelFormatRGBA8Unorm_sRGB)) ||
        (format==0x1903 && native_format==MTLPixelFormatR8Unorm) || (format==0x8227 && native_format==MTLPixelFormatRG8Unorm));
    std::vector<std::uint8_t> raw;
    if(image){
        if(!cube)raw=gl_decompress_region(*image,region);
    }
    else{
        raw.resize(plane);
        flush(true);
    }
    const auto count=std::size_t{region.width}*region.height;
    std::vector<float> pixels(copy_bytes?0U:count*4U);
    for(unsigned i=0;i<region.depth;++i){
        if(image && cube){
            const auto face_image=gl_compressed_image(*object,plane_target(i),level);
            raw=gl_decompress_region(*face_image,{level,region.x,region.y,0,region.width,region.height,1});
        }else if(!image){
            const auto& slice=cube?*gl_cube_face(object->cube.get(),level,region.z+i):surface;
            const auto area=MTLRegionMake3D(region.x,region.y,volume?region.z+i:0U,region.width,region.height,1U);
            [slice.native getBytes:raw.data() bytesPerRow:row bytesPerImage:plane fromRegion:area
                        mipmapLevel:slice.level slice:array?region.z+i:0U];
        }
        const auto* data=raw.data()+(image && !cube?i*plane:0U);
        const auto offset=(skip_images+i)*image_rows*geometry.stride;
        if(copy_bytes){
            const auto start=offset+store.skip_rows*geometry.stride+store.skip_pixels*geometry.group;
            for(unsigned y=0;y<region.height;++y)
                std::memcpy(output.data()+start+y*geometry.stride,data+y*row,row);
        }else{
            for(std::size_t j=0;j<count;++j){
                const auto pixel=gl_decode_readback(native_format,data+j*texel);
                std::copy(pixel.begin(),pixel.end(),pixels.begin()+static_cast<std::ptrdiff_t>(j*4U));
            }
            pack_pixels(pixels,4,region.width,region.height,format,type,false,output.subspan(offset));
        }
    }
    return required;
}
