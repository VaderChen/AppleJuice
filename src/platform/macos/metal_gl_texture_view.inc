namespace {
// 格式相容性採 OpenGL 的資料位元配置類別。深度格式與表外格式只允許相同格式。
unsigned gl_texture_view_class(unsigned format){
    switch(format){
    case 0x8814:case 0x8d70:case 0x8d82:return 0x82c4;
    case 0x8815:case 0x8d71:case 0x8d83:return 0x82c5;
    case 0x881a:case 0x8230:case 0x8d76:case 0x823c:case 0x8d88:case 0x823b:
    case 0x805b:case 0x8f9b:return 0x82c6;
    case 0x8054:case 0x8f9a:case 0x881b:case 0x8d77:case 0x8d89:return 0x82c7;
    case 0x822f:case 0x8c3a:case 0x822e:case 0x906f:case 0x8d7c:case 0x823a:case 0x8236:
    case 0x8d8e:case 0x8239:case 0x8235:case 0x8059:case 0x8058:case 0x822c:
    case 0x8f97:case 0x8f99:case 0x8c43:case 0x8c3d:return 0x82c8;
    case 0x8051:case 0x8f96:case 0x8c41:case 0x8d7d:case 0x8d8f:return 0x82c9;
    case 0x822d:case 0x8238:case 0x8234:case 0x8237:case 0x8233:case 0x822b:case 0x822a:
    case 0x8f95:case 0x8f98:return 0x82ca;
    case 0x8232:case 0x8231:case 0x8229:case 0x8f94:return 0x82cb;
    case 0x83f0:case 0x8c4c:return 0x82cc;
    case 0x83f1:case 0x8c4d:return 0x82cd;
    case 0x83f2:case 0x8c4e:return 0x82ce;
    case 0x83f3:case 0x8c4f:return 0x82cf;
    case 0x8dbb:case 0x8dbc:return 0x82d0;
    case 0x8dbd:case 0x8dbe:return 0x82d1;
    case 0x8e8c:case 0x8e8d:return 0x82d2;
    case 0x8e8e:case 0x8e8f:return 0x82d3;
    default:return 0;
    }
}

std::optional<MTLTextureType> gl_native_view_type(unsigned target){
    switch(target){
    case 0xde0:case 0xde1:return MTLTextureType2D; // 1D 共用高度為 1 的 2D 儲存。
    case gl_texture_1d_array:case gl_texture_2d_array:return MTLTextureType2DArray;
    case 0x806f:return MTLTextureType3D;
    case gl_texture_cube:return MTLTextureTypeCube;
    case gl_texture_cube_array:return MTLTextureTypeCubeArray;
    case gl_texture_2d_ms:return MTLTextureType2DMultisample;
    case gl_texture_2d_ms_array:return MTLTextureType2DMultisampleArray;
    default:return std::nullopt;
    }
}

bool gl_texture_view_target_compatible(unsigned source,unsigned target){
    switch(source){
    case 0xde0:case gl_texture_1d_array:return target==0xde0 || target==gl_texture_1d_array;
    case 0xde1:return target==0xde1 || target==gl_texture_2d_array;
    case gl_texture_cube:case gl_texture_2d_array:case gl_texture_cube_array:
        return target==0xde1 || target==gl_texture_2d_array || target==gl_texture_cube || target==gl_texture_cube_array;
    case 0x806f:return target==source;
    case gl_texture_2d_ms:case gl_texture_2d_ms_array:return gl_is_multisample_target(target);
    default:return false;
    }
}
}

