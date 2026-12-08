std::optional<GlVolumeLevel> MetalGl::gl_texture_image(const Texture& texture,unsigned target,unsigned level){
    if(const auto* image=gl_indexed_image(texture,target,level))
        return GlVolumeLevel{nil,image->lease,level,image->width,image->height,image->depth,image->format};
    if(const auto image=gl_compressed_image(texture,target,level))
        return GlVolumeLevel{nil,image->blocks->lease,level,image->width,image->height,image->depth,image->format};
    if(gl_is_cube_face(target)){
        const auto* image=gl_cube_face(texture.cube.get(),level,target-gl_cube_positive_x);
        if(image && (image->native || gl_compressed_block_bytes(image->format)))return *image;
        return std::nullopt;
    }
    if(target==0x806f){
        const auto found=texture.volume_levels.find(level);
        if(found!=texture.volume_levels.end() && found->second.native)return found->second;
        return std::nullopt;
    }
    const auto found=texture.formats.find(level);
    if(found==texture.formats.end() || !texture.native || level>=texture.native.mipmapLevelCount)return std::nullopt;
    return GlVolumeLevel{texture.native,texture.lease,level,
        static_cast<unsigned>(std::max<NSUInteger>(1,texture.native.width>>level)),
        static_cast<unsigned>(std::max<NSUInteger>(1,texture.native.height>>level)),
        gl_is_texture_array(target)?texture.view.layers:1U,found->second};
}

