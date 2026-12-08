std::uint64_t MetalGl::gl_indexed_buffers(GlOperation op,std::span<const std::uint64_t> args,
                                        std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto u=[&](unsigned index){return static_cast<unsigned>(args[index]);};
    const auto first=u(1);
    const auto target=u(0);
    const bool query=op==GlOperation::GetIndexedBufferState;
    const bool storage=query?target>=gl_shader_storage_buffer_binding && target<=gl_shader_storage_buffer_binding+2:
        target==gl_shader_storage_buffer;
    const bool atomic=query?target>=gl_atomic_counter_buffer_binding && target<=gl_atomic_counter_buffer_binding+2:
        target==gl_atomic_counter_buffer;
    const bool feedback=query?(target==gl_feedback_binding || target==gl_feedback_start || target==gl_feedback_size):target==gl_feedback_buffer;
    auto bindings=feedback?std::span<GlIndexedBuffer>(gl_.feedback().buffers):atomic?std::span<GlIndexedBuffer>(gl_.atomic_counter_bindings):
        storage?std::span<GlIndexedBuffer>(gl_.storage_bindings):std::span<GlIndexedBuffer>(gl_.uniform_bindings);
    if(query){
        if(!gl_buffer_indexed_state(target)){error(0x500);return 0;}
        if(first>=bindings.size()){error(0x501);return 0;}
        const auto& binding=bindings[first];
        const auto field=target-(atomic?gl_atomic_counter_buffer_binding:storage?gl_shader_storage_buffer_binding:0x8a28U);
        std::uint64_t value=0;
        if(feedback)value=gl_feedback_binding_value(binding,target);
        else if(binding.buffer){
            if(field==0)value=binding.buffer->name;
            else if(field==1)value=binding.offset;
            else value=binding.size;
        }
        if(output.size()==4)value=std::min<std::uint64_t>(value,INT32_MAX);
        else if(output.size()!=8)return 0;
        std::memcpy(output.data(),&value,output.size());
        return 1;
    }
    if(target!=0x8a11 && !storage && !atomic && !feedback){error(0x500);return 0;}
    if(feedback && gl_.feedback().active){error(0x502);return 0;}
    const bool base=op==GlOperation::BindBufferBase;
    const auto count=base?1U:u(2);
    const bool range=!base && u(3),multi=!base && u(4);
    if(first>=bindings.size() || count>bindings.size()-first){
        if(!multi || first!=bindings.size() || count)error(multi?0x502:0x501);
        return 0;
    }
    if(!base && data.size()<count*sizeof(OpenGlIndexedBufferRequest)){error(0x501);return 0;}
    for(unsigned i=0;i<count;++i){
        OpenGlIndexedBufferRequest request{};
        if(base)request.name=u(2);
        else std::memcpy(&request,data.data()+i*sizeof(request),sizeof(request));
        if(feedback){
            if(gl_set_feedback_buffer(gl_.feedback(),first+i,request,range,multi?0x502U:0U) && !multi)
                gl_.buffer_bindings[target]=request.name;
            continue;
        }
        std::shared_ptr<GlBuffer> object;
        if(request.name){
            const auto found=gl_.buffers.find(request.name);
            if(range && (request.offset<0 || request.size<=0 ||
                         request.offset%(atomic?4U:storage?gl_storage_offset_alignment:gl_uniform_offset_alignment))){
                error(0x501);continue;
            }
            if(found!=gl_.buffers.end() && found->second->created)object=found->second;
            else if(!multi){
                // 單項綁定與相容設定檔的 BindBuffer 共用同一個物件建立流程。
                vertex_buffers_execute(GlOperation::PrepareNamedBuffer,std::array<std::uint64_t,1>{request.name},{},{});
                object=gl_.buffers.at(request.name);
            }else{error(0x502);continue;}
        }
        auto& binding=bindings[first+i];
        const bool limited=object && range;
        binding={std::move(object),limited?static_cast<std::uint64_t>(request.offset):0,
                 limited?static_cast<std::uint64_t>(request.size):0};
        if(!multi)gl_.buffer_bindings[target]=request.name;
    }
    return 1;
}

