namespace {
constexpr unsigned gl_full_support=0x82b7,gl_caveat_support=0x82b8;
constexpr unsigned gl_renderbuffer_target=0x8d41;
constexpr unsigned gl_samples_pname=0x80a9,gl_sample_count_pname=0x9380;

bool gl_internalformat_target(unsigned target){
    switch(target){
    case 0xde0:case 0xde1:case 0x806f: // 1D、2D、3D
    case 0x8c18:case 0x8c1a:case 0x9009: // 1D、2D、cube array
    case gl_texture_cube:case 0x84f5:case gl_texture_buffer: // cube、rectangle、buffer
    case gl_texture_2d_ms:case gl_texture_2d_ms_array:case gl_renderbuffer_target:
        return true;
    default:return false;
    }
}

bool gl_internalformat_pname(unsigned pname){
    return (pname>=0x826f && pname<=0x82aa) || (pname>=0x82ac && pname<=0x82af) ||
           (pname>=0x82b1 && pname<=0x82b6) || pname==0x86a1 || pname==0x90c7 ||
           pname==0x9365 || pname==gl_samples_pname || pname==gl_sample_count_pname;
}

unsigned gl_preferred_internalformat(unsigned internal){
    switch(internal){
    case 0x1902:return 0x8cac; // DEPTH_COMPONENT → DEPTH_COMPONENT32F
    case 0x1903:return 0x8229; // RED → R8
    case 3:case 0x1907:return 0x8051; // RGB → RGB8
    case 4:case 0x1908:return 0x8058; // RGBA → RGBA8
    case 0x84f9:return 0x8cad; // DEPTH_STENCIL → DEPTH32F_STENCIL8
    default:return internal;
    }
}

unsigned gl_internalformat_color_type(MTLPixelFormat format,const GlIntegerColor* integer){
    if(integer)return integer->signed_values?0x1404:0x1405; // INT、UNSIGNED_INT
    switch(format){
    case MTLPixelFormatR16Float:case MTLPixelFormatRG16Float:case MTLPixelFormatRGBA16Float:
    case MTLPixelFormatR32Float:case MTLPixelFormatRG32Float:case MTLPixelFormatRGBA32Float:
    case MTLPixelFormatRG11B10Float:return 0x1406;
    case MTLPixelFormatR8Snorm:case MTLPixelFormatRG8Snorm:case MTLPixelFormatRGBA8Snorm:
    case MTLPixelFormatR16Snorm:case MTLPixelFormatRG16Snorm:case MTLPixelFormatRGBA16Snorm:return 0x8f9c;
    default:return 0x8c17; // UNSIGNED_NORMALIZED
    }
}
}

