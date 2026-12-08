int MetalGl::active_convolution(unsigned dimensions)const{
    if(pixel_transfer_readback_bypass_)return -1;
    if(dimensions==1)return state_.enabled.contains(gl_convolution_1d)?0:-1;
    if(dimensions==2){
        if(state_.enabled.contains(gl_convolution_2d))return 1;
        if(state_.enabled.contains(gl_separable_2d))return 2;
    }
    return -1;
}

GlConvolutionExtent MetalGl::convolution_extent(GlConvolutionExtent size,int filter)const{
    if(filter<0)return size;
    const auto index=static_cast<unsigned>(filter);
    const auto& image=convolution_filters_[index];
    return gl_convolution_extent(size,{image.width,filter==0?1U:image.height},state_.transfer.convolution[index].mode);
}

void MetalGl::apply_convolution(PixelImage& image,int filter,unsigned imaging,bool clamp,bool indexed){
    if(!image.width || !image.height)return;
    const GlConvolutionExtent source{image.width,image.height};
    const auto extent=convolution_extent(source,filter);
    const auto index=static_cast<unsigned>(filter);
    const auto& descriptor=convolution_filters_[index];
    const auto& parameters=state_.transfer.convolution[index];
    const auto& post=state_.transfer.post_convolution;
    const auto mask=gl_color_table_lookup_mask(descriptor.base);
    const bool statistics=pixel_statistics_active();
    if(std::uint64_t{extent.width}*extent.height>32U*1024U*1024U)throw std::bad_alloc{};
    for(std::size_t i=0;i<image.values.size();i+=4){
        Vec color{image.values[i],image.values[i+1],image.values[i+2],image.values[i+3]};
        if(indexed){
            if(imaging&1U)color_table_transfer(color,1);
        }else color_transfer(color,false,imaging&1U);
        std::ranges::copy(color,image.values.begin()+static_cast<std::ptrdiff_t>(i));
    }
    std::vector<float> result;
    const bool sink=statistics && pixel_statistics_sink();
    if(!sink)result.resize(static_cast<std::size_t>(extent.width)*extent.height*4);
    for(unsigned y=0;y<extent.height;++y)for(unsigned x=0;x<extent.width;++x){
        auto color=gl_convolved_color(image.values,source,descriptor.weights,{descriptor.width,filter==0?1U:descriptor.height},
                                      mask,parameters.mode,parameters.border,x,y);
        for(unsigned i=0;i<color.size();++i)color[i]=color[i]*post.scale[i]+post.bias[i];
        if(imaging&~1U)color_table_transfer(color,imaging&~1U);
        if(statistics && observe_pixel_statistics(color))continue;
        if(clamp)color=clamp_rgba(color);
        std::ranges::copy(color,result.begin()+static_cast<std::ptrdiff_t>((std::size_t{y}*extent.width+x)*4));
    }
    image.width=extent.width;
    image.height=extent.height;
    image.discarded=sink;
    image.values=std::move(result);
}

bool MetalGl::convolved_read_pixels(std::span<const std::uint64_t> args,std::span<std::uint8_t> output,int filter){
    const auto format=static_cast<unsigned>(args[4]),type=static_cast<unsigned>(args[5]);
    if(const auto invalid=pixel_format_error(format,type)){error(invalid);return false;}
    const auto width=static_cast<unsigned>(args[2]),height=static_cast<unsigned>(args[3]);
    if(width>INT32_MAX || height>INT32_MAX){error(0x501);return false;}
    if(std::uint64_t{width}*height>32U*1024U*1024U)throw std::bad_alloc{};
    PixelImage image{width,height,1,{}};
    image.values.resize(static_cast<std::size_t>(width)*height*4);
    const std::array<std::uint64_t,6> read{args[0],args[1],width,height,0x1908U,0x1406U};
    auto bytes=std::span(reinterpret_cast<std::uint8_t*>(image.values.data()),image.values.size()*sizeof(float));
    if(!read_pixels_without_transfer(read,bytes))return false;
    apply_convolution(image,filter,color_table_lookup_flags(),false,false);
    if(image.discarded || !image.width || !image.height)return false;
    bool fixed=true;
    if(gl_.read_framebuffer){
        const auto& framebuffer=*gl_.framebuffers.at(gl_.read_framebuffer);
        const auto attachment=framebuffer.attachments.find(framebuffer.read_buffer);
        if(attachment!=framebuffer.attachments.end())
            fixed=!gl_float_color(attachment->second.texture.native.pixelFormat);
    }
    const bool clamp=gl_clamps_color(state_.clamp_read,fixed) || !gl_float_read_type(type);
    pack_pixels(image.values,4,image.width,image.height,format,type,true,output,clamp);
    return true;
}

