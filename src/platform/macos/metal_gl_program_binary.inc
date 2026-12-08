// 版本化的連結快照保存可重新產生 Metal 程式的資料。載入時沿用相同的受信任編譯及快取路徑。
static constexpr std::string_view gl_program_binary_version="applejuice-gl-program-3";

static unsigned gl_program_binary_legacy_stage_count(const GlProgramLinkInputs& program){
    return std::ranges::any_of(program.sources,[](const auto& source){return source.stage==gl_compute_shader;})
        ?gl_shader_stage_count:2;
}

static std::vector<std::uint8_t> gl_encode_program_binary(const GlProgramLinkInputs& program){
    detail::ShaderResourceWriter writer;
    const auto fits=[&](std::size_t size){
        constexpr auto limit=gl_max_program_binary_bytes-CC_SHA256_DIGEST_LENGTH;
        return writer.bytes.size()<=limit && size<=limit-writer.bytes.size();
    };
    writer.text(gl_program_binary_version);
    writer.number((program.spirv?1U:0U)|(program.separable?2U:0U));
    writer.number(static_cast<unsigned>(program.sources.size()));
    for(const auto& source:program.sources){
        if(source.source.size()>gl_max_shader_source_bytes || source.preamble.size()>gl_max_shader_source_bytes ||
           !fits(source.source.size()+source.preamble.size()+12))return {};
        writer.number(source.stage);
        writer.text(source.source);
        writer.text(source.preamble);
    }
    const auto write_map=[&](const auto& bindings,const auto& write_value){
        if(bindings.size()>gl_max_shader_objects || !fits(4))return false;
        writer.number(static_cast<unsigned>(bindings.size()));
        for(const auto& [name,value]:bindings){
            if(name.size()>4096 || !fits(name.size()+16))return false;
            writer.text(name);
            write_value(value);
        }
        return true;
    };
    if(!write_map(program.attributes,[&](auto location){writer.number(location);}) ||
       !write_map(program.fragments,[&](const auto& binding){writer.number(binding.location);writer.number(binding.index);}))return {};
    if(program.spirv)for(const auto& stage:program.uniforms){
        if(!write_map(stage,[&](const auto& uniform){
            const auto flags=(uniform.location?1U:0U)|(uniform.texture_unit?2U:0U);
            writer.number(flags);
            if(uniform.location)writer.number(*uniform.location);
            if(uniform.texture_unit)writer.number(*uniform.texture_unit);
        }))return {};
    }
    if(!fits(8) || program.feedback.names.size()>gl_feedback_varying_limit)return {};
    writer.number(program.feedback.mode);
    writer.number(static_cast<unsigned>(program.feedback.names.size()));
    for(const auto& name:program.feedback.names){
        if(name.size()>gl_feedback_name_limit || !fits(name.size()+4))return {};
        writer.text(name);
    }
    const std::string_view payload(reinterpret_cast<const char*>(writer.bytes.data()),writer.bytes.size());
    const auto digest=metal_library_digest(payload);
    writer.bytes.insert(writer.bytes.end(),digest.begin(),digest.end());
    return std::move(writer.bytes);
}

static GlProgramLinkInputs gl_decode_program_binary(std::span<const std::uint8_t> bytes){
    const auto reject=[](){throw std::invalid_argument("OpenGL 程式二進位的格式或資料不完整");};
    constexpr auto digest_size=CC_SHA256_DIGEST_LENGTH;
    if(bytes.size()<=digest_size || bytes.size()>gl_max_program_binary_bytes)reject();
    const auto payload=bytes.first(bytes.size()-digest_size);
    const auto digest=metal_library_digest({reinterpret_cast<const char*>(payload.data()),payload.size()});
    if(!std::ranges::equal(bytes.last(digest_size),digest))reject();
    detail::ShaderResourceReader reader{payload};
    const auto version=reader.text();
    const bool legacy=version=="applejuice-gl-program-1";
    const bool legacy_uniforms=legacy || version=="applejuice-gl-program-2";
    if(!legacy_uniforms && version!=gl_program_binary_version)reject();
    const auto flags=reader.number();
    if(flags&~3U)reject();
    GlProgramLinkInputs program;
    program.spirv=(flags&1U)!=0;
    program.separable=(flags&2U)!=0;
    const auto count=reader.count();
    if(!count || count>gl_max_shader_objects)reject();
    program.sources.reserve(count);
    for(unsigned i=0;i<count;++i){
        GlslSource source{reader.number(),reader.text(),reader.text()};
        if(!gl_supported_shader_stage(source.stage) ||
           source.source.size()>gl_max_shader_source_bytes || source.preamble.size()>gl_max_shader_source_bytes)reject();
        program.sources.push_back(std::move(source));
    }
    const auto read_map=[&](auto& items,const auto& read_value){
        const auto size=reader.count();
        if(size>gl_max_shader_objects)reject();
        for(unsigned i=0;i<size;++i){
            auto name=reader.text();
            if(name.size()>4096 || name.find('\0')!=std::string::npos)reject();
            if(!items.try_emplace(std::move(name),read_value()).second)reject();
        }
    };
    read_map(program.attributes,[&](){
        const auto location=reader.number();
        if(location>=gl_vertex_slots)reject();
        return location;
    });
    read_map(program.fragments,[&](){
        const GlslFragmentBinding binding{reader.number(),reader.number()};
        if(binding.index>1 || binding.location>=(binding.index?gl_dual_source_draw_buffer_count:gl_draw_buffer_count))reject();
        return binding;
    });
    const auto uniform_stages=legacy_uniforms?gl_program_binary_legacy_stage_count(program):gl_shader_stage_count;
    if(program.spirv)for(auto& uniforms:std::span(program.uniforms).first(uniform_stages)){
        read_map(uniforms,[&](){
            const auto mask=reader.number();
            if(mask&~3U)reject();
            GlSpirvUniform uniform;
            if(mask&1U){
                const auto location=reader.number();
                if(location>=gl_max_uniform_locations)reject();
                uniform.location=location;
            }
            if(mask&2U)uniform.texture_unit=reader.number();
            return uniform;
        });
    }
    if(!legacy){
        program.feedback.mode=reader.number();
        const auto names=reader.count();
        if(names>gl_feedback_varying_limit)reject();
        for(unsigned i=0;i<names;++i){
            auto name=reader.text();
            if(name.size()>gl_feedback_name_limit || name.find('\0')!=std::string::npos)reject();
            program.feedback.names.push_back(std::move(name));
        }
        if(gl_transform_feedback_request_error(program.feedback) || (program.spirv && names))reject();
    }
    if(!reader.bytes.empty())reject();
    return program;
}