void MetalGl::gl_copy_texture_slice(Texture& texture,unsigned target,const GlTextureRegion& region,int source_x,int source_y,bool convolution){
    if(gl_framebuffer_status(true)!=0x8cd5){error(0x506);return;}
    // 完整性檢查可能將同一立方體的獨立面整合成共用儲存，之後才能取得複製目的影像。
    const auto destination=*gl_texture_image(texture,target,region.level);
    const bool volume=target==0x806f,depth=destination.native.pixelFormat==MTLPixelFormatDepth32Float;
    const bool compressed_array=gl_is_texture_array(target) && gl_compressed_block_bytes(destination.format);
    const auto filter=!depth && convolution?active_convolution(target==0xde0?1U:2U):-1;
    const auto extent=convolution_extent({region.width,region.height},filter);
    if(!extent.width || !extent.height)return;
    if(!gl_.read_framebuffer && !depth && !state_.read_buffer){error(0x502);return;}
    const unsigned format=depth?0x1902U:0x1908U,type=0x1406;
    if(gl_.read_framebuffer){
        const auto& framebuffer=*gl_.framebuffers.at(gl_.read_framebuffer);
        const auto found=framebuffer.attachments.find(depth?0x8d00U:framebuffer.read_buffer);
        if(found==framebuffer.attachments.end()){error(0x502);return;}
        const auto& attachment=found->second;
        auto source=attachment.texture_target==gl_texture_cube && attachment.layered?attachment.slice_view:attachment.texture.native;
        if(source.sampleCount>1){error(0x502);return;}
        const auto source_level=attachment.native_level;
        const auto width=std::max<NSUInteger>(1,source.width>>source_level),height=std::max<NSUInteger>(1,source.height>>source_level);
        const auto root=[](id<MTLTexture> image){
            while(image.parentTexture)image=image.parentTexture;
            return image;
        };
        const auto input_format=attachment.renderbuffer?attachment.renderbuffer->format:
            attachment.texture_target==0x806f?attachment.texture.volume_levels.at(attachment.level).format:
            attachment.texture_target==gl_texture_cube?
                gl_cube_face(attachment.texture.cube.get(),attachment.level,attachment.layer)->format:
                attachment.texture.formats.at(attachment.level);
        const auto rgba=[](unsigned internal){
            return internal==4 || internal==0x1908 || internal==0x8058 ||
                   internal==0x805b || internal==0x8814 || internal==0x881a;
        };
        const bool equivalent=depth?state_.transfer.depth_scale==1 && state_.transfer.depth_bias==0:
            rgba(input_format) && rgba(destination.format) && !color_transfer_active() && !pixel_statistics_active() && filter<0;
        // FBO 與貼圖共享同一列方向。格式相容且沒有傳輸轉換時，直接發出 Metal 區域複製。
        if(destination.native && source.pixelFormat==destination.native.pixelFormat && equivalent &&
           root(source)!=root(destination.native) && source_x>=0 && source_y>=0 &&
           static_cast<std::uint64_t>(source_x)+region.width<=width &&
           static_cast<std::uint64_t>(source_y)+region.height<=height){
            const auto source_z=attachment.texture_target==0x806f?attachment.layer:0U;
            begin_commands(true,"texture_subimage_copy");
            auto encoder=[commands_ blitCommandEncoder];
            MetalEncoderScope scope{encoder};
            [encoder copyFromTexture:source sourceSlice:0 sourceLevel:source_level
                 sourceOrigin:MTLOriginMake(static_cast<unsigned>(source_x),static_cast<unsigned>(source_y),source_z)
                   sourceSize:MTLSizeMake(region.width,region.height,1) toTexture:destination.native
              destinationSlice:0 destinationLevel:destination.level
             destinationOrigin:MTLOriginMake(region.x,region.y,volume?region.z:0U)];
            scope.end();
            pending_leases_.push_back(attachment.texture.lease);
            pending_leases_.push_back(destination.lease);
            if(volume)texture.volume_mips={};
            if(gl_is_cube_face(target))texture.cube->mip_chain={};
            if(region.level==texture.effective_base() && texture.generate_mipmap){
                if(volume)generate_gl_volume_mips(texture,true);
                else if(gl_is_cube_face(target))generate_gl_cube_mips(texture,true);
                else gl_generate_texture_2d_mips(texture,true);
            }
            return;
        }
    }

    // 視窗、格式轉換及共享儲存的重疊區域先讀回。像素傳輸只在寫入目的貼圖時套用。
    const auto bytes=std::uint64_t{region.width}*region.height*(depth?4U:16U);
    if(bytes>256U*1024U*1024U)throw std::bad_alloc{};
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(bytes));
    struct RestorePixelStore {
        MetalGl& gl;
        std::map<unsigned,int> store;
        ~RestorePixelStore(){gl.pixel_.swap(store);}
    } restore{*this,std::move(pixel_)};
    pixel_={{0xd05,1},{0xcf5,1}};
    const std::array<std::uint64_t,6> read{static_cast<unsigned>(source_x),static_cast<unsigned>(source_y),
        region.width,region.height,format,type};
    if(!read_pixels_without_transfer(read,pixels))return;
    if(volume || compressed_array){
        const std::array<std::uint64_t,10> write{target,region.level,region.x,region.y,region.z,
            region.width,region.height,1,format,type};
        gl_volume_texture(GlOperation::TexSubImage3D,write,pixels,&texture,false,filter>=0?2U:0U);
    }else{
        const std::array<std::uint64_t,8> write{target,region.level,region.x,region.y,region.width,region.height,format,type};
        gl_texture(write,pixels,true,&texture,false,convolution);
    }
}

