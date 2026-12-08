bool MetalGl::pixel_statistics_active()const{
    return !pixel_transfer_readback_bypass_ &&
        (((histogram_.width || histogram_.sink) && state_.enabled.contains(gl_histogram)) ||
         state_.enabled.contains(gl_minmax));
}

bool MetalGl::pixel_statistics_sink()const{
    return !pixel_transfer_readback_bypass_ &&
        ((histogram_.sink && state_.enabled.contains(gl_histogram)) ||
         (minmax_sink_ && state_.enabled.contains(gl_minmax)));
}

bool MetalGl::observe_pixel_statistics(const std::array<float,4>& rgba){
    if(state_.enabled.contains(gl_histogram)){
        const auto mask=histogram_.width?gl_statistics_channel_mask(histogram_.base):0U;
        for(unsigned channel=0;channel<rgba.size();++channel){
            if(!(mask&(1U<<channel)))continue;
            auto& count=histogram_bins_[gl_statistics_bin(rgba[channel],histogram_.width)][channel];
            if(count!=UINT32_MAX)++count;
        }
        if(histogram_.sink)return true;
    }
    if(!state_.enabled.contains(gl_minmax))return false;
    pixel_extrema_.observe(rgba,gl_statistics_channel_mask(minmax_base_));
    return minmax_sink_;
}

std::uint64_t MetalGl::pack_histogram(unsigned format,unsigned type,bool ext,std::span<std::uint8_t> output){
    const auto store=pixel_store(true,histogram_.width,false);
    const auto geometry=pixel_geometry(store,format,type);
    const auto start=store.skip_rows*geometry.stride+store.skip_pixels*geometry.group;
    const auto bytes=start+histogram_.width*geometry.group;
    if(bytes>output.size())return 0;
    const auto components=format_components(format);
    const auto packed=packed_layout(type);
    const auto put=[&](std::size_t at,std::uint32_t word){
        if(store.swap && geometry.element==2)word=__builtin_bswap16(static_cast<std::uint16_t>(word));
        if(store.swap && geometry.element==4)word=__builtin_bswap32(word);
        std::memcpy(output.data()+at,&word,geometry.element);
    };
    for(unsigned bin=0;bin<histogram_.width;++bin){
        auto color=gl_statistics_color(histogram_bins_[bin],histogram_.base,ext?0U:1U);
        if(format>=0x1903 && format<=0x1906)color[0]=color[format-0x1903];
        if(format==0x190a)color[1]=color[3];
        if(format==0x80e0 || format==0x80e1)std::swap(color[0],color[2]);
        if(format==0x8000)std::ranges::reverse(color);
        const auto at=start+bin*geometry.group;
        if(packed){
            unsigned shift=packed->rev?0U:packed->bytes*8;
            std::uint32_t word=0;
            for(unsigned i=0;i<components;++i){
                const auto bits=packed->bits[i];
                if(!packed->rev)shift-=bits;
                word|=std::min(color[i],(1U<<bits)-1)<<shift;
                if(packed->rev)shift+=bits;
            }
            put(at,word);
            continue;
        }
        if(type==0x8c3b){
            put(at,pack_rg11b10(static_cast<float>(color[0]),static_cast<float>(color[1]),static_cast<float>(color[2])));
            continue;
        }
        for(unsigned i=0;i<components;++i){
            auto word=color[i];
            switch(type){
            case 0x1400:word=std::min(word,127U);break;
            case 0x1401:word=std::min(word,255U);break;
            case 0x1402:word=std::min(word,32767U);break;
            case 0x1403:word=std::min(word,65535U);break;
            case 0x1404:word=std::min(word,2147483647U);break;
            case 0x1406:word=std::bit_cast<std::uint32_t>(static_cast<float>(word));break;
            case 0x140b:{
                const __fp16 half=static_cast<__fp16>(std::min(word,65504U));
                std::uint16_t bits;
                std::memcpy(&bits,&half,sizeof(bits));
                word=bits;
                break;
            }
            default:break;
            }
            put(at+i*geometry.element,word);
        }
    }
    return bytes;
}

