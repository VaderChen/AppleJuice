// 僅序列化可重建的 MSL／反射；不保存 MTLDevice、pipeline、uniform 當前值或宿主指標。
using detail::ShaderResourceReader;
using detail::ShaderResourceWriter;

std::vector<std::uint8_t> encode_shader_resource(const GlslResult& result){
    ShaderResourceWriter out;out.text("glsl-msl-35");out.text(result.log);out.number(static_cast<std::uint32_t>(result.stages.size()));
    for(const auto& stage:result.stages){out.number(stage.stage);out.number(stage.buffer_index);out.number((stage.coverage_input?1U:0U)|(stage.point_coord_input?2U:0U)|(stage.viewport_index?4U:0U)|(stage.flat_inputs?8U:0U)|(stage.sample_builtins?16U:0U)|(stage.color_clamp?32U:0U)|(stage.storage_lengths?64U:0U)|(stage.device_buffer_fence?128U:0U)|(stage.fixed_vertex?256U:0U)|(stage.fixed_fragment?512U:0U));
        for(const auto* text:{&stage.msl,&stage.flipped_msl,&stage.coverage_msl,&stage.sample_msl,&stage.entry,&stage.clip_mask,&stage.point_size_enabled,&stage.point_size_value,&stage.clip_control,&stage.num_samples,&stage.fixed_flat_colors,&stage.fixed_vertex_clamp})out.text(*text);
        for(const auto& parameter:stage.draw_parameters)out.text(parameter);
        for(const auto size:stage.workgroup_size)out.number(size);
        out.data(stage.initial_uniforms);out.number(static_cast<std::uint32_t>(stage.attributes.size()));
        for(const auto& a:stage.attributes){out.text(a.name);out.number(a.location);out.number(a.components);out.number(a.columns);out.number(a.scalar_type);out.number(a.conventional_array);}
        out.number(static_cast<std::uint32_t>(stage.varyings.size()));
        for(const auto& v:stage.varyings){
            out.text(v.name);
            for(const auto value:{v.location,v.component,v.scalar_type,v.width,v.components})out.number(value);
            out.number(v.explicit_location?1U:0U);
        }
        out.number(static_cast<std::uint32_t>(stage.uniforms.size()));for(const auto& u:stage.uniforms){out.text(u.name);for(const auto n:{u.type,u.components,u.columns,u.count,u.offset,u.array_stride,u.matrix_stride})out.number(n);}
        out.number(static_cast<unsigned>(stage.legacy_matrices.size()));
        for(const auto& matrix:stage.legacy_matrices){
            out.number(matrix.uniform);out.number(static_cast<unsigned>(matrix.state));out.number(static_cast<unsigned>(matrix.form));
        }
        out.number(static_cast<std::uint32_t>(stage.uniform_blocks.size()));
        for(const auto& block:stage.uniform_blocks){
            out.text(block.name);out.number(block.argument);out.number(block.count);out.number(block.data_size);
        }
        out.number(static_cast<std::uint32_t>(stage.storage_blocks.size()));
        for(const auto& block:stage.storage_blocks){
            out.text(block.name);out.number(block.argument);out.number(block.count);out.number(block.data_size);
            out.number(block.writable?1U:0U);
        }
        out.number(static_cast<unsigned>(stage.atomic_counter_buffers.size()));
        for(const auto& block:stage.atomic_counter_buffers){
            out.number(block.argument);out.number(block.binding);out.number(block.writable?1U:0U);
        }
        out.number(static_cast<std::uint32_t>(stage.samplers.size()));for(const auto& s:stage.samplers){out.text(s.name);out.number(s.texture);out.number(s.sampler);out.number(s.count);out.number(s.type);}
        out.number(static_cast<unsigned>(stage.images.size()));
        for(const auto& image:stage.images){
            out.text(image.name);
            for(const auto value:{image.argument,image.count,image.type,image.format,image.access,image.first_unit})
                out.number(value);
        }
        out.number(static_cast<std::uint32_t>(stage.fragment_outputs.size()));
        for(const auto& output:stage.fragment_outputs){
            out.text(output.name);out.number(output.binding.location);out.number(output.binding.index);out.number(output.array_size);
        }
        const auto& subroutines=stage.subroutines;
        out.text(subroutines.selector_prefix);
        out.number(subroutines.locations);
        out.number(static_cast<unsigned>(subroutines.functions.size()));
        for(const auto& name:subroutines.functions)out.text(name);
        out.number(static_cast<unsigned>(subroutines.uniforms.size()));
        for(const auto& uniform:subroutines.uniforms){
            out.text(uniform.name);
            out.text(uniform.selector);
            out.number(uniform.location);
            out.number(uniform.count);
            out.number(static_cast<unsigned>(uniform.dimensions.size()));
            for(const auto dimension:uniform.dimensions)out.number(dimension);
            out.number(static_cast<unsigned>(uniform.compatible.size()));
            for(const auto index:uniform.compatible)out.number(index);
        }
        const auto& ir=stage.interface_ir;
        out.number(static_cast<std::uint32_t>(ir.words.size()));
        if(!ir.words.empty()){
            for(const auto word:ir.words)out.number(word);
            out.text(ir.default_block);
            for(const auto* declarations:{&ir.explicit_inputs,&ir.explicit_outputs}){
                out.number(static_cast<std::uint32_t>(declarations->size()));
                for(const auto& name:*declarations)out.text(name);
            }
            if(stage.stage==gl_fragment_shader){
                out.number(ir.legacy_fragment_outputs);
                out.text(ir.raster_legacy_prefix);
            }
        }
    }
    for(const auto* variables:{&result.active_uniforms,&result.active_attributes}){
        out.number(static_cast<std::uint32_t>(variables->size()));
        for(const auto& variable:*variables){
            out.text(variable.name);out.number(variable.type);out.number(variable.count);out.number(variable.stages);
            for(auto value:{variable.block,variable.offset,variable.array_stride,variable.matrix_stride,variable.row_major,
                            variable.location,variable.atomic_counter_buffer})
                out.number(std::bit_cast<std::uint32_t>(value));
        }
    }
    out.number(static_cast<std::uint32_t>(result.buffer_variables.size()));
    for(const auto& variable:result.buffer_variables){
        const auto& member=variable.member;
        out.text(member.name);out.number(member.type);out.number(member.count);out.number(member.stages);
        for(auto value:{member.block,member.offset,member.array_stride,member.matrix_stride,member.row_major,
                       variable.top_level_array_size,variable.top_level_array_stride})
            out.number(std::bit_cast<std::uint32_t>(value));
    }
    for(const auto* blocks:{&result.uniform_blocks,&result.storage_blocks,&result.atomic_counter_buffers}){
        out.number(static_cast<std::uint32_t>(blocks->size()));
        for(const auto& block:*blocks){
            out.text(block.name);out.number(block.data_size);out.number(block.binding);out.number(block.stages);
            out.number(static_cast<std::uint32_t>(block.uniforms.size()));
            for(auto index:block.uniforms)out.number(index);
        }
    }
    for(const auto* variables:{&result.program_inputs,&result.program_outputs}){
        out.number(static_cast<std::uint32_t>(variables->size()));
        for(const auto& variable:*variables){
            out.text(variable.name);
            for(auto value:{variable.type,variable.count,variable.stages,variable.location_stride})out.number(value);
            for(auto value:{variable.location,variable.component,variable.color_index})out.number(std::bit_cast<std::uint32_t>(value));
        }
    }
    out.number(result.feedback.mode);
    for(const auto stride:result.feedback.strides)out.number(stride);
    out.number(static_cast<unsigned>(result.feedback.varyings.size()));
    for(const auto& varying:result.feedback.varyings){
        out.text(varying.name);
        for(const auto value:{varying.type,varying.count,varying.binding,varying.offset})out.number(value);
    }
    out.text(result.feedback.capture_msl);
    out.text(result.feedback.capture_entry);
    out.text(result.feedback.capture_log);
    for(const auto& entry:result.feedback.pack_entries)out.text(entry);
    out.number(result.feedback.index_argument);
    out.text(result.feedback.tessellation_raw_prefix);
    out.number(result.feedback.tessellation_bindings);
    const auto& tess=result.tessellation;
    out.number(tess.active?1U:0U);
    out.number(tess.control_points);
    if(tess.active){
        out.number(static_cast<unsigned>(tess.domain));
        out.number(static_cast<unsigned>(tess.spacing));
        out.number((tess.point_mode?1U:0U)|(tess.counterclockwise?2U:0U)|(tess.feedback?4U:0U));
        out.number(tess.vertex_index_buffer);
        out.text(tess.factor_msl);
        out.text(tess.factor_entry);
    }
    return out.bytes;
}
GlslResult decode_shader_resource(std::span<const std::uint8_t> bytes){
    ShaderResourceReader in{bytes};if(in.text()!="glsl-msl-35")throw std::invalid_argument("著色器快取版本不合法");
    GlslResult result;result.log=in.text();const auto stages=in.number();if(stages>gl_shader_stage_count)throw std::invalid_argument("著色器快取 stage 過多");
    unsigned stage_mask=0;
    for(unsigned i=0;i<stages;++i){GlslStage stage;stage.stage=in.number();
        const auto stage_bit=1U<<gl_shader_stage_index(stage.stage);
        if(!gl_supported_shader_stage(stage.stage) || (stage_mask&stage_bit) ||
           (stage.stage==gl_compute_shader && stages!=1))throw std::invalid_argument("著色器快取 stage 不合法");
        stage_mask|=stage_bit;
        stage.buffer_index=in.number();
        const auto flags=in.number();if(flags>1023 || ((flags&4U) && stage.stage!=gl_vertex_shader && stage.stage!=gl_tess_evaluation_shader) ||
           ((flags&56U) && stage.stage!=gl_fragment_shader) ||
           ((flags&256U) && (stage.stage!=gl_fragment_shader || stages!=1)) ||
           ((flags&512U) && (stage.stage!=gl_vertex_shader || stages!=1)))throw std::invalid_argument("著色器快取端點欄位不合法");
        stage.coverage_input=(flags&1U)!=0;stage.point_coord_input=(flags&2U)!=0;stage.viewport_index=(flags&4U)!=0;stage.flat_inputs=(flags&8U)!=0;stage.sample_builtins=(flags&16U)!=0;stage.color_clamp=(flags&32U)!=0;
        stage.storage_lengths=(flags&64U)!=0;
        stage.device_buffer_fence=(flags&128U)!=0;
        stage.fixed_vertex=(flags&256U)!=0;
        stage.fixed_fragment=(flags&512U)!=0;
        stage.msl=in.text();stage.flipped_msl=in.text();stage.coverage_msl=in.text();stage.sample_msl=in.text();stage.entry=in.text();stage.clip_mask=in.text();stage.point_size_enabled=in.text();stage.point_size_value=in.text();stage.clip_control=in.text();stage.num_samples=in.text();stage.fixed_flat_colors=in.text();
        stage.fixed_vertex_clamp=in.text();
        if((!stage.fixed_vertex && !stage.fixed_flat_colors.empty()) || (!stage.fixed_fragment && !stage.fixed_vertex_clamp.empty()))
            throw std::invalid_argument("著色器快取的固定色彩狀態不合法");
        for(auto& parameter:stage.draw_parameters)parameter=in.text();
        for(auto& size:stage.workgroup_size)size=in.number();
        if(stage.stage==gl_compute_shader?!gl_valid_compute_local_size(stage.workgroup_size):
           stage.workgroup_size!=std::array<unsigned,3>{})throw std::invalid_argument("著色器快取的工作群組大小不合法");
        const auto initial=in.data();stage.initial_uniforms.assign(initial.begin(),initial.end());
        const auto attributes=in.count();
        for(unsigned n=0;n<attributes;++n){
            GlslAttribute a;a.name=in.text();a.location=in.number();a.components=in.number();a.columns=in.number();a.scalar_type=in.number();a.conventional_array=in.number();
            if(a.scalar_type<0x1404 || a.scalar_type>0x1406)throw std::invalid_argument("著色器快取頂點屬性型別不合法");
            if(a.conventional_array!=UINT32_MAX && (stage.stage!=gl_vertex_shader || a.columns!=1 || a.scalar_type!=0x1406 ||
               std::ranges::find(gl_fixed_draw_arrays,a.conventional_array)==gl_fixed_draw_arrays.end()))
                throw std::invalid_argument("著色器快取的傳統頂點陣列不合法");
            stage.attributes.push_back(std::move(a));
        }
        const auto varyings=in.count();
        for(unsigned n=0;n<varyings;++n){
            GlslVarying varying{in.text(),in.number(),in.number(),in.number(),in.number(),in.number()};
            const auto explicit_location=in.number();
            if(varying.name.empty() || varying.component>3 || !varying.components || varying.components>4 || explicit_location>1)
                throw std::invalid_argument("著色器快取的跨階段介面不合法");
            varying.explicit_location=explicit_location!=0;
            stage.varyings.push_back(std::move(varying));
        }
        const auto uniforms=in.count();for(unsigned n=0;n<uniforms;++n){GlslUniform u;u.name=in.text();u.type=in.number();u.components=in.number();u.columns=in.number();u.count=in.number();u.offset=in.number();u.array_stride=in.number();u.matrix_stride=in.number();stage.uniforms.push_back(std::move(u));}
        const auto matrices=in.count();
        if(matrices>legacy_matrix_symbols.size())throw std::invalid_argument("著色器快取的傳統矩陣數量不合法");
        for(unsigned n=0;n<matrices;++n){
            const auto slot=in.number();
            const auto state=static_cast<GlslMatrixState>(in.number());
            const auto form=static_cast<GlslMatrixForm>(in.number());
            if(slot>=uniforms || (n && slot<=stage.legacy_matrices.back().uniform) ||
               (stage.stage!=gl_vertex_shader && stage.stage!=gl_fragment_shader) ||
               state>GlslMatrixState::normal_scale || form>GlslMatrixForm::inverse_transpose ||
               (state>=GlslMatrixState::normal && form!=GlslMatrixForm::direct))
                throw std::invalid_argument("著色器快取的傳統矩陣綁定不合法");
            const auto& u=stage.uniforms[slot];
            const unsigned width=state==GlslMatrixState::normal_scale?1:state==GlslMatrixState::normal?3:4;
            const bool texture=state==GlslMatrixState::texture;
            const auto matrix_bytes=std::uint64_t{width-1}*u.matrix_stride+width*sizeof(float);
            if(u.type!=0x1406 || u.components!=width || u.columns!=width || !u.count ||
               (texture?u.count>glsl_legacy_texture_coordinates || u.array_stride<matrix_bytes:u.count!=1) ||
               (width>1 && u.matrix_stride<width*sizeof(float)) ||
               u.offset+std::uint64_t{u.count-1}*u.array_stride+matrix_bytes>stage.initial_uniforms.size())
                throw std::invalid_argument("著色器快取的傳統矩陣配置不合法");
            stage.legacy_matrices.push_back({slot,state,form});
        }
        const auto blocks=in.count();
        unsigned stages_used=0;
        for(unsigned n=0;n<blocks;++n){
            GlslStageUniformBlock block{in.text(),in.number(),in.number(),in.number()};
            if(block.name.empty() || block.argument>1024 || !block.count ||
               block.count>gl_stage_uniform_blocks-stages_used || block.data_size>gl_uniform_block_limit)
                throw std::invalid_argument("著色器快取 uniform block 綁定不合法");
            stages_used+=block.count;
            stage.uniform_blocks.push_back(std::move(block));
        }
        const auto storage_count=in.count();
        if(storage_count>gl_stage_storage_blocks)throw std::invalid_argument("著色器快取 storage block 數量不合法");
        for(unsigned n=0;n<storage_count;++n){
            GlslStageStorageBlock block{in.text(),in.number(),in.number(),in.number()};
            const auto writable=in.number();
            if(block.name.empty() || block.argument<gl_storage_buffer_argument ||
               block.argument>=gl_storage_buffer_argument+gl_stage_storage_blocks || !block.count ||
               block.count>gl_storage_buffer_argument+gl_stage_storage_blocks-block.argument ||
               block.data_size>gl_storage_block_limit || writable>1)
                throw std::invalid_argument("著色器快取 storage block 端點不合法");
            block.writable=writable!=0;
            stage.storage_blocks.push_back(std::move(block));
        }
        const auto counters=in.count();
        if(counters>gl_stage_atomic_counter_buffers)throw std::invalid_argument("著色器快取原子計數器區塊數量不合法");
        for(unsigned n=0;n<counters;++n){
            GlslStageAtomicCounterBuffer block{in.number(),in.number()};
            const auto writable=in.number();
            if(writable>1 || block.binding>=gl_atomic_counter_binding_count || block.argument<gl_atomic_counter_buffer_argument ||
               block.argument>=gl_atomic_counter_buffer_argument+gl_stage_atomic_counter_buffers)
                throw std::invalid_argument("著色器快取原子計數器區塊繫結不合法");
            block.writable=writable!=0;
            stage.atomic_counter_buffers.push_back(block);
        }
        const auto samplers=in.count();for(unsigned n=0;n<samplers;++n){GlslSampler s;s.name=in.text();s.texture=in.number();s.sampler=in.number();s.count=in.number();s.type=in.number();stage.samplers.push_back(std::move(s));}
        const auto images=in.count();
        if(images>gl_stage_image_units)throw std::invalid_argument("著色器快取 storage image 數量不合法");
        for(unsigned n=0;n<images;++n){
            GlslImage image{in.text(),in.number(),in.number(),in.number(),in.number(),in.number(),in.number()};
            if(image.name.empty() || !image.count || image.argument>=gl_stage_image_units ||
               image.count>gl_stage_image_units-image.argument || !gl_image_uniform(image.type) ||
               (image.format && !gl_image_format(image.format)) || !image.access ||
               ((image.access&gl_image_atomic)?
                    (image.access!=gl_image_atomic_access || !gl_image_atomic_type(image.type) || !gl_image_atomic_format(image.format)):
                    image.access>gl_image_read_write) ||
               (image.first_unit!=UINT32_MAX && image.first_unit>=gl_image_unit_count))
                throw std::invalid_argument("著色器快取 storage image 綁定不合法");
            stage.images.push_back(std::move(image));
        }
        const auto outputs=in.count();
        if(outputs && stage.stage!=0x8b30)throw std::invalid_argument("著色器快取片段輸出的 stage 不合法");
        for(unsigned n=0;n<outputs;++n){
            GlslFragmentOutput output{in.text(),{in.number(),in.number()},in.number()};
            const auto limit=output.binding.index?gl_dual_source_draw_buffer_count:gl_draw_buffer_count;
            if(output.name.empty() || output.binding.index>1 || output.binding.location>=limit || output.array_size>limit-output.binding.location)
                throw std::invalid_argument("著色器快取片段輸出不合法");
            stage.fragment_outputs.push_back(std::move(output));
        }
        auto& subroutines=stage.subroutines;
        subroutines.selector_prefix=in.text();
        subroutines.locations=in.number();
        const auto functions=in.count();
        if(subroutines.selector_prefix.size()>4096 || subroutines.locations>gl_subroutine_location_limit ||
           functions>gl_subroutine_function_limit)
            throw std::invalid_argument("著色器快取 subroutine 數量不合法");
        for(unsigned n=0;n<functions;++n){
            auto name=in.text();
            if(name.size()>4096)throw std::invalid_argument("著色器快取 subroutine 名稱過長");
            subroutines.functions.push_back(std::move(name));
        }
        const auto subroutine_uniforms=in.count();
        if(subroutine_uniforms>subroutines.locations || (subroutine_uniforms && subroutines.selector_prefix.empty()))
            throw std::invalid_argument("著色器快取 subroutine uniform 數量不合法");
        std::vector<bool> occupied(subroutines.locations);
        for(unsigned n=0;n<subroutine_uniforms;++n){
            GlslSubroutineUniform uniform{in.text(),in.text(),in.number(),in.number(),{},{}};
            if(uniform.name.empty() || uniform.name.size()>4096 || uniform.selector.size()>4096 ||
               !uniform.selector.starts_with(subroutines.selector_prefix) || !uniform.count ||
               uniform.location>=subroutines.locations || uniform.count>subroutines.locations-uniform.location)
                throw std::invalid_argument("著色器快取 subroutine uniform 位置不合法");
            for(unsigned i=uniform.location;i<uniform.location+uniform.count;++i){
                if(occupied[i])throw std::invalid_argument("著色器快取 subroutine uniform 位置重疊");
                occupied[i]=true;
            }
            const auto dimensions=in.count();
            if(dimensions>4096)throw std::invalid_argument("著色器快取 subroutine uniform 維度過多");
            unsigned count=1;
            for(unsigned i=0;i<dimensions;++i){
                const auto dimension=in.number();
                if(!dimension || dimension>uniform.count/count)
                    throw std::invalid_argument("著色器快取 subroutine uniform 維度不合法");
                count*=dimension;
                uniform.dimensions.push_back(dimension);
            }
            const auto compatible=in.count();
            if(count!=uniform.count || !compatible || compatible>functions)
                throw std::invalid_argument("著色器快取 subroutine uniform 反射不合法");
            for(unsigned i=0;i<compatible;++i){
                const auto index=in.number();
                if(index>=functions || subroutines.functions[index].empty())
                    throw std::invalid_argument("著色器快取 subroutine 函式索引不合法");
                uniform.compatible.push_back(index);
            }
            subroutines.uniforms.push_back(std::move(uniform));
        }
        const auto ir_count=in.number();
        if(ir_count){
            if(ir_count<5 || ir_count>in.bytes.size()/4 || stage.stage==gl_compute_shader)
                throw std::invalid_argument("著色器快取的介面中介碼長度不合法");
            auto& ir=stage.interface_ir;
            ir.words.reserve(ir_count);
            for(unsigned i=0;i<ir_count;++i)ir.words.push_back(in.number());
            if(ir.words[0]!=spv::MagicNumber)throw std::invalid_argument("著色器快取的介面中介碼格式不合法");
            for(unsigned i=5;i<ir_count;){
                const auto count=ir.words[i]>>16;
                if(!count || count>ir_count-i)throw std::invalid_argument("著色器快取的介面中介碼指令不合法");
                i+=count;
            }
            ir.default_block=in.text();
            if(ir.default_block.empty())throw std::invalid_argument("著色器快取的介面 uniform 區塊不合法");
            for(auto* declarations:{&ir.explicit_inputs,&ir.explicit_outputs}){
                const auto count=in.count();
                for(unsigned i=0;i<count;++i)declarations->push_back(in.text());
            }
            if(stage.stage==gl_fragment_shader){
                const auto legacy=in.number();
                if(legacy>1)throw std::invalid_argument("著色器快取的片段輸出旗標不合法");
                ir.legacy_fragment_outputs=legacy!=0;
                ir.raster_legacy_prefix=in.text();
            }
        }
        result.stages.push_back(std::move(stage));
    }
    for(auto* variables:{&result.active_uniforms,&result.active_attributes}){
        const auto count=in.count();variables->reserve(count);
        for(unsigned i=0;i<count;++i){
            GlslActiveVariable variable{in.text(),in.number(),in.number(),in.number()};
            for(auto* value:{&variable.block,&variable.offset,&variable.array_stride,&variable.matrix_stride,
                             &variable.row_major,&variable.location,&variable.atomic_counter_buffer})
                *value=std::bit_cast<std::int32_t>(in.number());
            variables->push_back(std::move(variable));
        }
    }
    const auto buffer_variables=in.count();
    for(unsigned i=0;i<buffer_variables;++i){
        GlslBufferVariable variable{{in.text(),in.number(),in.number(),in.number()}};
        auto& member=variable.member;
        for(auto* value:{&member.block,&member.offset,&member.array_stride,&member.matrix_stride,&member.row_major,
                         &variable.top_level_array_size,&variable.top_level_array_stride})
            *value=std::bit_cast<std::int32_t>(in.number());
        result.buffer_variables.push_back(std::move(variable));
    }
    for(auto* blocks:{&result.uniform_blocks,&result.storage_blocks,&result.atomic_counter_buffers}){
        const bool storage=blocks==&result.storage_blocks;
        const bool atomic=blocks==&result.atomic_counter_buffers;
        const auto members=storage?result.buffer_variables.size():result.active_uniforms.size();
        const auto block_count=in.count();
        if(block_count>2*(atomic?gl_stage_atomic_counter_buffers:storage?gl_stage_storage_blocks:gl_stage_uniform_blocks))
            throw std::invalid_argument("著色器快取 block 數量不合法");
        for(unsigned i=0;i<block_count;++i){
            GlslUniformBlock block{in.text(),in.number(),in.number(),in.number(),{}};
            if(block.name.empty()!=atomic || block.data_size>(atomic?gl_atomic_counter_buffer_limit:
                   storage?gl_storage_block_limit:gl_uniform_block_limit) ||
               block.binding>=(atomic?gl_atomic_counter_binding_count:storage?gl_storage_binding_count:gl_uniform_binding_count))
                throw std::invalid_argument("著色器快取 block 狀態不合法");
            const auto count=in.count();
            for(unsigned j=0;j<count;++j){
                const auto index=in.number();
                if(index>=members)throw std::invalid_argument("著色器快取 block 成員索引不合法");
                block.uniforms.push_back(index);
            }
            blocks->push_back(std::move(block));
        }
    }
    for(const auto& uniform:result.active_uniforms){
        if(uniform.type==gl_unsigned_int_atomic_counter){
            const auto index=uniform.atomic_counter_buffer;
            if(index<0 || static_cast<std::size_t>(index)>=result.atomic_counter_buffers.size() ||
               uniform.offset<0 || uniform.block!=-1 || uniform.location!=-1)
                throw std::invalid_argument("著色器快取原子計數器 uniform 不合法");
        }else if(uniform.atomic_counter_buffer!=-1)throw std::invalid_argument("著色器快取原子計數器索引不合法");
    }
    if(std::ranges::any_of(result.buffer_variables,[&](const auto& variable){
        return variable.member.block<0 || static_cast<unsigned>(variable.member.block)>=result.storage_blocks.size();
    }))throw std::invalid_argument("著色器快取 buffer variable 的 block 不合法");
    for(auto* variables:{&result.program_inputs,&result.program_outputs}){
        const auto count=in.count();variables->reserve(count);
        for(unsigned i=0;i<count;++i){
            GlslProgramVariable variable{in.text(),in.number(),in.number(),in.number(),in.number()};
            for(auto* value:{&variable.location,&variable.component,&variable.color_index})
                *value=std::bit_cast<std::int32_t>(in.number());
            if(variable.name.empty() || !variable.type || !variable.count || !variable.location_stride ||
               variable.location_stride>4 || variable.stages>=(1U<<gl_shader_stage_count) || variable.location< -1 ||
               variable.component< -1 || variable.component>3 || variable.color_index< -1 || variable.color_index>1)
                throw std::invalid_argument("著色器快取的程式介面變數不合法");
            variables->push_back(std::move(variable));
        }
    }
    auto& feedback=result.feedback;
    feedback.mode=in.number();
    if(feedback.mode!=gl_feedback_interleaved && feedback.mode!=gl_feedback_separate)
        throw std::invalid_argument("著色器快取的 transform feedback 模式不合法");
    for(auto& stride:feedback.strides){
        stride=in.number();
        if(stride%4 || stride>gl_feedback_buffer_components*4)
            throw std::invalid_argument("著色器快取的 transform feedback 步幅不合法");
    }
    const auto varyings=in.count();
    if(varyings>gl_feedback_varying_limit)throw std::invalid_argument("著色器快取的 transform feedback 輸出過多");
    for(unsigned index=0;index<varyings;++index){
        GlslFeedbackVarying varying{in.text(),in.number(),in.number(),in.number(),in.number()};
        if(varying.name.empty() || varying.name.size()>gl_feedback_name_limit || varying.binding>=feedback.strides.size() ||
           varying.offset%4 || varying.offset>feedback.strides[varying.binding] ||
           (varying.type?!varying.count:varying.count!=gl_feedback_skipped_components(varying.name)))
            throw std::invalid_argument("著色器快取的 transform feedback 輸出不合法");
        feedback.varyings.push_back(std::move(varying));
    }
    feedback.capture_msl=in.text();
    feedback.capture_entry=in.text();
    feedback.capture_log=in.text();
    for(auto& entry:feedback.pack_entries)entry=in.text();
    feedback.index_argument=in.number();
    feedback.tessellation_raw_prefix=in.text();
    feedback.tessellation_bindings=in.number();
    const bool has_capture=!feedback.capture_msl.empty();
    if(has_capture==feedback.capture_entry.empty() ||
       (has_capture?(feedback.index_argument>=31 || feedback.index_argument==gl_feedback_capture_argument):
        feedback.index_argument!=UINT32_MAX))throw std::invalid_argument("著色器快取的 Metal 擷取入口不合法");
    unsigned capture_bindings=0;
    for(unsigned binding=0;binding<feedback.pack_entries.size();++binding){
        const bool active=std::ranges::any_of(feedback.varyings,[binding](const auto& item){
            return item.binding==binding && item.type;
        });
        if(active)capture_bindings|=1U<<binding;
        if((active && has_capture)==feedback.pack_entries[binding].empty())
            throw std::invalid_argument("著色器快取的 Metal 擷取繫結不合法");
    }
    auto& tess=result.tessellation;
    const auto active=in.number();
    tess.control_points=in.number();
    const auto evaluation_bit=1U<<gl_shader_stage_index(gl_tess_evaluation_shader);
    const auto control_bit=1U<<gl_shader_stage_index(gl_tess_control_shader);
    if(active>1 || (active!=0)!=((stage_mask&evaluation_bit)!=0) || tess.control_points>gl_patch_vertex_limit ||
       (tess.control_points!=0)!=((stage_mask&control_bit)!=0))
        throw std::invalid_argument("著色器快取的細分階段配置不合法");
    if(active){
        tess.active=true;
        tess.domain=static_cast<GlTessellationDomain>(in.number());
        tess.spacing=static_cast<GlTessellationSpacing>(in.number());
        const auto flags=in.number();
        tess.point_mode=(flags&1U)!=0;
        tess.counterclockwise=(flags&2U)!=0;
        tess.feedback=(flags&4U)!=0;
        tess.vertex_index_buffer=in.number();
        tess.factor_msl=in.text();
        tess.factor_entry=in.text();
        if(tess.domain>GlTessellationDomain::isolines || tess.spacing>GlTessellationSpacing::fractional_even ||
           flags>7 || ((stage_mask&1U)?tess.vertex_index_buffer>=31:tess.vertex_index_buffer!=UINT32_MAX) ||
           tess.factor_msl.empty() || tess.factor_entry.empty())
            throw std::invalid_argument("著色器快取的細分資料不合法");
    }
    if(feedback.tessellation_bindings!=(tess.feedback?capture_bindings:0U) ||
       (tess.feedback && (has_capture || !capture_bindings || feedback.tessellation_raw_prefix.empty())))
        throw std::invalid_argument("著色器快取的細分擷取配置不合法");
    if(!in.bytes.empty())throw std::invalid_argument("著色器快取有多餘資料");result.success=true;return result;
}
template<class Compile> GlslResult cached_shader_resource(std::span<const GlslSource> sources,bool link,
    const GlslFragmentBindings& bindings,const GlslTransformFeedbackRequest& feedback,bool separable,Compile&& compile){
    const auto directory=generated_resource_cache_directory();if(directory.empty())return compile();
    ShaderResourceWriter identity;identity.text("x64arm-glsl-resource-24");identity.text(X64ARM_GLSL_RESOURCE_REVISION);identity.number(link?1:0);identity.number(separable?1:0);
    identity.number(static_cast<std::uint32_t>(sources.size()));for(const auto& source:sources){identity.number(source.stage);identity.text(source.source);identity.text(source.preamble);}
    identity.number(static_cast<std::uint32_t>(bindings.size()));
    for(const auto& [name,binding]:bindings){identity.text(name);identity.number(binding.location);identity.number(binding.index);}
    identity.number(feedback.mode);identity.number(static_cast<unsigned>(feedback.names.size()));
    for(const auto& name:feedback.names)identity.text(name);
    GlslResult compiled;
    const auto resource=ResourceCache(directory).get_or_create(identity.bytes,[&]{compiled=compile();return compiled.success?encode_shader_resource(compiled):std::vector<std::uint8_t>{};});
    if(const auto* trace=std::getenv("X64ARM_RESOURCE_CACHE_TRACE");trace && std::string_view(trace)=="1")
        std::fprintf(stderr,"shader_cache link=%u hit=%u stored=%u pending=%u memory_hit=%u bytes=%zu stored_bytes=%llu build_ms=%.3f read_ms=%.3f decode_ms=%.3f encode_ms=%.3f write_ms=%.3f\n",link,resource.hit,resource.stored,resource.pending,resource.memory_hit,resource.bytes.size(),static_cast<unsigned long long>(resource.stored_bytes),resource.build_ms,resource.read_ms,resource.decode_ms,resource.encode_ms,resource.write_ms);
    if(resource.hit){try{return decode_shader_resource(resource.bytes);}catch(const std::invalid_argument&){return compile();}}
    return compiled;
}
