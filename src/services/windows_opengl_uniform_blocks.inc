// Uniform、儲存與原子計數器緩衝區共用範圍綁定。客體陣列的指標寬度依 Windows ABI 解碼。
if(operation_in({GlOperation::BindBufferBase,GlOperation::BindIndexedBuffers,
                 GlOperation::GetUniformIndices,GlOperation::GetActiveUniformsiv,GlOperation::GetActiveUniformName,
                 GlOperation::GetUniformBlockIndex,GlOperation::GetActiveUniformBlockName,
                 GlOperation::GetActiveUniformBlockiv,GlOperation::GetActiveAtomicCounterBufferiv,GlOperation::UniformBlockBinding})){
    const auto operation=found->operation;
    if(!c.native->programmable()){
        error(c,invalid_operation);
        return finish(operation==GlOperation::GetUniformBlockIndex?UINT32_MAX:0);
    }
    try{
        if(operation==GlOperation::BindBufferBase || operation==GlOperation::BindIndexedBuffers){
            if(d(0)!=0x8a11 && d(0)!=gl_shader_storage_buffer && d(0)!=gl_atomic_counter_buffer && d(0)!=gl_feedback_buffer){
                error(c,invalid_enum);return finish(0);
            }
            const auto limit=d(0)==gl_shader_storage_buffer?gl_storage_binding_count:
                d(0)==gl_atomic_counter_buffer?gl_atomic_counter_binding_count:
                d(0)==gl_feedback_buffer?gl_feedback_buffer_count:gl_uniform_binding_count;
            const bool multi=symbol.starts_with("glBindBuffers");
            const bool range=symbol.ends_with("Range");
            const auto count=multi?n(2):1;
            const auto first=d(1);
            if(count<0){error(c,invalid_value);return finish(0);}
            if(first>limit || static_cast<unsigned>(count)>limit-first){
                error(c,multi?invalid_operation:invalid_value);return finish(0);
            }
            const auto value_width=win32_gl?4U:8U;
            const auto read_signed=[&](std::uint64_t pointer,unsigned i)->std::int64_t{
                const auto value=memory.load(GuestAddress{pointer+i*value_width},static_cast<std::uint8_t>(value_width*8));
                return win32_gl?std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(value)):std::bit_cast<std::int64_t>(value);
            };
            std::array<OpenGlIndexedBufferRequest,gl_uniform_binding_count> requests{};
            for(unsigned i=0;i<static_cast<unsigned>(count);++i){
                auto& request=requests[i];
                if(multi && arg(3)){
                    request.name=static_cast<unsigned>(memory.load(GuestAddress{arg(3)+i*4},32));
                    if(request.name && range){request.offset=read_signed(arg(4),i);request.size=read_signed(arg(5),i);}
                }else if(!multi){
                    request.name=d(2);
                    if(request.name && range){request.offset=gl_size(3);request.size=gl_size(4);}
                }
            }
            const std::array<std::uint64_t,5> values{d(0),first,static_cast<unsigned>(count),range,multi};
            c.native->execute(GlOperation::BindIndexedBuffers,values,{reinterpret_cast<const std::uint8_t*>(requests.data()),
                static_cast<std::size_t>(count)*sizeof(requests[0])});
            return finish(0);
        }
        const std::array<std::uint64_t,3> query{d(0),d(1),operation==GlOperation::GetUniformBlockIndex?0U:d(2)};
        if(operation==GlOperation::UniformBlockBinding){
            c.native->execute(operation,query);
            return finish(0);
        }
        if(operation==GlOperation::GetUniformBlockIndex){
            const auto name=read_ansi(memory,arg(1),4096);
            return finish(c.native->execute(operation,query,{reinterpret_cast<const std::uint8_t*>(name.data()),name.size()}));
        }
        auto& buffer=c.output_scratch;
        if(operation==GlOperation::GetActiveUniformName || operation==GlOperation::GetActiveUniformBlockName){
            if(n(2)<0){error(c,invalid_value);return finish(0);}
            buffer.resize(std::min(d(2),4097U));
            const auto written=c.native->execute(operation,query,{},buffer);
            if(!written)return finish(0);
            if(arg(3))memory.check(GuestAddress{arg(3)},4,Access::Write);
            if(d(2))memory.write(GuestAddress{arg(4)},std::span(buffer).first(static_cast<std::size_t>(written)));
            if(arg(3))memory.store(GuestAddress{arg(3)},32,written-1);
            return finish(0);
        }
        auto& input=c.input_scratch;
        input.clear();
        unsigned destination=3;
        if(operation==GlOperation::GetUniformIndices || operation==GlOperation::GetActiveUniformsiv){
            const auto count=n(1);
            if(count<0 || d(1)>transfer_limit/4){error(c,invalid_value);return finish(0);}
            buffer.resize(d(1)*sizeof(std::uint32_t));
            if(operation==GlOperation::GetUniformIndices){
                const auto width=win32_gl?4U:8U;
                for(unsigned i=0;i<d(1);++i){
                    const auto pointer=memory.load(GuestAddress{arg(2)+static_cast<std::uint64_t>(i)*width},static_cast<std::uint8_t>(width*8));
                    const auto name=read_ansi(memory,pointer,4096);
                    if(input.size()>transfer_limit-name.size()-1){error(c,out_of_memory);return finish(0);}
                    input.insert(input.end(),name.begin(),name.end());input.push_back(0);
                }
            }else{
                destination=4;
                if(count)read_reusable(memory,arg(2),buffer.size(),input);
            }
        }else if((operation==GlOperation::GetActiveUniformBlockiv && d(2)==0x8a43) ||
                 (operation==GlOperation::GetActiveAtomicCounterBufferiv && d(2)==0x92c6)){
            std::uint32_t members=0;
            const std::array<std::uint64_t,3> count_query{d(0),d(1),d(2)-1};
            if(!c.native->execute(operation,count_query,{},std::span(reinterpret_cast<std::uint8_t*>(&members),sizeof(members))))
                return finish(0);
            buffer.resize(static_cast<std::size_t>(members)*sizeof(members));
        }else buffer.resize(4);
        const std::array<std::uint64_t,3> values{d(0),d(1),operation==GlOperation::GetActiveUniformsiv?d(3):d(2)};
        if(c.native->execute(operation,values,input,buffer) && !buffer.empty())memory.write(GuestAddress{arg(destination)},buffer);
    }catch(const std::bad_alloc&){
        error(c,out_of_memory);
        if(operation==GlOperation::GetUniformBlockIndex)return finish(UINT32_MAX);
    }
    return finish(0);
}
