std::optional<GlTessellatedPatches> MetalGl::gl_tessellate_draw(const GlBoundStage& vertex,const GlBoundStage& control,
    const GlslTessellationLayout& layout,GlTessellationNative& native,
    const GlVertexCaptureInputs& inputs,std::span<const std::uint32_t> indices,unsigned instances,
    const GlStageBuffers& vertex_buffers,const GlStageBuffers* control_buffers,std::span<const GlDrawTexture> textures,
    bool& submitted){
    auto& vertex_code=*vertex.executable();
    NSError* failure=nil;
    const auto pipeline_error=[&]()->std::optional<GlTessellatedPatches>{
        if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-tessellation] %s\n",
            failure.localizedDescription.UTF8String ?: "Metal 細分管線無法建立");
        error(0x502);
        return {};
    };
    const auto* capture=gl_vertex_capture_variant(device_,vertex_code.function,vertex.stage->reflection.attributes,
        inputs,layout.vertex_index_buffer,native.variants,&failure);
    if(!capture)return pipeline_error();
    if(control.stage && !native.control){
        auto descriptor=[MTLComputePipelineDescriptor new];
        descriptor.computeFunction=control.executable()->function;
        MTLComputePipelineReflection* reflection=nil;
        const auto pipeline=[device_ newComputePipelineStateWithDescriptor:descriptor
            options:MTLPipelineOptionArgumentInfo|MTLPipelineOptionBufferTypeInfo reflection:&reflection error:&failure];
        if(!pipeline)return pipeline_error();
        const auto points=gl_capture_buffer_stride(reflection,gl_tess_output_buffer);
        const auto patches=gl_capture_buffer_stride(reflection,gl_tess_patch_output_buffer);
        if(!points || !patches || pipeline.maxTotalThreadsPerThreadgroup<layout.control_points)
            return pipeline_error();
        native.control_stride=*points;
        native.patch_stride=*patches;
        native.control=pipeline;
    }
    if(!native.factors){
        const auto library=gl_new_stage_library(device_,layout.factor_msl,vertex.stage->reflection,&failure);
        if(!library)return pipeline_error();
        const auto function=[library newFunctionWithName:[NSString stringWithUTF8String:layout.factor_entry.c_str()]];
        if(!function)return pipeline_error();
        native.factors=[device_ newComputePipelineStateWithFunction:function error:&failure];
        if(!native.factors)return pipeline_error();
    }

    GlTessellatedPatches result;
    result.input_count=gl_.patch.vertices;
    result.output_count=layout.control_points?layout.control_points:result.input_count;
    result.patches=static_cast<unsigned>(indices.size()/result.input_count);
    result.instances=instances;
    result.default_levels=!control.stage;
    result.primitive_mode=gl_tess_primitive_mode(layout.domain,layout.point_mode);
    result.control_stride=control.stage?native.control_stride:capture->stride;
    result.patch_stride=control.stage?native.patch_stride:0;
    const bool expanded=layout.expands_primitives();
    result.factor_stride=expanded?0U:layout.domain==GlTessellationDomain::triangles?
        sizeof(MTLTriangleTessellationFactorsHalf):sizeof(MTLQuadTessellationFactorsHalf);
    if(expanded)result.range_stride=layout.domain==GlTessellationDomain::isolines?
        sizeof(GlIsolinePatchRange):sizeof(GlTessellationPointRange);
    const auto blocks=expanded?gl_tess_batches(result.patches):0U;
    static_assert(sizeof(MTLDrawPrimitivesIndirectArguments)==4*sizeof(std::uint32_t));
    const auto patches=std::uint64_t{result.patches}*instances;
    constexpr unsigned limit=512U*1024U*1024U;
    if((capture->stride && std::uint64_t{indices.size()}*instances>limit/capture->stride) ||
       (result.control_stride && patches*result.output_count>limit/result.control_stride) ||
       (result.patch_stride && patches>limit/result.patch_stride) ||
       (expanded && patches>limit/result.range_stride) ||
       patches>limit/sizeof(GlPatchLevels) || indices.size_bytes()>limit){
        error(0x505);
        return {};
    }
    result.scratch=std::make_shared<GlTessellationScratch>();
    const auto scratch=[&](std::uint64_t bytes,bool shared=false)->id<MTLBuffer>{
        if(!bytes)return nil;
        const auto slot=result.scratch->count++;
        result.scratch->leases[slot]=reserve_gpu_memory(bytes);
        auto& item=result.scratch->buffers[slot];
        item=graphics_scratch_buffer(bytes,shared);
        if(!item || !item->buffer)throw std::bad_alloc{};
        return item->buffer;
    };
    auto index_lease=reserve_gpu_memory(indices.size_bytes());
    const auto index_buffer=[device_ newBufferWithBytes:indices.data() length:indices.size_bytes() options:MTLResourceStorageModeShared];
    if(!index_buffer)throw std::bad_alloc{};
    const auto vertices=scratch(std::uint64_t{indices.size()}*instances*capture->stride);
    result.control_points=control.stage?scratch(patches*result.output_count*result.control_stride):vertices;
    result.patch_constants=scratch(patches*result.patch_stride);
    const auto raw_size=patches*sizeof(GlPatchLevels);
    result.raw_factors=scratch(raw_size);
    if(expanded){
        result.expanded_ranges=scratch(patches*result.range_stride);
        result.expanded_arguments=scratch(std::uint64_t{blocks}*instances*sizeof(MTLDrawPrimitivesIndirectArguments),layout.feedback);
    }else result.hardware_factors=scratch(patches*result.factor_stride);

    begin_commands(true,"gl_tessellation");
    graphics_pending_.push_back(result.scratch);
    pending_leases_.push_back(std::move(index_lease));
    if(control.stage){
        // 未寫入的係數在 GL 中未定義；將回收的 GPU 緩衝歸零，避免讀到上一個批次的係數。
        const auto blit=[commands_ blitCommandEncoder];
        if(!blit)throw std::runtime_error("Metal 細分係數初始化 encoder 建立失敗");
        MetalEncoderScope scope{blit};
        [blit fillBuffer:result.raw_factors range:NSMakeRange(0,raw_size) value:0];
    }
    const auto encoder=[commands_ computeCommandEncoder];
    if(!encoder)throw std::runtime_error("Metal 細分運算 encoder 建立失敗");
    MetalEncoderScope scope{encoder};
    ++compute_encoders_;
    [encoder setComputePipelineState:capture->state];
    gl_bind_capture_vertices(encoder,inputs);
    gl_bind_stage_resources(*vertex.stage,vertex_code.function,vertex_code.arguments,vertex_buffers,textures,nil,encoder,
                            vertex.has_default_uniforms());
    [encoder setBuffer:index_buffer offset:0 atIndex:layout.vertex_index_buffer];
    if(vertices)[encoder setBuffer:vertices offset:0 atIndex:gl_feedback_capture_argument];
    if(!vertex.stage->reflection.attributes.empty())
        [encoder setStageInRegion:MTLRegionMake2D(0,0,indices.size(),instances)];
    [encoder dispatchThreads:MTLSizeMake(indices.size(),instances,1)
         threadsPerThreadgroup:MTLSizeMake(std::min<NSUInteger>(64,capture->state.maxTotalThreadsPerThreadgroup),1,1)];
    submitted=true;
    ++pending_;
    gl_mark_stage_buffer_writes(std::span(&vertex_buffers,1));
    gl_mark_stage_image_writes(std::span(&vertex_buffers,1));
    if(control.stage){
        [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers|MTLBarrierScopeTextures];
        [encoder setComputePipelineState:native.control];
        auto& control_code=*control.executable();
        gl_bind_stage_resources(*control.stage,control_code.function,control_code.arguments,*control_buffers,textures,nil,encoder,
                                control.has_default_uniforms());
        const std::array params{result.input_count,result.patches};
        [encoder setBytes:params.data() length:sizeof(params) atIndex:gl_tess_params_buffer];
        const auto width=result.output_count*(native.control.maxTotalThreadsPerThreadgroup/result.output_count);
        const auto threads=std::uint64_t{result.patches}*result.output_count;
        for(unsigned instance=0;instance<instances;++instance){
            const auto first=std::uint64_t{instance}*result.patches;
            if(vertices)[encoder setBuffer:vertices offset:std::uint64_t{instance}*indices.size()*capture->stride atIndex:gl_tess_input_buffer];
            if(result.control_points)[encoder setBuffer:result.control_points
                offset:first*result.output_count*result.control_stride atIndex:gl_tess_output_buffer];
            if(result.patch_constants)[encoder setBuffer:result.patch_constants
                offset:first*result.patch_stride atIndex:gl_tess_patch_output_buffer];
            [encoder setBuffer:result.raw_factors offset:first*sizeof(GlPatchLevels) atIndex:gl_tess_raw_factor_buffer];
            [encoder dispatchThreads:MTLSizeMake(threads,1,1) threadsPerThreadgroup:MTLSizeMake(std::min<std::uint64_t>(threads,width),1,1)];
        }
        gl_mark_stage_buffer_writes(std::span(control_buffers,1));
        gl_mark_stage_image_writes(std::span(control_buffers,1));
        [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
    }
    struct FactorArgs {std::uint32_t count,has_control;GlPatchLevels defaults;};
    static_assert(sizeof(FactorArgs)==8+6*sizeof(float));
    const FactorArgs parameters{expanded?result.patches:static_cast<std::uint32_t>(patches),control.stage?1U:0U,gl_.patch.defaults};
    [encoder setComputePipelineState:native.factors];
    [encoder setBuffer:result.raw_factors offset:0 atIndex:0];
    [encoder setBuffer:expanded?result.expanded_ranges:result.hardware_factors offset:0 atIndex:1];
    [encoder setBytes:&parameters length:sizeof(parameters) atIndex:2];
    if(expanded)[encoder setBuffer:result.expanded_arguments offset:0 atIndex:3];
    [encoder dispatchThreads:MTLSizeMake(expanded?blocks:patches,expanded?instances:1,1)
         threadsPerThreadgroup:MTLSizeMake(std::min<NSUInteger>(64,native.factors.maxTotalThreadsPerThreadgroup),1,1)];
    return result;
}

