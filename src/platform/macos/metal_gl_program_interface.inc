static std::string_view gl_resource_base_name(std::string_view name){
    if(name.ends_with("[0]"))name.remove_suffix(3);
    return name;
}

static std::optional<unsigned> gl_resource_element(std::string_view query,std::string_view base,unsigned count){
    if(query==base)return 0;
    if(!count || !query.starts_with(base))return {};
    auto suffix=query.substr(base.size());
    if(suffix.size()<3 || suffix.front()!='[' || suffix.back()!=']')return {};
    suffix.remove_prefix(1);suffix.remove_suffix(1);
    if(suffix.size()>1 && suffix.front()=='0')return {};
    unsigned element=0;
    const auto end=suffix.data()+suffix.size();
    const auto parsed=std::from_chars(suffix.data(),end,element);
    if(parsed.ec==std::errc{} && parsed.ptr==end && element<count)return element;
    return {};
}

static bool gl_resource_scalar_query(GlOperation op){
    return op==GlOperation::GetProgramResourceIndex || op==GlOperation::GetProgramResourceLocation ||
           op==GlOperation::GetProgramResourceLocationIndex;
}

enum GlProgramInterface : unsigned {
    gl_interface_uniform=1U<<0,gl_interface_uniform_block=1U<<1,
    gl_interface_input=1U<<2,gl_interface_output=1U<<3,
    gl_interface_buffer_variable=1U<<4,gl_interface_storage_block=1U<<5,
    gl_interface_atomic_buffer=1U<<6,gl_interface_subroutine=1U<<7,
    gl_interface_subroutine_uniform=1U<<8,gl_interface_xfb_varying=1U<<9,gl_interface_xfb_buffer=1U<<10,
};
static unsigned gl_program_interface_kind(unsigned token){
    if(token>=0x92e1 && token<=0x92e6)return 1U<<(token-0x92e1);
    if(token>=0x92e8 && token<=0x92ed)return gl_interface_subroutine;
    if(token>=0x92ee && token<=0x92f3)return gl_interface_subroutine_uniform;
    switch(token){
    case 0x92c0:return gl_interface_atomic_buffer;
    case 0x92f4:return gl_interface_xfb_varying;
    case 0x8c8e:return gl_interface_xfb_buffer;
    default:return 0;
    }
}

static constexpr unsigned gl_interface_io=gl_interface_input|gl_interface_output;
static constexpr unsigned gl_interface_members=gl_interface_uniform|gl_interface_buffer_variable;
static constexpr unsigned gl_interface_blocks=gl_interface_uniform_block|gl_interface_storage_block|gl_interface_atomic_buffer;
static constexpr unsigned gl_interface_buffered=gl_interface_blocks|gl_interface_xfb_buffer;
static constexpr unsigned gl_interface_located=gl_interface_uniform|gl_interface_io|gl_interface_subroutine_uniform;
static constexpr unsigned gl_interface_unnamed=gl_interface_atomic_buffer|gl_interface_xfb_buffer;
static constexpr unsigned gl_interface_typed=gl_interface_members|gl_interface_io|gl_interface_xfb_varying;

static unsigned gl_resource_property_interfaces(unsigned property){
    switch(property){
    case 0x92f9:return ~gl_interface_unnamed; // NAME_LENGTH
    case 0x92fa:return gl_interface_typed; // TYPE
    case 0x92fb:return gl_interface_typed|gl_interface_subroutine_uniform; // ARRAY_SIZE
    case 0x92fc:return gl_interface_members|gl_interface_xfb_varying; // OFFSET
    case 0x92fd:case 0x92fe:case 0x92ff:case 0x9300:return gl_interface_members;
    case 0x9301:return gl_interface_uniform; // ATOMIC_COUNTER_BUFFER_INDEX
    case 0x9302:case 0x9304:case 0x9305:return gl_interface_buffered;
    case 0x9303:return gl_interface_blocks; // BUFFER_DATA_SIZE
    case 0x9306:case 0x9307:case 0x9308:case 0x9309:case 0x930a:case 0x930b:
        return gl_interface_members|gl_interface_io|gl_interface_blocks;
    case 0x930c:case 0x930d:return gl_interface_buffer_variable;
    case 0x930e:return gl_interface_located; // LOCATION
    case 0x930f:return gl_interface_output; // LOCATION_INDEX
    case 0x92e7:case 0x934a:return gl_interface_io; // IS_PER_PATCH、LOCATION_COMPONENT
    case 0x934b:return gl_interface_xfb_varying;
    case 0x934c:return gl_interface_xfb_buffer;
    case 0x8e4a:case 0x8e4b:return gl_interface_subroutine_uniform;
    default:return 0;
    }
}

