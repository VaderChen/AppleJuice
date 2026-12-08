static std::optional<unsigned> gl_capture_buffer_stride(MTLComputePipelineReflection* reflection,unsigned index){
    if(!reflection)return {};
    for(MTLArgument* argument in reflection.arguments){
        if(argument.type!=MTLArgumentTypeBuffer || argument.index!=index)continue;
        const auto bytes=argument.bufferDataSize;
        if(!bytes || bytes>UINT32_MAX)return {};
        return static_cast<unsigned>(bytes);
    }
    return 0U;
}

static const GlVertexCapturePipeline* gl_vertex_capture_variant(id<MTLDevice> device,id<MTLFunction> function,
    std::span<const GlslAttribute> attributes,const GlVertexCaptureInputs& inputs,unsigned index_slot,
    std::map<std::string,GlVertexCapturePipeline>& variants,NSError** failure){
    if(const auto found=variants.find(inputs.key);found!=variants.end())return &found->second;
    auto descriptor=[MTLComputePipelineDescriptor new];
    auto stage_input=[MTLStageInputOutputDescriptor stageInputOutputDescriptor];
    stage_input.indexType=MTLIndexTypeUInt32;
    stage_input.indexBufferIndex=index_slot;
    for(const auto& input:attributes){
        const auto attribute=inputs.layout.attributes[input.location];
        const auto buffer=attribute.bufferIndex;
        const auto source=inputs.layout.layouts[buffer];
        auto destination=stage_input.attributes[input.location];
        destination.bufferIndex=buffer;
        destination.offset=attribute.offset;
        destination.format=static_cast<MTLAttributeFormat>(attribute.format);
        auto stream=stage_input.layouts[buffer];
        stream.stride=source.stride;
        stream.stepRate=source.stepRate;
        switch(source.stepFunction){
        case MTLVertexStepFunctionConstant:stream.stepFunction=MTLStepFunctionConstant;break;
        case MTLVertexStepFunctionPerInstance:stream.stepFunction=MTLStepFunctionThreadPositionInGridY;break;
        default:stream.stepFunction=MTLStepFunctionThreadPositionInGridXIndexed;break;
        }
    }
    descriptor.computeFunction=function;
    if(!attributes.empty())descriptor.stageInputDescriptor=stage_input;
    MTLComputePipelineReflection* reflection=nil;
    const auto pipeline=[device newComputePipelineStateWithDescriptor:descriptor
        options:MTLPipelineOptionArgumentInfo|MTLPipelineOptionBufferTypeInfo reflection:&reflection error:failure];
    if(!pipeline)return nullptr;
    const auto stride=gl_capture_buffer_stride(reflection,gl_feedback_capture_argument);
    if(!stride)return nullptr;
    if(variants.size()>=32)variants.clear();
    return &variants.emplace(inputs.key,GlVertexCapturePipeline{pipeline,*stride}).first->second;
}

void MetalGl::gl_bind_capture_vertices(id<MTLComputeCommandEncoder> encoder,const GlVertexCaptureInputs& inputs){
    for(unsigned i=0;i<inputs.buffers.size();++i){
        if(!inputs.buffers[i])continue;
        [encoder setBuffer:inputs.buffers[i] offset:inputs.offsets[i] atIndex:15+i];
        if(inputs.resources[i])graphics_pending_.push_back(inputs.resources[i]);
        if(inputs.leases[i])pending_leases_.push_back(inputs.leases[i]);
    }
}

