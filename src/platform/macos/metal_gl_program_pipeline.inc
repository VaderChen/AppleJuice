namespace {
constexpr auto gl_pipeline_shader_stages=gl_shader_stages;
constexpr std::array gl_pipeline_executable_bits{0x01U,0x02U,0x20U,0x08U,0x10U};
constexpr unsigned gl_pipeline_stage_bits=0x3f;
constexpr unsigned gl_pipeline_limit=4096;

GlBoundStage gl_select_bound_stage(GlProgram* program,unsigned type){
    if(program)for(unsigned i=0;i<program->stages.size();++i){
        auto& stage=program->stages[i];
        if(stage.reflection.stage==type)return {program,&stage,i};
    }
    return {};
}

GlBoundStage gl_select_pipeline_stage(const GlProgramPipeline& pipeline,unsigned type){
    auto* program=pipeline.stages[gl_shader_stage_index(type)].program.get();
    return program && program->linked_separable?gl_select_bound_stage(program,type):GlBoundStage{};
}

std::string_view gl_pipeline_validation_error(const std::array<GlBoundStage,4>& stages,bool require_fragment){
    if(!stages[0].stage || (require_fragment && !stages[3].stage))
        return "Metal rendering requires a vertex and a fragment executable.";
    if(stages[1].stage && !stages[2].stage)return "細分控制階段需要細分求值階段。";
    for(const auto& input:stages[0].stage->reflection.attributes)
        if(input.location>=16 || input.columns!=1)return "A vertex shader input cannot be represented by the renderer.";
    std::array<unsigned,gl_texture_unit_count> used{};
    unsigned active=0;
    for(unsigned i=0;i<stages.size();++i){
        const auto& binding=stages[i];
        if(!binding.stage)continue;
        for(const auto& member:binding.program->stages){
            if(member.reflection.stage==gl_compute_shader)continue;
            if(std::ranges::none_of(stages,[&](const auto& active_stage){return active_stage.stage==&member;}))
                return "分立管線必須啟用該繪圖程式已連結的全部階段。";
        }
        bool crossed=false;
        for(unsigned j=i+1;j<stages.size();++j)if(stages[j].stage){
            if(stages[j].program!=binding.program)crossed=true;
            else if(crossed)return "分立程式的階段之間不能插入另一程式。";
        }
        for(const auto& uniform:binding.program->uniforms)for(const auto& target:uniform.targets){
            if(target.kind!=GlUniformKind::sampler || target.stage!=binding.index)continue;
            const auto unit=static_cast<unsigned>(binding.stage->units[target.index][target.element]);
            if(unit>=used.size())return "An active sampler references an unsupported texture image unit.";
            if(used[unit] && used[unit]!=uniform.type)return "Active samplers of different types reference the same texture image unit.";
            used[unit]=uniform.type;
            if(++active>gl_texture_unit_count)return "The shader stages exceed the combined texture image unit limit.";
        }
    }
    return {};
}
}

void MetalGl::gl_replace_pipeline_program(GlPipelineProgram& slot,unsigned name,std::shared_ptr<GlProgram> program){
    if(slot.name==name)return;
    const auto previous=slot.name;
    if(slot.program)--slot.program->current_contexts;
    slot={name,std::move(program)};
    if(slot.program)++slot.program->current_contexts;
    if(previous)gl_release_deleted_program(previous);
}

void MetalGl::gl_delete_program_pipeline(unsigned name){
    const auto found=gl_.pipelines.find(name);
    if(found==gl_.pipelines.end())return;
    if(gl_.pipeline==name){
        gl_.pipeline=0;
        gl_invalidate_subroutine_selection();
    }
    for(auto& stage:found->second.stages)gl_replace_pipeline_program(stage,0);
    gl_replace_pipeline_program(found->second.active,0);
    gl_.pipelines.erase(found);
}

