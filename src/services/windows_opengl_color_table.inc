if(found && found->operation>=GlOperation::ColorTable && found->operation<=GlOperation::GetColorTable){
    const auto op=found->operation;
    const auto target=d(0),pname=d(1);
    const bool proxy=gl_proxy_color_table_target(target),sgi=service.symbol.ends_with("SGI");
    if(!gl_regular_color_table(target) &&
       !(proxy && (op==GlOperation::ColorTable || op==GlOperation::GetColorTableParameter))){
        error(c,invalid_enum);
        return finish(0);
    }
    try{
        if(op==GlOperation::GetColorTableParameter || op==GlOperation::SetColorTableParameter){
            const auto count=gl_color_table_parameter_count(pname);
            if(!count || (proxy && count==4) || (op==GlOperation::SetColorTableParameter && count!=4)){
                error(c,invalid_enum);
                return finish(0);
            }
            const std::array<std::uint64_t,3> args{target,pname,symbol.ends_with("fv")};
            std::array<std::uint8_t,16> storage{};
            auto bytes=std::span(storage).first(count*4);
            if(op==GlOperation::SetColorTableParameter){
                memory.read(GuestAddress{arg(2)},bytes);
                c.native->execute(op,args,bytes,{});
            }else if(c.native->execute(op,args,{},bytes)==bytes.size()){
                memory.write(GuestAddress{arg(2)},bytes);
            }
        }else if(op==GlOperation::GetColorTable){
            const bool bounded=found->arguments==5;
            if(bounded && n(3)<0){error(c,invalid_value);return finish(0);}
            if(const auto failure=gl_statistics_output_error(d(1),d(2),sgi)){error(c,failure);return finish(0);}
            const std::array<std::uint64_t,3> query{target,gl_color_table_width,0};
            std::array<std::uint8_t,4> value{};
            if(c.native->execute(GlOperation::GetColorTableParameter,query,{},value)!=value.size())return finish(0);
            std::int32_t width;
            std::memcpy(&width,value.data(),sizeof(width));
            const auto bytes=pixel_bytes(c.client,width,1,d(1),d(2),true,{},SIZE_MAX);
            if(!bytes){error(c,invalid_enum);return finish(0);}
            if(bounded && *bytes>d(3)){error(c,invalid_operation);return finish(0);}
            if(*bytes>transfer_limit){error(c,out_of_memory);return finish(0);}
            const std::array<std::uint64_t,4> args{target,d(1),d(2),sgi};
            copy_pixel_output(op,args,arg(bounded?4:3),*bytes,pixel_pack_alignment(d(2)),true);
        }else{
            const bool copy=op==GlOperation::CopyColorTable || op==GlOperation::CopyColorSubTable;
            const bool define=op==GlOperation::ColorTable || op==GlOperation::CopyColorTable;
            const bool extension_format=sgi || service.symbol.ends_with("EXT");
            const auto width=n(copy?4:2);
            if(define){
                if(const auto failure=gl_color_table_definition_error(d(1),width,proxy,sgi)){
                    error(c,failure);
                    return finish(0);
                }
            }else{
                const auto start=n(1);
                if(start<0 || width<0 || static_cast<std::int64_t>(start)+width>gl_color_table_limit){
                    error(c,invalid_value);
                    return finish(0);
                }
            }
            const std::array<std::uint64_t,6> args{target,d(1),d(2),d(3),d(4),extension_format};
            if(!copy){
                if(const auto failure=gl_statistics_output_error(d(3),d(4),extension_format)){error(c,failure);return finish(0);}
                if(!proxy && width){
                    const auto bytes=pixel_bytes(c.client,width,1,d(3),d(4),false,{},SIZE_MAX);
                    if(!bytes){error(c,invalid_enum);return finish(0);}
                    if(*bytes>transfer_limit){error(c,out_of_memory);return finish(0);}
                    const auto pointer=arg(5);
                    if(!pointer && !has_pixel_unpack()){error(c,invalid_value);return finish(0);}
                    auto& input=c.input_scratch;
                    if(!copy_pixel_input(pointer,*bytes,input))return finish(0);
                    c.native->execute(op,args,input,{});
                    return finish(0);
                }
            }
            c.native->execute(op,args);
        }
    }catch(const std::bad_alloc&){error(c,out_of_memory);}
    return finish(0);
}
