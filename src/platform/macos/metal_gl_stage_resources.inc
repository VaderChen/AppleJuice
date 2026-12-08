// 繪圖與運算管線共用 OpenGL 的緩衝區、取樣器配置與 GPU 資源生命週期。
bool MetalGl::gl_prepare_stage_buffers(std::span<const GlBoundStage> stages,std::span<GlStageBuffers> resources){
    for(unsigned s=0;s<stages.size();++s){
        const auto resolve=[&](const GlIndexedBuffer& binding,unsigned argument,unsigned required,bool writable){
            if(!binding.buffer || binding.buffer->mapping.blocks_use()){error(0x502);return false;}
            const auto capacity=binding.buffer->contents().size();
            if(binding.offset>=capacity){error(0x502);return false;}
            const auto available=capacity-binding.offset;
            const auto length=binding.size?std::min(binding.size,available):available;
            if(length<required){error(0x502);return false;}
            resources[s].storage.push_back({binding.buffer,{},static_cast<NSUInteger>(binding.offset),
                argument,static_cast<unsigned>(length),writable});
            return true;
        };
        const auto& storage_layouts=stages[s].program->storage_blocks;
        for(const auto& slot:stages[s].stage->storage){
            const auto& storage=storage_layouts[slot.block];
            const auto& binding=gl_.storage_bindings[storage.binding];
            if(!resolve(binding,slot.argument,std::max(storage.data_size,slot.data_size),slot.writable))return false;
        }
        const auto& counter_layouts=stages[s].program->atomic_counter_buffers;
        for(const auto& slot:stages[s].stage->reflection.atomic_counter_buffers){
            const auto block=std::ranges::find(counter_layouts,slot.binding,&GlslUniformBlock::binding);
            if(block==counter_layouts.end()){error(0x502);return false;}
            if(!resolve(gl_.atomic_counter_bindings[slot.binding],slot.argument,block->data_size,slot.writable))return false;
        }
    }
    // 同一緩衝區可能同時作為 SSBO、uniform 或間接參數。先建立可寫 backing，再取得所有原生參考。
    for(auto& stage:resources)for(auto& binding:stage.storage)
        if(binding.writable)gl_make_storage_writable(binding.buffer);
    for(unsigned s=0;s<stages.size();++s){
        const auto& blocks=stages[s].stage->blocks;
        const auto& layouts=stages[s].program->uniform_blocks;
        for(unsigned i=0;i<blocks.size();++i){
            const auto& block=blocks[i];
            auto& resolved=resources[s].uniforms[i];
            if(block.block<layouts.size()){
                const auto& uniform=layouts[block.block];
                const auto& binding=gl_.uniform_bindings[uniform.binding];
                if(binding.buffer){
                    if(binding.buffer->mapping.blocks_use()){error(0x502);return false;}
                    const auto length=binding.buffer->contents().size();
                    const auto required=std::max(uniform.data_size,block.data_size);
                    if(length && binding.offset<=length && required<=length-binding.offset &&
                       (!binding.size || required<=binding.size)){
                        resolved.resource=gl_buffer_resource(binding.buffer);
                        resolved.buffer=metal_resource(resolved.resource).buffer;
                        resolved.offset=static_cast<NSUInteger>(binding.offset);
                    }
                }
            }
            // 規格允許未完整配置時得到未定義值。使用零值資源，避免 Metal 對無效範圍解參照。
            if(!resolved.buffer)resolved.buffer=gl_uniform_zero_buffer();
        }
        for(auto& binding:resources[s].storage)binding.resource=gl_buffer_resource(binding.buffer);
    }
    return true;
}

bool MetalGl::gl_prepare_stage_textures(std::span<const GlBoundStage> stages,std::span<GlDrawTexture> sampled_textures,
    const GlAttachmentRoots& roots,std::vector<GlTextureSnapshot>& snapshots){
    for(const auto& bound:stages){
        const auto& stage=*bound.stage;
        for(unsigned s=0;s<stage.reflection.samplers.size();++s){
            const auto& sampler=stage.reflection.samplers[s];
            for(const auto value:stage.units[s]){
                auto& binding=sampled_textures[static_cast<unsigned>(value)];
                if(!binding.native && !gl_prepare_draw_texture(binding,sampler,static_cast<unsigned>(value),roots,snapshots))return false;
            }
        }
    }
    return true;
}

void MetalGl::gl_mark_stage_buffer_writes(std::span<const GlStageBuffers> resources){
    for(const auto& stage:resources)for(const auto& binding:stage.storage){
        if(!binding.writable)continue;
        binding.buffer->storage_gpu_written=true;
        binding.buffer->storage_mapping_dirty=true;
        ++binding.buffer->content_generation;
        note_gpu_write(binding.resource);
    }
}

