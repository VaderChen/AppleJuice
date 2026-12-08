if(found && found->operation>=GlOperation::GenProgramPipelines && found->operation<=GlOperation::ValidateProgramPipeline){
    if(c.beginning || !c.native->programmable()){error(c,invalid_operation);return finish(0);}
    const auto op=found->operation;
    try{
        if(op==GlOperation::GenProgramPipelines || op==GlOperation::DeleteProgramPipelines){
            if(n(0)<0 || d(0)>transfer_limit/4){error(c,invalid_value);return finish(0);}
            const auto bytes=static_cast<std::size_t>(d(0))*4;
            const std::array<std::uint64_t,2> args{d(0),symbol=="glCreateProgramPipelines"};
            if(op==GlOperation::GenProgramPipelines){
                auto& names=c.output_scratch;
                names.resize(bytes);
                if(c.native->execute(op,args,{},names) && bytes)memory.write(GuestAddress{arg(1)},names);
            }else{
                auto& names=c.input_scratch;
                names.resize(bytes);
                if(bytes)memory.read(GuestAddress{arg(1)},names);
                c.native->execute(op,args,names,{});
            }
        }else if(op==GlOperation::CreateShaderProgram){
            if(!gl_supported_shader_stage(d(0))){error(c,invalid_enum);return finish(0);}
            if(n(1)<0){error(c,invalid_value);return finish(0);}
            if(d(1)>4096){error(c,out_of_memory);return finish(0);}
            const auto pointer_width=memory.execution_mode()==ExecutionMode::X86?4U:8U;
            auto& input=c.input_scratch;
            input.clear();
            for(unsigned i=0;i<d(1);++i){
                const auto address=memory.load(GuestAddress{arg(2)+std::uint64_t{i}*pointer_width},
                    static_cast<std::uint8_t>(pointer_width*8));
                const auto remaining=gl_max_shader_source_bytes-input.size();
                const auto text=read_ansi(memory,address,remaining+1);
                if(text.size()>remaining){error(c,out_of_memory);return finish(0);}
                input.insert(input.end(),text.begin(),text.end());
            }
            return finish(c.native->execute(op,std::array<std::uint64_t,1>{d(0)},input,{}));
        }else if(op==GlOperation::GetProgramPipeline){
            const std::array<std::uint64_t,2> args{d(0),d(1)};
            std::array<std::uint8_t,4> value{};
            if(c.native->execute(op,args,{},value))memory.write(GuestAddress{arg(2)},value);
        }else if(op==GlOperation::GetProgramPipelineLog){
            if(n(1)<0){error(c,invalid_value);return finish(0);}
            const auto capacity=std::min<std::size_t>(d(1),gl_max_shader_source_bytes+1);
            const std::array<std::uint64_t,1> args{d(0)};
            auto& output=c.output_scratch;
            output.resize(capacity);
            const auto size=c.native->execute(op,args,{},output);
            if(!size)return finish(0);
            const auto length=static_cast<unsigned>(size-1);
            if(capacity)memory.write(GuestAddress{arg(3)},std::span(output).first(length+1));
            if(arg(2))memory.store(GuestAddress{arg(2)},32,length);
        }else{
            const std::array<std::uint64_t,3> args{d(0),found->arguments>1?d(1):0U,found->arguments>2?d(2):0U};
            return finish(c.native->execute(op,args));
        }
    }catch(const std::bad_alloc&){error(c,out_of_memory);}
    return finish(0);
}
