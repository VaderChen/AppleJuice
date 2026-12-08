namespace {
unsigned gl_image_texture_target(unsigned type){
    constexpr std::array targets{0xde0U,0xde1U,0x806fU,0x84f5U,gl_texture_cube,gl_texture_buffer,
        gl_texture_1d_array,gl_texture_2d_array,gl_texture_cube_array,gl_texture_2d_ms,gl_texture_2d_ms_array};
    return gl_image_uniform(type)?targets[(type-0x904c)%targets.size()]:0;
}

bool gl_image_read_write_supported(id<MTLDevice> device,MTLPixelFormat format){
    const auto tier=device.readWriteTextureSupport;
    switch(format){
    case MTLPixelFormatR32Float:case MTLPixelFormatR32Uint:case MTLPixelFormatR32Sint:
        return tier>=MTLReadWriteTextureTier1;
    case MTLPixelFormatRGBA32Float:case MTLPixelFormatRGBA32Uint:case MTLPixelFormatRGBA32Sint:
    case MTLPixelFormatRGBA16Float:case MTLPixelFormatRGBA16Uint:case MTLPixelFormatRGBA16Sint:
    case MTLPixelFormatRGBA8Unorm:case MTLPixelFormatRGBA8Uint:case MTLPixelFormatRGBA8Sint:
    case MTLPixelFormatR16Float:case MTLPixelFormatR16Uint:case MTLPixelFormatR16Sint:
    case MTLPixelFormatR8Unorm:case MTLPixelFormatR8Uint:case MTLPixelFormatR8Sint:
        return tier>=MTLReadWriteTextureTier2;
    default:return false;
    }
}
}

std::uint64_t MetalGl::gl_image_binding(GlOperation op,std::span<const std::uint64_t> args,
    std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto unit=u(0);
    if(op==GlOperation::GetImageBinding){
        const auto pname=unit,index=u(1);
        if(index>=gl_image_unit_count){error(0x501);return 0;}
        if(output.size()<sizeof(double))return 0;
        const auto& bind=gl_.image_bindings[index];
        unsigned value;
        switch(pname){
        case 0x8f3a:value=bind.name;break;
        case 0x8f3b:value=bind.level;break;
        case 0x8f3c:value=bind.layered;break;
        case 0x8f3d:value=bind.layer;break;
        case 0x8f3e:value=bind.access;break;
        case 0x906e:value=bind.format;break;
        default:error(0x500);return 0;
        }
        const double numeric=value;
        std::memcpy(output.data(),&numeric,sizeof(numeric));
        return 1;
    }
    const auto lookup=[&](unsigned name)->Texture*{
        if(name==UINT32_MAX || name==texture_1d_default)return nullptr;
        const auto found=textures_.find(name);
        return found!=textures_.end() && found->second.created?&found->second:nullptr;
    };
    if(op==GlOperation::BindImageTexture){
        const auto name=u(1),level=u(2),layer=u(4),access=u(5),format=u(6);
        if(unit>=gl_image_unit_count || level>INT32_MAX || layer>INT32_MAX || (name && !lookup(name))){
            error(0x501);return 0;
        }
        if(access<0x88b8 || access>0x88ba){error(0x500);return 0;}
        if(!gl_image_format(format)){error(0x501);return 0;}
        gl_.image_bindings[unit]=name?GlImageBinding{name,level,layer,access,format,u(3)!=0}:GlImageBinding{};
        return 0;
    }

    const auto count=u(1);
    if(count>INT32_MAX){error(0x501);return 0;}
    if(unit>gl_image_unit_count || count>gl_image_unit_count-unit){error(0x502);return 0;}
    if(!data.empty() && data.size()<count*sizeof(std::uint32_t)){error(0x501);return 0;}
    for(unsigned i=0;i<count;++i){
        unsigned name=0;
        if(!data.empty())std::memcpy(&name,data.data()+i*sizeof(name),sizeof(name));
        auto& bind=gl_.image_bindings[unit+i];
        if(!name){bind={};continue;}
        const auto* texture=lookup(name);
        if(!texture){error(0x502);continue;}
        unsigned format=0;
        if(texture->target==gl_texture_buffer){
            const auto& view=texture->buffer_texture;
            if(gl_texture_buffer_width(view,gl_texture_buffer_format(view.format)))format=view.format;
        }else{
            const auto target=texture->target==gl_texture_cube?gl_cube_positive_x:texture->target;
            if(const auto image=gl_texture_image(*texture,target,0);image && image->width && image->height && image->depth)
                format=image->format;
        }
        format=gl_sized_image_format(format);
        if(!gl_image_format(format)){error(0x502);continue;}
        bind={name,0,0,0x88ba,format,true};
    }
    return 0;
}

