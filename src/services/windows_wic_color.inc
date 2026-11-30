// WIC 的整數像素格式。offset 與 width 以 Windows 小端序位元為單位，通道順序為
// RGB、Gray 或 CMYK。透明度獨立於 ICC 通道，預乘資料在色彩轉換前還原。
struct ColorLayout {
    unsigned colors;
    std::array<unsigned,4> offset,width;
    unsigned alpha_offset{},alpha_width{};
};

std::optional<ColorLayout> color_layout(const PixelFormat& f){
    const auto rgb=[](unsigned width,bool bgr,unsigned alpha=0){
        return ColorLayout{3,{bgr?2*width:0,width,bgr?0:2*width,0},{width,width,width,0},3*width,alpha};
    };
    if(f.id==formats[0].id || f.id==formats[1].id)return rgb(8,true,8);
    if(f.id==formats[2].id || f.id==formats[6].id)return rgb(8,true);
    if(f.id==formats[3].id || f.id==formats[4].id)return rgb(8,false,8);
    if(f.id==formats[5].id || f.id==formats[7].id)return rgb(8,false);
    if(f.id==formats[8].id || f.id==formats[10].id)return ColorLayout{1,{0},{f.bits}};
    if(f.id==formats[11].id)return ColorLayout{3,{11,5,0},{5,6,5}};
    if(f.id==formats[13].id || f.id==fmt_prgba64)return rgb(16,false,16);
    if(f.id==fmt_bgr555)return ColorLayout{3,{10,5,0},{5,5,5}};
    if(f.id==fmt_bgr101010)return rgb(10,true);
    if(f.id==fmt_cmyk)return ColorLayout{4,{0,8,16,24},{8,8,8,8}};
    if(f.id==fmt_bgr48)return rgb(16,true);
    if(f.id==fmt_bgra64 || f.id==fmt_pbgra64)return rgb(16,true,16);
    return std::nullopt;
}

unsigned component_bits(const std::uint8_t* pixel,unsigned start,unsigned width){
    unsigned value=0;
    for(unsigned shift=0;shift<width;){
        const auto bit=(start+shift)%8,n=std::min(width-shift,8-bit);
        value|=((unsigned(pixel[(start+shift)/8])>>bit)&((1U<<n)-1))<<shift;
        shift+=n;
    }
    return value;
}
float color_value(const std::uint8_t* pixel,unsigned start,unsigned width){
    return float(component_bits(pixel,start,width))/float((1U<<width)-1);
}
void store_component(std::uint8_t* pixel,unsigned start,unsigned width,float sample){
    const auto value=static_cast<unsigned>(std::lround(std::clamp(sample,0.0f,1.0f)*float((1U<<width)-1)));
    for(unsigned shift=0;shift<width;){
        const auto bit=(start+shift)%8,n=std::min(width-shift,8-bit),mask=((1U<<n)-1)<<bit;
        auto& byte=pixel[(start+shift)/8];
        byte=static_cast<std::uint8_t>((byte&~mask)|(((value>>shift)<<bit)&mask));
        shift+=n;
    }
}

// 無 ICC 的一般格式轉換也沿用相同的打包／解包流程；CMYK 必須經設定檔轉換。
Image transform_color(const Image& source,const PixelFormat& target,const NativeColorTransform* native){
    const auto& from=*find_format(source.format);
    const auto input=color_layout(from),output=color_layout(target);
    if(!input || !output || (!native && (input->colors==4 || output->colors==4)))throw unsupported_pixel_format;
    Image image{source.width,source.height,target.id,{},source.dpi_x,source.dpi_y};
    const std::size_t width=source.width;
    image.bytes.resize(width*source.height*(target.bits/8));
    std::vector<float> in(width*input->colors),out(width*output->colors),alpha(width);
    for(unsigned y=0;y<source.height;++y){
        for(std::size_t x=0;x<width;++x){
            const auto pixel=source.bytes.data()+(y*width+x)*(from.bits/8);
            alpha[x]=input->alpha_width?color_value(pixel,input->alpha_offset,input->alpha_width):1.0f;
            for(unsigned c=0;c<input->colors;++c){
                float sample=color_value(pixel,input->offset[c],input->width[c]);
                if(from.premultiplied)sample=alpha[x]>0?std::min(1.0f,sample/alpha[x]):0.0f;
                in[x*input->colors+c]=sample;
            }
        }
        if(native){
            if(!native_color_convert(*native,width,input->colors,in.data(),output->colors,out.data(),false))throw std::uint32_t{0x80004005U};
        }else for(std::size_t x=0;x<width;++x){
            const auto p=in.data()+x*input->colors;
            for(unsigned c=0;c<output->colors;++c)
                out[x*output->colors+c]=input->colors==1?p[0]:output->colors==1?0.299f*p[0]+0.587f*p[1]+0.114f*p[2]:p[c];
        }
        for(std::size_t x=0;x<width;++x){
            auto pixel=image.bytes.data()+(y*width+x)*(target.bits/8);
            for(unsigned c=0;c<output->colors;++c)
                store_component(pixel,output->offset[c],output->width[c],out[x*output->colors+c]*(target.premultiplied?alpha[x]:1.0f));
            if(output->alpha_width)store_component(pixel,output->alpha_offset,output->alpha_width,alpha[x]);
        }
    }
    return image;
}

constexpr std::uint32_t invalid_profile=0x80070000U|icm_error_invalid_profile;
service_callback::Task<std::vector<std::uint8_t>> wic_profile(const MetadataCalls& com,std::uint64_t context){
    const auto value=com.allocate(4);
    com.check(co_await com.method(context,6,{value}));
    const auto type=com.memory.load(GuestAddress{value},32);
    if(type==2){
        com.check(co_await com.method(context,8,{value}));
        const auto exif=com.memory.load(GuestAddress{value},32);
        auto profile=icc_srgb_parameters();
        if(exif==2){
            // Adobe RGB (1998)，D50 PCS 的原色矩陣、563/256 次方曲線。
            profile.colorants={{{0.6097559,0.3111242,0.0194811},{0.2052401,0.6256560,0.0608902},{0.1492240,0.0632197,0.7448387}}};
            profile.gamma.fill(563.0/256.0);profile.description="Adobe RGB (1998)";
        }else if(exif!=1)throw invalid_profile;
        co_return icc_rgb_profile(profile);
    }
    if(type!=1)throw invalid_profile;
    const auto hr=co_await com.method(context,7,{0,0,value});
    if(hr!=insufficient_buffer)com.check(hr);
    const auto size=com.memory.load(GuestAddress{value},32);
    if(size<132)throw invalid_profile;
    const auto buffer=com.allocate(size);
    com.check(co_await com.method(context,7,{size,buffer,value}));
    const auto actual=com.memory.load(GuestAddress{value},32);
    if(actual>size || actual<132)throw invalid_profile;
    std::vector<std::uint8_t> bytes(actual);
    com.memory.read(GuestAddress{buffer},bytes);
    if(!icc_parse(bytes))throw invalid_profile;
    co_return bytes;
}
