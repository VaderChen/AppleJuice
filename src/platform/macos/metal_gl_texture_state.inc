unsigned* MetalGl::gl_texture_binding(unsigned target,unsigned unit){
    if(const auto array=gl_texture_array_index(target);array!=3)return &state_.texture_units[unit].array_bindings[array];
    switch(target){
    case 0xde0:return &state_.texture_units[unit].binding_1d;
    case 0xde1:return &gl_.texture_units[unit];
    case 0x806f:return &state_.volume_units[unit].binding;
    case gl_texture_cube:return &state_.texture_units[unit].binding_cube;
    case gl_texture_buffer:return &state_.texture_units[unit].binding_buffer;
    case gl_texture_2d_ms:return &state_.multisample_units[unit][0];
    case gl_texture_2d_ms_array:return &state_.multisample_units[unit][1];
    default:return nullptr;
    }
}

void MetalGl::gl_bind_texture(unsigned unit,unsigned target,unsigned name){
    auto* binding=gl_texture_binding(target,unit);
    if(!binding || name==UINT32_MAX || name==texture_1d_default){error(0x500);return;}
    if(name){
        if(!textures_.contains(name) && textures_.size()>=4096)throw std::bad_alloc{};
        auto& texture=textures_[name];
        if(texture.target && texture.target!=target){error(0x502);return;}
        texture.created=true;
        texture.target=target;
    }
    *binding=name;
    if(target==0xde1 && unit==gl_.active_texture)state_.binding=name;
}

void MetalGl::gl_bind_texture_units(std::span<const std::uint64_t> args,std::span<const std::uint8_t> data){
    const auto u=[&](unsigned index){return static_cast<unsigned>(args[index]);};
    if(u(0)){
        if(u(1)-gl_texture0>=gl_texture_unit_count){error(0x500);return;}
        gl_bind_texture(u(1)-gl_texture0,u(2),u(3));
        return;
    }
    const auto first=u(1),count=u(2);
    if(count>INT32_MAX){error(0x501);return;}
    if(first>gl_texture_unit_count || count>gl_texture_unit_count-first){error(0x502);return;}
    if(!data.empty() && data.size()!=count*sizeof(std::uint32_t))throw std::invalid_argument("texture names bounds");
    for(unsigned i=0;i<count;++i){
        std::uint32_t name=0;
        if(!data.empty())std::memcpy(&name,data.data()+i*sizeof(name),sizeof(name));
        if(name){
            const auto found=textures_.find(name);
            if(name==UINT32_MAX || name==texture_1d_default || found==textures_.end() || !found->second.created){
                error(0x502);
                continue;
            }
            gl_bind_texture(first+i,found->second.target,name);
        }else for(const auto target:gl_texture_targets)gl_bind_texture(first+i,target,0);
    }
}

namespace {
double gl_texture_parameter_value(std::uint32_t word,GlTextureParameterType type){
    if(type==gl_texture_float)return std::bit_cast<float>(word);
    if(type==gl_texture_unsigned)return word;
    return std::bit_cast<std::int32_t>(word);
}
std::uint32_t gl_texture_parameter_word(double value,GlTextureParameterType type,bool normalized){
    if(type==gl_texture_float)return std::bit_cast<std::uint32_t>(static_cast<float>(value));
    if(std::isnan(value))return 0;
    if(normalized && type==gl_texture_integer)value*=static_cast<double>(INT32_MAX);
    if(type==gl_texture_unsigned)return static_cast<std::uint32_t>(std::clamp(std::round(value),0.,static_cast<double>(UINT32_MAX)));
    return std::bit_cast<std::uint32_t>(static_cast<std::int32_t>(std::clamp(std::round(value),
        static_cast<double>(INT32_MIN),static_cast<double>(INT32_MAX))));
}
std::optional<MTLTextureSwizzle> gl_metal_swizzle(unsigned value){
    switch(value){
    case 0:return MTLTextureSwizzleZero;
    case 1:return MTLTextureSwizzleOne;
    case 0x1903:return MTLTextureSwizzleRed;
    case 0x1904:return MTLTextureSwizzleGreen;
    case 0x1905:return MTLTextureSwizzleBlue;
    case 0x1906:return MTLTextureSwizzleAlpha;
    default:return std::nullopt;
    }
}
}

