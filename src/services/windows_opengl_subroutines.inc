if(operation_in({GlOperation::GetSubroutineUniformLocation,GlOperation::GetSubroutineIndex,
                 GlOperation::GetActiveSubroutineUniformiv,GlOperation::GetActiveSubroutineUniformName,
                 GlOperation::GetActiveSubroutineName,GlOperation::UniformSubroutinesuiv,
                 GlOperation::GetUniformSubroutineuiv,GlOperation::GetProgramStageiv})){
    const auto op=found->operation;
    const bool name_lookup=op==GlOperation::GetSubroutineUniformLocation || op==GlOperation::GetSubroutineIndex;
    if(c.beginning || !c.native->programmable()){
        error(c,invalid_operation);
        return finish(name_lookup?UINT32_MAX:0);
    }
    try{
        std::array<std::uint64_t,4> request{d(0),d(1)};
        if(name_lookup){
            const auto name=read_ansi(memory,arg(2),4096);
            return finish(c.native->execute(op,request,{reinterpret_cast<const std::uint8_t*>(name.data()),name.size()}));
        }
        auto& output=c.output_scratch;
        if(op==GlOperation::UniformSubroutinesuiv){
            if(n(1)<0 || d(1)>gl_subroutine_location_limit){error(c,invalid_value);return finish(0);}
            auto& input=c.input_scratch;
            input.clear();
            if(d(1))read_reusable(memory,arg(2),d(1)*sizeof(std::uint32_t),input);
            c.native->execute(op,request,input);
            return finish(0);
        }
        request[2]=d(2);
        if(op==GlOperation::GetActiveSubroutineUniformName || op==GlOperation::GetActiveSubroutineName){
            if(n(3)<0){error(c,invalid_value);return finish(0);}
            output.resize(std::min(d(3),4097U));
            const auto result=c.native->execute(op,request,{},output);
            if(!result)return finish(0);
            if(arg(4))memory.check(GuestAddress{arg(4)},4,Access::Write);
            if(!output.empty())memory.write(GuestAddress{arg(5)},std::span(output).first(static_cast<std::size_t>(result)));
            if(arg(4))memory.store(GuestAddress{arg(4)},32,result-1);
            return finish(0);
        }
        unsigned destination=3;
        unsigned count=1;
        if(op==GlOperation::GetUniformSubroutineuiv)destination=2;
        if(op==GlOperation::GetActiveSubroutineUniformiv){
            destination=4;
            request[3]=d(3);
            if(request[3]==0x8e4b){
                request[3]=0x8e4a;
                if(!c.native->execute(op,request,{},std::span(reinterpret_cast<std::uint8_t*>(&count),sizeof(count))))
                    return finish(0);
                if(count>gl_subroutine_function_limit){error(c,invalid_operation);return finish(0);}
                request[3]=0x8e4b;
            }
        }
        output.resize(count*sizeof(std::uint32_t));
        if(c.native->execute(op,request,{},output) && !output.empty())memory.write(GuestAddress{arg(destination)},output);
    }catch(const std::bad_alloc&){
        error(c,out_of_memory);
        return finish(name_lookup?UINT32_MAX:0);
    }
    return finish(0);
}