void MetalGl::gl_bind_stage_resources(GlProgramStage& stage,id<MTLFunction> function,id<MTLArgumentEncoder> __strong& cached,
    const GlStageBuffers& buffers,std::span<const GlDrawTexture> textures,
    id<MTLRenderCommandEncoder> render,id<MTLComputeCommandEncoder> compute,bool default_uniforms){
    const bool vertex_stage=stage.reflection.stage!=gl_fragment_shader;
    const auto set_buffer=[&](id<MTLBuffer> buffer,NSUInteger offset,NSUInteger index){
        if(compute)[compute setBuffer:buffer offset:offset atIndex:index];
        else if(vertex_stage)[render setVertexBuffer:buffer offset:offset atIndex:index];
        else [render setFragmentBuffer:buffer offset:offset atIndex:index];
    };
    const auto set_bytes=[&](const void* bytes,NSUInteger length,NSUInteger index){
        if(compute)[compute setBytes:bytes length:length atIndex:index];
        else if(vertex_stage)[render setVertexBytes:bytes length:length atIndex:index];
        else [render setFragmentBytes:bytes length:length atIndex:index];
    };
    const auto use_read=[&](id<MTLResource> resource){
        if(compute)[compute useResource:resource usage:MTLResourceUsageRead];
        else [render useResource:resource usage:MTLResourceUsageRead];
    };
    std::array<std::uint32_t,gl_storage_buffer_argument+gl_stage_storage_blocks> storage_lengths{};
    for(const auto& storage:buffers.storage){
        const auto native=metal_resource(storage.resource).buffer;
        set_buffer(native,storage.offset,storage.argument);
        graphics_pending_.push_back(storage.resource);
        if(storage.argument<storage_lengths.size())storage_lengths[storage.argument]=storage.length;
    }
    if(stage.reflection.storage_lengths)
        set_bytes(storage_lengths.data(),sizeof(storage_lengths),gl_storage_length_argument);
    for(const auto& image:buffers.images){
        if(compute)[compute setTexture:image.native atIndex:image.argument];
        else if(vertex_stage)[render setVertexTexture:image.native atIndex:image.argument];
        else [render setFragmentTexture:image.native atIndex:image.argument];
        if(image.lease)pending_leases_.push_back(image.lease);
        if(image.resource)graphics_pending_.push_back(image.resource);
    }
    const bool bind_uniforms=default_uniforms && !stage.uniforms.empty();
    if(!bind_uniforms && stage.reflection.samplers.empty() && stage.blocks.empty())return;
    if(!cached)cached=[function newArgumentEncoderWithBufferIndex:0];
    const auto arguments=cached;
    if(!arguments)throw std::runtime_error("Metal GLSL argument encoder 建立失敗");
    auto arguments_lease=reserve_gpu_memory(arguments.encodedLength);
    const auto arguments_buffer=[device_ newBufferWithLength:arguments.encodedLength options:MTLResourceStorageModeShared];
    if(!arguments_buffer)throw std::bad_alloc{};
    [arguments setArgumentBuffer:arguments_buffer offset:0];
    pending_leases_.push_back(std::move(arguments_lease));
    if(bind_uniforms){
        auto lease=reserve_gpu_memory(stage.uniforms.size());
        std::vector<std::uint8_t> snapshot;
        std::span<const std::uint8_t> bytes=stage.uniforms;
        if(!stage.reflection.subroutines.uniforms.empty()){
            snapshot=stage.uniforms;
            gl_subroutine_uniform_bytes(stage.reflection,gl_subroutine_selection(stage).values,snapshot);
            bytes=snapshot;
        }
        const auto buffer=[device_ newBufferWithBytes:bytes.data() length:bytes.size() options:MTLResourceStorageModeShared];
        if(!buffer)throw std::bad_alloc{};
        pending_leases_.push_back(std::move(lease));
        [arguments setBuffer:buffer offset:0 atIndex:stage.reflection.buffer_index];
        use_read(buffer);
    }
    for(unsigned i=0;i<stage.blocks.size();++i){
        const auto& uniform=buffers.uniforms[i];
        [arguments setBuffer:uniform.buffer offset:uniform.offset atIndex:stage.blocks[i].argument];
        use_read(uniform.buffer);
        if(uniform.resource){
            graphics_pending_.push_back(uniform.resource);
            ++gl_.uniform_buffer_bindings;
        }else ++gl_.uniform_buffer_fallbacks;
    }
    for(unsigned s=0;s<stage.reflection.samplers.size();++s){
        const auto& sampler=stage.reflection.samplers[s];
        for(unsigned e=0;e<sampler.count;++e){
            const auto& binding=textures[static_cast<unsigned>(stage.units[s][e])];
            [arguments setTexture:binding.native atIndex:sampler.texture+e];
            use_read(binding.native);
            if(binding.sampler){
                [arguments setSamplerState:binding.sampler->sampler atIndex:sampler.sampler+e];
                // 保留 argument buffer 間接引用的取樣器，直到 GPU 完成。
                graphics_pending_.push_back(binding.sampler);
            }
            if(binding.buffer)graphics_pending_.push_back(binding.buffer);
            if(binding.lease)pending_leases_.push_back(binding.lease);
        }
    }
    set_buffer(arguments_buffer,0,0);
}
