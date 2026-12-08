// 先解出 x86／x64 參數，再把具名及目前綁定的入口統一交給 Metal。
if(operation_in({GlOperation::VertexArrayControl,GlOperation::GetVertexArrayState,
                 GlOperation::VertexAttribL4,GlOperation::VertexAttribPacked,GlOperation::GetVertexAttribLdv})){
    if(!c.native->programmable()){error(c,invalid_operation);return finish(0);}
    const auto operation=found->operation;
    const auto width=win32_gl?4U:8U;
    const auto set_client_marker=[&](unsigned vao,unsigned index,bool client){
        if(!vao && index<c.generic_arrays.size())c.generic_arrays[index].client=client;
    };
    try{
        if(operation==GlOperation::VertexAttribL4){
            constexpr std::size_t prefix=sizeof("glVertexAttribL")-1;
            const auto count=static_cast<unsigned>(symbol[prefix]-'0');
            const bool vector=symbol.ends_with('v');
            std::array<std::uint64_t,5> values{d(0),0,0,0,std::bit_cast<std::uint64_t>(1.)};
            if(d(0)>=gl_vertex_slots){error(c,invalid_value);return finish(0);}
            for(unsigned i=0;i<count;++i)values[i+1]=vector?memory.load(GuestAddress{arg(1)+i*8},64):floating_argument(i+1,true);
            c.native->execute(operation,values);
            return finish(0);
        }
        if(operation==GlOperation::VertexAttribPacked){
            constexpr std::size_t prefix=sizeof("glVertexAttribP")-1;
            const auto count=static_cast<unsigned>(symbol[prefix]-'0');
            if(d(0)>=gl_vertex_slots){error(c,invalid_value);return finish(0);}
            if(d(1)!=0x8368 && d(1)!=0x8d9f && d(1)!=0x8c3b){error(c,invalid_enum);return finish(0);}
            const auto packed=symbol.ends_with('v')?memory.load(GuestAddress{arg(3)},32):d(3);
            c.native->execute(operation,std::array<std::uint64_t,5>{d(0),d(1),d(2)&0xffU,count,packed});
            return finish(0);
        }
        if(operation==GlOperation::GetVertexAttribLdv || operation==GlOperation::GetVertexArrayState){
            std::array<std::uint8_t,4*sizeof(double)> bytes{};
            if(operation==GlOperation::GetVertexAttribLdv){
                if(c.native->execute(operation,std::array<std::uint64_t,2>{d(0),d(1)},{},bytes))
                    memory.write(GuestAddress{arg(2)},bytes);
            }else{
                const bool object=symbol=="glGetVertexArrayiv";
                const auto mode=symbol.ends_with("EXT")?2U:1U;
                const bool pointer=symbol.find("Pointer")!=std::string_view::npos;
                const auto size=pointer?width:symbol.ends_with("64iv")?8U:4U;
                if(object && d(1)!=0x8895){error(c,invalid_enum);return finish(0);}
                const std::array<std::uint64_t,7> query{mode,d(0),object?0U:d(1),d(object?1:2),size,pointer,object};
                const auto destination=std::span(bytes).first(size);
                if(c.native->execute(operation,query,{},destination))memory.write(GuestAddress{arg(object?2:3)},destination);
            }
            return finish(0);
        }

        const bool named=symbol.find("VertexArray")!=std::string_view::npos;
        const bool ext=symbol.ends_with("EXT");
        const auto vao=named?d(0):c.vertex_array;
        const unsigned first=named?1:0;
        const auto index=d(first);
        const auto mode=symbol.find("IFormat")!=std::string_view::npos || symbol.find("IOffset")!=std::string_view::npos?gl_vertex_integer:
            symbol.find("LFormat")!=std::string_view::npos || symbol.find("LOffset")!=std::string_view::npos ||
            symbol=="glVertexAttribLPointer"?gl_vertex_long:gl_vertex_float;
        std::array<std::uint64_t,10> command{0,named?(ext?2U:1U):0U,vao,index};
        if(symbol=="glVertexArrayElementBuffer"){
            command[0]=gl_vao_element;
        }else if(symbol.ends_with("VertexBuffers")){
            const auto count=n(first+1);
            if(count<0){error(c,invalid_value);return finish(0);}
            if(index>gl_vertex_slots || static_cast<unsigned>(count)>gl_vertex_slots-index){error(c,invalid_operation);return finish(0);}
            const auto names=arg(first+2),offsets=arg(first+3),strides=arg(first+4);
            std::array<OpenGlVertexBindingRequest,gl_vertex_slots> requests{};
            for(unsigned i=0;i<static_cast<unsigned>(count);++i){
                auto& request=requests[i];
                if(names){
                    request.buffer=static_cast<std::uint32_t>(memory.load(GuestAddress{names+i*4},32));
                    const auto offset=memory.load(GuestAddress{offsets+i*width},static_cast<std::uint8_t>(width*8));
                    request.offset=win32_gl?static_cast<std::uint64_t>(static_cast<std::int64_t>(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(offset)))):offset;
                    request.stride=static_cast<std::uint32_t>(memory.load(GuestAddress{strides+i*4},32));
                }else request.stride=16;
            }
            command[0]=gl_vao_buffers;
            command[4]=static_cast<unsigned>(count);
            c.native->execute(operation,command,
                {reinterpret_cast<const std::uint8_t*>(requests.data()),static_cast<std::size_t>(count)*sizeof(requests[0])});
            return finish(0);
        }else if(symbol.ends_with("VertexBuffer") || symbol=="glVertexArrayBindVertexBufferEXT"){
            command[0]=gl_vao_buffer;
            command[4]=d(first+1);
            command[5]=static_cast<std::uint64_t>(gl_size(first+2));
            command[6]=d(first+3);
        }else if(symbol.find("Format")!=std::string_view::npos){
            command[0]=gl_vao_format;
            command[4]=d(first+1);command[5]=d(first+2);
            command[6]=mode==gl_vertex_float?(d(first+3)&0xffU):0U;
            command[7]=d(first+(mode==gl_vertex_float?4U:3U));command[8]=mode;
        }else if(symbol.find("OffsetEXT")!=std::string_view::npos || symbol=="glVertexAttribLPointer"){
            const auto base=ext?2U:0U;
            const auto stride=base+(mode==gl_vertex_float?4U:3U);
            const auto buffer=ext?nullptr:c.native->bound_buffer(0x8892);
            const auto reference=ext?d(1):buffer?buffer->name:0U;
            command={gl_vao_pointer,named?2U:0U,vao,d(base),d(base+1),d(base+2),
                mode==gl_vertex_float?(d(base+3)&0xffU):0U,d(stride),
                ext?static_cast<std::uint64_t>(gl_size(stride+1)):arg(stride+1),mode};
            const std::array<std::uint8_t,4> name{
                static_cast<std::uint8_t>(reference),static_cast<std::uint8_t>(reference>>8),
                static_cast<std::uint8_t>(reference>>16),static_cast<std::uint8_t>(reference>>24)};
            if(c.native->execute(operation,command,name))set_client_marker(vao,d(base),!reference);
            return finish(0);
        }else if(symbol.find("AttribBinding")!=std::string_view::npos){
            command[0]=gl_vao_binding;command[4]=d(first+1);
        }else if(symbol.find("Divisor")!=std::string_view::npos){
            command[0]=gl_vao_divisor;command[4]=d(first+1);
            command[5]=symbol=="glVertexArrayVertexAttribDivisorEXT";
        }else{
            command[0]=gl_vao_enable;command[4]=symbol.starts_with("glEnable");
        }
        c.native->execute(operation,command);
    }catch(const std::bad_alloc&){error(c,out_of_memory);}
    return finish(0);
}