unsigned MetalGl::gl_get_internalformat(std::span<const std::uint64_t> args,std::span<std::uint8_t> out){
    const auto target=static_cast<unsigned>(args[0]),internal=static_cast<unsigned>(args[1]);
    const auto pname=static_cast<unsigned>(args[2]);
    const auto limit=std::bit_cast<std::int32_t>(static_cast<unsigned>(args[3]));
    const auto scalar=[&](std::uint64_t value){
        if(!limit || out.size()<sizeof(value))return 0U;
        std::memcpy(out.data(),&value,sizeof(value));
        return 1U;
    };

    const bool rb=target==gl_renderbuffer_target,ms_array=target==gl_texture_2d_ms_array;
    const bool ms=ms_array || target==gl_texture_2d_ms,one_d=target==0xde0,volume=target==0x806f;
    const bool array=gl_is_texture_array(target),cube=target==gl_texture_cube,ordinary=one_d || target==0xde1 || volume || cube || array;
    const auto attachment=rb?gl_renderbuffer_format(internal):ms?gl_multisample_format(internal):std::nullopt;
    if(args.size()==5){ // NV_internalformat_sample_query
        const auto samples=static_cast<unsigned>(args[4]);
        if(!attachment || pname<0x9371 || pname>0x9374){error(0x500);return 0;}
        if(limit<0){error(0x501);return 0;}
        if((ms_array && !gl_multisample_array_supported()) ||
           std::find(gl_renderbuffer_sample_counts.begin(),gl_renderbuffer_sample_counts.end(),samples)==
               gl_renderbuffer_sample_counts.end() || !gl_supports_format_samples(*attachment,samples)){
            error(0x502);
            return 0;
        }
        // Metal 使用等尺寸的原生多重取樣，X/Y 比例與相容性值皆為 1。
        return scalar(pname==0x9371?samples:1U);
    }
    if(!gl_internalformat_target(target) || !gl_internalformat_pname(pname)){error(0x500);return 0;}
    if(limit<0){error(0x501);return 0;}
    if(!limit || out.size()<sizeof(std::uint64_t))return 0;
    std::array<std::uint64_t,gl_renderbuffer_sample_counts.size()> counts{};
    unsigned sample_modes=0;
    if(attachment && (!ms_array || gl_multisample_array_supported()) &&
       (ms || pname==gl_samples_pname || pname==gl_sample_count_pname || pname==0x8282)){
        for(auto it=gl_renderbuffer_sample_counts.rbegin();it!=gl_renderbuffer_sample_counts.rend();++it)
            if(gl_supports_format_samples(*attachment,*it))counts[sample_modes++]=*it;
    }
    if(pname==gl_samples_pname){
        const auto count=std::min({std::size_t{sample_modes},static_cast<std::size_t>(limit),out.size()/sizeof(counts[0])});
        if(count)std::memcpy(out.data(),counts.data(),count*sizeof(counts[0]));
        return static_cast<unsigned>(count);
    }
    if(pname==gl_sample_count_pname)return scalar(sample_modes);
    if(pname==0x82b4) // CLEAR_BUFFER 使用格式，與貼圖緩衝區綁定無關。
        return scalar(gl_buffer_texel(internal).count && (target==gl_texture_buffer || ordinary || ms || rb)?gl_full_support:0U);

    if((pname>=0x82a4 && pname<=0x82aa) || pname==0x90c7){
        const auto buffer=target==gl_texture_buffer;
        if(pname==0x90c7)return scalar(ordinary || ms || buffer?0x90c8U:0U);
        if(!gl_image_format(internal) || (!ordinary && !ms && !buffer) || (ms && !sample_modes))return scalar(0);
        const auto image=gl_image_texture_storage(internal);
        const auto buffer_format=buffer?gl_texture_buffer_format(internal):GlTextureBufferFormat{};
        if(!image || (buffer && (!buffer_format.bytes() || buffer_format.expand())))return scalar(0);
        const auto* integer=gl_integer_renderbuffer(internal);
        const auto color_type=gl_internalformat_color_type(image->format,integer);
        switch(pname){
        case 0x82a4:return scalar(buffer?gl_caveat_support:gl_full_support);
        case 0x82a5:return scalar(ms?0U:buffer?gl_caveat_support:gl_full_support);
        case 0x82a6:
            return scalar(!ms && !cube && target!=gl_texture_cube_array && gl_native_image_atomic_usage(device_,internal)?
                          buffer?gl_caveat_support:gl_full_support:0U);
        case 0x82a7:return scalar(image->texel_size()*8);
        case 0x82a8:
            if(!image->component)return scalar(internal==0x8c3a?0x82c2U:0x82c3U);
            return scalar(0x82b9+(image->component==4?0U:image->component==2?3U:6U)+
                          (image->channels==4?0U:image->channels==2?1U:2U));
        case 0x82a9:
            if(internal==0x8c3a)return scalar(0x1907);
            return scalar(image->channels==4?(integer?0x8d99U:0x1908U):
                          image->channels==2?(integer?0x8228U:0x8227U):(integer?0x8d94U:0x1903U));
        case 0x82aa:
            if(!image->component)return scalar(internal==0x8c3a?0x8c3bU:0x8368U);
            if(color_type==0x1406)return scalar(image->component==4?0x1406U:0x140bU);
            return scalar((color_type==0x1404 || color_type==0x8f9c?0x1400U:0x1401U)+
                          (image->component==4?4U:image->component==2?2U:0U));
        default:return scalar(0);
        }
    }
    if(target==gl_texture_buffer){
        const auto format=gl_texture_buffer_format(internal);
        if(!format.bytes())return scalar(0);
        if(pname>=0x8271 && pname<=0x8274)return scalar(format.component_bits(pname-0x8271));
        if(pname>=0x8278 && pname<=0x827b)
            return scalar(format.component_bits(pname-0x8278)?format.component_type():0);
        switch(pname){
        case 0x826f:case 0x8283:return scalar(1); // INTERNALFORMAT_SUPPORTED、COLOR_COMPONENTS
        case 0x8270:return scalar(internal);
        case 0x827e:case 0x8282:return scalar(gl_texture_buffer_limit); // MAX_WIDTH、MAX_COMBINED_DIMENSIONS
        case 0x829b:case 0x829f:return scalar(gl_full_support); // VERTEX_TEXTURE、FRAGMENT_TEXTURE
        default:return scalar(0);
        }
    }

    const auto storage=ordinary?gl_image_texture_storage(internal):std::nullopt;
    const bool block_target=target==0xde1 || cube || target==gl_texture_2d_array || target==gl_texture_cube_array ||
                            (volume && gl_bptc_format(internal));
    const auto block_bytes=block_target?gl_compressed_block_bytes(internal):0U;
    const bool supported=(attachment && (rb || sample_modes)) || block_bytes ||
                         (storage && !(volume && storage->format==MTLPixelFormatDepth32Float));
    if(!supported)return scalar(0);
    if(pname==0x826f)return scalar(1); // INTERNALFORMAT_SUPPORTED
    if(pname==0x8270)return scalar(gl_preferred_internalformat(internal));
    if(pname==0x82b6)return scalar(gl_texture_view_class(internal));

    const auto native=attachment?attachment->format:storage?storage->format:
        block_bytes?gl_compressed_decoded_format(internal):MTLPixelFormatInvalid;
    std::array<unsigned,6> bits{};
    if(attachment)bits=attachment->bits;
    else{
        const auto level=gl_level_info(1,1,1,internal,native);
        std::copy(level.bits.begin(),level.bits.end(),bits.begin());
        bits[4]=level.depth;
    }
    const auto* integer=gl_integer_renderbuffer(internal);
    const auto color_type=gl_internalformat_color_type(native,integer);
    if(pname>=0x8271 && pname<=0x8276)return scalar(bits[pname-0x8271]);
    if(pname>=0x8278 && pname<=0x827d){
        const auto component=pname-0x8278;
        return scalar(bits[component]?(component==4?0x1406U:component==5?0x1405U:color_type):0);
    }

    const bool depth=bits[4]!=0,stencil=bits[5]!=0,color=!depth && !stencil;
    const bool renderable=block_bytes==0;
    const bool layered=gl_layered_texture_target(target);
    const auto size=volume?max_volume_size:16384U;
    const auto height=one_d?0U:target==gl_texture_1d_array?gl_texture_array_layers:size;
    const auto layers=ms_array || array?gl_texture_array_layers:0U;
    const auto extent=volume?size:layers;
    const auto srgb=native==MTLPixelFormatRGBA8Unorm_sRGB;
    const bool readable=renderable && !ms;
    const auto read_format=depth?0x1902U:stencil?0x1901U:integer?0x8d99U:0x1908U;
    const auto read_type=depth?0x1406U:stencil?0x1401U:integer?color_type:
                         color_type==0x1406 || bits[0]>8?0x1406U:0x1401U;
    const auto transfer_format=depth?0x1902U:0x1908U;
    const auto transfer_type=depth || color_type==0x1406 || bits[0]>8?0x1406U:0x1401U;
    const bool wide_float=native==MTLPixelFormatR32Float || native==MTLPixelFormatRG32Float ||
                          native==MTLPixelFormatRGBA32Float;
    const bool filter=ordinary && !integer && (!wide_float || device_.supports32BitFloatFiltering);
    const auto sampling=block_bytes && !device_.supportsBCTextureCompression?gl_caveat_support:gl_full_support;

    switch(pname){
    case 0x827e:return scalar(size); // MAX_WIDTH
    case 0x827f:return scalar(height);
    case 0x8280:return scalar(extent);
    case 0x8281:return scalar(layers);
    case 0x8282:return scalar(std::uint64_t{size}*std::max(1U,height)*(cube?6U:std::max(1U,extent))*
                              std::max<std::uint64_t>(1,counts[0]));
    case 0x8283:return scalar(color); // COLOR_COMPONENTS
    case 0x8284:return scalar(depth);
    case 0x8285:return scalar(stencil);
    case 0x8286:return scalar(renderable && color);
    case 0x8287:return scalar(renderable && depth);
    case 0x8288:return scalar(renderable && stencil);
    case 0x8289:return scalar(renderable?gl_full_support:0U);
    case 0x828a:return scalar(renderable && layered?gl_full_support:0U);
    case 0x828b:return scalar(renderable && color && !integer?gl_full_support:0U);
    case 0x828c:return scalar(readable?gl_full_support:0U);
    case 0x828d:return scalar(readable?read_format:0U);
    case 0x828e:return scalar(readable?read_type:0U);
    case 0x828f:case 0x8291:return scalar(ordinary?transfer_format:0U);
    case 0x8290:case 0x8292:return scalar(ordinary?transfer_type:0U);
    case 0x8293:return scalar(ordinary); // MIPMAP
    case 0x8294:return scalar(filter && !depth?block_bytes?gl_caveat_support:gl_full_support:0U);
    case 0x8295:return scalar(filter && !depth && !volume && !cube?block_bytes?gl_caveat_support:gl_full_support:0U);
    case 0x8296:return scalar(color?(srgb?0x8c40U:0x2601U):0U);
    case 0x829a:return scalar(filter?sampling:0U);
    case 0x829b:case 0x829f:return scalar(ordinary || (ms && !stencil)?sampling:0U);
    case 0x82a1:return scalar(ordinary && depth?gl_full_support:0U);
    case 0x82a2:return scalar(!depth && (target==0xde1 || cube)?sampling:0U);
    case 0x86a1:return scalar(block_bytes!=0);
    case 0x82b1:case 0x82b2:return scalar(block_bytes?4U:0U);
    case 0x82b3:return scalar(block_bytes);
    case 0x82b5:{ // TEXTURE_VIEW
        const bool unsized=internal<5 || (internal>=0x1900 && internal<=0x190a) || internal==0x8049;
        return scalar((ordinary || ms) && !unsized?sampling:0U);
    }
    case 0x9365:return scalar((ordinary || ms) && !block_bytes?gl_full_support:0U);
    default:
        // 共用指數、其他 shader 階段、image load/store、sRGB 狀態與回授。
        return scalar(0);
    }
}