std::uint64_t MetalGl::gl_define_texture_image(std::span<const std::uint64_t> args,std::span<const std::uint8_t> data){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto selector=u(0),reference=u(1),dimensions=u(3),flags=u(12);
    const auto level=u(4),internal=u(5),width=u(6),height=u(7),depth=u(8),border=u(9);
    auto target=u(2);
    const bool proxy=gl_texture_image_proxy(target),copy=flags&gl_image_copy,probe=flags&gl_image_probe;
    const bool valid=dimensions==1?target==0xde0 || target==0x8063:
        dimensions==2?target==0xde1 || target==0x8064 || gl_is_cube_face(target) || target==gl_proxy_cube:
        dimensions==3 && (target==0x806f || target==0x8070);
    if(!valid || (copy && proxy) ||
       (selector==gl_texture_unit && reference-gl_texture0>=gl_texture_unit_count)){error(0x500);return 0;}
    if(proxy && selector==gl_texture_named_ext && reference){error(0x502);return 0;}
    const auto storage=copy?gl_texture_storage(internal):std::nullopt;
    if(copy && (gl_index_bits(internal) || internal==0x1900)){error(0x500);return 0;}
    const bool depth_copy=storage && storage->format==MTLPixelFormatDepth32Float;
    const bool recording=probe && compiling_ && !replaying_ && !proxy;
    if(copy && !recording){
        if(gl_framebuffer_status(true)!=0x8cd5){error(0x506);return 0;}
        if(gl_.read_framebuffer){
            const auto& framebuffer=*gl_.framebuffers.at(gl_.read_framebuffer);
            const auto attachment=framebuffer.attachments.find(depth_copy?0x8d00U:framebuffer.read_buffer);
            if(attachment==framebuffer.attachments.end() || attachment->second.texture.native.sampleCount>1){
                error(0x502);return 0;
            }
        }else if(!depth_copy && !state_.read_buffer){error(0x502);return 0;}
    }
    Texture uncreated;
    auto* texture=proxy?nullptr:recording?&uncreated:
        gl_texture_for_command(selector,reference,target,gl_is_cube_face(target),probe?&uncreated:nullptr);
    if(!texture && !proxy)return 0;
    const auto format=copy?(depth_copy?0x1902U:0x1908U):u(10);
    const auto type=copy?0x1406U:u(11);
    struct RestoreError{
        unsigned& slot;
        unsigned previous;
        ~RestoreError(){if(previous)slot=previous;}
    } restore{error_,std::exchange(error_,0)};
    if(dimensions==3){
        const std::array<std::uint64_t,9> image{target,level,internal,width,height,depth,border,format,type};
        gl_volume_texture(GlOperation::TexImage3D,image,data,texture,probe);
    }else{
        const std::array<std::uint64_t,8> image{target,level,internal,width,height,border,format,type};
        gl_texture(image,data,false,texture,probe);
        const auto extent=convolution_extent({width,height},depth_copy?-1:active_convolution(dimensions));
        if(!error_ && copy && !probe && extent.width && extent.height){
            gl_copy_texture_slice(*texture,target,GlTextureRegion{level,0,0,0,width,height,1},
                                  std::bit_cast<int>(u(10)),std::bit_cast<int>(u(11)));
        }
    }
    return !error_;
}

