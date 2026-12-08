namespace {
unsigned gl_fixed_texture_components(unsigned format){
    switch(format){
    case 0x1906:case 0x803b:case 0x803c:case 0x803d:case 0x803e:
        return 2;
    case 0x8049:case 0x804a:case 0x804b:case 0x804c:case 0x804d:
        return 7;
    case 1:case 3:case 0x1903:case 0x1907:case 0x1909:case 0x8229:case 0x822a:
    case 0x822b:case 0x822c:case 0x822d:case 0x822e:case 0x822f:case 0x8230:
    case 0x803f:case 0x8040:case 0x8041:case 0x8042:case 0x804f:case 0x8050:
    case 0x8051:case 0x8052:case 0x8053:case 0x8054:case 0x8815:case 0x881b:
    case 0x8c3a:case 0x83f0:
        return 1;
    default:
        return 3;
    }
}
}

GlFixedTextureBinding MetalGl::gl_fixed_texture_binding(unsigned unit,bool sprite,bool incomplete_fallback){
    GlFixedTextureBinding result;
    const auto target=gl_fixed_target_enabled(unit,0x806f)?0x806fU:
        gl_fixed_target_enabled(unit,0xde1)?0xde1U:gl_fixed_target_enabled(unit,0xde0)?0xde0U:0U;
    if(!target)return result;
    auto& texture=*bound_texture(target,unit);
    const auto& sampling=gl_sampling_state(texture,unit);
    const bool volume=target==0x806f,one_d=target==0xde0;
    if(volume){
        const auto image=sample_gl_volume(texture,sampling.min);
        if(!incomplete_fallback && image.native==gl_volume_fallback().native)return result;
        result.image=image.native;result.lease=image.lease;result.format=image.format;
    }else if(const auto compressed=gl_compressed_image(texture,texture.target,texture.effective_base())){
        result.image=gl_sample_compressed(texture,sampling.min);
        result.lease=texture.compressed_lease;
        result.format=compressed->format;
    }else{
        const auto image=sample_gl_texture_2d(texture,sampling.min);
        result.image=image.native;result.lease=image.lease;result.format=image.format;
    }
    const bool complete=result.image && (!volume || result.image!=volume_fallback_.native);
    if(complete)
        result.image=gl_swizzled_texture(texture,result.image);
    if(!result.image){
        if(!incomplete_fallback)return result;
        const auto& fallback=textures_.at(UINT32_MAX);
        result.image=fallback.native;result.lease=fallback.lease;
    }
    auto sampler=gl_sampler_descriptor(complete?sampling:static_cast<const GlSamplerParameters&>(textures_.at(UINT32_MAX)),result.image,one_d);
    result.sampler=cached_sampler_state(sampler);
    const auto& environment=state_.environments[unit];
    result.stage={environment.color,{volume?3U:1U,environment.mode,gl_fixed_texture_components(result.format),sprite && environment.point_coord_replace?1U:0U}};
    return result;
}