struct GlProgramResourceView {
    std::string_view name;
    const GlslActiveVariable* uniform{};
    const GlslUniformBlock* block{};
    const GlslProgramVariable* endpoint{};
    std::int32_t location{-1};
    const GlslBufferVariable* buffer_variable{};
    const GlslFeedbackVarying* feedback{};
    std::int32_t feedback_buffer{-1};
    GlSubroutineResource subroutine{};

    std::int32_t property(unsigned token)const{
        const auto stages=uniform?uniform->stages:block?block->stages:endpoint?endpoint->stages:0;
        switch(token){
        case 0x92f9:return static_cast<std::int32_t>((subroutine.uniform?subroutine.name().size():name.size())+1);
        case 0x92fa:return static_cast<std::int32_t>(feedback?feedback->type:uniform?uniform->type:endpoint->type);
        case 0x92fb:return static_cast<std::int32_t>(subroutine.uniform?subroutine.array_size():feedback?feedback->count:uniform?uniform->count:endpoint->count);
        case 0x92fc:return feedback?(feedback->type?static_cast<std::int32_t>(feedback->offset):-1):uniform->offset;
        case 0x92fd:return uniform->block;
        case 0x92fe:return uniform->array_stride;
        case 0x92ff:return uniform->matrix_stride;
        case 0x9300:return uniform->row_major;
        case 0x9301:return uniform->atomic_counter_buffer;
        case 0x9302:return static_cast<std::int32_t>(block->binding);
        case 0x9303:return static_cast<std::int32_t>(block->data_size);
        case 0x9304:return static_cast<std::int32_t>(block->uniforms.size());
        case 0x9306:return bool(stages&GlslActiveVariable::vertex);
        case 0x9307:return bool(stages&GlslActiveVariable::tess_control);
        case 0x9308:return bool(stages&GlslActiveVariable::tess_evaluation);
        case 0x930a:return bool(stages&GlslActiveVariable::fragment);
        case 0x930b:return bool(stages&GlslActiveVariable::compute);
        case 0x930c:return buffer_variable->top_level_array_size;
        case 0x930d:return buffer_variable->top_level_array_stride;
        case 0x930e:return location;
        case 0x930f:return endpoint->color_index;
        case 0x934a:return std::max(0,endpoint->component);
        case 0x934b:return feedback_buffer;
        case 0x934c:return static_cast<std::int32_t>(block->data_size);
        case 0x8e4a:return static_cast<std::int32_t>(subroutine.uniform->compatible.size());
        default:return 0; // 其餘著色器階段與 per-patch 屬性未使用。
        }
    }
};