GlProgram* MetalGl::gl_uniform_program()const{
    if(gl_.current)return gl_.current.get();
    if(gl_.pipeline)return gl_.pipelines.at(gl_.pipeline).active.program.get();
    return nullptr;
}

bool MetalGl::gl_fixed_vertex_program()const{
    return gl_.current && gl_.current->stages.size()==1 && gl_.current->stages.front().reflection.fixed_vertex;
}

bool MetalGl::gl_programmable_draw_bound()const{
    if(gl_.current)return !gl_.current->stages.empty() && !gl_has_compute_executable(*gl_.current) && !gl_fixed_vertex_program();
    if(!gl_.pipeline)return false;
    const auto& stages=gl_.pipelines.at(gl_.pipeline).stages;
    return stages[0].program || stages[1].program || stages[gl_shader_stage_index(gl_tess_control_shader)].program ||
        stages[gl_shader_stage_index(gl_tess_evaluation_shader)].program;
}

std::array<GlBoundStage,2> MetalGl::gl_graphics_stages(const GlProgramPipeline* pipeline)const{
    return {gl_graphics_stage(pipeline,gl_vertex_shader),gl_graphics_stage(pipeline,gl_fragment_shader)};
}

GlBoundStage MetalGl::gl_graphics_stage(const GlProgramPipeline* pipeline,unsigned type)const{
    return pipeline?gl_select_pipeline_stage(*pipeline,type):gl_select_bound_stage(gl_.current.get(),type);
}

GlTessellationAdapter* MetalGl::gl_pipeline_tessellation(GlProgramPipeline& pipeline,const GlBoundStage& vertex,
                                                        const GlBoundStage& control,const GlBoundStage& evaluation,
                                                        std::string& failure){
    const std::array generations{vertex.program->pipeline_generation,control.program?control.program->pipeline_generation:0,
        evaluation.program->pipeline_generation};
    if(pipeline.tessellation_adapter && pipeline.tessellation_adapter->generations==generations)
        return pipeline.tessellation_adapter.get();
    auto layout=evaluation.program->tessellation;
    layout.control_points=control.program?control.program->tessellation.control_points:0;
    auto linked=link_glsl_tessellation_pipeline(vertex.stage->reflection,control.stage?&control.stage->reflection:nullptr,
                                                evaluation.stage->reflection,std::move(layout),evaluation.program->feedback);
    if(!linked.success){failure=std::move(linked.log);return nullptr;}
    auto adapter=std::make_unique<GlTessellationAdapter>();
    for(auto& stage:linked.stages){
        const auto index=stage.stage==gl_vertex_shader?0U:stage.stage==gl_tess_control_shader?1U:2U;
        auto& native=adapter->stages[index];
        const auto compile=[&](const std::string& source)->id<MTLFunction>{
            NSError* issue=nil;
            auto library=gl_new_stage_library(device_,source,stage,&issue);
            auto function=[library newFunctionWithName:[NSString stringWithUTF8String:stage.entry.c_str()]];
            if(!function)failure=issue.localizedDescription.UTF8String ?: "Metal 缺少分立細分著色器入口。";
            return function;
        };
        native.function=compile(stage.msl);
        if(!native.function)return nullptr;
        if(!stage.flipped_msl.empty()){
            native.flipped=compile(stage.flipped_msl);
            if(!native.flipped)return nullptr;
        }
        native.reflection=std::move(stage);
    }
    adapter->layout=std::move(linked.tessellation);
    adapter->generations=generations;
    pipeline.tessellation_adapter=std::move(adapter);
    return pipeline.tessellation_adapter.get();
}

