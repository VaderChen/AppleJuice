if(operation_in({GlOperation::ClearTextureImage,GlOperation::InvalidateTextureImage,GlOperation::CopyImageSubData})){
    if(!c.native->programmable() || c.beginning){error(c,invalid_operation);return finish(0);}
    const auto operation=found->operation;
    try{
        if(operation==GlOperation::CopyImageSubData){
            std::array<std::uint64_t,15> command;
            for(unsigned i=0;i<command.size();++i)command[i]=d(i);
            c.native->execute(operation,command);
            return finish(0);
        }
        const bool whole=symbol.find("SubImage")==std::string_view::npos;
        const bool clear=operation==GlOperation::ClearTextureImage;
        std::array<std::uint64_t,12> command{};
        for(unsigned i=0;i<(whole?2U:8U);++i)command[i]=d(i);
        command[10]=whole;
        if(!clear){c.native->execute(operation,command);return finish(0);}
        const unsigned first=whole?2U:8U,format=d(first),type=d(first+1);
        command[8]=format;command[9]=type;
        std::span<const std::uint8_t> data;
        if(const auto pointer=arg(first+2)){
            command[11]=1;
            if(!c.native->execute(operation,command))return finish(0);
            command[11]=0;
            // 規格直接從客體指標讀取一個 texel，與 PIXEL_UNPACK_BUFFER 及 UNPACK 列距無關。
            const OpenGlClientState packed{};
            const auto size=format==0x84f9?std::optional<std::size_t>{type==0x8dad?8U:4U}:
                pixel_bytes(packed,1,1,gl_image_clear_base_format(format),type,false);
            if(!size){error(c,invalid_enum);return finish(0);}
            read_reusable(memory,pointer,*size,c.input_scratch);
            data=c.input_scratch;
        }
        c.native->execute(operation,command,data);
    }catch(const std::bad_alloc&){error(c,out_of_memory);}
    return finish(0);
}
