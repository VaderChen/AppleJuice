const GlSamplerParameters& MetalGl::gl_sampling_state(const Texture& texture,unsigned unit)const{
    const auto& sampler=gl_.sampler_units[unit];
    if(sampler)return *sampler;
    return texture;
}

unsigned MetalGl::gl_bound_sampler(unsigned unit)const{
    const auto& sampler=gl_.sampler_units[unit];
    return sampler?sampler->name:0U;
}

std::uint64_t MetalGl::gl_sampler_objects(GlOperation op,std::span<const std::uint64_t> args,
    std::span<const std::uint8_t> input,std::span<std::uint8_t> output){
    const auto first=static_cast<unsigned>(args[0]);
    if(op==GlOperation::IsSampler)return gl_.samplers.contains(first);
    const auto bind=[&](unsigned unit,unsigned name){
        auto& binding=gl_.sampler_units[unit];
        if(!name){
            binding.reset();
            return;
        }
        const auto found=gl_.samplers.find(name);
        if(found==gl_.samplers.end()){error(0x502);return;}
        binding=found->second;
    };
    if(op==GlOperation::BindSampler){
        if(first>=gl_texture_unit_count)error(0x501);
        else bind(first,static_cast<unsigned>(args[1]));
        return 0;
    }

    const bool batch=op==GlOperation::BindSamplers;
    const auto count=batch?static_cast<unsigned>(args[1]):first;
    if(count>INT32_MAX){error(0x501);return 0;}
    if(batch && (first>gl_texture_unit_count || count>gl_texture_unit_count-first)){
        error(0x502);
        return 0;
    }
    const auto bytes=std::size_t{count}*sizeof(std::uint32_t);
    if(op==GlOperation::GenSamplers){
        if(count>gl_sampler_object_limit-gl_.samplers.size())throw std::bad_alloc{};
        if(output.size()<bytes)throw std::invalid_argument("sampler names output");
        std::vector<std::uint32_t> names;
        names.reserve(count);
        try{
            for(unsigned i=0;i<count;++i){
                while(!gl_.next_sampler || gl_.samplers.contains(gl_.next_sampler))++gl_.next_sampler;
                const auto name=gl_.next_sampler++;
                gl_.samplers.emplace(name,std::make_shared<GlSampler>(name));
                names.push_back(name);
            }
        }catch(...){
            for(const auto name:names)gl_.samplers.erase(name);
            throw;
        }
        if(bytes)std::memcpy(output.data(),names.data(),bytes);
        return count;
    }

    if((!batch || !input.empty()) && input.size()<bytes)throw std::invalid_argument("sampler names input");
    for(unsigned i=0;i<count;++i){
        std::uint32_t name=0;
        if(!input.empty())std::memcpy(&name,input.data()+i*sizeof(name),sizeof(name));
        if(batch){
            bind(first+i,name);
        }else if(const auto found=gl_.samplers.find(name);found!=gl_.samplers.end()){
            // 其他共用 context 的既有綁定保留物件。目前 context 的所有綁定解除。
            for(auto& binding:gl_.sampler_units)if(binding==found->second)binding.reset();
            gl_.samplers.erase(found);
        }
    }
    return 0;
}
