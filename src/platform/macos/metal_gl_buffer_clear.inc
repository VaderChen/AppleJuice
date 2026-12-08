namespace {
enum class Kind {unorm,floating,sint,uint};
struct GlBufferTexel {unsigned count{},width{};Kind kind{};};
GlBufferTexel gl_buffer_texel(unsigned internal){
    switch(internal){
    case 0x8229:return {1,1,Kind::unorm}; // GL_R8
    case 0x822a:return {1,2,Kind::unorm}; // GL_R16
    case 0x822d:return {1,2,Kind::floating}; // GL_R16F
    case 0x822e:return {1,4,Kind::floating}; // GL_R32F
    case 0x8231:return {1,1,Kind::sint}; // GL_R8I
    case 0x8233:return {1,2,Kind::sint}; // GL_R16I
    case 0x8235:return {1,4,Kind::sint}; // GL_R32I
    case 0x8232:return {1,1,Kind::uint}; // GL_R8UI
    case 0x8234:return {1,2,Kind::uint}; // GL_R16UI
    case 0x8236:return {1,4,Kind::uint}; // GL_R32UI
    case 0x822b:return {2,1,Kind::unorm}; // GL_RG8
    case 0x822c:return {2,2,Kind::unorm}; // GL_RG16
    case 0x822f:return {2,2,Kind::floating}; // GL_RG16F
    case 0x8230:return {2,4,Kind::floating}; // GL_RG32F
    case 0x8237:return {2,1,Kind::sint}; // GL_RG8I
    case 0x8239:return {2,2,Kind::sint}; // GL_RG16I
    case 0x823b:return {2,4,Kind::sint}; // GL_RG32I
    case 0x8238:return {2,1,Kind::uint}; // GL_RG8UI
    case 0x823a:return {2,2,Kind::uint}; // GL_RG16UI
    case 0x823c:return {2,4,Kind::uint}; // GL_RG32UI
    case 0x8815:return {3,4,Kind::floating}; // GL_RGB32F
    case 0x8d83:return {3,4,Kind::sint}; // GL_RGB32I
    case 0x8d71:return {3,4,Kind::uint}; // GL_RGB32UI
    case 0x8058:return {4,1,Kind::unorm}; // GL_RGBA8
    case 0x805b:return {4,2,Kind::unorm}; // GL_RGBA16
    case 0x881a:return {4,2,Kind::floating}; // GL_RGBA16F
    case 0x8814:return {4,4,Kind::floating}; // GL_RGBA32F
    case 0x8d8e:return {4,1,Kind::sint}; // GL_RGBA8I
    case 0x8d88:return {4,2,Kind::sint}; // GL_RGBA16I
    case 0x8d82:return {4,4,Kind::sint}; // GL_RGBA32I
    case 0x8d7c:return {4,1,Kind::uint}; // GL_RGBA8UI
    case 0x8d76:return {4,2,Kind::uint}; // GL_RGBA16UI
    case 0x8d70:return {4,4,Kind::uint}; // GL_RGBA32UI
    default:return {};
    }
}
}

std::optional<std::pair<unsigned,unsigned>> MetalGl::gl_buffer_clear_pattern(unsigned internal,unsigned format,unsigned type,
    bool query,std::span<const std::uint8_t> data,std::array<std::uint8_t,16>& pattern){
    const auto texel=gl_buffer_texel(internal);
    if(!texel.count){error(0x500);return std::nullopt;}
    const bool integer=texel.kind==Kind::sint || texel.kind==Kind::uint;
    const unsigned formats[]{0x1903,0x1904,0x1905,0x1906,0x1907,0x1908,0x80e0,0x80e1};
    if(format>=0x8d94 && format<=0x8d9b){
        if(!integer){error(0x502);return std::nullopt;}
        format=formats[format-0x8d94];
    }else if(format==0x8228){
        if(!integer){error(0x502);return std::nullopt;}
        format=0x8227;
    }else if(integer){error(0x502);return std::nullopt;}
    const auto count=format_components(format);
    if(!count || format==0x1900 || format==0x1901 || format==0x1902 || format==0x1909 || format==0x190a){
        error(0x501);return std::nullopt;
    }
    const auto packed=packed_layout(type);
    const auto scalar=scalar_size(type);
    const bool float_packed=type==0x8c3b || type==0x8c3e;
    if(!scalar && !packed && !float_packed){error(0x501);return std::nullopt;}
    if((packed && packed->count!=count) || (float_packed && (integer || format!=0x1907)) ||
       (integer && (type==0x1406 || type==0x140b))){error(0x502);return std::nullopt;}
    const auto bytes=packed?packed->bytes:float_packed?4U:scalar*count;
    const auto result=std::pair{texel.count*texel.width,bytes};
    if(query || data.empty())return result;
    if(data.size()!=bytes){error(0x501);return std::nullopt;}
    std::array<double,4> source{},rgba{0,0,0,1};
    if(float_packed){
        std::uint32_t word=0;
        std::memcpy(&word,data.data(),4);
        for(unsigned i=0;i<3;++i)source[i]=type==0x8c3b?unpack_rg11b10(word,i):
            std::ldexp(static_cast<double>((word>>(i*9))&511U),static_cast<int>(word>>27)-24);
    }else if(packed){
        std::uint32_t word=0;
        std::memcpy(&word,data.data(),packed->bytes);
        unsigned shift=packed->rev?0:packed->bytes*8;
        for(unsigned i=0;i<count;++i){
            const auto bits=packed->bits[i],mask=(1U<<bits)-1;
            if(!packed->rev)shift-=bits;
            source[i]=((word>>shift)&mask)/(integer?1.:mask);
            if(packed->rev)shift+=bits;
        }
    }else for(unsigned i=0;i<count;++i){
        std::uint64_t raw=0;
        std::memcpy(&raw,data.data()+i*scalar,scalar);
        source[i]=integer?index_element(raw,type):normalized_element(raw,type);
    }
    if(format==0x1904 || format==0x1905 || format==0x1906)rgba[format-0x1903]=source[0];
    else if(format==0x80e0 || format==0x80e1){
        rgba={source[2],source[1],source[0],count==4?source[3]:1.};
    }else std::copy_n(source.begin(),count,rgba.begin());
    for(unsigned i=0;i<texel.count;++i){
        auto* destination=pattern.data()+i*texel.width;
        if(texel.kind==Kind::floating){
            if(texel.width==2){
                const __fp16 value=static_cast<__fp16>(rgba[i]);
                std::memcpy(destination,&value,2);
            }else{
                const auto value=static_cast<float>(rgba[i]);
                std::memcpy(destination,&value,4);
            }
        }else{
            const auto bits=texel.width*8;
            const auto upper=static_cast<double>(texel.kind==Kind::sint?(std::uint64_t{1}<<(bits-1))-1:
                (std::uint64_t{1}<<bits)-1);
            const auto lower=texel.kind==Kind::sint?-upper-1:0.;
            const auto component=std::isnan(rgba[i])?0.:rgba[i];
            const auto value=texel.kind==Kind::unorm?std::round(std::clamp(component,0.,1.)*upper):
                std::clamp(component,lower,upper);
            const auto word=static_cast<std::uint32_t>(static_cast<std::int64_t>(value));
            std::memcpy(destination,&word,texel.width);
        }
    }
    return result;
}
