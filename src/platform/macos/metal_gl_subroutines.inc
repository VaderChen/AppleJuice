GlProgramStage* MetalGl::gl_active_subroutine_stage(unsigned type){
    if(gl_.current)return gl_select_bound_stage(gl_.current.get(),type).stage;
    const auto i=gl_shader_stage_index(type);
    if(!gl_.pipeline || i>=gl_shader_stage_count)return nullptr;
    return gl_select_bound_stage(gl_.pipelines.at(gl_.pipeline).stages[i].program.get(),type).stage;
}

void MetalGl::gl_invalidate_subroutine_selection(){
    for(const auto type:gl_pipeline_shader_stages){
        auto& selection=gl_.subroutine_selection[gl_shader_stage_index(type)];
        if(!selection.generation)continue;
        const auto* stage=gl_active_subroutine_stage(type);
        if(!stage || stage->generation!=selection.generation)selection={};
    }
}

GlSubroutineSelection& MetalGl::gl_subroutine_selection(GlProgramStage& stage){
    auto& selection=gl_.subroutine_selection[gl_shader_stage_index(stage.reflection.stage)];
    if(selection.generation==stage.generation)return selection;
    const auto& layout=stage.reflection.subroutines;
    selection.values.assign(layout.locations,UINT32_MAX);
    for(const auto& uniform:layout.uniforms)
        std::fill_n(selection.values.begin()+uniform.location,uniform.count,uniform.compatible.front());
    selection.generation=stage.generation;
    return selection;
}

static void gl_subroutine_uniform_bytes(const GlslStage& stage,std::span<const std::uint32_t> selection,
                                       std::span<std::uint8_t> bytes){
    for(const auto& uniform:stage.subroutines.uniforms){
        const auto field=std::ranges::find(stage.uniforms,uniform.selector,&GlslUniform::name);
        if(field==stage.uniforms.end())continue;
        if(field->type!=0x1405 || field->count!=uniform.count || (uniform.count>1 && field->array_stride<sizeof(std::uint32_t)))
            throw std::logic_error("Metal subroutine selector 的反射格式不符");
        for(unsigned i=0;i<uniform.count;++i){
            const auto offset=static_cast<std::size_t>(field->offset)+static_cast<std::size_t>(i)*field->array_stride;
            if(offset>bytes.size() || sizeof(std::uint32_t)>bytes.size()-offset)
                throw std::logic_error("Metal subroutine selector 超出 uniform 緩衝範圍");
            std::memcpy(bytes.data()+offset,&selection[uniform.location+i],sizeof(std::uint32_t));
        }
    }
}

std::uint64_t MetalGl::gl_subroutines_execute(GlOperation op,std::span<const std::uint64_t> args,
        std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const bool select=op==GlOperation::UniformSubroutinesuiv || op==GlOperation::GetUniformSubroutineuiv;
    const bool lookup=op==GlOperation::GetSubroutineIndex || op==GlOperation::GetSubroutineUniformLocation;
    const auto fail=[&](unsigned code)->std::uint64_t{
        if(code)error(code);
        return lookup?UINT32_MAX:0;
    };
    const auto type=u(select?0:1);
    if(std::ranges::find(gl_subroutine_shader_stages,type)==gl_subroutine_shader_stages.end())return fail(0x500);
    const auto write=[&](unsigned value,std::size_t index=0){
        if(index<output.size()/sizeof(value))std::memcpy(output.data()+index*sizeof(value),&value,sizeof(value));
        return 1U;
    };
    if(select){
        auto* stage=gl_active_subroutine_stage(type);
        if(!stage)return fail(0x502);
        const auto& layout=stage->reflection.subroutines;
        auto& values=gl_subroutine_selection(*stage).values;
        if(op==GlOperation::GetUniformSubroutineuiv){
            if(u(1)>=values.size())return fail(0x501);
            return write(values[u(1)]);
        }
        if(u(1)!=values.size() || data.size()!=values.size()*sizeof(std::uint32_t))return fail(0x501);
        std::array<std::uint32_t,gl_subroutine_location_limit> next;
        std::ranges::copy(values,next.begin());
        for(const auto& uniform:layout.uniforms){
            for(unsigned i=uniform.location;i<uniform.location+uniform.count;++i){
                auto& index=next[i];
                std::memcpy(&index,data.data()+i*sizeof(index),sizeof(index));
                if(index>=layout.functions.size() || layout.functions[index].empty())return fail(0x501);
                if(std::ranges::find(uniform.compatible,index)==uniform.compatible.end())return fail(0x502);
            }
        }
        std::copy_n(next.begin(),values.size(),values.begin());
        return 0;
    }
    const auto program=gl_.programs.find(u(0));
    if(program==gl_.programs.end())return fail(gl_.shaders.contains(u(0))?0x502:0x501);
    if(!program->second->linked && op==GlOperation::GetSubroutineUniformLocation)return fail(0x502);
    const auto& layout=gl_subroutine_layout(*program->second,type);
    if(op==GlOperation::GetProgramStageiv){
        unsigned length=0;
        switch(u(2)){
        case 0x8de5:return write(static_cast<unsigned>(layout.functions.size()));
        case 0x8de6:return write(gl_subroutine_resource_count(layout));
        case 0x8e47:return write(layout.locations);
        case 0x8e48:
            for(const auto& name:layout.functions)if(!name.empty())length=std::max(length,static_cast<unsigned>(name.size()+1));
            return write(length);
        case 0x8e49:{
            const auto count=gl_subroutine_resource_count(layout);
            for(unsigned i=0;i<count;++i)length=std::max(length,static_cast<unsigned>(gl_subroutine_resource(layout,i).name().size()+1));
            return write(length);
        }
        default:return fail(0x500);
        }
    }
    if(lookup){
        if(data.empty())return fail(0);
        const std::string_view name(reinterpret_cast<const char*>(data.data()),data.size());
        if(op==GlOperation::GetSubroutineIndex){
            const auto found=std::ranges::find(layout.functions,name);
            if(found!=layout.functions.end())return static_cast<unsigned>(found-layout.functions.begin());
        }else for(const auto& uniform:layout.uniforms)
            if(const auto element=gl_subroutine_element(uniform,name))return uniform.location+*element;
        return fail(0);
    }
    const auto write_name=[&](std::string_view name){
        if(output.empty())return std::size_t{1};
        const auto count=std::min(output.size()-1,name.size());
        if(count)std::memcpy(output.data(),name.data(),count);
        output[count]=0;
        return count+1;
    };
    const auto index=u(2);
    if(op==GlOperation::GetActiveSubroutineName){
        if(index>=layout.functions.size() || layout.functions[index].empty())return fail(0x501);
        return write_name(layout.functions[index]);
    }
    const auto resource=gl_subroutine_resource(layout,index);
    if(!resource.uniform)return fail(0x501);
    const auto& uniform=*resource.uniform;
    if(op==GlOperation::GetActiveSubroutineUniformName)return write_name(resource.name());
    switch(u(3)){
    case 0x8a38:return write(resource.array_size());
    case 0x8a39:return write(static_cast<unsigned>(resource.name().size()+1));
    case 0x8e4a:return write(static_cast<unsigned>(uniform.compatible.size()));
    case 0x8e4b:
        for(std::size_t i=0;i<uniform.compatible.size();++i)write(uniform.compatible[i],i);
        return 1;
    default:return fail(0x500);
    }
}