std::uint64_t MetalGl::pixel_statistics(GlOperation op,std::span<const std::uint64_t> args,std::span<std::uint8_t> output){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto target=u(0);
    const bool histogram=op==GlOperation::Histogram || op==GlOperation::ResetHistogram ||
        op==GlOperation::GetHistogram || op==GlOperation::GetHistogramParameter;
    const bool proxy=target==gl_proxy_histogram;
    if(target!=(histogram?gl_histogram:gl_minmax) &&
       !(proxy && (op==GlOperation::Histogram || op==GlOperation::GetHistogramParameter))){
        error(0x500);
        return 0;
    }
    if(op==GlOperation::Histogram || op==GlOperation::Minmax){
        const auto format=u(histogram?2:1),base=gl_statistics_base_format(format);
        if(!base){error(0x500);return 0;}
        if(histogram){
            const auto width=u(1);
            if(width>INT32_MAX || (width && !std::has_single_bit(width))){error(0x501);return 0;}
            constexpr unsigned max_width=16384;
            if(proxy){
                proxy_histogram_=width<=max_width?GlHistogramState{width,format,base,false}:GlHistogramState{0,0,0,false};
            }else{
                if(width>max_width){error(0x8031);return 0;}
                std::vector<std::array<std::uint32_t,4>> bins(width);
                histogram_={width,format,base,u(3)!=0};
                histogram_bins_=std::move(bins);
            }
        }else{
            minmax_format_=format;
            minmax_base_=base;
            minmax_sink_=u(2)!=0;
            pixel_extrema_.reset();
        }
        return 0;
    }
    if(op==GlOperation::ResetHistogram || op==GlOperation::ResetMinmax){
        if(histogram)std::ranges::fill(histogram_bins_,std::array<std::uint32_t,4>{});
        else pixel_extrema_.reset();
        return 0;
    }
    if(op==GlOperation::GetHistogramParameter || op==GlOperation::GetMinmaxParameter){
        unsigned result;
        const auto name=u(1);
        const auto& info=proxy?proxy_histogram_:histogram_;
        switch(name){
        case gl_histogram_width:result=info.width;break;
        case 0x8027:result=info.format;break;
        case 0x8028:case 0x8029:case 0x802a:case 0x802b:case 0x802c:{
            const bool luminance=info.base==0x1909 || info.base==0x190a;
            const auto mask=gl_statistics_channel_mask(info.base);
            const bool present=name==0x802c?luminance:
                (name==0x802b || !luminance) && (mask&(1U<<(name-0x8028)));
            result=present?32U:0U;
            break;
        }
        case 0x802d:result=info.sink;break;
        case 0x802f:result=minmax_format_;break;
        case 0x8030:result=minmax_sink_;break;
        default:error(0x500);return 0;
        }
        if(histogram!=(name<=0x802d) || (proxy && name==0x802d)){error(0x500);return 0;}
        if(output.size()<4)return 0;
        const auto word=u(2)?std::bit_cast<std::uint32_t>(static_cast<float>(result)):result;
        std::memcpy(output.data(),&word,4);
        return 4;
    }
    const auto format=u(2),type=u(3);
    const bool ext=u(4)!=0;
    const auto reset_mask=ext?gl_statistics_ext_query_mask(format):15U;
    if(const auto failure=gl_statistics_output_error(format,type,ext)){error(failure);return 0;}
    if(histogram && !histogram_.width)return 0;
    std::uint64_t written;
    if(histogram){
        written=pack_histogram(format,type,ext,output);
        if(written && u(1))for(auto& bin:histogram_bins_){
            for(unsigned channel=0;channel<bin.size();++channel)
                if(reset_mask&(1U<<channel))bin[channel]=0;
        }
    }else{
        std::array<float,8> values{};
        const auto mask=gl_statistics_channel_mask(minmax_base_);
        for(unsigned i=0;i<4;++i){
            if(!(mask&(1U<<i)))continue;
            values[i]=pixel_extrema_.minimum[i];
            values[i+4]=pixel_extrema_.maximum[i];
        }
        for(unsigned i=0;i<2;++i){
            auto* destination=values.data()+4*i;
            const auto color=gl_statistics_color(Vec{destination[0],destination[1],destination[2],destination[3]},minmax_base_,ext?0.F:1.F);
            std::ranges::copy(color,destination);
        }
        written=pack_pixels(values,4,2,1,format,type,false,output);
        if(written && u(1))pixel_extrema_.reset(reset_mask);
    }
    return written;
}