GlProgramStage* MetalGl::gl_pipeline_fragment(GlProgramPipeline& pipeline,const std::array<GlBoundStage,2>& stages,
                                            std::string& failure){
    auto& vertex=*stages[0].stage;
    auto& fragment=*stages[1].stage;
    if(stages[0].program==stages[1].program)return &fragment;
    const std::array generations{stages[0].program->pipeline_generation,stages[1].program->pipeline_generation};
    if(pipeline.adapter_generations==generations)
        return pipeline.fragment_adapter.function?&pipeline.fragment_adapter:&fragment;
    auto linked=link_glsl_fragment_pipeline(vertex.reflection,fragment.reflection);
    if(!linked.success){failure=std::move(linked.log);return nullptr;}
    GlProgramStage adapter;
    if(!linked.stages.empty()){
        const auto& reflection=fragment.reflection;
        adapter.reflection=std::move(linked.stages.front());
        NSError* issue=nil;
        const auto library=gl_new_stage_library(device_,adapter.reflection.msl,reflection,&issue);
        adapter.function=[library newFunctionWithName:[NSString stringWithUTF8String:adapter.reflection.entry.c_str()]];
        if(!adapter.function){
            failure=issue.localizedDescription.UTF8String ?: "Metal 缺少分立片段著色器入口。";
            return nullptr;
        }
    }
    // 不同的光柵介面才需要重新編譯片段端點。uniform 與資源位置仍由原程式管理。
    pipeline.fragment_adapter=std::move(adapter);
    pipeline.adapter_generations=generations;
    return pipeline.fragment_adapter.function?&pipeline.fragment_adapter:&fragment;
}

