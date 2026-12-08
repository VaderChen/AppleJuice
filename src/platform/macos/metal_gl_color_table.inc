bool MetalGl::color_matrix_active()const{
    static const auto initial=identity();
    const auto& post=state_.transfer.post_matrix;
    return color_matrices_.back()!=initial || post.scale!=Vec{1,1,1,1} || post.bias!=Vec{};
}

unsigned MetalGl::color_table_lookup_flags()const{
    if(pixel_transfer_readback_bypass_)return 0;
    unsigned flags=color_matrix_active()?8U:0U;
    for(unsigned i=0;i<color_tables_.size();++i)
        if(color_tables_[i].info.width && state_.enabled.contains(gl_color_table+i))flags|=1U<<i;
    return flags;
}

void MetalGl::color_table_transfer(Vec& rgba,unsigned flags)const{
    // 兩張前置色表分別位於卷積階段前後；後置色表接收色彩矩陣與縮放／偏移的結果。
    if(flags&1)gl_color_table_lookup(rgba,color_tables_[0].info.base,color_tables_[0].entries);
    if(flags&2)gl_color_table_lookup(rgba,color_tables_[1].info.base,color_tables_[1].entries);
    if(flags&8){
        rgba=transform(color_matrices_.back(),rgba);
        const auto& post=state_.transfer.post_matrix;
        for(unsigned i=0;i<rgba.size();++i)rgba[i]=rgba[i]*post.scale[i]+post.bias[i];
    }
    if(flags&4)gl_color_table_lookup(rgba,color_tables_[2].info.base,color_tables_[2].entries);
}

std::uint64_t MetalGl::color_table_command(GlOperation op,std::span<const std::uint64_t> args,
                                          std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto n=[&](unsigned i){return std::bit_cast<std::int32_t>(u(i));};
    const auto target=u(0);
    const bool proxy=gl_proxy_color_table_target(target);
    if(!gl_regular_color_table(target) && !(proxy && (op==GlOperation::ColorTable || op==GlOperation::GetColorTableParameter))){
        error(0x500);
        return 0;
    }
    const auto index=target-(proxy?gl_proxy_color_table:gl_color_table);
    auto& table=color_tables_[index];
    auto& parameters=state_.transfer.color_tables[index];
    if(op==GlOperation::SetColorTableParameter || op==GlOperation::GetColorTableParameter){
        const auto name=u(1);
        const auto count=gl_color_table_parameter_count(name);
        if(!count || (proxy && count==4)){error(0x500);return 0;}
        if(op==GlOperation::SetColorTableParameter){
            if(count!=4 || data.size()<16){error(0x500);return 0;}
            auto& values=name==gl_color_table_scale?parameters.scale:parameters.bias;
            for(unsigned i=0;i<values.size();++i){
                std::uint32_t word;
                std::memcpy(&word,data.data()+4*i,4);
                values[i]=u(2)?std::bit_cast<float>(word):static_cast<float>(std::bit_cast<std::int32_t>(word));
            }
            return 0;
        }
        if(output.size()<count*4)return 0;
        const auto& info=proxy?proxy_color_tables_[index]:table.info;
        Vec result{};
        switch(name){
        case gl_color_table_scale:result=parameters.scale;break;
        case gl_color_table_bias:result=parameters.bias;break;
        case gl_color_table_format:result[0]=static_cast<float>(info.format);break;
        case gl_color_table_width:result[0]=static_cast<float>(info.width);break;
        default:result[0]=static_cast<float>(gl_color_table_bits(info.base,name));break;
        }
        for(unsigned i=0;i<count;++i){
            const double value=std::isnan(result[i])?0:std::round(static_cast<double>(result[i]));
            const auto word=u(2)?std::bit_cast<std::uint32_t>(result[i]):
                static_cast<std::uint32_t>(static_cast<std::int32_t>(std::clamp(value,-2147483648.0,2147483647.0)));
            std::memcpy(output.data()+4*i,&word,4);
        }
        return count*4;
    }

    if(op==GlOperation::GetColorTable){
        const bool sgi=u(3)!=0;
        if(const auto failure=gl_statistics_output_error(u(1),u(2),sgi)){error(failure);return 0;}
        if(!table.info.width)return 0;
        return pack_pixels(table.entries,4,table.info.width,1,u(1),u(2),false,output);
    }

    const bool copy=op==GlOperation::CopyColorTable || op==GlOperation::CopyColorSubTable;
    const bool define=op==GlOperation::ColorTable || op==GlOperation::CopyColorTable;
    const auto width=n(copy?4:2);
    const bool sgi=u(5)!=0;
    unsigned base=table.info.base;
    if(define){
        if(const auto failure=gl_color_table_definition_error(u(1),width,proxy,sgi)){error(failure);return 0;}
        base=gl_color_table_base(u(1),sgi);
    }else if(n(1)<0 || width<0 || std::int64_t{n(1)}+width>table.info.width){
        error(0x501);
        return 0;
    }
    if(!copy)if(const auto failure=gl_statistics_output_error(u(3),u(4),sgi)){error(failure);return 0;}
    const auto count=static_cast<unsigned>(width);
    if(proxy){
        proxy_color_tables_[index]=count<=gl_color_table_limit?GlColorTableInfo{count,u(1),base}:GlColorTableInfo{0,0,0};
        return 0;
    }
    std::vector<float> pixels;
    if(count){
        if(copy){
            const std::array<std::uint64_t,6> read{u(2),u(3),count,1,0x1908,0x1406};
            pixels.resize(static_cast<std::size_t>(count)*4);
            auto bytes=std::span(reinterpret_cast<std::uint8_t*>(pixels.data()),pixels.size()*sizeof(float));
            if(!read_pixels_without_transfer(read,bytes))return 0;
        }else{
            if(data.empty()){error(0x501);return 0;}
            auto image=unpack_image(count,1,u(3),u(4),data,false,false,false);
            if(!image)return 0;
            pixels=std::move(image->values);
        }
        for(std::size_t i=0;i<pixels.size();i+=4){
            const auto entry=gl_color_table_entry(Vec{pixels[i],pixels[i+1],pixels[i+2],pixels[i+3]},
                                                 base,parameters.scale,parameters.bias);
            std::ranges::copy(entry,pixels.begin()+static_cast<std::ptrdiff_t>(i));
        }
    }
    if(define){
        table.info={count,u(1),base};
        table.entries=std::move(pixels);
    }else if(count)std::ranges::copy(pixels,table.entries.begin()+static_cast<std::ptrdiff_t>(4*u(1)));
    return 0;
}
