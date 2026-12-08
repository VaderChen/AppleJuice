std::optional<unsigned> MetalGl::gl_vertex_format_error(unsigned size,unsigned type,bool normalized,
                                                        unsigned relative,unsigned mode)const{
    const bool bgra=size==0x80e1 && mode==gl_vertex_float;
    if(!bgra && (size<1 || size>4))return 0x501;
    const bool integral=type>=0x1400 && type<=0x1405;
    const bool packed=type==0x8368 || type==0x8d9f;
    const bool fp10=type==0x8c3b;
    const bool floating=type==0x1406 || type==0x140a || type==0x140b || type==0x140c;
    const bool valid=mode==gl_vertex_long?type==0x140a:mode==gl_vertex_integer?integral:integral||floating||packed||fp10;
    if(!valid)return 0x500;
    if((bgra && (!normalized || (type!=0x1401 && !packed))) || (packed && size!=4 && !bgra) ||
       (fp10 && size!=3))return 0x502;
    if(relative>gl_max_vertex_relative_offset)return 0x501;
    return std::nullopt;
}

bool MetalGl::gl_vertex_pointer(GlVertexArray& vao,unsigned index,unsigned size,unsigned type,bool normalized,
                                 unsigned stride,std::uint64_t pointer,unsigned mode,std::shared_ptr<GlBuffer> buffer,
                                 bool client_allowed){
    if(index>=gl_vertex_slots || stride>INT32_MAX){error(0x501);return false;}
    if(const auto bad=gl_vertex_format_error(size,type,normalized,0,mode)){error(*bad);return false;}
    if(!buffer && pointer && !client_allowed){error(0x502);return false;}
    auto& attr=vao.attributes[index];
    auto& binding=vao.bindings[index];
    attr={size,type,index,0,stride,pointer,attr.enabled,normalized,mode==gl_vertex_integer,mode==gl_vertex_long,true};
    binding.client=!buffer && client_allowed;
    binding.client_data.reset();
    binding.buffer=std::move(buffer);
    binding.offset=pointer;
    binding.stride=stride?stride:gl_vertex_element_width(attr);
    return true;
}

