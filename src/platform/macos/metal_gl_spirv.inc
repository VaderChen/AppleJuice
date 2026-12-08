    case GlOperation::ShaderBinary:{
        const auto count=static_cast<std::size_t>(u(0));
        const auto handles_bytes=count*sizeof(std::uint32_t);
        if(count>gl_max_shader_objects || data.size()<handles_bytes){error(0x501);return 0;}
        const auto module=data.subspan(handles_bytes);
        if(!count)return 0;
        if(module.size()%4 || module.size()>gl_max_shader_source_bytes){error(0x501);return 0;}
        std::vector<std::shared_ptr<GlShader>> targets;
        targets.reserve(count);
        for(std::size_t i=0;i<count;++i){
            std::uint32_t name;
            std::memcpy(&name,data.data()+i*sizeof(name),sizeof(name));
            const auto found=gl_.shaders.find(name);
            if(found==gl_.shaders.end()){error(gl_.programs.contains(name)?0x502:0x501);return 0;}
            targets.push_back(found->second);
        }
        auto words=std::make_shared<std::vector<std::uint32_t>>(module.size()/sizeof(std::uint32_t));
        if(!module.empty())std::memcpy(words->data(),module.data(),module.size());
        if(!validate_gl_spirv_module(*words)){error(0x501);return 0;}
        for(auto& target:targets){
            target->spirv=words;
            target->spirv_uniforms.clear();
            target->source.source.clear();
            target->log.clear();
            target->compiled=false;
            target->source_set=false;
        }
        return 0;
    }
    case GlOperation::SpecializeShader:{
        const auto target=shader();
        if(!target)return 0;
        if(!target->spirv || target->compiled){error(0x502);return 0;}
        if(u(2))return 1; // 探查 shader 狀態，先於讀取客體指標。
        const auto count=static_cast<std::size_t>(u(1));
        const auto values_bytes=count*sizeof(std::uint32_t);
        if(values_bytes>data.size()/2 || values_bytes*2==data.size()){error(0x501);return 0;}
        std::vector<std::uint32_t> constants(count*2);
        if(count)std::memcpy(constants.data(),data.data(),values_bytes*2);
        const auto name=data.subspan(values_bytes*2);
        const std::string_view entry(reinterpret_cast<const char*>(name.data()),name.size());
        const auto begin=std::chrono::steady_clock::now();
        const auto words=std::span(constants);
        auto result=specialize_gl_spirv(*target->spirv,target->source.stage,entry,words.first(count),words.subspan(count));
        if(result.error){error(result.error);return 0;}
        target->source=std::move(result.source);
        target->spirv_uniforms=std::move(result.uniforms);
        target->log=std::move(result.log);
        target->compiled=result.compiled;
        ++gl_.compiles;
        gl_.compile_ns+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
        return 0;
    }
