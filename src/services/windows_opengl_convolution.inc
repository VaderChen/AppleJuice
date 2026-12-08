if(found && found->operation>=GlOperation::ConvolutionFilter && found->operation<=GlOperation::GetConvolutionFilter){
    const auto op=found->operation;
    const auto target=d(0);
    if(!gl_convolution_target(target)){error(c,invalid_enum);return finish(0);}
    const bool ext=service.symbol.ends_with("EXT"),fixed=symbol.ends_with("OES");
    const bool separable=target==gl_separable_2d,one_d=target==gl_convolution_1d;
    try{
        if(op==GlOperation::SetConvolutionParameter || op==GlOperation::GetConvolutionParameter){
            const auto pname=d(1),count=gl_convolution_parameter_count(pname);
            const bool setting=op==GlOperation::SetConvolutionParameter;
            const bool vector=symbol.ends_with("v") || symbol.ends_with("vOES");
            if(!count || (setting && pname!=gl_convolution_border_mode && count!=4) ||
               (setting && !vector && count!=1)){error(c,invalid_enum);return finish(0);}
            const bool real=symbol.ends_with("f") || symbol.ends_with("fv") || fixed;
            const std::array<std::uint64_t,3> args{target,pname,real};
            std::array<std::uint32_t,4> values{};
            auto bytes=std::span(reinterpret_cast<std::uint8_t*>(values.data()),count*4);
            if(setting){
                if(vector)memory.read(GuestAddress{arg(2)},bytes);
                else values[0]=real && !fixed?static_cast<std::uint32_t>(floating_argument(2,false)):d(2);
                if(fixed)for(unsigned i=0;i<count;++i){
                    const auto integer=std::bit_cast<std::int32_t>(values[i]);
                    const auto value=static_cast<float>(integer)/(gl_convolution_enum_parameter(pname)?1.F:65536.F);
                    values[i]=std::bit_cast<std::uint32_t>(value);
                }
                c.native->execute(op,args,bytes,{});
            }else if(c.native->execute(op,args,{},bytes)==bytes.size()){
                if(fixed)for(unsigned i=0;i<count;++i){
                    const auto value=std::bit_cast<float>(values[i]);
                    const auto rounded=std::isnan(value)?0.0:
                        std::round(static_cast<double>(value)*(gl_convolution_enum_parameter(pname)?1.0:65536.0));
                    values[i]=static_cast<std::uint32_t>(static_cast<std::int32_t>(std::clamp(rounded,-2147483648.0,2147483647.0)));
                }
                memory.write(GuestAddress{arg(2)},bytes);
            }
        }else if(op==GlOperation::GetConvolutionFilter){
            const bool reads_separable=symbol.find("Separable")!=std::string_view::npos;
            const bool bounded=symbol.starts_with("glGetn");
            if(reads_separable!=separable){error(c,invalid_enum);return finish(0);}
            if(bounded && (n(3)<0 || (separable && n(5)<0))){error(c,invalid_value);return finish(0);}
            if(const auto failure=gl_statistics_output_error(d(1),d(2),ext)){error(c,failure);return finish(0);}
            const auto size=[&](unsigned pname,std::int32_t& value){
                const std::array<std::uint64_t,3> query{target,pname,0};
                std::array<std::uint8_t,4> data{};
                if(c.native->execute(GlOperation::GetConvolutionParameter,query,{},data)!=data.size())return false;
                std::memcpy(&value,data.data(),sizeof(value));
                return value>=0;
            };
            std::int32_t width{},height=1;
            if(!size(gl_convolution_width,width) || (!one_d && !size(gl_convolution_height,height)))return finish(0);
            const auto row_bytes=pixel_bytes(c.client,width,separable?1:height,d(1),d(2),true,{},SIZE_MAX);
            const auto col_bytes=separable?pixel_bytes(c.client,height,1,d(1),d(2),true,{},SIZE_MAX):std::optional<std::size_t>{0};
            if(!row_bytes || !col_bytes){error(c,invalid_enum);return finish(0);}
            if(bounded && (*row_bytes>d(3) || (separable && *col_bytes>d(5)))){error(c,invalid_operation);return finish(0);}
            if(*row_bytes>transfer_limit || *col_bytes>transfer_limit-*row_bytes){error(c,out_of_memory);return finish(0);}
            const std::array<std::uint64_t,5> args{target,d(1),d(2),*row_bytes,*col_bytes};
            const auto row_address=arg(bounded?4:3);
            const auto alignment=pixel_pack_alignment(d(2));
            if(!separable)copy_pixel_output(op,args,row_address,*row_bytes,alignment,true);
            else{
                const auto col_address=arg(bounded?6:4);
                if(!check_pixel_output(row_address,*row_bytes,alignment) ||
                   !check_pixel_output(col_address,*col_bytes,alignment))return finish(0);
                auto& storage=c.output_scratch;
                storage.resize(*row_bytes+*col_bytes);
                auto row=std::span(storage).first(*row_bytes),column=std::span(storage).subspan(*row_bytes);
                read_pixel_output(row_address,row);
                read_pixel_output(col_address,column);
                if(c.native->execute(op,args,{},storage)==storage.size()){
                    store_pixel_output(row_address,row);
                    store_pixel_output(col_address,column);
                }
            }
        }else{
            const bool copy=op==GlOperation::CopyConvolutionFilter;
            const bool api_1d=symbol.ends_with("1D"),api_separable=symbol=="glSeparableFilter2D";
            if(one_d!=api_1d || separable!=api_separable){error(c,invalid_enum);return finish(0);}
            const auto width=n(copy?4:2),height=one_d?1:n(copy?5:3);
            if(!gl_color_table_base(d(1),ext)){error(c,invalid_enum);return finish(0);}
            if(width<0 || height<0 || (c.native->programmable() &&
               (width>static_cast<int>(gl_convolution_limit) || height>static_cast<int>(gl_convolution_limit)))){
                error(c,invalid_value);return finish(0);
            }
            if(copy){
                const std::array<std::uint64_t,6> args{target,d(1),d(2),d(3),static_cast<unsigned>(width),static_cast<unsigned>(height)};
                c.native->execute(op,args);
            }else{
                const unsigned fmt=one_d?3U:4U;
                if(const auto failure=gl_statistics_output_error(d(fmt),d(fmt+1),ext)){error(c,failure);return finish(0);}
                const auto row_bytes=pixel_bytes(c.client,width,separable?1:height,d(fmt),d(fmt+1),false,{},SIZE_MAX);
                const auto col_bytes=separable?pixel_bytes(c.client,height,1,d(fmt),d(fmt+1),false,{},SIZE_MAX):std::optional<std::size_t>{0};
                if(!row_bytes || !col_bytes){error(c,invalid_enum);return finish(0);}
                if(*row_bytes>transfer_limit || *col_bytes>transfer_limit-*row_bytes){error(c,out_of_memory);return finish(0);}
                auto& row=c.input_scratch;
                if((*row_bytes && !arg(fmt+2) && !has_pixel_unpack()) ||
                   (*col_bytes && !arg(fmt+3) && !has_pixel_unpack())){error(c,invalid_value);return finish(0);}
                if(!copy_pixel_input(arg(fmt+2),*row_bytes,row))return finish(0);
                if(*col_bytes){
                    std::vector<std::uint8_t> column;
                    if(!copy_pixel_input(arg(fmt+3),*col_bytes,column))return finish(0);
                    row.insert(row.end(),column.begin(),column.end());
                }
                const std::array<std::uint64_t,7> args{target,d(1),static_cast<unsigned>(width),static_cast<unsigned>(height),
                    d(fmt),d(fmt+1),*row_bytes};
                c.native->execute(op,args,row,{});
            }
        }
    }catch(const std::bad_alloc&){error(c,out_of_memory);}
    return finish(0);
}
