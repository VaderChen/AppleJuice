// 具名與綁定緩衝共用同一個物件、映射及 Metal 上傳契約。
if(c.native->programmable() && operation_in({GlOperation::GenBuffers,GlOperation::BufferData,
    GlOperation::BufferStorage,GlOperation::BufferSubData,GlOperation::GetBufferParameteriv,GlOperation::GetBufferSubData,
    GlOperation::CopyBufferSubData,GlOperation::ClearBufferStorage,GlOperation::InvalidateBufferStorage})){
    const auto op=found->operation;
    try{
        if(op==GlOperation::GenBuffers){
            if(n(0)<0 || d(0)>65536){error(c,n(0)<0?invalid_value:out_of_memory);return finish(0);}
            const auto size=static_cast<std::size_t>(d(0))*sizeof(std::uint32_t);
            if(size)memory.check(GuestAddress{arg(1)},size,Access::Write);
            auto& output=c.output_scratch;
            output.resize(size);
            const std::array<std::uint64_t,2> values{d(0),symbol=="glCreateBuffers"};
            if(c.native->execute(op,values,{},output) && size)memory.write(GuestAddress{arg(1)},output);
            return finish(0);
        }
        const bool invalidate=op==GlOperation::InvalidateBufferStorage;
        const auto selector=invalidate?gl_buffer_named:buffer_selector();
        const auto reference=d(0);
        const bool clear=op==GlOperation::ClearBufferStorage,copy=op==GlOperation::CopyBufferSubData;
        if(invalidate && (!reference || !c.native->buffer_object(reference) ||
           !c.native->buffer_object(reference)->created)){error(c,invalid_value);return finish(0);}
        if(clear && selector==gl_buffer_bound && gl_buffer_target(reference) && !c.native->bound_buffer(reference)){
            error(c,invalid_value);return finish(0);
        }
        const auto buffer=get_buffer(selector,reference);
        if(!buffer)return finish(0);
        const auto size=buffer->contents().size();
        auto& input=c.input_scratch;
        auto& output=c.output_scratch;
        std::array<std::uint64_t,6> values{reference,0,0,0,0,selector};
        const auto writable=[&](std::uint64_t pointer,std::size_t count){
            if(count)memory.check(GuestAddress{pointer},count,Access::Write);
            output.resize(count);
        };
        if(op==GlOperation::GetBufferParameteriv){
            values[1]=d(1);
            writable(arg(2),symbol.ends_with("64v")?8:4);
            if(c.native->execute(op,values,{},output))memory.write(GuestAddress{arg(2)},output);
            return finish(0);
        }
        if(op==GlOperation::BufferData || op==GlOperation::BufferStorage){
            const auto requested=gl_size(1);
            const bool immutable=op==GlOperation::BufferStorage;
            const auto flags=d(3);
            if(buffer->immutable || (immutable && buffer->mapping)){error(c,invalid_operation);return finish(0);}
            if(requested<0 || (immutable && !requested) || static_cast<std::uint64_t>(requested)>transfer_limit){
                error(c,invalid_value);return finish(0);
            }
            if(immutable && ((flags&~gl_buffer_storage_flags) ||
                ((flags&gl_map_persistent) && !(flags&(gl_map_read|gl_map_write))) ||
                ((flags&gl_map_coherent) && !(flags&gl_map_persistent)))){
                error(c,invalid_value);return finish(0);
            }
            if(!immutable && (flags<0x88e0 || flags>0x88ea || (flags&3)==3)){error(c,invalid_enum);return finish(0);}
            values[1]=static_cast<std::uint64_t>(requested);
            values[3]=flags;
            input.clear();
            if(requested && arg(2))read_reusable(memory,arg(2),values[1],input);
            const auto retired=buffer->mapping;
            if(c.native->execute(op,values,input) && retired)release_buffer_mapping(retired);
            return finish(0);
        }
        if(buffer->mapping.blocks_use() && !clear && !invalidate){
            error(c,invalid_operation);return finish(0);
        }
        if(op==GlOperation::BufferSubData && buffer->immutable && !(buffer->storage_flags&gl_dynamic_storage)){
            error(c,invalid_operation);return finish(0);
        }
        const bool whole=(clear && service.arguments==5) || (invalidate && service.arguments==1);
        const auto offset=whole?0:gl_size(copy || clear?2:1);
        const auto count=whole?static_cast<std::int64_t>(size):gl_size(copy?4:clear?3:2);
        if(offset<0 || count<0 || static_cast<std::uint64_t>(offset)>size ||
           static_cast<std::uint64_t>(count)>size-static_cast<std::uint64_t>(offset)){
            error(c,invalid_value);return finish(0);
        }
        values[1]=static_cast<std::uint64_t>(offset);
        values[2]=static_cast<std::uint64_t>(count);
        input.clear();
        if(copy){
            const auto destination=get_buffer(selector,d(1));
            if(!destination)return finish(0);
            if(destination->mapping.blocks_use()){error(c,invalid_operation);return finish(0);}
            const auto to=gl_size(3);
            const auto destination_size=destination->contents().size();
            if(to<0 || static_cast<std::uint64_t>(to)>destination_size ||
               values[2]>destination_size-static_cast<std::uint64_t>(to)){
                error(c,invalid_value);return finish(0);
            }
            values={reference,d(1),values[1],static_cast<std::uint64_t>(to),values[2],selector};
            if(c.native->execute(op,values))publish_buffer_read(destination,values[3],values[4]);
        }else if(op==GlOperation::GetBufferSubData){
            writable(arg(3),static_cast<std::size_t>(count));
            if(c.native->execute(op,values,{},output) && count)memory.write(GuestAddress{arg(3)},output);
        }else{
            if(clear){
                const unsigned first=whole?2:4;
                std::array<std::uint8_t,4> texel_bytes{};
                const std::array<std::uint64_t,8> query{reference,values[1],values[2],d(1),d(first),selector,d(first+1),1};
                if(!c.native->execute(op,query,{},texel_bytes))return finish(0);
                std::uint32_t bytes=0;
                std::memcpy(&bytes,texel_bytes.data(),sizeof(bytes));
                if(arg(first+2))read_reusable(memory,arg(first+2),bytes,input);
                auto command=query;
                command[7]=0;
                if(c.native->execute(op,command,input))publish_buffer_read(buffer,values[1],values[2]);
            }else{
                if(op==GlOperation::BufferSubData && count)read_reusable(memory,arg(3),values[2],input);
                if(c.native->execute(op,values,input))publish_buffer_read(buffer,values[1],values[2]);
            }
        }
    }catch(const std::bad_alloc&){error(c,out_of_memory);}
    return finish(0);
}
