    if(operation_in({GlOperation::GetProgramInterfaceiv,GlOperation::GetProgramResourceIndex,
        GlOperation::GetProgramResourceName,GlOperation::GetProgramResourceiv,GlOperation::GetProgramResourceLocation,
        GlOperation::GetProgramResourceLocationIndex})){
        const auto op=found->operation;
        const bool scalar=op==GlOperation::GetProgramResourceIndex || op==GlOperation::GetProgramResourceLocation ||
                          op==GlOperation::GetProgramResourceLocationIndex;
        const auto fail=[&](unsigned status){error(c,status);return finish(scalar?UINT32_MAX:0);};
        if(!c.native->programmable())return fail(invalid_operation);
        try{
            if(scalar){
                if(!arg(2))return fail(invalid_value);
                const auto name=read_ansi(memory,arg(2),gl_max_shader_source_bytes);
                return finish(c.native->execute(op,std::array<std::uint64_t,2>{d(0),d(1)},
                    {reinterpret_cast<const std::uint8_t*>(name.data()),name.size()}));
            }
            if(op==GlOperation::GetProgramInterfaceiv){
                std::array<std::uint8_t,sizeof(std::uint32_t)> value{};
                if(c.native->execute(op,std::array<std::uint64_t,3>{d(0),d(1),d(2)},{},value)){
                    if(!arg(3))return fail(invalid_value);
                    memory.write(GuestAddress{arg(3)},value);
                }
                return finish(0);
            }
            const bool name_query=op==GlOperation::GetProgramResourceName;
            const auto capacity_arg=name_query?3U:5U;
            if(n(capacity_arg)<0)return fail(invalid_value);
            std::vector<std::uint8_t> properties;
            if(!name_query){
                if(n(3)<=0 || !arg(4))return fail(invalid_value);
                if(d(3)>transfer_limit/sizeof(std::uint32_t))return fail(out_of_memory);
                properties=read_bytes(memory,arg(4),std::size_t{d(3)}*sizeof(std::uint32_t));
            }
            const std::array<std::uint64_t,4> request{d(0),d(1),d(2),d(capacity_arg)};
            const auto result=c.native->execute(op,request,properties);
            if(!result)return finish(0);
            const auto bytes=static_cast<std::size_t>(result-1);
            const auto size_pointer=arg(capacity_arg+1),output_pointer=arg(capacity_arg+2);
            if(size_pointer)memory.check(GuestAddress{size_pointer},sizeof(std::uint32_t),Access::Write);
            if(bytes){
                if(!output_pointer)return fail(invalid_value);
                if(bytes>transfer_limit)return fail(out_of_memory);
                memory.check(GuestAddress{output_pointer},bytes,Access::Write);
                std::vector<std::uint8_t> output(bytes);
                if(c.native->execute(op,request,properties,output)!=result)return finish(0);
                memory.write(GuestAddress{output_pointer},output);
            }
            if(size_pointer)memory.store(GuestAddress{size_pointer},32,
                name_query?(bytes?bytes-1:0):bytes/sizeof(std::int32_t));
        }catch(const std::bad_alloc&){
            return fail(out_of_memory);
        }
        return finish(0);
    }