std::uint64_t MetalGl::gl_texture_parameter(bool query,std::span<const std::uint64_t> args,
                                            std::span<const std::uint8_t> input,std::span<std::uint8_t> output){
    const auto u=[&](unsigned index){return static_cast<unsigned>(args[index]);};
    const auto selector=u(0),pname=u(3);
    auto target=u(2);
    const auto type=static_cast<GlTextureParameterType>(u(4));
    const auto count=selector==gl_named_sampler?gl_sampler_parameter_count(pname):gl_texture_parameter_count(pname);
    if(!count){error(0x500);return 0;}
    Texture* texture=nullptr;
    GlSamplerParameters* sampling=nullptr;
    if(selector==gl_named_sampler){
        const auto found=gl_.samplers.find(u(1));
        if(found==gl_.samplers.end()){error(0x502);return 0;}
        sampling=found->second.get();
    }else{
        if(selector==gl_texture_unit){
            if(u(1)-gl_texture0>=gl_texture_unit_count){error(0x500);return 0;}
            texture=bound_texture(target,u(1)-gl_texture0);
            if(!texture){error(0x500);return 0;}
        }else texture=gl_texture_for_command(selector,u(1),target);
        if(!texture)return 0;
        if(target==gl_texture_buffer && !(query && pname==0x90c7)){error(selector==gl_texture_named?0x502:0x500);return 0;}
        sampling=texture;
    }
    auto& state=*sampling;
    const auto length=count*sizeof(std::uint32_t);
    if((query?output.size():input.size())<length)throw std::invalid_argument("texture parameter bounds");
    std::array<std::uint32_t,4> words{};
    if(!query)std::memcpy(words.data(),input.data(),length);
    const auto numeric=[&](unsigned index){return gl_texture_parameter_value(words[index],type);};
    const auto write=[&](){std::memcpy(output.data(),words.data(),length);return static_cast<std::uint64_t>(count);};
    const auto scalar_query=[&](double value,bool normalized=false){
        words[0]=gl_texture_parameter_word(value,type,normalized);
        return write();
    };
    const bool swizzle=pname>=0x8e42 && pname<=0x8e46;
    if(pname==0x1004){
        if(query){
            const bool normalized=state.border_type==gl_texture_float;
            const bool clamp=normalized && (type==gl_texture_float || type==gl_texture_integer) && gl_fragment_query_clamp();
            if(type==state.border_type && !clamp)words=state.border;
            else for(unsigned i=0;i<count;++i){
                const auto value=state.border_component(i);
                words[i]=gl_texture_parameter_word(clamp?std::clamp(value,0.,1.):value,type,normalized);
            }
            return write();
        }
        if(gl_is_multisample_target(target)){error(0x500);return 0;}
        state.border_type=type==gl_texture_integer?gl_texture_float:type;
        if(type==gl_texture_integer)for(auto& word:words)
            word=std::bit_cast<std::uint32_t>(static_cast<float>(gl_legacy_normalized_attribute(0x1404,std::bit_cast<std::int32_t>(word))));
        state.border=words;
        return 0;
    }
    if(swizzle){
        const auto first=count==4?0U:pname-0x8e42;
        if(query){
            for(unsigned i=0;i<count;++i)words[i]=gl_texture_parameter_word(texture->swizzle[first+i],type,false);
            return write();
        }
        std::array<unsigned,4> channels=texture->swizzle;
        for(unsigned i=0;i<count;++i){
            const auto value=std::round(numeric(i));
            if(!std::isfinite(value) || value<0 || value>UINT32_MAX ||
               !gl_metal_swizzle(static_cast<unsigned>(value))){error(selector==gl_texture_named?0x500:0x502);return 0;}
            channels[first+i]=static_cast<unsigned>(value);
        }
        texture->swizzle=channels;
        texture->swizzle_view=nil;
        return 0;
    }

    if(query){
        switch(pname){
        case 0x2800:return scalar_query(state.mag);
        case 0x2801:return scalar_query(state.min);
        case 0x2802:return scalar_query(state.s);
        case 0x2803:return scalar_query(state.t);
        case 0x8072:return scalar_query(state.r);
        case 0x8066:return scalar_query(texture->priority,true);
        case 0x8067:return scalar_query(1);
        case 0x813a:return scalar_query(state.min_lod);
        case 0x813b:return scalar_query(state.max_lod);
        case 0x813c:return scalar_query(texture->base_level);
        case 0x813d:return scalar_query(texture->max_level);
        case 0x84fe:return scalar_query(state.anisotropy);
        case 0x884b:return scalar_query(texture->depth_mode);
        case 0x884c:return scalar_query(state.compare_mode);
        case 0x884d:return scalar_query(state.compare_func);
        case 0x8191:return scalar_query(texture->generate_mipmap);
        case 0x8501:return scalar_query(state.lod_bias);
        case 0x912f:return scalar_query(texture->immutable_levels || texture->multisample.immutable);
        case 0x90c7:return scalar_query(0x90c8);
        case 0x82db:return scalar_query(texture->view.first_level);
        case 0x82dc:return scalar_query(texture->multisample.immutable?1U:texture->view.levels);
        case 0x82dd:return scalar_query(texture->view.first_layer);
        case 0x82de:return scalar_query(texture->view.layers?texture->view.layers:
            texture->multisample.immutable?texture->multisample.layers:0U);
        case 0x82df:return scalar_query(texture->multisample.immutable?1U:texture->immutable_levels);
        default:error(0x500);return 0;
        }
    }

    const auto value=numeric(0);
    if(gl_is_multisample_target(target) && pname!=0x813d){
        if(pname!=0x813c)error(0x500);
        else if(value!=0)error(0x502);
        return 0;
    }
    if(!std::isfinite(value)){error(0x501);return 0;}
    switch(pname){
    case 0x8066:{
        const auto priority=type==gl_texture_integer?gl_legacy_normalized_attribute(0x1404,value):value;
        texture->priority=static_cast<float>(std::clamp(priority,0.,1.));
        return 0;
    }
    case 0x84fe:
        if(value<1)error(0x501);
        else state.anisotropy=static_cast<float>(std::min(value,16.));
        return 0;
    case 0x813a:state.min_lod=static_cast<float>(value);return 0;
    case 0x813b:state.max_lod=static_cast<float>(value);return 0;
    case 0x8501:state.lod_bias=static_cast<float>(value);return 0;
    case 0x813c:case 0x813d:
        if(value<0 || std::round(value)>INT32_MAX)error(0x501);
        else (pname==0x813c?texture->base_level:texture->max_level)=static_cast<unsigned>(std::round(value));
        return 0;
    case 0x8191:texture->generate_mipmap=value!=0;return 0;
    default:break;
    }
    const auto rounded=std::round(value);
    if(rounded<0 || rounded>UINT32_MAX){error(0x500);return 0;}
    const auto parameter=static_cast<unsigned>(rounded);
    const auto assign=[&](unsigned& field,std::initializer_list<unsigned> valid){
        if(std::find(valid.begin(),valid.end(),parameter)==valid.end())error(0x500);
        else field=parameter;
    };
    switch(pname){
    case 0x2800:assign(state.mag,{0x2600,0x2601});break;
    case 0x2801:assign(state.min,{0x2600,0x2601,0x2700,0x2701,0x2702,0x2703});break;
    case 0x2802:case 0x2803:case 0x8072:
        assign(pname==0x2802?state.s:pname==0x2803?state.t:state.r,{0x2900,0x2901,0x812d,0x812f,0x8370,0x8743});break;
    case 0x884b:assign(texture->depth_mode,{0x1909,0x8049,0x1906,0x1903});break;
    case 0x884c:assign(state.compare_mode,{0,0x884e});break;
    case 0x884d:assign(state.compare_func,{0x200,0x201,0x202,0x203,0x204,0x205,0x206,0x207});break;
    default:error(0x500);break;
    }
    return 0;
}