std::uint64_t MetalGl::gl_uniform_block_query(GlProgram& program,GlOperation op,std::span<const std::uint64_t> args,
                                             std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto u=[&](unsigned index){return static_cast<unsigned>(args[index]);};
    const auto index=u(1);
    const auto names=[](std::string_view query,std::string_view active){
        return !active.empty() && (query==active || (active.ends_with("[0]") && query==active.substr(0,active.size()-3)));
    };
    if(!program.linked){
        error(0x502);
        return op==GlOperation::GetUniformBlockIndex?UINT32_MAX:0;
    }
    if(op==GlOperation::GetUniformBlockIndex){
        const std::string_view name(reinterpret_cast<const char*>(data.data()),data.size());
        for(unsigned i=0;i<program.uniform_blocks.size();++i)
            if(names(name,program.uniform_blocks[i].name))return i;
        return UINT32_MAX;
    }
    const auto write_name=[&](std::string_view name)->std::uint64_t{
        if(output.empty())return 1;
        const auto size=std::min(name.size(),output.size()-1);
        std::memcpy(output.data(),name.data(),size);
        output[size]=0;
        return size+1;
    };
    if(op==GlOperation::GetUniformIndices){
        if(output.size()<index*sizeof(std::uint32_t))return 0;
        for(unsigned i=0;i<index;++i){
            const auto end=std::find(data.begin(),data.end(),std::uint8_t{});
            if(end==data.end())return 0;
            const auto length=static_cast<std::size_t>(end-data.begin());
            const std::string_view name(reinterpret_cast<const char*>(data.data()),length);
            unsigned value=UINT32_MAX;
            for(unsigned j=0;j<program.active_uniforms.size();++j){
                if(names(name,program.active_uniforms[j].name)){value=j;break;}
            }
            std::memcpy(output.data()+i*sizeof(value),&value,sizeof(value));
            data=data.subspan(length+1);
        }
        return 1;
    }
    if(op==GlOperation::GetActiveUniformName){
        if(index>=program.active_uniforms.size()){error(0x501);return 0;}
        return write_name(program.active_uniforms[index].name);
    }
    if(op==GlOperation::GetActiveUniformsiv){
        const auto count=index,pname=u(2);
        if((pname<0x8a37 || pname>0x8a3e) && pname!=0x92da){error(0x500);return 0;}
        if(data.size()<count*sizeof(std::uint32_t) || output.size()<count*sizeof(std::uint32_t))return 0;
        for(unsigned i=0;i<count;++i){
            unsigned uniform=0;
            std::memcpy(&uniform,data.data()+i*sizeof(uniform),sizeof(uniform));
            if(uniform>=program.active_uniforms.size()){error(0x501);return 0;}
            const auto& member=program.active_uniforms[uniform];
            const std::array<unsigned,8> values{member.type,member.count,static_cast<unsigned>(member.name.size()+1),
                static_cast<unsigned>(member.block),static_cast<unsigned>(member.offset),static_cast<unsigned>(member.array_stride),
                static_cast<unsigned>(member.matrix_stride),static_cast<unsigned>(member.row_major)};
            const auto value=pname==0x92da?static_cast<unsigned>(member.atomic_counter_buffer):values[pname-0x8a37];
            std::memcpy(output.data()+i*sizeof(value),&value,sizeof(value));
        }
        return 1;
    }

    if(op==GlOperation::GetActiveAtomicCounterBufferiv){
        if(index>=program.atomic_counter_buffers.size()){error(0x501);return 0;}
        const auto& block=program.atomic_counter_buffers[index];
        unsigned value;
        switch(u(2)){
        case gl_atomic_counter_buffer_binding:value=block.binding;break;
        case 0x92c4:value=block.data_size;break;
        case 0x92c5:value=static_cast<unsigned>(block.uniforms.size());break;
        case 0x92c6:{
            const auto bytes=std::span(block.uniforms).size_bytes();
            if(output.size()<bytes)return 0;
            if(bytes)std::memcpy(output.data(),block.uniforms.data(),bytes);
            return 1;
        }
        case 0x92c7:value=bool(block.stages&GlslActiveVariable::vertex);break;
        case 0x92cb:value=bool(block.stages&GlslActiveVariable::fragment);break;
        case 0x90ed:value=bool(block.stages&GlslActiveVariable::compute);break;
        case 0x92c8:case 0x92c9:case 0x92ca:value=0;break;
        default:error(0x500);return 0;
        }
        if(output.size()<sizeof(value))return 0;
        std::memcpy(output.data(),&value,sizeof(value));
        return 1;
    }
    if(index>=program.uniform_blocks.size()){error(0x501);return 0;}
    auto& block=program.uniform_blocks[index];
    if(op==GlOperation::UniformBlockBinding){
        if(u(2)>=gl_uniform_binding_count){error(0x501);return 0;}
        block.binding=u(2);
        return 1;
    }
    if(op==GlOperation::GetActiveUniformBlockName)return write_name(block.name);
    unsigned value=0;
    switch(u(2)){
    case 0x8a3f:value=block.binding;break;
    case 0x8a40:value=block.data_size;break;
    case 0x8a41:value=static_cast<unsigned>(block.name.size()+1);break;
    case 0x8a42:value=static_cast<unsigned>(block.uniforms.size());break;
    case 0x8a43:{
        const auto count=block.uniforms.size()*sizeof(block.uniforms[0]);
        if(output.size()<count)return 0;
        if(count)std::memcpy(output.data(),block.uniforms.data(),count);
        return 1;
    }
    case 0x8a44:value=(block.stages&GlslActiveVariable::vertex)!=0;break;
    case 0x8a46:value=(block.stages&GlslActiveVariable::fragment)!=0;break;
    case 0x90ec:value=bool(block.stages&GlslActiveVariable::compute);break;
    case 0x8a45:case 0x84f0:case 0x84f1:break;
    default:error(0x500);return 0;
    }
    if(output.size()<sizeof(value))return 0;
    std::memcpy(output.data(),&value,sizeof(value));
    return 1;
}

id<MTLBuffer> MetalGl::gl_uniform_zero_buffer(){
    if(!gl_uniform_zero_){
        auto lease=reserve_gpu_memory(gl_uniform_block_limit);
        auto buffer=[device_ newBufferWithLength:gl_uniform_block_limit options:MTLResourceStorageModeShared];
        if(!buffer)throw std::bad_alloc{};
        std::memset(buffer.contents,0,gl_uniform_block_limit);
        gl_uniform_zero_=buffer;
        gl_uniform_zero_lease_=std::move(lease);
    }
    return gl_uniform_zero_;
}