std::uint64_t MetalGl::gl_vertex_array_control(std::span<const std::uint64_t> args,
                                               std::span<const std::uint8_t> data){
    const auto u=[&](unsigned slot){return static_cast<unsigned>(args[slot]);};
    const auto action=u(0),selector=u(1),name=selector?u(2):gl_.vertex_array,index=u(3);
    const auto found=gl_.vertex_arrays.find(name);
    if(found==gl_.vertex_arrays.end() || (name && !found->second.created)){error(0x502);return 0;}
    auto& vao=found->second;
    const auto named_buffer=[&](unsigned buffer,bool create)->std::shared_ptr<GlBuffer>{
        if(!buffer)return {};
        const auto entry=gl_.buffers.find(buffer);
        if(entry!=gl_.buffers.end() && entry->second->created)return entry->second;
        if(create && vertex_buffers_execute(GlOperation::PrepareNamedBuffer,std::array<std::uint64_t,1>{buffer}, {}, {}).value_or(0))
            return gl_.buffers.at(buffer);
        error(0x502);
        return {};
    };
    if(action==gl_vao_element){
        auto buffer=named_buffer(index,false);
        if(index && !buffer)return 0;
        vao.elements=std::move(buffer);
        return 1;
    }
    if(action==gl_vao_buffers){
        const auto count=u(4);
        if(index>gl_vertex_slots || count>gl_vertex_slots-index){error(0x502);return 0;}
        if(data.size()<count*sizeof(OpenGlVertexBindingRequest)){error(0x501);return 0;}
        for(unsigned i=0;i<count;++i){
            OpenGlVertexBindingRequest request{};
            std::memcpy(&request,data.data()+i*sizeof(request),sizeof(request));
            if(request.offset>INT64_MAX || request.stride>gl_max_vertex_stride){error(0x501);continue;}
            auto buffer=named_buffer(request.buffer,false);
            if(request.buffer && !buffer)continue;
            auto& binding=vao.bindings[index+i];
            binding={std::move(buffer),{},request.offset,request.stride,binding.divisor,false};
        }
        return 1;
    }
    if(index>=gl_vertex_slots){error(0x501);return 0;}
    auto& attr=vao.attributes[index];
    switch(action){
    case gl_vao_buffer:{
        if(args[5]>INT64_MAX || u(6)>gl_max_vertex_stride){error(0x501);return 0;}
        auto buffer=named_buffer(u(4),true);
        if(u(4) && !buffer)return 0;
        auto& binding=vao.bindings[index];
        binding={std::move(buffer),{},args[5],u(6),binding.divisor,false};
        break;
    }
    case gl_vao_format:{
        const auto mode=u(8);
        if(const auto bad=gl_vertex_format_error(u(4),u(5),u(6)!=0,u(7),mode)){error(*bad);return 0;}
        attr.size=u(4);attr.type=u(5);attr.normalized=u(6)!=0;attr.relative=u(7);
        attr.integer=mode==gl_vertex_integer;attr.wide=mode==gl_vertex_long;attr.legacy_normalization=false;
        break;
    }
    case gl_vao_binding:
        if(u(4)>=gl_vertex_slots){error(0x501);return 0;}
        attr.binding=u(4);
        break;
    case gl_vao_divisor:
        if(u(5))attr.binding=index; // EXT 的逐屬性入口須先恢復同索引綁定。
        vao.bindings[index].divisor=u(4);
        break;
    case gl_vao_enable:attr.enabled=u(4)!=0;break;
    case gl_vao_pointer:{
        unsigned reference=0;
        if(data.size()!=sizeof(reference)){error(0x501);return 0;}
        std::memcpy(&reference,data.data(),sizeof(reference));
        if(selector==2 && args[8]>INT64_MAX){error(0x501);return 0;}
        auto buffer=named_buffer(reference,false);
        if(reference && !buffer)return 0;
        return gl_vertex_pointer(vao,index,u(4),u(5),u(6)!=0,u(7),args[8],u(9),std::move(buffer),!name);
    }
    default:error(0x500);return 0;
    }
    return 1;
}

std::uint64_t MetalGl::gl_vertex_array_state(std::span<const std::uint64_t> args,
                                             std::span<std::uint8_t> output){
    const auto u=[&](unsigned slot){return static_cast<unsigned>(args[slot]);};
    const auto selector=u(0),name=selector?u(1):gl_.vertex_array,index=u(2),pname=u(3),width=u(4);
    const auto found=gl_.vertex_arrays.find(name);
    if(found==gl_.vertex_arrays.end() || (name && !found->second.created)){error(0x502);return 0;}
    const auto& vao=found->second;
    std::uint64_t value=0;
    if(args.size()>6 && u(6) && pname==0x8895){
        value=vao.elements?vao.elements->name:0;
    }else{
        if(index>=gl_vertex_slots){error(0x501);return 0;}
        const auto& binding=vao.bindings[index];
        const bool pointer=args.size()>5 && u(5);
        if(pointer){
            if(pname!=0x8645){error(0x500);return 0;}
            value=vao.attributes[index].legacy_pointer;
        }else if(selector==1 && ((width==8)!=(pname==0x82d7))){
            error(0x500);return 0;
        }else if(gl_vertex_indexed_state(pname)){
            switch(pname){
            case 0x82d6:value=binding.divisor;break;
            case 0x82d7:value=binding.offset;break;
            case 0x82d8:value=binding.stride;break;
            case 0x8f4f:value=binding.buffer?binding.buffer->name:0;break;
            }
        }else if(selector && pname!=0x8645 && (selector==2 || pname!=0x82d4)){
            const auto attribute=gl_vertex_attribute_state(vao,index,pname);
            if(!attribute){error(0x500);return 0;}
            value=*attribute;
        }else{error(0x500);return 0;}
    }
    if((width!=4 && width!=8) || output.size()<width)return 0;
    if(width==4 && pname==0x82d7)value=std::min<std::uint64_t>(value,INT32_MAX);
    std::memcpy(output.data(),&value,width);
    return 1;
}
