    if(operation_in({GlOperation::ShaderBinary,GlOperation::SpecializeShader})){
        const auto fail=[&](unsigned status){error(c,status);return finish(0);};
        if(!c.native->programmable())return fail(invalid_operation);
        try{
            if(found->operation==GlOperation::ShaderBinary){
                if(n(0)<0 || n(4)<0)return fail(invalid_value);
                if(d(2)!=gl_shader_binary_format_spir_v)return fail(invalid_enum);
                if(!d(0))return finish(0);
                if(d(0)>gl_max_shader_objects || d(4)<5*sizeof(std::uint32_t) || d(4)%4 || !arg(1) || !arg(3))
                    return fail(invalid_value);
                if(d(4)>gl_max_shader_source_bytes)return fail(out_of_memory);
                const auto handles=static_cast<std::size_t>(d(0))*sizeof(std::uint32_t);
                std::vector<std::uint8_t> payload(handles+d(4));
                memory.read(GuestAddress{arg(1)},std::span(payload).first(handles));
                memory.read(GuestAddress{arg(3)},std::span(payload).subspan(handles));
                c.native->execute(found->operation,std::array<std::uint64_t,1>{d(0)},payload);
            }else{
                std::array<std::uint64_t,3> request{d(0),d(2),1};
                if(!c.native->execute(found->operation,request))return finish(0);
                if(!arg(1) || (d(2) && (!arg(3) || !arg(4))))return fail(invalid_value);
                constexpr auto bytes_per_constant=2*sizeof(std::uint32_t);
                if(d(2)>gl_max_shader_source_bytes/bytes_per_constant)return fail(out_of_memory);
                std::string entry;
                try{entry=read_ansi(memory,arg(1),gl_max_shader_source_bytes);}
                catch(const HostCallFault&){return fail(invalid_value);}
                if(entry.empty())return fail(invalid_value);
                const auto values_bytes=static_cast<std::size_t>(d(2))*sizeof(std::uint32_t);
                std::vector<std::uint8_t> payload(values_bytes*2+entry.size());
                if(values_bytes){
                    memory.read(GuestAddress{arg(3)},std::span(payload).first(values_bytes));
                    memory.read(GuestAddress{arg(4)},std::span(payload).subspan(values_bytes,values_bytes));
                }
                std::memcpy(payload.data()+values_bytes*2,entry.data(),entry.size());
                request[2]=0;
                c.native->execute(found->operation,request,payload);
            }
        }catch(const std::bad_alloc&){
            return fail(out_of_memory);
        }
        return finish(0);
    }