GlTessellationReplay MetalGl::gl_tessellation_replay(const GlBoundStage& evaluation,GlTessellationEvaluation& native,
    const GlTessellatedPatches& draw,const GlStageBuffers& resources,std::span<const GlDrawTexture> textures,
    bool capturing,bool flipped){
    // GPU 先決定有效圖元數。CPU 只讀取每批計數，求值結果與擷取資料均留在 GPU。
    flush(true);
    if(reset_.lost())return {};
    const auto* arguments=static_cast<const MTLDrawPrimitivesIndirectArguments*>(draw.expanded_arguments.contents);
    const auto blocks=gl_tess_batches(draw.patches);
    const auto batches=std::uint64_t{blocks}*draw.instances;
    std::uint64_t vertices=0;
    for(std::uint64_t i=0;i<batches;++i)vertices+=arguments[i].vertexCount;
    if(!vertices)return {};

    const auto& feedback=evaluation.program->feedback;
    GlFeedbackTargets targets;
    if(capturing){
        auto bound=gl_feedback_targets(feedback,vertices);
        if(!bound)return {};
        targets=std::move(*bound);
    }
    if(!native.state){
        const auto& stage=evaluation.executable()->reflection;
        NSError* failure=nil;
        const auto library=gl_new_stage_library(device_,flipped?stage.flipped_msl:stage.msl,stage,&failure);
        const auto entry=feedback.tessellation_raw_prefix+"evaluate";
        const auto function=[library newFunctionWithName:[NSString stringWithUTF8String:entry.c_str()]];
        MTLComputePipelineReflection* reflection=nil;
        const auto state=function?[device_ newComputePipelineStateWithFunction:function
            options:MTLPipelineOptionArgumentInfo|MTLPipelineOptionBufferTypeInfo reflection:&reflection error:&failure]:nil;
        const auto stride=gl_capture_buffer_stride(reflection,gl_feedback_capture_argument);
        if(!state || !stride || !*stride){
            if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-tessellation] %s\n",
                failure.localizedDescription.UTF8String ?: "Metal 細分擷取缺少求值運算入口或緩衝步距");
            error(0x502);
            return {};
        }
        native.function=function;
        native.state=state;
        native.stride=*stride;
    }
    const auto maximum=std::min<std::uint64_t>(device_.maxBufferLength,512U*1024U*1024U);
    if(vertices>maximum/native.stride){error(0x505);return {};}
    const auto bytes=vertices*native.stride;
    GlTessellationReplay replay{graphics_scratch_buffer(bytes,false),reserve_gpu_memory(bytes),native.stride};
    if(!replay.output || !replay.output->buffer)throw std::bad_alloc{};

    begin_commands(true,"gl_tessellation_evaluation");
    graphics_pending_.push_back(draw.scratch);
    graphics_pending_.push_back(replay.output);
    pending_leases_.push_back(replay.lease);
    const auto encoder=[commands_ computeCommandEncoder];
    if(!encoder)throw std::runtime_error("Metal 細分求值 encoder 建立失敗");
    MetalEncoderScope scope{encoder};
    ++compute_encoders_;
    [encoder setComputePipelineState:native.state];
    gl_bind_stage_resources(*evaluation.stage,native.function,native.arguments,resources,textures,nil,encoder,
                            evaluation.has_default_uniforms());
    if(draw.default_levels)[encoder setBytes:&draw.output_count length:sizeof(draw.output_count) atIndex:gl_tess_params_buffer];
    for(unsigned binding=0;binding<targets.resources.size();++binding){
        if(!feedback.captures_binding(binding))continue;
        const auto& resource=targets.resources[binding];
        const auto buffer=resource?metal_resource(resource).buffer:replay.output->buffer;
        [encoder setBuffer:buffer offset:0 atIndex:gl_tess_feedback_buffer+binding];
    }
    const auto width=std::min<NSUInteger>(64,native.state.maxTotalThreadsPerThreadgroup);
    std::uint64_t first_vertex=0,captured=0;
    for(unsigned instance=0;instance<draw.instances;++instance){
        const auto first=std::uint64_t{instance}*draw.patches;
        if(draw.control_points)[encoder setBuffer:draw.control_points
            offset:first*draw.output_count*draw.control_stride atIndex:gl_tess_input_buffer];
        if(draw.patch_constants)[encoder setBuffer:draw.patch_constants
            offset:first*draw.patch_stride atIndex:gl_tess_patch_input_buffer];
        [encoder setBuffer:draw.raw_factors offset:first*sizeof(GlPatchLevels) atIndex:gl_tess_raw_factor_buffer];
        for(unsigned block=0;block<blocks;++block){
            const auto count=arguments[std::uint64_t{instance}*blocks+block].vertexCount;
            if(!count)continue;
            const auto patch=block*gl_tess_batch_patches;
            // 細分圖元的平面內插頂點由實作選擇，擷取與光柵化共用固定順序。
            const std::array batch{patch,std::min(draw.patches-patch,gl_tess_batch_patches),0U};
            [encoder setBuffer:draw.expanded_ranges offset:(first+patch)*draw.range_stride atIndex:gl_tess_ranges_buffer];
            [encoder setBytes:batch.data() length:sizeof(batch) atIndex:gl_tess_batch_buffer];
            std::array<unsigned,gl_feedback_buffer_count+1> capture{};
            if(captured<targets.vertices){
                capture[0]=static_cast<unsigned>(std::min<std::uint64_t>(count,targets.vertices-captured));
                for(unsigned binding=0;binding<feedback.strides.size();++binding)
                    capture[binding+1]=static_cast<unsigned>(targets.origins[binding]+captured*(feedback.strides[binding]/4));
                captured+=capture[0];
            }
            [encoder setBytes:capture.data() length:sizeof(capture) atIndex:gl_tess_feedback_parameters];
            [encoder setBuffer:replay.output->buffer offset:first_vertex*replay.stride atIndex:gl_feedback_capture_argument];
            [encoder dispatchThreads:MTLSizeMake(count,1,1) threadsPerThreadgroup:MTLSizeMake(width,1,1)];
            first_vertex+=count;
        }
    }
    ++pending_;
    gl_feedback_written(targets);
    gl_mark_stage_buffer_writes(std::span(&resources,1));
    gl_mark_stage_image_writes(std::span(&resources,1));
    return replay;
}

