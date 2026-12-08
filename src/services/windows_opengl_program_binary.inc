    if(operation_in({GlOperation::GetProgramBinary,GlOperation::ProgramBinary})){
        const auto fail=[&](unsigned status){error(c,status);return finish(0);};
        if(!c.native->programmable())return fail(invalid_operation);
        try{
            if(found->operation==GlOperation::ProgramBinary){
                if(n(3)<0)return fail(invalid_value);
                if(d(1)!=gl_program_binary_format)return fail(invalid_enum);
                if(static_cast<std::uint64_t>(d(3))>gl_max_program_binary_bytes)return fail(out_of_memory);
                const std::array<std::uint64_t,2> probe{d(0),1};
                if(!c.native->execute(found->operation,probe))return finish(0);
                if(d(3) && !arg(2))return fail(invalid_value);
                const auto input=read_bytes(memory,arg(2),d(3));
                c.native->execute(found->operation,std::array<std::uint64_t,2>{d(0),0},input);
            }else{
                if(n(1)<0)return fail(invalid_value);
                const std::array<std::uint64_t,2> request{d(0),d(1)};
                const auto length=c.native->execute(found->operation,request);
                if(length==gl_program_binary_short_buffer){
                    if(service.symbol.ends_with("OES") && arg(2))memory.store(GuestAddress{arg(2)},32,0);
                    return finish(0);
                }
                if(!length)return finish(0);
                if(!arg(3) || !arg(4))return fail(invalid_value);
                if(arg(2))memory.check(GuestAddress{arg(2)},4,Access::Write);
                memory.check(GuestAddress{arg(3)},4,Access::Write);
                memory.check(GuestAddress{arg(4)},length,Access::Write);
                std::vector<std::uint8_t> binary(static_cast<std::size_t>(length));
                if(c.native->execute(found->operation,request,{},binary)!=length)return finish(0);
                memory.write(GuestAddress{arg(4)},binary);
                memory.store(GuestAddress{arg(3)},32,gl_program_binary_format);
                if(arg(2))memory.store(GuestAddress{arg(2)},32,length);
            }
        }catch(const std::bad_alloc&){
            return fail(out_of_memory);
        }
        return finish(0);
    }