id<MTLTexture> MetalGl::gl_swizzled_texture(Texture& texture,id<MTLTexture> native){
    if(texture.swizzle==gl_identity_swizzle || !native)return native;
    if(auto cached=texture.swizzle_view;cached && texture.swizzle_source==native)return cached;
    const auto type=native.textureType;
    const auto slices=gl_native_texture_slices(native);
    // 將客體通道對應到來源的實體分量，保留 BC1 RGB 原生貼圖固定為 1 的 alpha。
    const auto& channel=texture.swizzle;
    const auto source=native.swizzle;
    const std::array mapping{source.red,source.green,source.blue,source.alpha};
    const auto physical=[&](unsigned value){
        return value>=0x1903 && value<=0x1906?mapping[value-0x1903]:*gl_metal_swizzle(value);
    };
    auto view=[native newTextureViewWithPixelFormat:native.pixelFormat textureType:type
        levels:NSMakeRange(0,native.mipmapLevelCount) slices:NSMakeRange(0,slices)
        swizzle:MTLTextureSwizzleChannelsMake(physical(channel[0]),physical(channel[1]),physical(channel[2]),physical(channel[3]))];
    if(!view)throw std::bad_alloc{};
    texture.swizzle_source=native;
    texture.swizzle_view=view;
    return view;
}