static MTLPrimitiveType gl_metal_tessellation_primitive(unsigned mode){
    return mode==0?MTLPrimitiveTypePoint:mode==1?MTLPrimitiveTypeLine:MTLPrimitiveTypeTriangle;
}

static void gl_encode_tessellated_patches(id<MTLRenderCommandEncoder> encoder,const GlTessellatedPatches& draw,bool reverse_lines){
    if(draw.default_levels)[encoder setVertexBytes:&draw.output_count length:sizeof(draw.output_count) atIndex:gl_tess_params_buffer];
    const auto blocks=draw.expanded_arguments?gl_tess_batches(draw.patches):0U;
    // 每個實例的 gl_PrimitiveID 從 0 起算，求值階段的輸入緩衝也用同一個局部索引。
    for(unsigned instance=0;instance<draw.instances;++instance){
        const auto first=std::uint64_t{instance}*draw.patches;
        if(draw.control_points)[encoder setVertexBuffer:draw.control_points
            offset:first*draw.output_count*draw.control_stride atIndex:gl_tess_input_buffer];
        if(draw.patch_constants)[encoder setVertexBuffer:draw.patch_constants
            offset:first*draw.patch_stride atIndex:gl_tess_patch_input_buffer];
        [encoder setVertexBuffer:draw.raw_factors offset:first*sizeof(GlPatchLevels) atIndex:gl_tess_raw_factor_buffer];
        if(blocks){
            const auto mode=gl_metal_tessellation_primitive(draw.primitive_mode);
            for(unsigned block=0;block<blocks;++block){
                const auto patch=block*gl_tess_batch_patches;
                const std::array parameters{patch,std::min(draw.patches-patch,gl_tess_batch_patches),reverse_lines?1U:0U};
                [encoder setVertexBuffer:draw.expanded_ranges offset:(first+patch)*draw.range_stride atIndex:gl_tess_ranges_buffer];
                [encoder setVertexBytes:parameters.data() length:sizeof(parameters) atIndex:gl_tess_batch_buffer];
                [encoder drawPrimitives:mode indirectBuffer:draw.expanded_arguments
                    indirectBufferOffset:(std::uint64_t{instance}*blocks+block)*sizeof(MTLDrawPrimitivesIndirectArguments)];
            }
            continue;
        }
        [encoder setTessellationFactorBuffer:draw.hardware_factors offset:first*draw.factor_stride instanceStride:0];
        [encoder drawPatches:draw.output_count patchStart:0 patchCount:draw.patches patchIndexBuffer:nil patchIndexBufferOffset:0
            instanceCount:1 baseInstance:0];
    }
}