std::uint64_t MetalGl::gl_program_pipeline(GlOperation op,std::span<const std::uint64_t> args,
                                          std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto u=[&](unsigned index){return static_cast<unsigned>(args[index]);};
    const auto name=u(0);
    if(op==GlOperation::GenProgramPipelines || op==GlOperation::DeleteProgramPipelines){
        if(name>INT32_MAX){error(0x501);return 0;}
        const auto bytes=std::size_t{name}*4;
        if(op==GlOperation::DeleteProgramPipelines){
            if(data.size()<bytes){error(0x501);return 0;}
            for(unsigned i=0;i<name;++i){
                unsigned id;
                std::memcpy(&id,data.data()+std::size_t{i}*4,4);
                gl_delete_program_pipeline(id);
            }
            return 0;
        }
        if(output.size()<bytes){error(0x501);return 0;}
        if(name>gl_pipeline_limit-gl_.pipelines.size())throw std::bad_alloc{};
        for(unsigned i=0;i<name;++i){
            while(!gl_.next_pipeline || gl_.pipelines.contains(gl_.next_pipeline))++gl_.next_pipeline;
            const auto id=gl_.next_pipeline++;
            gl_.pipelines[id].created=u(1)!=0;
            std::memcpy(output.data()+std::size_t{i}*4,&id,4);
        }
        return 1;
    }
    if(op==GlOperation::CreateShaderProgram){
        if(!gl_supported_shader_stage(name)){error(0x500);return 0;}
        if(gl_.programs.size()>=4096)throw std::bad_alloc{};
        GlProgramLinkInputs input;
        input.separable=true;
        input.sources.push_back({name,std::string(data.begin(),data.end()),{}});
        auto program=std::make_shared<GlProgram>();
        program->separable=true;
        gl_install_program(*program,input);
        const auto id=gl_.next_object++;
        gl_.programs.emplace(id,std::move(program));
        return id;
    }
    const auto found=gl_.pipelines.find(name);
    if(op==GlOperation::IsProgramPipeline)return found!=gl_.pipelines.end() && found->second.created;
    if(op==GlOperation::BindProgramPipeline && !gl_.current && gl_.feedback().running() && name!=gl_.pipeline){
        error(0x502);return 0;
    }
    if(op==GlOperation::BindProgramPipeline && !name){gl_.pipeline=0;gl_invalidate_subroutine_selection();return 0;}
    if(found==gl_.pipelines.end()){error(0x502);return 0;}
    auto& pipeline=found->second;
    if(op==GlOperation::UseProgramStages || op==GlOperation::ActiveShaderProgram){
        const bool stages=op==GlOperation::UseProgramStages;
        if(stages && !gl_.current && gl_.pipeline==name && gl_.feedback().running()){error(0x502);return 0;}
        const auto mask=stages?u(1):0U;
        if(stages && mask!=UINT32_MAX && (mask&~gl_pipeline_stage_bits)){error(0x501);return 0;}
        const auto program_name=u(stages?2:1);
        std::shared_ptr<GlProgram> program;
        if(program_name){
            const auto entry=gl_.programs.find(program_name);
            if(entry==gl_.programs.end()){error(0x501);return 0;}
            program=entry->second;
            if(!program->linked || (stages && !program->linked_separable)){error(0x502);return 0;}
        }
        pipeline.created=true;
        if(!stages){
            gl_replace_pipeline_program(pipeline.active,program_name,std::move(program));
        }else for(unsigned i=0;i<pipeline.stages.size();++i)
            if(mask&gl_pipeline_executable_bits[i]){
                const auto executable=gl_select_bound_stage(program.get(),gl_pipeline_shader_stages[i]);
                if(executable.stage)gl_replace_pipeline_program(pipeline.stages[i],program_name,program);
                else gl_replace_pipeline_program(pipeline.stages[i],0);
            }
        if(stages && gl_.pipeline==name)gl_invalidate_subroutine_selection();
        return 0;
    }
    if(op==GlOperation::BindProgramPipeline){
        pipeline.created=true;
        gl_.pipeline=name;
        gl_invalidate_subroutine_selection();
        return 0;
    }
    if(op==GlOperation::ValidateProgramPipeline){
        pipeline.created=true;
        const auto stages=gl_graphics_stages(&pipeline);
        const auto& compute=pipeline.stages[gl_shader_stage_index(gl_compute_shader)].program;
        pipeline.log.clear();
        if(compute){
            if(compute->linked_separable && gl_has_compute_executable(*compute))pipeline.log=gl_program_validation_error(*compute);
            else pipeline.log="The pipeline has no valid compute executable.";
        }
        const auto control=gl_select_pipeline_stage(pipeline,gl_tess_control_shader);
        const auto evaluation=gl_select_pipeline_stage(pipeline,gl_tess_evaluation_shader);
        if(pipeline.log.empty() && (!compute || stages[0].stage || stages[1].stage || control.stage || evaluation.stage)){
            pipeline.log=gl_pipeline_validation_error({stages[0],control,evaluation,stages[1]},true);
            if(pipeline.log.empty() && evaluation.stage &&
               (stages[0].program!=evaluation.program || (control.stage && control.program!=evaluation.program)))
                gl_pipeline_tessellation(pipeline,stages[0],control,evaluation,pipeline.log);
            if(pipeline.log.empty())
                gl_pipeline_fragment(pipeline,evaluation.stage?std::array{evaluation,stages[1]}:stages,pipeline.log);
        }
        pipeline.validated=pipeline.log.empty();
        return 0;
    }
    if(op==GlOperation::GetProgramPipelineLog){
        pipeline.created=true;
        if(output.empty())return 1;
        const auto count=std::min(pipeline.log.size(),output.size()-1);
        if(count)std::memcpy(output.data(),pipeline.log.data(),count);
        output[count]=0;
        return count+1;
    }
    unsigned value=0;
    switch(u(1)){
    case 0x8259:value=pipeline.active.name;break;
    case 0x8b31:value=pipeline.stages[0].name;break;
    case 0x8b30:value=pipeline.stages[1].name;break;
    case gl_compute_shader:case gl_tess_control_shader:case gl_tess_evaluation_shader:
        value=pipeline.stages[gl_shader_stage_index(u(1))].name;break;
    case 0x8dd9:break;
    case 0x8b83:value=pipeline.validated;break;
    case 0x8b84:value=pipeline.log.empty()?0U:static_cast<unsigned>(pipeline.log.size()+1);break;
    default:error(0x500);return 0;
    }
    if(output.size()<sizeof(value))return 0;
    pipeline.created=true;
    std::memcpy(output.data(),&value,sizeof(value));
    return 1;
}
