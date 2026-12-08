std::array<unsigned,3> MetalGl::gl_compute_local_size_limits()const{
    const auto limits=device_.maxThreadsPerThreadgroup;
    return {static_cast<unsigned>(std::min<NSUInteger>(limits.width,gl_compute_local_limits[0])),
        static_cast<unsigned>(std::min<NSUInteger>(limits.height,gl_compute_local_limits[1])),
        static_cast<unsigned>(std::min<NSUInteger>(limits.depth,gl_compute_local_limits[2]))};
}

unsigned MetalGl::gl_compute_max_invocations()const{
    return gl_compute_local_size_limits().front();
}

std::uint64_t MetalGl::gl_compute_limits(std::span<const std::uint64_t> args,std::span<std::uint8_t> output){
    if(args.size()<2 || output.size()<sizeof(double))return 0;
    const auto pname=static_cast<unsigned>(args[0]);
    if(!gl_compute_indexed_limit(pname)){error(0x500);return 0;}
    const auto axis=args[1];
    if(axis>=gl_compute_local_limits.size()){error(0x501);return 0;}
    const double value=pname==gl_compute_workgroup_count?gl_compute_group_limit:gl_compute_local_size_limits()[axis];
    std::memcpy(output.data(),&value,sizeof(value));
    return 1;
}

void MetalGl::gl_dispatch_compute(GlOperation op,std::span<const std::uint64_t> args){
    const bool indirect=op==GlOperation::DispatchComputeIndirect;
    const auto offset=indirect?std::bit_cast<std::int64_t>(args[0]):0;
    std::shared_ptr<GlBuffer> indirect_buffer;
    MTLSize groups{};
    if(indirect){
        if(offset<0 || offset%4){error(0x501);return;}
        indirect_buffer=gl_buffer(gl_dispatch_indirect_buffer);
        if(!indirect_buffer || indirect_buffer->mapping.blocks_use()){error(0x502);return;}
        const auto size=indirect_buffer->contents().size();
        if(static_cast<std::uint64_t>(offset)>size || size-static_cast<std::uint64_t>(offset)<sizeof(std::uint32_t)*3){
            error(0x502);
            return;
        }
    }else{
        groups=MTLSizeMake(args[0],args[1],args[2]);
        if(groups.width>gl_compute_group_limit || groups.height>gl_compute_group_limit || groups.depth>gl_compute_group_limit){
            error(0x501);
            return;
        }
    }

    auto* program=gl_.current.get();
    if(!program && gl_.pipeline){
        program=gl_.pipelines.at(gl_.pipeline).stages[gl_shader_stage_index(gl_compute_shader)].program.get();
        if(program && !program->linked_separable){error(0x502);return;}
    }
    const auto executable=gl_select_bound_stage(program,gl_compute_shader);
    if(!executable.stage || !executable.stage->compute || !gl_program_validation_error(*program).empty()){
        error(0x502);
        return;
    }
    if(!indirect && (!groups.width || !groups.height || !groups.depth))return;

    const std::array stages{executable};
    std::array<GlStageBuffers,1> buffers;
    if(!gl_prepare_stage_images(stages,buffers))return;
    if(!gl_prepare_stage_buffers(stages,buffers))return;
    std::array<GlDrawTexture,gl_texture_unit_count> textures{};
    std::vector<GlTextureSnapshot> snapshots;
    if(!gl_prepare_stage_textures(stages,textures,GlAttachmentRoots{},snapshots))return;
    const auto arguments=indirect_buffer?gl_buffer_resource(indirect_buffer):nullptr;

    auto& stage=*executable.stage;
    const auto& local=stage.reflection.workgroup_size;
    const auto threads=MTLSizeMake(local[0],local[1],local[2]);
    auto encoder=compute_encoder();
    compute_order(encoder,nullptr);
    [encoder setComputePipelineState:stage.compute];
    gl_bind_stage_resources(stage,stage.function,stage.arguments,buffers.front(),textures,nil,encoder);
    if(indirect){
        graphics_pending_.push_back(arguments);
        [encoder dispatchThreadgroupsWithIndirectBuffer:metal_resource(arguments).buffer
            indirectBufferOffset:static_cast<NSUInteger>(offset) threadsPerThreadgroup:threads];
    }else{
        [encoder dispatchThreadgroups:groups threadsPerThreadgroup:threads];
    }
    gl_mark_stage_buffer_writes(buffers);
    gl_mark_stage_image_writes(buffers);
    ++pending_;
    batch_commit();
}
