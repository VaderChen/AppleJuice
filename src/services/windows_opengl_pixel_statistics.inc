if(found && found->operation>=GlOperation::Histogram && found->operation<=GlOperation::GetMinmaxParameter){
    const auto op=found->operation;
    try{
        if(op==GlOperation::GetHistogramParameter || op==GlOperation::GetMinmaxParameter){
            const std::array<std::uint64_t,3> query{d(0),d(1),symbol.ends_with("fv")};
            std::array<std::uint8_t,4> value{};
            if(c.native->execute(op,query,{},value)==value.size()){
                if(symbol=="glGetHistogramParameterxvOES"){
                    std::int32_t parameter;
                    std::memcpy(&parameter,value.data(),sizeof(parameter));
                    parameter=gl_histogram_fixed_parameter(d(1),parameter);
                    std::memcpy(value.data(),&parameter,sizeof(parameter));
                }
                memory.write(GuestAddress{arg(2)},value);
            }
        }else if(op==GlOperation::GetHistogram || op==GlOperation::GetMinmax){
            const bool histogram=op==GlOperation::GetHistogram;
            const bool bounded=found->arguments==6;
            const bool ext=service.symbol.ends_with("EXT");
            if(bounded && n(4)<0){error(c,invalid_value);return finish(0);}
            if(d(0)!=(histogram?gl_histogram:gl_minmax)){
                error(c,invalid_enum);
                return finish(0);
            }
            if(const auto failure=gl_statistics_output_error(d(2),d(3),ext)){
                error(c,failure);
                return finish(0);
            }
            std::int32_t width=2;
            if(histogram){
                const std::array<std::uint64_t,3> query{gl_histogram,gl_histogram_width,0};
                std::array<std::uint8_t,4> value{};
                if(c.native->execute(GlOperation::GetHistogramParameter,query,{},value)!=value.size())return finish(0);
                std::memcpy(&width,value.data(),4);
            }
            const auto bytes=pixel_bytes(c.client,std::max(1,width),1,d(2),d(3),true,{},SIZE_MAX);
            if(!bytes){error(c,invalid_enum);return finish(0);}
            const auto length=width?*bytes:0;
            if(bounded && length>d(4)){error(c,invalid_operation);return finish(0);}
            if(length>transfer_limit){error(c,out_of_memory);return finish(0);}
            const std::array<std::uint64_t,5> args{d(0),d(1)&0xffU,d(2),d(3),ext};
            copy_pixel_output(op,args,arg(bounded?5:4),length,pixel_pack_alignment(d(3)),true);
        }else{
            const std::array<std::uint64_t,4> args{d(0),found->arguments>1?d(1):0U,
                found->arguments>2?d(2):0U,found->arguments>3?d(3):0U};
            c.native->execute(op,std::span(args).first(found->arguments));
        }
    }catch(const std::bad_alloc&){error(c,out_of_memory);}
    return finish(0);
}