std::optional<GlFeedbackTargets> MetalGl::gl_feedback_targets(const GlslTransformFeedbackLayout& layout,std::uint64_t requested){
    const auto& capture=gl_.feedback();
    GlFeedbackTargets targets;
    std::array<std::uint64_t,gl_feedback_buffer_count> origins{};
    auto admitted=requested;
    for(unsigned binding=0;binding<targets.resources.size();++binding){
        if(!layout.captures_binding(binding))continue;
        const auto& range=capture.buffers[binding];
        if(!range.buffer || range.buffer->mapping.blocks_use()){error(0x502);return {};}
        const auto stride=layout.strides[binding];
        const auto size=std::uint64_t{range.buffer->contents().size()};
        const auto remaining=range.offset<size?size-range.offset:0;
        const auto length=range.size?std::min(range.size,remaining):remaining;
        const auto records=length/stride;
        admitted=std::min(admitted,records>capture.vertices?records-capture.vertices:0);
        if(records>capture.vertices)origins[binding]=(range.offset+capture.vertices*stride)/sizeof(std::uint32_t);
    }
    targets.vertices=gl_feedback_complete_vertices(admitted,requested,capture.mode);
    if(targets.vertices)for(unsigned binding=0;binding<targets.resources.size();++binding){
        if(!layout.captures_binding(binding))continue;
        const auto first=origins[binding];
        const auto words=layout.strides[binding]/sizeof(std::uint32_t);
        if(first>UINT32_MAX || targets.vertices>(std::uint64_t{UINT32_MAX}+1-first)/words){error(0x505);return {};}
        targets.origins[binding]=static_cast<unsigned>(first);
        targets.resources[binding]=gl_buffer_resource(capture.buffers[binding].buffer);
    }
    return targets;
}

void MetalGl::gl_feedback_written(const GlFeedbackTargets& targets){
    if(!targets.vertices)return;
    auto& capture=gl_.feedback();
    for(unsigned binding=0;binding<targets.resources.size();++binding){
        if(!targets.resources[binding])continue;
        const auto& destination=targets.resources[binding];
        graphics_pending_.push_back(destination);
        auto& output=*capture.buffers[binding].buffer;
        output.storage_gpu_written=true;
        output.storage_mapping_dirty=true;
        ++output.content_generation;
        note_gpu_write(destination);
    }
    capture.vertices+=targets.vertices;
    if(gl_feedback_query_){
        const unsigned width=capture.mode==0?1U:capture.mode==1?2U:3U;
        auto& result=gl_feedback_query_->result;
        result+=std::min(targets.vertices/width,UINT64_MAX-result);
    }
}

