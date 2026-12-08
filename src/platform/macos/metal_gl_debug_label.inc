std::uint64_t MetalGl::gl_debug_label(std::span<const std::uint64_t> args,
    std::span<const std::uint8_t> input,std::span<std::uint8_t> output){
    const auto object=args[1];
    const auto name=static_cast<unsigned>(object);
    GlObjectLabel* label=nullptr;
    const auto shared_label=[&](auto& table){
        const auto it=table.find(name);
        return it!=table.end() && it->second?&it->second->label:nullptr;
    };
    if(args[3]){
        const auto it=gl_syncs_.find(object);
        if(it!=gl_syncs_.end())label=&it->second->label;
    }else switch(args[0]){
    case 0x82e0: // BUFFER
        if(const auto obj=buffer_object(name);obj && obj->created)label=shared_label(gl_.buffers);
        break;
    case 0x82e1:label=shared_label(gl_.shaders);break;
    case 0x82e2:label=shared_label(gl_.programs);break;
    case 0x82e3:label=shared_label(gl_queries_);break;
    case 0x82e4: // PROGRAM_PIPELINE
        if(const auto it=gl_.pipelines.find(name);it!=gl_.pipelines.end() && it->second.created)label=&it->second.label;
        break;
    case 0x8e22:break; // TRANSFORM_FEEDBACK
    case 0x82e6:label=shared_label(gl_.samplers);break;
    case 0x82e7: // DISPLAY_LIST
        if(const auto it=lists_.find(name);name && it!=lists_.end())label=&it->second.label;
        break;
    case 0x8074: // VERTEX_ARRAY
        if(const auto it=gl_.vertex_arrays.find(name);name && it!=gl_.vertex_arrays.end() && it->second.created)label=&it->second.label;
        break;
    case 0x1702: // TEXTURE
        if(const auto it=textures_.find(name);name && name!=texture_1d_default && it!=textures_.end() && it->second.created)
            label=&it->second.label;
        break;
    case 0x8d40: // FRAMEBUFFER
        if(const auto it=gl_.framebuffers.find(name);it!=gl_.framebuffers.end() && it->second && it->second->bound)
            label=&it->second->label;
        break;
    case 0x8d41:label=shared_label(gl_.renderbuffers);break;
    default:error(0x500);return 0;
    }
    if(!label){error((args[2]&2U)?0x502:0x501);return 0;}
    if(args[2]&1U){
        if(input.empty())label->reset();
        else *label=std::make_shared<const std::string>(reinterpret_cast<const char*>(input.data()),input.size());
        return 1;
    }
    const auto length=*label?(*label)->size():0;
    if(!output.empty()){
        const auto copied=std::min(length,output.size()-1);
        if(copied)std::memcpy(output.data(),(*label)->data(),copied);
        output[copied]=0;
    }
    return length+1;
}
