static std::uint64_t gl_feedback_binding_value(const GlIndexedBuffer& buffer,unsigned pname){
    if(!buffer.buffer)return 0;
    if(pname==gl_feedback_binding)return buffer.buffer->name;
    return pname==gl_feedback_start?buffer.offset:buffer.size;
}

bool MetalGl::gl_set_feedback_buffer(GlTransformFeedback& feedback,unsigned index,
                                     const OpenGlIndexedBufferRequest& request,bool range,unsigned uncreated_error){
    if(index>=feedback.buffers.size()){error(0x501);return false;}
    if(feedback.active){error(0x502);return false;}
    std::shared_ptr<GlBuffer> buffer;
    if(request.name){
        if(range && (request.offset<0 || request.size<=0 || request.offset%4 || request.size%4)){
            error(0x501);return false;
        }
        const auto found=gl_.buffers.find(request.name);
        if(found!=gl_.buffers.end() && found->second->created)buffer=found->second;
        else if(uncreated_error){error(uncreated_error);return false;}
        else{
            vertex_buffers_execute(GlOperation::PrepareNamedBuffer,std::array<std::uint64_t,1>{request.name},{},{});
            buffer=gl_.buffers.at(request.name);
        }
    }
    const bool limited=buffer && range;
    feedback.buffers[index]={std::move(buffer),limited?static_cast<std::uint64_t>(request.offset):0,
        limited?static_cast<std::uint64_t>(request.size):0};
    return true;
}

std::uint64_t MetalGl::gl_transform_feedback(GlOperation op,std::span<const std::uint64_t> args,
    std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto u=[&](unsigned index){return static_cast<unsigned>(args[index]);};
    const auto fail=[&](unsigned code)->std::uint64_t{error(code);return 0;};
    auto& current=gl_.feedback();
    switch(op){
    case GlOperation::GenTransformFeedbacks:case GlOperation::CreateTransformFeedbacks:{
        const auto count=u(0);
        if(count>INT32_MAX || output.size()/4<count)return fail(0x501);
        if(count>gl_max_buffer_objects-gl_.feedbacks.size())return fail(0x505);
        const auto start=gl_.next_feedback;
        unsigned generated=0;
        try{
            for(;generated<count;++generated){
                auto& next=gl_.next_feedback;
                while(!next || gl_.feedbacks.contains(next))++next;
                const auto name=next++;
                gl_.feedbacks.emplace(name,GlTransformFeedback{.created=op==GlOperation::CreateTransformFeedbacks});
                std::memcpy(output.data()+generated*4,&name,4);
            }
        }catch(const std::bad_alloc&){
            for(unsigned i=0;i<generated;++i){
                unsigned name;
                std::memcpy(&name,output.data()+i*4,4);
                gl_.feedbacks.erase(name);
            }
            gl_.next_feedback=start;
            throw;
        }
        return 1;
    }
    case GlOperation::DeleteTransformFeedbacks:{
        const auto count=u(0);
        if(count>INT32_MAX || data.size()/4<count)return fail(0x501);
        const auto name_at=[&](unsigned index){
            unsigned name;
            std::memcpy(&name,data.data()+index*4,4);
            return name;
        };
        for(unsigned index=0;index<count;++index){
            const auto name=name_at(index);
            if(const auto it=gl_.feedbacks.find(name);name && it!=gl_.feedbacks.end() && it->second.active)return fail(0x502);
        }
        for(unsigned index=0;index<count;++index){
            const auto name=name_at(index);
            if(!name)continue;
            if(gl_.feedback_name==name)gl_.feedback_name=0;
            gl_.feedbacks.erase(name);
        }
        return 1;
    }
    case GlOperation::IsTransformFeedback:{
        const auto at=gl_.feedbacks.find(u(0));
        return u(0) && at!=gl_.feedbacks.end() && at->second.created;
    }
    case GlOperation::BindTransformFeedback:{
        if(u(0)!=gl_feedback_object)return fail(0x500);
        const auto at=gl_.feedbacks.find(u(1));
        if(current.running() || at==gl_.feedbacks.end())return fail(0x502);
        at->second.created=true;
        gl_.feedback_name=u(1);
        return 1;
    }
    case GlOperation::BeginTransformFeedback:case GlOperation::ResumeTransformFeedback:{
        const bool resume=op==GlOperation::ResumeTransformFeedback;
        if(resume?(!current.active || !current.paused):current.active)return fail(0x502);
        if(!resume && u(0)!=0 && u(0)!=1 && u(0)!=4)return fail(0x500);
        const auto* pipeline=!gl_.current && gl_.pipeline?&gl_.pipelines.at(gl_.pipeline):nullptr;
        const auto evaluation=gl_graphics_stage(pipeline,gl_tess_evaluation_shader);
        const auto stage=evaluation.stage?evaluation:gl_graphics_stage(pipeline,gl_vertex_shader);
        if(!stage.stage)return fail(0x502);
        const auto& layout=stage.program->feedback;
        if(resume){
            if(current.generation!=stage.program->pipeline_generation)return fail(0x502);
        }else{
            if(layout.capture_msl.empty() && !layout.tessellation_bindings){
                if(!layout.capture_log.empty() && std::getenv("X64ARM_GL_TRACE"))
                    std::fprintf(stderr,"[gl-feedback] %s\n",layout.capture_log.c_str());
                return fail(0x502);
            }
            for(unsigned binding=0;binding<layout.pack_entries.size();++binding)
                if(layout.captures_binding(binding) && !current.buffers[binding].buffer)return fail(0x502);
            current.mode=u(0);
            current.vertices=0;
            current.generation=stage.program->pipeline_generation;
            current.active=true;
        }
        current.paused=false;
        return 1;
    }
    case GlOperation::PauseTransformFeedback:
        if(!current.running())return fail(0x502);
        current.paused=true;
        return 1;
    case GlOperation::EndTransformFeedback:
        if(!current.active)return fail(0x502);
        current.active=false;
        current.paused=false;
        current.last_vertices=current.vertices;
        current.completed=true;
        return 1;
    default:break;
    }
    const auto at=gl_.feedbacks.find(u(0));
    if(op==GlOperation::GetTransformFeedbackDrawCount){
        if(u(1) || at==gl_.feedbacks.end() || !at->second.created)return fail(0x501);
        if(!at->second.completed)return fail(0x502);
        if(at->second.last_vertices>INT32_MAX)return fail(0x505);
        return at->second.last_vertices+1;
    }
    if(at==gl_.feedbacks.end() || !at->second.created)return fail(0x502);
    auto& object=at->second;
    if(op==GlOperation::TransformFeedbackBuffer){
        if(data.size()!=sizeof(OpenGlIndexedBufferRequest))return fail(0x501);
        OpenGlIndexedBufferRequest request;
        std::memcpy(&request,data.data(),sizeof(request));
        return gl_set_feedback_buffer(object,u(1),request,u(2),0x501);
    }
    const auto pname=u(1),index=u(2);
    const bool indexed=u(3),wide=u(4);
    std::uint64_t value=0;
    if(indexed){
        if(wide?(pname!=gl_feedback_start && pname!=gl_feedback_size):pname!=gl_feedback_binding)return fail(0x500);
        if(index>=object.buffers.size())return fail(0x501);
        value=gl_feedback_binding_value(object.buffers[index],pname);
    }else if(pname==gl_feedback_active)value=object.active;
    else if(pname==gl_feedback_paused)value=object.paused;
    else return fail(0x500);
    const unsigned width=wide?8:4;
    if(output.size()<width)return 0;
    std::memcpy(output.data(),&value,width);
    return 1;
}