bool MetalGl::gl_prepare_stage_images(std::span<const GlBoundStage> stages,std::span<GlStageBuffers> resources){
    for(unsigned s=0;s<stages.size();++s){
        const auto& stage=*stages[s].stage;
        for(unsigned i=0;i<stage.reflection.images.size();++i){
            const auto& uniform=stage.reflection.images[i];
            const auto expected=gl_image_texture_target(uniform.type);
            for(unsigned e=0;e<uniform.count;++e){
                const auto unit=static_cast<unsigned>(stage.image_units[i][e]);
                if(unit>=gl_image_unit_count){error(0x502);return false;}
                const auto& bind=gl_.image_bindings[unit];
                const auto found=textures_.find(bind.name);
                const auto access=uniform.access;
                if(!bind.name || found==textures_.end() || (uniform.format && bind.format!=uniform.format) ||
                   (bind.access==0x88b8 && (access&gl_image_write)) || (bind.access==0x88b9 && (access&gl_image_read))){
                    error(0x502);return false;
                }
                auto& texture=found->second;
                const auto storage=gl_image_texture_storage(bind.format);
                const auto* integer=gl_integer_renderbuffer(bind.format);
                const auto component_class=integer?(integer->signed_values?1U:2U):0U;
                const auto atomic_usage=(access&gl_image_atomic)?gl_native_image_atomic_usage(device_,bind.format):MTLTextureUsageUnknown;
                if(!storage || (uniform.type-0x904c)/11!=component_class ||
                   ((access&gl_image_atomic) && !atomic_usage) ||
                   ((access&gl_image_read_write)==gl_image_read_write && !gl_image_read_write_supported(device_,storage->format))){
                    error(0x502);return false;
                }
                auto target=texture.target;
                if(!bind.layered){
                    if(target==gl_texture_1d_array)target=0xde0;
                    else if(target==gl_texture_cube || target==gl_texture_2d_array || target==gl_texture_cube_array ||
                            target==0x806f)target=0xde1;
                    else if(target==gl_texture_2d_ms_array)target=gl_texture_2d_ms;
                }
                if(target!=expected){error(0x502);return false;}
                GlStageImage resolved;
                resolved.argument=uniform.argument+e;
                resolved.name=bind.name;
                resolved.access=access;
                if(target==gl_texture_buffer){
                    const auto& view=texture.buffer_texture;
                    const auto format=gl_texture_buffer_format(view.format);
                    const auto image_format=gl_texture_buffer_format(bind.format);
                    const auto width=gl_texture_buffer_width(view,format);
                    const auto dxgi=gl_texture_buffer_native_format(image_format);
                    if(bind.level || !width || !dxgi || format.expand() || image_format.expand() ||
                       format.bytes()!=image_format.bytes() || view.source->mapping.blocks_use()){
                        error(0x502);return false;
                    }
                    // 同一資料可能也是繪圖、uniform 或儲存緩衝區來源。共用 Metal backing 供各種繫結使用。
                    gl_make_storage_writable(view.source);
                    resolved.buffer=view.source;
                    resolved.resource=gl_buffer_resource(view.source);
                    MTLTextureUsage usage=MTLTextureUsageShaderRead;
                    if(access&gl_image_write)usage|=MTLTextureUsageShaderWrite;
                    usage|=atomic_usage;
                    resolved.native=gl_metal_texture_buffer(resolved.resource,dxgi,static_cast<unsigned>(view.offset),width,
                        image_format.bytes(),usage);
                }else{
                    auto source_target=texture.target;
                    std::optional<GlVolumeLevel> image;
                    if(source_target==gl_texture_cube){
                        const auto* cube=gl_complete_cube_level(texture,bind.level);
                        if(bind.layered && cube)image=cube->cube;
                        else if(!bind.layered && bind.layer<gl_cube_face_count)
                            image=gl_texture_image(texture,gl_cube_positive_x+bind.layer,bind.level);
                    }else{
                        image=gl_texture_image(texture,source_target,bind.level);
                    }
                    const auto original=image&&image->native?gl_image_texture_storage(image->format):std::nullopt;
                    if(!original || original->texel_size()!=storage->texel_size() ||
                       !gl_image_format(gl_sized_image_format(image->format)) ||
                       (access&gl_image_write && !(image->native.usage&MTLTextureUsageShaderWrite)) ||
                       (atomic_usage && !(image->native.usage&atomic_usage))){
                        error(0x502);return false;
                    }
                    auto native=image->native;
                    auto type=native.textureType;
                    NSUInteger layer=0,layers=gl_native_texture_slices(native);
                    if(!bind.layered && (gl_is_texture_array(texture.target) || texture.target==gl_texture_2d_ms_array)){
                        if(bind.layer>=layers){error(0x502);return false;}
                        layer=bind.layer;layers=1;
                        type=target==gl_texture_2d_ms?MTLTextureType2DMultisample:MTLTextureType2D;
                    }else if(!bind.layered && texture.target==0x806f){
                        error(0x502);return false;
                    }
                    if(storage->format!=native.pixelFormat || image->level || native.mipmapLevelCount!=1 ||
                       type!=native.textureType || layer || layers!=gl_native_texture_slices(native))
                        native=[native newTextureViewWithPixelFormat:storage->format textureType:type
                                levels:NSMakeRange(image->level,1) slices:NSMakeRange(layer,layers)];
                    resolved.native=native;
                    resolved.lease=image->lease;
                }
                if(!resolved.native){error(0x502);return false;}
                resources[s].images.push_back(std::move(resolved));
            }
        }
    }
    return true;
}

void MetalGl::gl_mark_stage_image_writes(std::span<const GlStageBuffers> resources){
    for(const auto& stage:resources)for(const auto& image:stage.images){
        if(!(image.access&gl_image_write))continue;
        if(image.buffer){
            image.buffer->storage_gpu_written=true;
            image.buffer->storage_mapping_dirty=true;
            ++image.buffer->content_generation;
            note_gpu_write(image.resource);
        }else if(const auto it=textures_.find(image.name);it!=textures_.end()){
            it->second.volume_mips={};
            if(it->second.cube)it->second.cube->mip_chain={};
        }
    }
}