bool MetalGl::gl_feedback_draw(const GlBoundStage& vertex,const GlFeedbackDrawPlan& plan,unsigned instances,
    const GlVertexCaptureInputs& inputs,const GlStageBuffers& resources,std::span<const GlDrawTexture> textures,bool& submitted){
    auto& program=*vertex.program;
    const auto& layout=program.feedback;
    auto& native=program.feedback_native;
    NSError* failure=nil;
    const auto pipeline_error=[&]{
        if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-feedback] %s\n",
            failure.localizedDescription.UTF8String ?: "Metal 擷取核心無法建立");
        error(0x502);
        return false;
    };
    if(plan.invocations.empty())return true;
    if(!native.capture){
        const auto library=gl_new_stage_library(device_,layout.capture_msl,vertex.stage->reflection,&failure);
        if(!library)return pipeline_error();
        const auto function=[library newFunctionWithName:[NSString stringWithUTF8String:layout.capture_entry.c_str()]];
        if(!function)return pipeline_error();
        std::array<id<MTLComputePipelineState>,gl_feedback_buffer_count> pack{};
        for(unsigned binding=0;binding<pack.size();++binding){
            if(layout.pack_entries[binding].empty())continue;
            const auto pack_function=[library newFunctionWithName:[NSString stringWithUTF8String:layout.pack_entries[binding].c_str()]];
            if(!pack_function)return pipeline_error();
            pack[binding]=[device_ newComputePipelineStateWithFunction:pack_function error:&failure];
            if(!pack[binding])return pipeline_error();
        }
        native.pack=std::move(pack);
        native.capture=function;
    }
    const auto* variant=gl_vertex_capture_variant(device_,native.capture,vertex.stage->reflection.attributes,
        inputs,layout.index_argument,native.variants,&failure);
    if(!variant || !variant->stride)return pipeline_error();
    const auto& pipeline=*variant;
    const auto requested=std::uint64_t{instances}*plan.gather.size();
    const auto targets=gl_feedback_targets(layout,requested);
    if(!targets)return false;
    const auto admitted=targets->vertices;
    if(admitted>UINT32_MAX || std::uint64_t{plan.invocations.size()}*instances>512U*1024U*1024U/pipeline.stride){
        error(0x505);return false;
    }
    const auto intermediate_size=std::uint64_t{plan.invocations.size()}*instances*pipeline.stride;
    auto intermediate_lease=reserve_gpu_memory(intermediate_size);
    auto intermediate=graphics_scratch_buffer(intermediate_size,false);
    if(!intermediate || !intermediate->buffer)throw std::bad_alloc{};
    const auto index_size=std::span(plan.invocations).size_bytes();
    auto index_lease=reserve_gpu_memory(index_size);
    const auto indices=[device_ newBufferWithBytes:plan.invocations.data() length:index_size options:MTLResourceStorageModeShared];
    if(!indices)throw std::bad_alloc{};
    id<MTLBuffer> gather=nil;
    std::shared_ptr<GpuMemoryReservation> gather_lease;
    if(admitted){
        const auto bytes=std::span(plan.gather).size_bytes();
        gather_lease=reserve_gpu_memory(bytes);
        gather=[device_ newBufferWithBytes:plan.gather.data() length:bytes options:MTLResourceStorageModeShared];
        if(!gather)throw std::bad_alloc{};
    }
    begin_commands(true,"gl_transform_feedback");
    pending_leases_.push_back(std::move(intermediate_lease));
    pending_leases_.push_back(std::move(index_lease));
    if(gather_lease)pending_leases_.push_back(std::move(gather_lease));
    graphics_pending_.push_back(intermediate);
    const auto encoder=[commands_ computeCommandEncoder];
    if(!encoder)throw std::runtime_error("Metal 頂點擷取 encoder 建立失敗");
    MetalEncoderScope scope{encoder};
    ++compute_encoders_;
    [encoder setComputePipelineState:pipeline.state];
    gl_bind_capture_vertices(encoder,inputs);
    gl_bind_stage_resources(*vertex.stage,native.capture,native.arguments,resources,textures,nil,encoder);
    [encoder setBuffer:intermediate->buffer offset:0 atIndex:gl_feedback_capture_argument];
    [encoder setBuffer:indices offset:0 atIndex:layout.index_argument];
    if(!vertex.stage->reflection.attributes.empty())
        [encoder setStageInRegion:MTLRegionMake2D(0,0,plan.invocations.size(),instances)];
    [encoder dispatchThreads:MTLSizeMake(plan.invocations.size(),instances,1)
         threadsPerThreadgroup:MTLSizeMake(std::min<NSUInteger>(64,pipeline.state.maxTotalThreadsPerThreadgroup),1,1)];
    submitted=true;
    ++pending_;
    gl_mark_stage_buffer_writes(std::span(&resources,1));
    gl_mark_stage_image_writes(std::span(&resources,1));
    if(!admitted)return true;
    [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
    for(unsigned binding=0;binding<targets->resources.size();++binding){
        if(!targets->resources[binding])continue;
        const auto& destination=targets->resources[binding];
        const auto& state=native.pack[binding];
        const std::array<unsigned,4> params{static_cast<unsigned>(plan.invocations.size()),
            static_cast<unsigned>(plan.gather.size()),static_cast<unsigned>(admitted),targets->origins[binding]};
        [encoder setComputePipelineState:state];
        [encoder setBuffer:intermediate->buffer offset:0 atIndex:0];
        [encoder setBuffer:metal_resource(destination).buffer offset:0 atIndex:1];
        [encoder setBuffer:gather offset:0 atIndex:2];
        [encoder setBytes:params.data() length:sizeof(params) atIndex:3];
        [encoder dispatchThreads:MTLSizeMake(admitted,1,1)
             threadsPerThreadgroup:MTLSizeMake(std::min<NSUInteger>(64,state.maxTotalThreadsPerThreadgroup),1,1)];
    }
    gl_feedback_written(*targets);
    return true;
}