std::uint64_t MetalGl::convolution_command(GlOperation op,std::span<const std::uint64_t> args,
                                           std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    if(op==GlOperation::ConvolutionExtent){
        const auto result=convolution_extent({u(1),u(2)},active_convolution(u(0)));
        return (std::uint64_t{result.width}<<32)|result.height;
    }
    const auto target=u(0);
    if(!gl_convolution_target(target)){error(0x500);return 0;}
    const auto index=target-gl_convolution_1d;
    const bool one_d=index==0,separable=index==2;
    auto& table=convolution_filters_[index];
    auto& parameters=state_.transfer.convolution[index];
    if(op==GlOperation::SetConvolutionParameter || op==GlOperation::GetConvolutionParameter){
        const auto pname=u(1),count=gl_convolution_parameter_count(pname);
        if(!count){error(0x500);return 0;}
        const bool real=u(2)!=0;
        if(op==GlOperation::SetConvolutionParameter){
            if(data.size()<4*count || (count!=4 && pname!=gl_convolution_border_mode)){error(0x500);return 0;}
            Vec values{};
            for(unsigned i=0;i<count;++i){
                std::uint32_t word;
                std::memcpy(&word,data.data()+i*4,4);
                values[i]=real?std::bit_cast<float>(word):static_cast<float>(std::bit_cast<std::int32_t>(word));
                if(!real && pname==gl_convolution_border_color)values[i]=std::max(-1.F,values[i]/2147483647.F);
            }
            switch(pname){
            case gl_convolution_border_mode:
                if(!std::isfinite(values[0]) || values[0]<0 || values[0]>65535 ||
                   values[0]!=std::trunc(values[0]) || !gl_convolution_mode(static_cast<unsigned>(values[0])))error(0x500);
                else parameters.mode=static_cast<unsigned>(values[0]);
                break;
            case gl_convolution_scale:parameters.filter.scale=values;break;
            case gl_convolution_bias:parameters.filter.bias=values;break;
            case gl_convolution_border_color:parameters.border=values;break;
            }
            return 0;
        }
        if(output.size()<4*count)return 0;
        Vec values{};
        switch(pname){
        case gl_convolution_border_mode:values[0]=static_cast<float>(parameters.mode);break;
        case gl_convolution_scale:values=parameters.filter.scale;break;
        case gl_convolution_bias:values=parameters.filter.bias;break;
        case gl_convolution_border_color:values=parameters.border;break;
        case gl_convolution_format:values[0]=static_cast<float>(table.format);break;
        case gl_convolution_width:values[0]=static_cast<float>(table.width);break;
        case gl_convolution_height:values[0]=static_cast<float>(table.height);break;
        case gl_max_convolution_width:case gl_max_convolution_height:values[0]=gl_convolution_limit;break;
        }
        for(unsigned i=0;i<count;++i){
            const auto scale=pname==gl_convolution_border_color?2147483647.0:1.0;
            const auto value=std::isnan(values[i])?0.0:std::round(static_cast<double>(values[i])*scale);
            const auto word=real?std::bit_cast<std::uint32_t>(values[i]):
                static_cast<std::uint32_t>(static_cast<std::int32_t>(std::clamp(value,-2147483648.0,2147483647.0)));
            std::memcpy(output.data()+i*4,&word,4);
        }
        return 4*count;
    }
    if(op==GlOperation::GetConvolutionFilter){
        if(const auto failure=gl_statistics_output_error(u(1),u(2),false)){error(failure);return 0;}
        const auto pack=[&](std::vector<float> pixels,unsigned w,unsigned h,std::span<std::uint8_t> destination){
            if(!w || !h)return std::uint64_t{0};
            if(!(gl_statistics_channel_mask(table.base)&8))
                for(std::size_t i=3;i<pixels.size();i+=4)pixels[i]=1;
            return pack_pixels(pixels,4,w,h,u(1),u(2),false,destination);
        };
        if(args[3]>output.size() || args[4]>output.size()-args[3])return 0;
        const auto row=pack(table.row,table.width,one_d || separable?1U:table.height,output.first(args[3]));
        if(!separable)return row;
        return row+pack(table.column,table.height,1,output.subspan(args[3],args[4]));
    }

    const bool copy=op==GlOperation::CopyConvolutionFilter;
    const auto width=u(copy?4:2),height=u(copy?5:3);
    const auto base=gl_color_table_base(u(1),false);
    if(!base || (copy && separable)){error(0x500);return 0;}
    if(width>gl_convolution_limit || height>gl_convolution_limit){error(0x501);return 0;}
    ConvolutionFilter next;
    next.width=width;next.height=one_d?0U:height;next.format=u(1);next.base=base;
    if(copy){
        if(width && height){
            next.row.resize(static_cast<std::size_t>(width)*height*4);
            const std::array<std::uint64_t,6> read{u(2),u(3),width,height,0x1908U,0x1406U};
            auto bytes=std::span(reinterpret_cast<std::uint8_t*>(next.row.data()),next.row.size()*sizeof(float));
            if(!read_pixels_without_transfer(read,bytes))return 0;
        }
    }else{
        if(const auto failure=gl_statistics_output_error(u(4),u(5),false)){error(failure);return 0;}
        if(args[6]>data.size())return 0;
        if(width && (height || separable)){
            auto row=unpack_image(width,separable?1U:height,u(4),u(5),data.first(args[6]),false,false,false);
            if(!row)return 0;
            next.row=std::move(row->values);
        }
        if(separable && height){
            auto column=unpack_image(height,1,u(4),u(5),data.subspan(args[6]),false,false,false);
            if(!column)return 0;
            next.column=std::move(column->values);
        }
    }
    const auto storage_mask=base==0x8049?1U:gl_statistics_channel_mask(base);
    for(auto* coefficients:{&next.row,&next.column})for(std::size_t i=0;i<coefficients->size();i+=4){
        for(unsigned c=0;c<4;++c){
            auto& value=(*coefficients)[i+c];
            value=storage_mask&(1U<<c)?value*parameters.filter.scale[c]+parameters.filter.bias[c]:0.F;
        }
    }
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){
        const auto tap=4*(static_cast<std::size_t>(separable?0U:y)*width+x);
        Vec weight{next.row[tap],next.row[tap+1],next.row[tap+2],next.row[tap+3]};
        if(separable)for(unsigned c=0;c<weight.size();++c)weight[c]*=next.column[4*y+c];
        next.weights.push_back(gl_convolution_weights(weight,base));
    }
    table=std::move(next);
    return 0;
}