std::uint64_t MetalGl::gl_texture_sub_image(std::span<const std::uint64_t> args,std::span<const std::uint8_t> data){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto selector=u(0),dimensions=u(3),flags=u(13);
    const GlTextureRegion region{u(4),u(5),u(6),u(7),u(8),u(9),u(10)};
    auto target=u(2);
    if(selector==gl_texture_unit && u(1)-gl_texture0>=gl_texture_unit_count){error(0x500);return 0;}
    // EXT 的 2D 入口以面枚舉選立方體；核心的 3D 入口以 Z 偏移和深度選面。
    if(selector!=gl_texture_named){
        const bool valid=dimensions==1?target==0xde0:dimensions==2?
            target==0xde1 || target==gl_texture_1d_array || gl_is_cube_face(target):
            target==0x806f || target==gl_texture_2d_array || target==gl_texture_cube_array;
        if(!valid){error(0x500);return 0;}
    }
    const bool copy=flags&gl_subimage_copy,probe=flags&gl_subimage_probe;
    const auto format=u(11),type=u(12);
    if(!copy)if(const auto invalid=pixel_format_error(format,type)){error(invalid);return 0;}
    if(probe && compiling_ && !replaying_){
        // 影像內容在編譯時擷取，物件內容與綁定的尺寸直到回放才有意義。
        if(region.level>14 || region.x>INT32_MAX || region.y>INT32_MAX || region.z>INT32_MAX ||
           region.width>INT32_MAX || region.height>INT32_MAX || region.depth>INT32_MAX){error(0x501);return 0;}
        return 1;
    }
    Texture uncreated;
    auto* texture=gl_texture_for_command(selector,u(1),target,selector!=gl_texture_named && gl_is_cube_face(target),probe?&uncreated:nullptr);
    if(!texture)return 0;
    const bool whole_cube=selector==gl_texture_named && target==gl_texture_cube;
    const bool volume=target==0x806f;
    const bool array=gl_is_texture_array(target),one_d_array=target==gl_texture_1d_array;
    if(selector==gl_texture_named){
        const bool valid=dimensions==1?target==0xde0:dimensions==2?target==0xde1 || one_d_array:
            volume || whole_cube || (array && !one_d_array);
        if(!valid){error(0x502);return 0;}
    }
    if(region.level>(volume?static_cast<unsigned>(std::bit_width(max_volume_size))-1U:14U) ||
       region.x>INT32_MAX || region.y>INT32_MAX || region.z>INT32_MAX ||
       region.width>INT32_MAX || region.height>INT32_MAX || region.depth>INT32_MAX ||
       (dimensions==1 && (region.y || region.height!=1)) ||
       (whole_cube && (region.z>gl_cube_face_count || region.depth>gl_cube_face_count-region.z))){error(0x501);return 0;}
    if(array){
        const auto image=gl_texture_image(*texture,target,region.level);
        if(!image){error(0x502);return 0;}
        const auto first_layer=one_d_array?region.y:region.z;
        const auto count=one_d_array?region.height:region.depth;
        const auto y=one_d_array?0U:region.y,height=one_d_array?1U:region.height;
        const bool depth=image->native.pixelFormat==MTLPixelFormatDepth32Float;
        const auto filter=!depth && (copy || one_d_array)?active_convolution(2):-1;
        const auto extent=convolution_extent({region.width,one_d_array?count:height},filter);
        const auto output_layers=one_d_array?extent.height:count,output_height=one_d_array?1U:extent.height;
        if(first_layer>image->depth || output_layers>image->depth-first_layer ||
           region.x>image->width || extent.width>image->width-region.x || y>image->height || output_height>image->height-y){
            error(0x501);return 0;
        }
        if(gl_compressed_block_bytes(image->format)){
            if(copy){
                if(!probe && region.width && height && count)
                    gl_copy_texture_slice(*texture,target,region,std::bit_cast<int>(format),std::bit_cast<int>(type));
                return !error_;
            }
            const std::array<std::uint64_t,10> write{target,region.level,region.x,y,first_layer,
                region.width,height,count,format,type};
            gl_volume_texture(GlOperation::TexSubImage3D,write,data,texture,probe);
            return !error_;
        }
        if(!copy && (format==0x1901 || (format==0x1902)!=(image->native.pixelFormat==MTLPixelFormatDepth32Float))){
            error(0x502);return 0;
        }
        if(probe || !region.width || !height || !count)return 1;
        if(!copy && data.empty()){error(0x502);return 0;}
        const auto source_y=std::bit_cast<std::int32_t>(type);
        const auto texture_slice=[&](unsigned layer_index){
            const auto layer=gl_texture_array_layer(*texture,region.level,first_layer+layer_index);
            Texture slice;
            slice.native=layer.native;
            slice.lease=layer.lease;
            slice.formats.emplace(0,layer.format);
            return slice;
        };
        if(one_d_array && filter>=0){
            if(!extent.width || !extent.height)return 1;
            if(std::uint64_t{region.width}*count>32U*1024U*1024U)throw std::bad_alloc{};
            PixelImage filtered{region.width,count,1,{}};
            if(copy){
                filtered.values.resize(static_cast<std::size_t>(region.width)*count*4);
                const std::array<std::uint64_t,6> read{format,type,region.width,count,0x1908U,0x1406U};
                auto bytes=std::span(reinterpret_cast<std::uint8_t*>(filtered.values.data()),filtered.values.size()*sizeof(float));
                if(!read_pixels_without_transfer(read,bytes))return 0;
                apply_convolution(filtered,filter,color_table_lookup_flags(),false,false);
            }else{
                auto decoded=unpack_image(region.width,count,format,type,data,false,false,true,2);
                if(!decoded)return 0;
                filtered=std::move(*decoded);
            }
            if(filtered.discarded)return 1;
            const auto stride=static_cast<std::size_t>(filtered.width)*4*sizeof(float);
            const auto* pixels=reinterpret_cast<const std::uint8_t*>(filtered.values.data());
            const std::array<std::uint64_t,8> write{0xde1,0,region.x,0,filtered.width,1,0x1908U,0x1406U};
            for(unsigned i=0;i<filtered.height;++i){
                auto slice=texture_slice(i);
                gl_texture(write,{pixels+i*stride,stride},true,&slice,false,false,false);
            }
            if(region.level==texture->effective_base() && texture->generate_mipmap)gl_generate_texture_2d_mips(*texture,true);
            return 1;
        }
        if(copy && one_d_array && std::int64_t{source_y}+count-1>INT32_MAX){error(0x501);return 0;}
        auto layout=std::pair<std::size_t,std::size_t>{};
        if(!copy)layout=one_d_array?std::pair{pixel_geometry(pixel_store(false,region.width,false),format,type).stride,std::size_t{0}}:
            volume_pixel_layout(false,region.width,height,format,type);
        if(!copy && (layout.second>=data.size() || (count>1 && layout.first>(data.size()-layout.second)/(count-1)))){
            error(0x501);return 0;
        }
        for(unsigned i=0;i<count;++i){
            auto slice=texture_slice(i);
            if(copy)gl_copy_texture_slice(slice,0xde1,{0,region.x,y,0,region.width,height,1},
                std::bit_cast<std::int32_t>(format),source_y+(one_d_array?static_cast<int>(i):0),!one_d_array);
            else{
                const std::array<std::uint64_t,8> write{0xde1,0,region.x,y,region.width,height,format,type};
                gl_texture(write,data.subspan(layout.second+i*layout.first),true,&slice,false,false);
            }
        }
        if(region.level==texture->effective_base() && texture->generate_mipmap &&
           (image->native.pixelFormat==MTLPixelFormatDepth32Float || !pixel_statistics_sink()))
            gl_generate_texture_2d_mips(*texture,true);
        return 1;
    }
    const auto image_count=whole_cube?region.depth:1U;
    const auto plane_target=[&](unsigned index){return whole_cube?gl_cube_positive_x+region.z+index:target;};
    for(unsigned index=0;index<image_count;++index){
        const auto plane=plane_target(index);
        const auto image=gl_texture_image(*texture,plane,region.level);
        if(!image){error(0x502);return 0;}
        const bool indexed=gl_index_bits(image->format)!=0;
        if(indexed && (copy || format!=0x1900)){error(0x502);return 0;}
        if(indexed && !gl_index_input_type(type)){error(0x500);return 0;}
        const bool color=!indexed && (copy?image->native.pixelFormat!=MTLPixelFormatDepth32Float:gl_convolution_color_format(format));
        const auto filter=color?active_convolution(copy && dimensions==3?2U:dimensions):-1;
        const auto extent=convolution_extent({region.width,region.height},filter);
        if(region.x>image->width || extent.width>image->width-region.x ||
           region.y>image->height || extent.height>image->height-region.y ||
           (volume && (region.z>image->depth || region.depth>image->depth-region.z))){error(0x501);return 0;}
        if(const auto blocks=gl_compressed_image(*texture,plane,region.level);
           blocks && extent.width && extent.height && (region.x || region.y) &&
           !gl_compressed_region(*blocks,region.x,region.y,extent.width,extent.height)){
            error(0x502);return 0;
        }
        if(!copy && (format==0x1901 || (format==0x1902)!=(image->native.pixelFormat==MTLPixelFormatDepth32Float))){
            error(0x502);return 0;
        }
    }
    if(probe || !region.width || !region.height || !region.depth)return 1;
    if(copy){
        gl_copy_texture_slice(*texture,plane_target(0),region,std::bit_cast<int>(format),std::bit_cast<int>(type));
        return 1;
    }
    if(data.empty()){error(0x502);return 0;}
    if(volume){
        const std::array<std::uint64_t,10> write{target,region.level,region.x,region.y,region.z,
            region.width,region.height,region.depth,format,type};
        gl_volume_texture(GlOperation::TexSubImage3D,write,data,texture);
    }else if(whole_cube){
        const auto [stride,first]=volume_pixel_layout(false,region.width,region.height,format,type);
        if(first>data.size() || (image_count>1 && stride>(data.size()-first)/(image_count-1))){error(0x501);return 0;}
        for(unsigned index=0;index<image_count;++index){
            const std::array<std::uint64_t,8> write{plane_target(index),region.level,region.x,region.y,
                region.width,region.height,format,type};
            gl_cube_texture(write,data.subspan(first+index*stride),true,texture,false,false,0);
        }
        if(region.level==texture->effective_base() && texture->generate_mipmap && (format==0x1902 || !pixel_statistics_sink()))
            generate_gl_cube_mips(*texture,true);
    }else{
        const std::array<std::uint64_t,8> write{target,region.level,region.x,region.y,region.width,region.height,format,type};
        gl_texture(write,data,true,texture);
    }
    return 1;
}