std::uint64_t MetalGl::gl_program_interface(const GlProgram& program,GlOperation op,
    std::span<const std::uint64_t> args,std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto fail=[&](unsigned value)->std::uint64_t{error(value);return gl_resource_scalar_query(op)?UINT32_MAX:0;};
    const auto token=static_cast<unsigned>(args[1]);
    const auto kind=gl_program_interface_kind(token);
    if(!kind)return fail(0x500);
    const bool location=op==GlOperation::GetProgramResourceLocation;
    const bool location_index=op==GlOperation::GetProgramResourceLocationIndex;
    if((location && !(kind&gl_interface_located)) || (location_index && kind!=gl_interface_output) ||
       ((op==GlOperation::GetProgramResourceIndex || op==GlOperation::GetProgramResourceName) && (kind&gl_interface_unnamed)))
        return fail(0x500);
    if((location || location_index) && !program.linked)return fail(0x502);

    const auto& endpoints=kind==gl_interface_input?program.program_inputs:program.program_outputs;
    std::array<GlslUniformBlock,gl_feedback_buffer_count> feedback_buffers;
    std::array<unsigned,gl_feedback_buffer_count> active_feedback_buffers{};
    unsigned feedback_buffer_count=0;
    if(program.linked && (kind&(gl_interface_xfb_varying|gl_interface_xfb_buffer))){
        for(unsigned i=0;i<program.feedback.varyings.size();++i){
            const auto& varying=program.feedback.varyings[i];
            if(varying.type)feedback_buffers[varying.binding].uniforms.push_back(i);
        }
        for(unsigned i=0;i<feedback_buffers.size();++i){
            auto& buffer=feedback_buffers[i];
            if(buffer.uniforms.empty())continue;
            buffer.binding=i;
            buffer.data_size=program.feedback.strides[i];
            active_feedback_buffers[feedback_buffer_count++]=i;
        }
    }
    std::size_t count=0;
    const GlslSubroutineLayout* subroutines=nullptr;
    if(program.linked){
        if(kind==gl_interface_uniform)count=program.active_uniforms.size();
        if(kind==gl_interface_uniform_block)count=program.uniform_blocks.size();
        if(kind==gl_interface_storage_block)count=program.storage_blocks.size();
        if(kind==gl_interface_atomic_buffer)count=program.atomic_counter_buffers.size();
        if(kind==gl_interface_buffer_variable)count=program.buffer_variables.size();
        if(kind==gl_interface_xfb_varying)count=program.feedback.varyings.size();
        if(kind==gl_interface_xfb_buffer)count=feedback_buffer_count;
        if(kind&gl_interface_io)count=endpoints.size();
        if(kind&(gl_interface_subroutine|gl_interface_subroutine_uniform)){
            const auto first=kind==gl_interface_subroutine?0x92e8U:0x92eeU;
            subroutines=&gl_subroutine_layout(program,gl_subroutine_shader_stages[token-first]);
            count=kind==gl_interface_subroutine?subroutines->functions.size():gl_subroutine_resource_count(*subroutines);
        }
    }
    const auto resource=[&](std::size_t index)->GlProgramResourceView{
        if(kind==gl_interface_uniform){
            const auto& item=program.active_uniforms[index];
            return {item.name,&item,nullptr,nullptr,program.resource_uniform_locations[index]};
        }
        if(kind==gl_interface_uniform_block || kind==gl_interface_storage_block){
            const auto& item=(kind==gl_interface_uniform_block?program.uniform_blocks:program.storage_blocks)[index];
            return {item.name,nullptr,&item};
        }
        if(kind==gl_interface_atomic_buffer)return {{},nullptr,&program.atomic_counter_buffers[index]};
        if(kind==gl_interface_buffer_variable){
            const auto& item=program.buffer_variables[index];
            return {item.member.name,&item.member,nullptr,nullptr,-1,&item};
        }
        if(kind==gl_interface_xfb_buffer)return {{},nullptr,&feedback_buffers[active_feedback_buffers[index]]};
        if(kind==gl_interface_xfb_varying){
            const auto& item=program.feedback.varyings[index];
            GlProgramResourceView view{item.name};
            view.feedback=&item;
            if(item.type){
                const auto buffers=std::span(active_feedback_buffers).first(feedback_buffer_count);
                view.feedback_buffer=static_cast<std::int32_t>(std::ranges::find(buffers,item.binding)-buffers.begin());
            }
            return view;
        }
        if(kind==gl_interface_subroutine)return {subroutines->functions[index]};
        if(kind==gl_interface_subroutine_uniform){
            const auto item=gl_subroutine_resource(*subroutines,static_cast<unsigned>(index));
            GlProgramResourceView view{item.uniform->name};
            view.location=static_cast<std::int32_t>(item.location());
            view.subroutine=item;
            return view;
        }
        const auto& item=endpoints[index];
        return {item.name,nullptr,nullptr,&item,item.location};
    };
    if(gl_resource_scalar_query(op)){
        if(program.spirv || data.empty())return UINT32_MAX;
        const std::string_view name(reinterpret_cast<const char*>(data.data()),data.size());
        if(location && kind==gl_interface_uniform){
            const auto found=program.locations.find(std::string(name));
            return found==program.locations.end()?UINT32_MAX:static_cast<unsigned>(found->second);
        }
        for(std::size_t i=0;i<count;++i){
            const auto item=resource(i);
            if(item.subroutine.uniform){
                const auto element=gl_subroutine_element(*item.subroutine.uniform,name);
                if(!element || *element<item.subroutine.element || *element-item.subroutine.element>=item.subroutine.array_size())
                    continue;
                if(location)return item.subroutine.uniform->location+*element;
                if(*element==item.subroutine.element)return i;
                continue;
            }
            const auto base=gl_resource_base_name(item.name);
            if(op==GlOperation::GetProgramResourceIndex){
                if(name==item.name || (name==base && (!item.feedback || item.feedback->count>1)))return i;
            }else if(item.location>=0){
                const auto element=gl_resource_element(name,base,base.size()==item.name.size()?0:item.endpoint->count);
                if(element)return location_index?static_cast<unsigned>(item.endpoint->color_index):
                    static_cast<unsigned>(item.location)+*element*item.endpoint->location_stride;
            }
        }
        return UINT32_MAX;
    }

    const auto index=static_cast<unsigned>(args[2]);
    if(op==GlOperation::GetProgramInterfaceiv){
        std::uint32_t value=0;
        switch(index){
        case 0x92f5:
            value=kind==gl_interface_subroutine && subroutines?
                static_cast<unsigned>(std::ranges::count_if(subroutines->functions,[](const auto& name){return !name.empty();})):
                static_cast<unsigned>(count);
            break;
        case 0x92f6:
            if(kind&gl_interface_unnamed)return fail(0x502);
            for(std::size_t i=0;i<count;++i){
                const auto item=resource(i);
                if(kind!=gl_interface_subroutine || !item.name.empty())
                    value=std::max(value,static_cast<unsigned>(item.property(0x92f9)));
            }
            break;
        case 0x92f7:
            if(!(kind&gl_interface_buffered))return fail(0x502);
            for(std::size_t i=0;i<count;++i)value=std::max(value,static_cast<unsigned>(resource(i).block->uniforms.size()));
            break;
        case 0x92f8:
            if(kind!=gl_interface_subroutine_uniform)return fail(0x502);
            for(std::size_t i=0;i<count;++i)value=std::max(value,static_cast<unsigned>(resource(i).property(0x8e4a)));
            break;
        default:return fail(0x500);
        }
        if(output.size()>=sizeof(value))std::memcpy(output.data(),&value,sizeof(value));
        return sizeof(value)+1;
    }
    if(index>=count)return fail(0x501);
    const auto item=resource(index);
    if(kind==gl_interface_subroutine && item.name.empty())return fail(0x501);
    const auto capacity=static_cast<std::size_t>(args[3]);
    if(op==GlOperation::GetProgramResourceName){
        const auto subroutine_name=item.subroutine.uniform?item.subroutine.name():std::string{};
        const std::string_view name=item.subroutine.uniform?std::string_view(subroutine_name):item.name;
        const auto size=std::min(name.size()+1,capacity);
        if(size && output.size()>=size){
            if(size>1)std::memcpy(output.data(),name.data(),size-1);
            output[size-1]=0;
        }
        return size+1;
    }
    std::size_t written=0;
    const auto append=[&](std::int32_t value){
        if(written>=capacity)return;
        if(written<output.size()/sizeof(value))std::memcpy(output.data()+written*sizeof(value),&value,sizeof(value));
        ++written;
    };
    for(std::size_t offset=0;offset<data.size();offset+=sizeof(std::uint32_t)){
        std::uint32_t property;
        std::memcpy(&property,data.data()+offset,sizeof(property));
        const auto allowed=gl_resource_property_interfaces(property);
        if(!allowed)return fail(0x500);
        if(!(allowed&kind))return fail(0x502);
        if(property==0x8e4b){
            const auto& compatible=item.subroutine.uniform->compatible;
            const auto members=std::min(capacity-written,compatible.size());
            for(std::size_t i=0;i<members;++i)append(static_cast<std::int32_t>(compatible[i]));
        }
        else if(property!=0x9305)append(item.property(property));
        else{
            const auto members=std::min(capacity-written,item.block->uniforms.size());
            if(output.empty())written+=members;
            else for(std::size_t i=0;i<members;++i)append(static_cast<std::int32_t>(item.block->uniforms[i]));
        }
    }
    return written*sizeof(std::int32_t)+1;
}
