if(found && ((found->operation>=GlOperation::TexturePalette && found->operation<=GlOperation::GetTexturePaletteParameter) ||
             (service.symbol=="glColorSubTableEXT" && gl_palette_target(d(0))))){
    const auto target=d(0);
    const bool proxy=gl_palette_proxy(target),define=found->operation==GlOperation::TexturePalette;
    const bool parameter=found->operation==GlOperation::GetTexturePaletteParameter;
    if(!gl_palette_target(target) || (proxy && !define && !parameter)){
        error(c,invalid_enum);
        return finish(0);
    }
    try{
        if(parameter){
            if(d(1)<gl_color_table_format || d(1)>gl_color_table_intensity_size){
                error(c,invalid_enum);
                return finish(0);
            }
            const std::array<std::uint64_t,4> args{target,d(1),service.symbol=="glGetColorTableParameterfvEXT",0};
            std::array<std::uint8_t,4> value{};
            if(c.native->execute(found->operation,args,{},value)==value.size())memory.write(GuestAddress{arg(2)},value);
            return finish(0);
        }
        const bool get=found->operation==GlOperation::GetTexturePalette;
        const auto format=d(get?1:3),type=d(get?2:4);
        const auto invalid=gl_statistics_output_error(format,type,true);
        if(invalid){error(c,invalid);return finish(0);}
        unsigned width=d(2);
        if(define){
            if(const auto failure=gl_palette_definition_error(d(1),n(2),proxy)){error(c,failure);return finish(0);}
        }else{
            if(!get && (n(1)<0 || n(2)<0)){error(c,invalid_value);return finish(0);}
            const std::array<std::uint64_t,4> query{target,gl_color_table_width,0,!get};
            std::array<std::uint8_t,4> value{};
            if(c.native->execute(GlOperation::GetTexturePaletteParameter,query,{},value)!=value.size())return finish(0);
            unsigned capacity;
            std::memcpy(&capacity,value.data(),sizeof(capacity));
            width=get?capacity:gl_palette_subtable_count(capacity,d(1),width);
        }
        if(get){
            if(!width)return finish(0);
            const auto bytes=pixel_bytes(c.client,static_cast<std::int32_t>(width),1,format,type,true,{},SIZE_MAX);
            if(!bytes || *bytes>transfer_limit){error(c,out_of_memory);return finish(0);}
            const std::array<std::uint64_t,3> args{target,format,type};
            copy_pixel_output(found->operation,args,arg(3),*bytes,pixel_pack_alignment(type),true);
        }else{
            const std::array<std::uint64_t,5> args{target,d(1),width,format,type};
            const auto op=define?GlOperation::TexturePalette:GlOperation::TexturePaletteSubTable;
            if(proxy || !width)c.native->execute(op,args);
            else{
                const auto bytes=pixel_bytes(c.client,static_cast<std::int32_t>(width),1,format,type,false,{},SIZE_MAX);
                if(!bytes || *bytes>transfer_limit){error(c,out_of_memory);return finish(0);}
                if(!arg(5) && !has_pixel_unpack()){error(c,invalid_value);return finish(0);}
                auto& input=c.input_scratch;
                if(copy_pixel_input(arg(5),*bytes,input))c.native->execute(op,args,input,{});
            }
        }
    }catch(const std::bad_alloc&){error(c,out_of_memory);}
    return finish(0);
}