void MetalGl::gl_texture_view(std::span<const std::uint64_t> args){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto name=u(0),target=u(1),old_name=u(2),internal=u(3);
    const auto minlevel=u(4),levels=u(5),minlayer=u(6),layers=u(7);
    const auto type=gl_native_view_type(target);
    if(!type){error(0x502);return;}
    if(!name || !old_name){error(0x501);return;}
    const auto destination=textures_.find(name),existing=textures_.find(old_name);
    if(destination==textures_.end() || destination->second.created || destination->second.target){error(0x502);return;}
    if(existing==textures_.end() || !existing->second.created){error(0x501);return;}
    const auto& source=existing->second;
    if((!source.immutable_levels && !source.multisample.immutable) ||
       !gl_texture_view_target_compatible(source.target,target)){error(0x502);return;}

    const bool multisample=gl_is_multisample_target(target),cube=target==gl_texture_cube,volume=target==0x806f;
    const auto range=source.multisample.immutable && !source.view.levels
        ? GlTextureViewRange{0,1,0,source.multisample.layers}:source.view;
    if(minlevel>=range.levels || minlayer>=range.layers){error(0x501);return;}
    const auto visible_levels=std::min(levels,range.levels-minlevel);
    const auto visible_layers=std::min(layers,range.layers-minlayer);
    const bool cube_array=target==gl_texture_cube_array;
    if((cube && visible_layers!=gl_cube_face_count) || (cube_array && visible_layers%gl_cube_face_count) ||
       (!cube && !gl_is_texture_array(target) && target!=gl_texture_2d_ms_array && layers!=1U)){
        error(0x501);return;
    }
    if(!visible_levels || !visible_layers){error(0x502);return;}
    if(target==gl_texture_2d_ms_array && !gl_multisample_array_supported()){error(0x502);return;}

    const auto format_class=gl_texture_view_class(internal);
    const auto compatible_format=[&](unsigned parent){
        return internal==parent || (format_class && format_class==gl_texture_view_class(parent));
    };
    Texture image;
    image.view={range.first_level+minlevel,visible_levels,range.first_layer+minlayer,visible_layers};
    image.created=true;
    image.target=target;
    image.immutable_levels=multisample?0U:source.immutable_levels;
    image.label=destination->second.label;
    if(source.compressed_storage){
        const auto& base=*source.compressed_storage->levels[image.view.first_level];
        if(!gl_compressed_block_bytes(internal) || !compatible_format(source.compressed_format) ||
           ((cube || cube_array) && base.width!=base.height)){
            error(0x502);return;
        }
        image.compressed_storage=source.compressed_storage;
        image.compressed_format=internal;
        destination->second=std::move(image);
        return;
    }

    GlVolumeLevel parent;
    if(source.target==gl_texture_cube){
        if(source.cube && source.cube->levels.contains(0))parent=source.cube->levels.at(0).cube;
    }else if(volume){
        if(const auto found=source.volume_levels.find(0);found!=source.volume_levels.end())parent=found->second;
    }else if(source.native && source.formats.contains(0)){
        parent={source.native,source.lease,0,static_cast<unsigned>(source.native.width),
                static_cast<unsigned>(source.native.height),range.layers,source.formats.at(0)};
    }
    if(!parent.native){error(0x502);return;}
    if((cube || cube_array) && parent.width!=parent.height){error(0x502);return;}
    if(!compatible_format(parent.format)){error(0x502);return;}
    MTLPixelFormat format=MTLPixelFormatInvalid;
    if(multisample){
        if(const auto storage=gl_multisample_format(internal))format=storage->format;
    }else if(const auto storage=gl_texture_storage(internal))format=storage->format;
    if(format==MTLPixelFormatInvalid){error(0x502);return;}

    auto native=[parent.native newTextureViewWithPixelFormat:format textureType:*type
        levels:NSMakeRange(minlevel,visible_levels) slices:NSMakeRange(minlayer,visible_layers)];
    if(!native){error(0x502);return;}
    const auto width=static_cast<unsigned>(native.width),height=static_cast<unsigned>(native.height);
    if(multisample){
        image.multisample={width,height,visible_layers,source.multisample.samples,source.multisample.fixed,true};
    }
    if(cube){
        image.cube=std::make_shared<GlCubeStorage>();
        const GlVolumeLevel storage{native,parent.lease,0,width,height,gl_cube_face_count,internal};
        for(unsigned mip=0;mip<visible_levels;++mip)image.cube->levels.emplace(mip,gl_cube_views(storage,mip));
    }else if(volume){
        const auto depth=static_cast<unsigned>(native.depth);
        for(unsigned mip=0;mip<visible_levels;++mip)image.volume_levels.emplace(mip,
            GlVolumeLevel{native,parent.lease,mip,std::max(1U,width>>mip),std::max(1U,height>>mip),
                          std::max(1U,depth>>mip),internal});
    }else{
        image.native=native;
        image.lease=parent.lease;
        for(unsigned mip=0;mip<visible_levels;++mip)image.formats.emplace(mip,internal);
    }
    destination->second=std::move(image);
}

GlVolumeLevel MetalGl::gl_texture_array_layer(const Texture& texture,unsigned level,unsigned layer){
    const auto found=texture.formats.find(level);
    if(!texture.native || found==texture.formats.end() || layer>=texture.view.layers)return {};
    auto slice=[texture.native newTextureViewWithPixelFormat:texture.native.pixelFormat textureType:MTLTextureType2D
        levels:NSMakeRange(level,1) slices:NSMakeRange(layer,1)];
    if(!slice)throw std::bad_alloc{};
    return {slice,texture.lease,0,static_cast<unsigned>(slice.width),static_cast<unsigned>(slice.height),1,found->second};
}

id<MTLTexture> MetalGl::gl_texture_array_fallback(unsigned target){
    auto& image=texture_array_fallbacks_[gl_texture_array_index(target)];
    if(!image.native){
        image=make_gl_texture_2d(1,1,0x8058,MTLPixelFormatRGBA8Unorm,4,1,target,target==gl_texture_cube_array?6U:1U);
        const std::array<std::uint8_t,4> pixel{0,0,0,255};
        for(NSUInteger layer=0;layer<gl_native_texture_slices(image.native);++layer)
            [image.native replaceRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0 slice:layer
                 withBytes:pixel.data() bytesPerRow:pixel.size() bytesPerImage:pixel.size()];
    }
    return image.native;
}
