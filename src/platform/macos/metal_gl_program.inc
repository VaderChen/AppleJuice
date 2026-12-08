// 可程式化 OpenGL 狀態與 Metal 轉接；沿用既有 command queue、資源額度及呈現。
#include "metal_gl_program_binary.inc"
#include "metal_gl_subroutine_reflection.inc"
#include "metal_gl_program_interface.inc"

static bool gl_native_image_atomics(id<MTLDevice> device){
    if(@available(macOS 14.0,*)){
        return [device supportsFamily:MTLGPUFamilyMetal3] &&
            ([device supportsFamily:MTLGPUFamilyApple6] || [device supportsFamily:MTLGPUFamilyMac2]);
    }
    return false;
}

static MTLTextureUsage gl_native_image_atomic_usage(id<MTLDevice> device,unsigned internal){
    if(@available(macOS 14.0,*)){
        if(gl_image_atomic_format(internal) && gl_native_image_atomics(device))return MTLTextureUsageShaderAtomic;
    }
    return MTLTextureUsageUnknown;
}

static id<MTLLibrary> gl_new_stage_library(id<MTLDevice> device,const std::string& text,
    const GlslStage& stage,NSError** failure){
    MTLCompileOptions* options=nil;
    if(stage.device_buffer_fence){
        if(@available(macOS 15.0,*)){
            options=[MTLCompileOptions new];
            options.languageVersion=MTLLanguageVersion3_2;
        }else return nil;
    }else if(stage.uses_image_atomics()){
        if(@available(macOS 14.0,*)){
            options=[MTLCompileOptions new];
            options.languageVersion=MTLLanguageVersion3_1;
        }else return nil;
    }
    return [device newLibraryWithSource:[NSString stringWithUTF8String:text.c_str()] options:options error:failure];
}

static bool gl_assign_explicit_uniform_locations(GlProgramExecutable& program){
    if(std::none_of(program.active_uniforms.begin(),program.active_uniforms.end(),
        [](const auto& uniform){return uniform.location>=0;}))return true;

    auto& locations=program.uniform_location_slots;
    std::vector<int> remap(program.uniforms.size(),-1);
    unsigned next=0;
    for(const bool explicitly_located:{true,false})for(const auto& uniform:program.active_uniforms){
        if(uniform.block>=0 || (uniform.location>=0)!=explicitly_located)continue;
        const auto first=program.locations.find(uniform.name);
        if(first==program.locations.end())continue;
        const auto count=uniform.count;
        if(count>gl_max_uniform_locations)return false;
        auto start=explicitly_located?static_cast<unsigned>(uniform.location):next;
        // 預留陣列的完整連續範圍，再為其他 uniform 配置位置。
        while(start<=gl_max_uniform_locations-count){
            const auto collision=locations.lower_bound(start);
            if(collision==locations.end() || collision->first>=start+count)break;
            if(explicitly_located)return false;
            start=collision->first+1;
        }
        if(start>gl_max_uniform_locations-count)return false;
        const auto base=gl_resource_base_name(uniform.name);
        for(unsigned element=0;element<count;++element){
            const auto slot=element?program.locations.find(std::string(base)+"["+std::to_string(element)+"]"):first;
            if(slot==program.locations.end())continue;
            const auto storage=static_cast<std::size_t>(slot->second);
            remap[storage]=static_cast<int>(start+element);
            locations.emplace(start+element,storage);
        }
        if(!explicitly_located)next=start+count;
    }
    for(auto& [name,location]:program.locations){
        (void)name;
        location=remap[static_cast<std::size_t>(location)];
        if(location<0)return false;
    }
    return true;
}

static void gl_begin_program_link(GlProgram& program){
    // 失敗時保留已裝入目前 context 的可執行狀態。物件查詢以最新一次連結結果為準。
    program.linked=false;
    program.validated=false;
    program.validation_error.reset();
    program.log.clear();
    program.binary.clear();
}

static void gl_publish_program_executable(GlProgram& program,GlProgramExecutable executable){
    static std::atomic<std::uint64_t> next_generation{1};
    executable.pipeline_generation=next_generation.fetch_add(1,std::memory_order_relaxed);
    for(auto& stage:executable.stages)stage.generation=executable.pipeline_generation;
    program.separable=executable.linked_separable;
    static_cast<GlProgramExecutable&>(program)=std::move(executable);
    program.linked=true;
}

static bool gl_assign_vertex_locations(std::span<const GlslAttribute> attributes,
    std::span<GlslProgramVariable> variables,const std::map<std::string,unsigned>& requested,
    std::map<std::string,unsigned>& resolved){
    struct UnboundInput {
        const GlslAttribute* attribute;
        GlslProgramVariable* variable;
        unsigned slots;
    };
    std::vector<UnboundInput> unbound;
    const bool conventional_position=std::ranges::any_of(attributes,[](const auto& a){return a.conventional_array==0;});
    unsigned occupied=conventional_position?1U:0U;
    unsigned conventional_count=0;
    const auto mask=[](unsigned slots,unsigned location){return ((1U<<slots)-1U)<<location;};
    const auto assign=[&](const UnboundInput& input,unsigned location){
        occupied|=mask(input.slots,location);
        if(input.variable)input.variable->location=static_cast<std::int32_t>(location);
        if(location!=input.attribute->location)resolved.emplace(input.attribute->name,location);
    };
    for(const auto& attribute:attributes){
        if(attribute.conventional_array!=UINT32_MAX){++conventional_count;continue;}
        const auto found=std::ranges::find_if(variables,[&](const auto& variable){
            return (variable.stages&GlslActiveVariable::vertex) && gl_resource_base_name(variable.name)==attribute.name;
        });
        auto* variable=found==variables.end()?nullptr:&*found;
        const auto width=std::uint64_t{attribute.columns}*(variable?variable->count:1U);
        if(!width || width>gl_vertex_slots)return false;
        const UnboundInput input{&attribute,variable,static_cast<unsigned>(width)};
        const auto binding=requested.find(attribute.name);
        if((!variable || variable->location<0) && binding==requested.end()){
            unbound.push_back(input);
            continue;
        }
        // 著色器的顯式 location 優先。API 明確指定的屬性仍可依 GL 規則共用位置。
        const auto location=variable && variable->location>=0?static_cast<unsigned>(variable->location):binding->second;
        if(location>gl_vertex_slots-input.slots || (conventional_position && !location))return false;
        assign(input,location);
    }
    // 先放需要多個連續位置的輸入。保留可用的原始位置，讓未指定繫結的既有程式維持配置。
    std::stable_sort(unbound.begin(),unbound.end(),[](const auto& a,const auto& b){return a.slots>b.slots;});
    auto needed=static_cast<unsigned>(std::popcount(occupied))+conventional_count-static_cast<unsigned>(conventional_position);
    for(const auto& input:unbound)needed+=input.slots;
    if(needed>gl_vertex_slots)return false;
    std::array<unsigned,gl_vertex_slots> locations{};
    std::unordered_set<unsigned> failed;
    const auto place=[&](auto&& self,unsigned index,unsigned used)->bool{
        if(index==unbound.size())return true;
        if(failed.contains(used))return false;
        const auto& input=unbound[index];
        const auto limit=gl_vertex_slots-input.slots;
        const auto preferred=input.attribute->location;
        const auto try_location=[&](unsigned location){
            const auto range=mask(input.slots,location);
            if((used&range) || !self(self,index+1,used|range))return false;
            locations[index]=location;
            return true;
        };
        if(preferred<=limit && try_location(preferred))return true;
        for(unsigned i=0;i<=limit;++i)
            if(i!=preferred && try_location(i))return true;
        // 每個步驟占用的欄數固定，因此相同的 used 必定在相同的深度。
        failed.insert(used);
        return false;
    };
    if(!place(place,0,occupied))return false;
    for(unsigned i=0;i<unbound.size();++i)assign(unbound[i],locations[i]);
    return true;
}

void MetalGl::gl_link(GlProgram& p){
    gl_begin_program_link(p);
    if(p.attached.empty()){
        // 相容 context 允許空程式。繫結後保留程式物件身分，兩個階段皆執行固定管線。
        if(p.feedback_request.names.empty()){
            GlProgramExecutable executable;
            executable.linked_separable=p.separable;
            gl_publish_program_executable(p,std::move(executable));
        }else p.log="沒有可供 transform feedback 擷取的著色器輸出";
        return;
    }
    GlProgramLinkInputs input;
    input.spirv=static_cast<bool>(p.attached.begin()->second->spirv);
    input.separable=p.separable;
    if(!input.spirv){
        input.attributes=p.attribute_bindings;
        input.fragments=p.fragment_bindings;
        input.feedback=p.feedback_request;
    }
    for(const auto& [name,shader]:p.attached){
        (void)name;
        if(!shader->compiled){p.log="附加的 shader 尚未編譯成功";return;}
        if(static_cast<bool>(shader->spirv)!=input.spirv){p.log="連結的著色器必須使用同一種來源格式";return;}
        if(input.spirv)input.uniforms[gl_shader_stage_index(shader->source.stage)]=shader->spirv_uniforms;
        input.sources.push_back(shader->source);
    }
    gl_install_program(p,input);
}

void MetalGl::gl_install_program(GlProgram& program,const GlProgramLinkInputs& input,std::span<const std::uint8_t> binary){
    auto result=link_glsl(input.sources,input.fragments,input.feedback,input.separable);
    program.log=std::move(result.log);
    if(!result.success)return;
    GlProgramExecutable p;
    p.spirv=input.spirv;
    p.linked_separable=input.separable;
    if(!p.spirv){
        const auto vertex=std::ranges::find(result.stages,gl_vertex_shader,&GlslStage::stage);
        if(vertex!=result.stages.end() &&
           !gl_assign_vertex_locations(vertex->attributes,result.program_inputs,input.attributes,p.linked_attributes)){
            program.log+="頂點著色器的屬性位置不足或超出可用範圍";
            return;
        }
    }
    p.feedback=std::move(result.feedback);
    p.tessellation=std::move(result.tessellation);
    std::map<std::string_view,unsigned,std::less<>> block_indices;
    for(unsigned i=0;i<result.uniform_blocks.size();++i)block_indices.emplace(result.uniform_blocks[i].name,i);
    std::map<std::string_view,unsigned,std::less<>> storage_indices;
    for(unsigned i=0;i<result.storage_blocks.size();++i)storage_indices.emplace(result.storage_blocks[i].name,i);
    std::vector<GlProgramStage> stages;
    for(auto& stage:result.stages){GlProgramStage native;
        const bool image_atomics=stage.uses_image_atomics();
        if(image_atomics && !gl_native_image_atomics(device_)){
            program.log+="影像原子操作需支援 Metal 3 紋理原子指令的裝置與 macOS 14 或更新版本";
            return;
        }
        const auto compile=[&](const std::string& text)->id<MTLFunction>{
            NSError* error=nil;
            auto library=gl_new_stage_library(device_,text,stage,&error);
            if(!library){
                program.log+=error?error.localizedDescription.UTF8String:
                    stage.device_buffer_fence?"裝置緩衝區記憶體屏障需要 macOS 15 或更新版本的 Metal device fence":"無法建立 Metal library";
                return nil;
            }
            auto function=[library newFunctionWithName:[NSString stringWithUTF8String:stage.entry.c_str()]];
            if(!function)program.log+="Metal library 缺少著色器入口";
            return function;
        };
        constexpr std::string_view layer_attribute="[[render_target_array_index]]";
        const auto replace_attribute=[](const std::string& text,std::string_view attribute,std::string_view replacement){
            auto source=text;
            if(const auto index=source.find(attribute);index!=std::string::npos)source.replace(index,attribute.size(),replacement);
            return source;
        };
        const auto flat=[&](const std::string& text){return replace_attribute(text,layer_attribute,"[[user(x64arm_ignored_layer)]]");};
        const bool layered=stage.stage==0x8b31 && stage.flipped_msl.find(layer_attribute)!=std::string::npos;
        native.function=compile(layered?flat(stage.msl):stage.msl);if(!native.function)return;
        if(stage.stage==gl_compute_shader){
            if(!gl_valid_compute_local_size(stage.workgroup_size,gl_compute_local_size_limits(),gl_compute_max_invocations())){
                program.log+="運算著色器的工作群組大小超出 Metal 裝置上限";
                return;
            }
            NSError* failure=nil;
            native.compute=[device_ newComputePipelineStateWithFunction:native.function error:&failure];
            if(!native.compute){
                program.log+=failure.localizedDescription.UTF8String ?: "無法建立 Metal 運算管線";
                return;
            }
            if(!gl_valid_compute_local_size(stage.workgroup_size,gl_compute_local_size_limits(),
                static_cast<unsigned>(std::min<NSUInteger>(gl_compute_invocation_limit,native.compute.maxTotalThreadsPerThreadgroup))) ||
               native.compute.staticThreadgroupMemoryLength>device_.maxThreadgroupMemoryLength){
                program.log+="運算著色器的執行緒或共用記憶體超出 Metal 管線上限";
                return;
            }
        }
        if(!stage.flipped_msl.empty()){
            native.flipped=compile(layered?flat(stage.flipped_msl):stage.flipped_msl);if(!native.flipped)return;
        }
        if(layered){
            native.layered_points=compile(stage.flipped_msl);
            // Metal 的分層 pipeline 必須指定圖元類別；線與三角形不能宣告 point_size 輸出。
            native.layered=compile(replace_attribute(stage.flipped_msl,"[[point_size]]","[[user(x64arm_ignored_point_size)]]"));
            if(!native.layered || !native.layered_points)return;
        }
        for(const auto& block:stage.uniform_blocks)for(unsigned element=0;element<block.count;++element){
            auto name=block.name;
            if(block.count>1)name+="["+std::to_string(element)+"]";
            auto found=block_indices.find(name);
            if(found==block_indices.end() && block.count==1)found=block_indices.find(name+"[0]");
            native.blocks.push_back({block.argument+element,found==block_indices.end()?UINT32_MAX:found->second,block.data_size});
        }
        for(const auto& block:stage.storage_blocks)for(unsigned element=0;element<block.count;++element){
            auto name=block.name;
            if(block.count>1)name+="["+std::to_string(element)+"]";
            auto found=storage_indices.find(name);
            if(found==storage_indices.end() && block.count==1)found=storage_indices.find(name+"[0]");
            if(found==storage_indices.end())continue;
            native.storage.push_back({block.argument+element,found->second,block.data_size,block.writable});
        }
        native.uniforms=stage.initial_uniforms;
        for(const auto& sampler:stage.samplers)native.units.emplace_back(sampler.count,0);
        for(const auto& image:stage.images){
            auto& units=native.image_units.emplace_back(image.count,0);
            if(image.first_unit!=UINT32_MAX){
                if(image.first_unit>=gl_image_unit_count || image.count>gl_image_unit_count-image.first_unit){
                    program.log+="storage image 的初始繫結超出影像單元上限";return;
                }
                for(unsigned i=0;i<image.count;++i)units[i]=static_cast<int>(image.first_unit+i);
            }
        }
        native.reflection=std::move(stage);stages.push_back(std::move(native));
    }
    p.stages=std::move(stages);
    p.dual_source=std::any_of(p.stages.begin(),p.stages.end(),[](const auto& stage){
        return std::any_of(stage.reflection.fragment_outputs.begin(),stage.reflection.fragment_outputs.end(),
            [](const auto& output){return output.binding.index==1;});
    });
    p.active_uniforms=std::move(result.active_uniforms);p.active_attributes=std::move(result.active_attributes);
    p.uniform_blocks=std::move(result.uniform_blocks);
    p.storage_blocks=std::move(result.storage_blocks);
    p.atomic_counter_buffers=std::move(result.atomic_counter_buffers);
    p.buffer_variables=std::move(result.buffer_variables);
    p.program_inputs=std::move(result.program_inputs);p.program_outputs=std::move(result.program_outputs);
    for(auto& variable:p.program_outputs){
        if(!(variable.stages&GlslActiveVariable::fragment) || variable.name.starts_with("gl_"))continue;
        const auto& outputs=p.stages.back().reflection.fragment_outputs;
        const auto base=gl_resource_base_name(variable.name);
        const auto native=std::find_if(outputs.begin(),outputs.end(),[&](const auto& item){return item.name==base;});
        if(native==outputs.end())continue;
        variable.location=static_cast<std::int32_t>(native->binding.location);
        variable.color_index=static_cast<std::int32_t>(native->binding.index);
    }
    std::map<std::string_view,const GlslActiveVariable*> active;
    for(const auto& variable:p.active_uniforms){
        if(variable.block>=0)continue;
        std::string_view name=variable.name;if(name.ends_with("[0]"))name.remove_suffix(3);
        if(!name.starts_with("gl_"))active.emplace(name,&variable);
    }
    bool invalid_spirv_location=false;
    for(unsigned s=0;s<p.stages.size();++s){auto& stage=p.stages[s];
        const auto stage_index=gl_shader_stage_index(stage.reflection.stage);
        const auto* metadata=input.spirv?&input.uniforms[stage_index]:nullptr;
        const auto add=[&](const std::string& name,unsigned type,unsigned components,unsigned columns,unsigned count,
                           unsigned index,GlUniformKind kind){
            const auto entry=active.find(name);if(entry==active.end())return;
            const auto& variable=*entry->second;
            const auto flag=1U<<stage_index;
            if((variable.stages || kind!=GlUniformKind::value) && !(variable.stages&flag))return;
            GlSpirvUniform spirv;
            if(metadata){
                // 共用 backing 可出現在兩個 stage，只有模組宣告的 uniform 實際屬於該 stage。
                const auto found=metadata->find(name);
                if(found==metadata->end())return;
                spirv=found->second;
            }
            if(kind!=GlUniformKind::value)type=variable.type;
            const bool array=count>1 || variable.name.ends_with("[0]");
            count=std::min(count,variable.count);
            if(variable.type>=0x8b56 && variable.type<=0x8b59)type=0x8b56;
            if(spirv.location && (*spirv.location>=gl_max_uniform_locations || count>gl_max_uniform_locations-*spirv.location)){
                invalid_spirv_location=true;
                return;
            }
            for(unsigned e=0;e<count;++e){const auto key=array?name+"["+std::to_string(e)+"]":name;auto it=p.locations.find(key);int location;
                if(it==p.locations.end()){location=static_cast<int>(p.uniforms.size());p.locations[key]=location;p.uniforms.push_back({type,components,columns,count-e,array,{}});}else location=it->second;
                const auto slot_index=static_cast<std::size_t>(location);
                auto& slot=p.uniforms[slot_index];
                slot.remaining=std::max(slot.remaining,count-e);
                slot.targets.push_back({s,index,e,count-e,kind});
                if(spirv.location){
                    const auto [at,added]=p.uniform_location_slots.try_emplace(*spirv.location+e,slot_index);
                    invalid_spirv_location|=!added && at->second!=slot_index;
                }
                if(spirv.texture_unit && kind!=GlUniformKind::value){
                    auto& units=kind==GlUniformKind::image?stage.image_units:stage.units;
                    units[index][e]=static_cast<int>(std::min<std::uint64_t>(std::uint64_t{*spirv.texture_unit}+e,INT_MAX));
                }
                if(e==0)p.locations[name]=location;
            }};
        for(unsigned i=0;i<stage.reflection.uniforms.size();++i){
            const auto& u=stage.reflection.uniforms[i];
            if(u.name==stage.reflection.clip_mask || u.name==stage.reflection.point_size_enabled ||
               u.name==stage.reflection.point_size_value || u.name==stage.reflection.clip_control || u.name==stage.reflection.num_samples ||
               std::ranges::find(stage.reflection.draw_parameters,u.name)!=stage.reflection.draw_parameters.end())continue;
            add(u.name,u.type,u.components,u.columns,u.count,i,GlUniformKind::value);
        }
        for(unsigned i=0;i<stage.reflection.samplers.size();++i){
            const auto& u=stage.reflection.samplers[i];add(u.name,u.type,1,1,u.count,i,GlUniformKind::sampler);
        }
        for(unsigned i=0;i<stage.reflection.images.size();++i){
            const auto& u=stage.reflection.images[i];add(u.name,u.type,1,1,u.count,i,GlUniformKind::image);
        }
    }
    if(invalid_spirv_location){program.log="SPIR-V uniform 位置重疊或超過上限";return;}
    if(!p.spirv && !gl_assign_explicit_uniform_locations(p)){
        program.log="GLSL uniform 位置重疊或超過上限";return;
    }
    std::map<std::size_t,unsigned> spirv_uniform_locations;
    if(p.spirv)for(const auto& [location,slot]:p.uniform_location_slots)spirv_uniform_locations.try_emplace(slot,location);
    for(const auto& uniform:p.active_uniforms){
        std::int32_t location=-1;
        if(uniform.block<0)if(const auto slot=p.locations.find(uniform.name);slot!=p.locations.end()){
            if(!p.spirv)location=slot->second;
            else if(const auto native=spirv_uniform_locations.find(static_cast<std::size_t>(slot->second));native!=spirv_uniform_locations.end())
                location=static_cast<std::int32_t>(native->second);
        }
        p.resource_uniform_locations.push_back(location);
    }
    if(p.spirv){
        // SPIR-V 除錯名稱可省略，內部轉譯所產生的名字不屬於客體介面。
        p.locations.clear();
        for(auto& uniform:p.active_uniforms)uniform.name.clear();
        for(auto& attribute:p.active_attributes)attribute.name.clear();
        for(auto& block:p.uniform_blocks)block.name.clear();
        for(auto& block:p.storage_blocks)block.name.clear();
        for(auto& variable:p.buffer_variables)variable.member.name.clear();
        for(auto& varying:p.feedback.varyings)varying.name.clear();
        for(auto* variables:{&p.program_inputs,&p.program_outputs})for(auto& variable:*variables)variable.name.clear();
    }
    if(binary.empty())p.binary=gl_encode_program_binary(input);
    else p.binary.assign(binary.begin(),binary.end());
    gl_publish_program_executable(program,std::move(p));
}
static bool gl_has_compute_executable(const GlProgram& program){
    return program.stages.size()==1 && program.stages.front().compute;
}
static std::string_view gl_validate_program_samplers(const GlProgram& program,std::optional<unsigned> stage={}){
    std::array<unsigned,gl_texture_unit_count> types{};
    unsigned sampler_count=0;
    for(const auto& uniform:program.uniforms)for(const auto& target:uniform.targets){
        if(target.kind!=GlUniformKind::sampler || (stage && target.stage!=*stage))continue;
        const auto unit=static_cast<unsigned>(program.stages[target.stage].units[target.index][target.element]);
        if(unit>=types.size())return "An active sampler references a texture image unit outside the supported range.";
        if(types[unit] && types[unit]!=uniform.type)return "Active samplers of different types reference the same texture image unit.";
        types[unit]=uniform.type;
        if(++sampler_count>gl_texture_unit_count)return "The linked program exceeds the combined texture image unit limit.";
    }
    return {};
}
static std::string_view gl_program_validation_error(GlProgram& program){
    if(program.stages.empty())return {};
    if(program.validation_error)return *program.validation_error;
    const auto validate=[&]()->std::string_view{
        if(!gl_has_compute_executable(program)){
            const auto vertex=std::ranges::find_if(program.stages,[](const auto& stage){return stage.reflection.stage==gl_vertex_shader;});
            const auto fragment=std::ranges::find_if(program.stages,[](const auto& stage){return stage.reflection.stage==gl_fragment_shader;});
            const bool fixed_vertex=fragment!=program.stages.end() && fragment->reflection.fixed_vertex;
            const bool fixed_fragment=vertex!=program.stages.end() && vertex->reflection.fixed_fragment;
            if(!program.linked_separable &&
               ((!fixed_vertex && vertex==program.stages.end()) || (!fixed_fragment && !program.tessellation.active && fragment==program.stages.end())))
                return "The renderer requires both vertex and fragment shaders.";
            if(vertex!=program.stages.end())for(const auto& input:vertex->reflection.attributes)
                if(input.location>=16 || input.columns!=1)return "A vertex shader input cannot be represented by the renderer.";
        }

        return gl_validate_program_samplers(program);
    };
    program.validation_error=validate();
    return *program.validation_error;
}
static std::optional<GlslFragmentBinding> gl_fragment_output(const GlProgram& program,std::string_view name){
    if(program.spirv)return {};
    for(const auto& stage:program.stages)for(const auto& output:stage.reflection.fragment_outputs){
        if(const auto element=gl_resource_element(name,output.name,output.array_size))
            return GlslFragmentBinding{output.binding.location+*element,output.binding.index};
    }
    return std::nullopt;
}
static std::optional<unsigned> gl_shader_parameter(const GlShader& shader,unsigned name){
    switch(name){
    case 0x8b80:return shader.deleted;
    case 0x8b81:return shader.compiled;
    case gl_spir_v_binary:return static_cast<bool>(shader.spirv);
    case 0x8b4f:return shader.source.stage;
    case 0x8b84:return shader.log.empty()?0U:static_cast<unsigned>(shader.log.size()+1);
    case 0x8b88:return shader.source_set?static_cast<unsigned>(shader.source.source.size()+1):0U;
    default:return {};
    }
}
static std::optional<unsigned> gl_program_parameter(const GlProgram& program,unsigned name){
    const auto max_name=[](const auto& variables){
        std::size_t maximum=0;for(const auto& v:variables)maximum=std::max(maximum,v.name.size()+1);
        return static_cast<unsigned>(maximum);
    };
    const auto& tess=program.tessellation;
    switch(name){
    case gl_tess_control_output_vertices:if(program.linked && tess.control_points)return tess.control_points;return {};
    case gl_tess_gen_mode:
        if(program.linked && tess.active)
            return tess.domain==GlTessellationDomain::triangles?0x0004U:tess.domain==GlTessellationDomain::quads?0x0007U:0x8e7aU;
        return {};
    case gl_tess_gen_spacing:
        if(program.linked && tess.active)
            return tess.spacing==GlTessellationSpacing::equal?0x0202U:tess.spacing==GlTessellationSpacing::fractional_odd?0x8e7bU:0x8e7cU;
        return {};
    case gl_tess_gen_vertex_order:if(program.linked && tess.active)return tess.counterclockwise?0x0901U:0x0900U;return {};
    case gl_tess_gen_point_mode:if(program.linked && tess.active)return tess.point_mode;return {};
    case 0x8b80:return program.deleted;
    case 0x8b82:return program.linked;
    case 0x8b83:return program.validated;
    case 0x8257:return program.retrievable;
    case 0x8258:return program.separable;
    case 0x8741:return program.linked?static_cast<unsigned>(program.binary.size()):0;
    case 0x8b84:return program.log.empty()?0U:static_cast<unsigned>(program.log.size()+1);
    case 0x8b85:return static_cast<unsigned>(program.attached.size());
    case 0x8b86:return program.linked?static_cast<unsigned>(program.active_uniforms.size()):0;
    case 0x8b87:return program.linked?max_name(program.active_uniforms):0;
    case 0x8b89:return program.linked?static_cast<unsigned>(program.active_attributes.size()):0;
    case 0x8b8a:return program.linked?max_name(program.active_attributes):0;
    case 0x8a35:return program.linked?max_name(program.uniform_blocks):0;
    case 0x8a36:return program.linked?static_cast<unsigned>(program.uniform_blocks.size()):0;
    case 0x92d9:return program.linked?static_cast<unsigned>(program.atomic_counter_buffers.size()):0;
    case 0x8c76:return program.linked?max_name(program.feedback.varyings):0;
    case 0x8c7f:return program.linked?program.feedback.mode:gl_feedback_interleaved;
    case 0x8c83:return program.linked?static_cast<unsigned>(program.feedback.varyings.size()):0;
    default:return {};
    }
}
static std::size_t gl_uniform_offset(const GlslUniform& uniform,unsigned element,unsigned column,unsigned row){
    return uniform.offset+static_cast<std::size_t>(element)*uniform.array_stride+
           static_cast<std::size_t>(column)*uniform.matrix_stride+static_cast<std::size_t>(row)*gl_uniform_scalar_size(uniform.type);
}
static const GlUniformLocation* gl_uniform_location(const GlProgram& program,unsigned location){
    if(program.spirv || !program.uniform_location_slots.empty()){
        const auto found=program.uniform_location_slots.find(location);
        return found==program.uniform_location_slots.end()?nullptr:&program.uniforms[found->second];
    }
    return location<program.uniforms.size()?&program.uniforms[location]:nullptr;
}
static double gl_uniform_query_number(std::uint64_t word,unsigned type){
    if(type==0x140a)return std::bit_cast<double>(word);
    if(type==0x1406)return std::bit_cast<float>(static_cast<std::uint32_t>(word));
    if(type==0x1404)return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(word));
    if(type==0x8b56)return word!=0;
    return static_cast<double>(word);
}
std::uint64_t MetalGl::gl_write_uniform(std::span<const std::uint64_t> args,std::span<const std::uint8_t> data){
    const auto u=[&](unsigned index){return static_cast<std::uint32_t>(args[index]);};
    const auto name=u(0),index=u(1),requested=u(2),rows=u(3),columns=u(4),type=u(5),flags=u(6);
    const auto input_width=gl_uniform_scalar_size(type);
    const bool probe=flags&gl_uniform_probe,named=flags&gl_uniform_named,transpose=flags&gl_uniform_transpose;
    const auto fail=[&](unsigned code){error(code);return std::uint64_t{0};};
    if(requested>INT32_MAX)return fail(0x501);
    if(probe && compiling_ && !replaying_)
        return 1+(index==UINT32_MAX?0U:std::uint64_t{requested}*rows*columns*input_width);

    GlProgram* program=gl_uniform_program();
    if(named){
        const auto found=gl_.programs.find(name);
        if(found==gl_.programs.end())return fail(gl_.shaders.contains(name)?0x502:0x501);
        program=found->second.get();
        if(!program->linked)return fail(0x502);
    }
    if(index==UINT32_MAX)return probe?1U:0U;
    const auto* slot=program?gl_uniform_location(*program,index):nullptr;
    if(!slot)return fail(0x502);
    const auto& location=*slot;
    const auto kind=location.targets.front().kind;
    const bool opaque=kind!=GlUniformKind::value;
    const auto target_type=opaque?0x1404U:location.type;
    if(rows!=location.components || columns!=location.columns || (type!=target_type && target_type!=0x8b56) ||
       (requested>1 && !location.array))return fail(0x502);

    const auto count=std::min(requested,location.remaining);
    const auto length=std::size_t{count}*rows*columns*input_width;
    if(probe)return length+1;
    if(data.size()<length)return fail(0x501);
    if(!count)return 0;
    if(opaque){
        const auto limit=kind==GlUniformKind::image?gl_image_unit_count:gl_texture_unit_count;
        for(unsigned i=0;i<count;++i){
            std::uint32_t unit;
            std::memcpy(&unit,data.data()+i*sizeof(unit),sizeof(unit));
            if(unit>=limit)return fail(0x501);
        }
        program->validation_error.reset();
    }
    for(const auto& target:location.targets){
        auto& stage=program->stages[target.stage];
        const auto elements=std::min(count,target.remaining);
        if(target.kind!=GlUniformKind::value){
            auto& units=(target.kind==GlUniformKind::image?stage.image_units:stage.units)[target.index];
            for(unsigned i=0;i<elements;++i)
                std::memcpy(&units[target.element+i],data.data()+i*sizeof(std::uint32_t),sizeof(std::uint32_t));
            continue;
        }
        const auto& uniform=stage.reflection.uniforms[target.index];
        for(unsigned i=0;i<elements;++i)for(unsigned column=0;column<columns;++column)for(unsigned row=0;row<rows;++row){
            const auto source=transpose?(i*rows+row)*columns+column:(i*columns+column)*rows+row;
            std::uint64_t value=0;
            std::memcpy(&value,data.data()+source*input_width,input_width);
            if(target_type==0x8b56)value=gl_uniform_query_number(value,type)!=0.0;
            const auto offset=gl_uniform_offset(uniform,target.element+i,column,row);
            std::memcpy(stage.uniforms.data()+offset,&value,gl_uniform_scalar_size(uniform.type));
        }
    }
    return 0;
}
static std::uint32_t gl_uniform_query_value(std::uint64_t word,unsigned type,unsigned result_type){
    if(type==result_type)return static_cast<std::uint32_t>(word);
    const auto number=gl_uniform_query_number(word,type);
    if(result_type==0x1406)return std::bit_cast<std::uint32_t>(static_cast<float>(number));
    const auto rounded=std::isnan(number)?0.0:std::round(number);
    if(result_type==0x1405)return static_cast<std::uint32_t>(std::clamp(rounded,0.0,static_cast<double>(UINT32_MAX)));
    return static_cast<std::uint32_t>(static_cast<std::int32_t>(std::clamp(rounded,static_cast<double>(INT32_MIN),static_cast<double>(INT32_MAX))));
}
void MetalGl::gl_release_deleted_shader(unsigned name){
    const auto found=gl_.shaders.find(name);
    // 附加至各個共用程式的著色器仍持有強引用。
    if(found!=gl_.shaders.end() && found->second->deleted && found->second.use_count()==1)
        gl_.shaders.erase(found);
}

void MetalGl::gl_release_deleted_program(unsigned name){
    const auto found=gl_.programs.find(name);
    if(found==gl_.programs.end() || !found->second->deleted || found->second->current_contexts)return;
    auto& attached=found->second->attached;
    while(!attached.empty()){
        const auto shader=attached.begin()->first;
        attached.erase(attached.begin());
        gl_release_deleted_shader(shader);
    }
    gl_.programs.erase(found);
}

void MetalGl::gl_bind_program(unsigned name,std::shared_ptr<GlProgram> program){
    const auto previous=gl_.program;
    if(previous==name)return;
    if(gl_.current)--gl_.current->current_contexts;
    gl_.current=std::move(program);
    gl_.program=name;
    if(gl_.current)++gl_.current->current_contexts;
    gl_invalidate_subroutine_selection();
    if(previous)gl_release_deleted_program(previous);
}

#include "metal_gl_program_pipeline.inc"
#include "metal_gl_subroutines.inc"
#include "metal_gl_stage_resources.inc"
#include "metal_gl_compute.inc"

std::optional<std::uint64_t> MetalGl::programmable_execute(GlOperation op,std::span<const std::uint64_t> args,std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    if(op>=GlOperation::GenProgramPipelines && op<=GlOperation::ValidateProgramPipeline)
        return gl_program_pipeline(op,args,data,output);
    if(const auto result=vertex_buffers_execute(op,args,data,output))return result;
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};const auto n=[&](unsigned i){return std::bit_cast<int>(u(i));};
    const auto text=[&](){return std::string(reinterpret_cast<const char*>(data.data()),data.size());};
    const auto write=[&](unsigned value){if(output.size()>=4)std::memcpy(output.data(),&value,4);};
    const auto log=[&](std::string_view value)->std::uint64_t{if(output.empty())return 0;const auto length=std::min(value.size(),output.size()-1);if(length)std::memcpy(output.data(),value.data(),length);output[length]=0;return length;};
    const auto shader=[&]()->GlShader*{auto it=gl_.shaders.find(u(0));if(it==gl_.shaders.end()){error(gl_.programs.contains(u(0))?0x502:0x501);return nullptr;}return it->second.get();};
    const auto program=[&]()->std::shared_ptr<GlProgram>{auto it=gl_.programs.find(u(0));if(it==gl_.programs.end()){error(gl_.shaders.contains(u(0))?0x502:0x501);return {};}return it->second;};
    if(gl_.feedback().running() && (op==GlOperation::LinkProgram || op==GlOperation::ProgramBinary)){
        const auto found=gl_.programs.find(u(0));
        if(found!=gl_.programs.end() && found->second->pipeline_generation==gl_.feedback().generation){error(0x502);return 0;}
    }
    switch(op){
    case GlOperation::PatchParameteri:{
        if(const auto code=gl_.patch.set_vertices(u(0),u(1)))error(code);
        return 0;
    }
    case GlOperation::PatchParameterfv:{
        const auto count=gl_patch_level_components(u(0));
        if(!count){error(0x500);return 0;}
        if(data.size()!=count*sizeof(float)){error(0x501);return 0;}
        std::array<float,4> values{};
        std::memcpy(values.data(),data.data(),data.size());
        if(const auto code=gl_.patch.set_levels(u(0),std::span(values).first(count)))error(code);
        return 0;
    }
    case GlOperation::GetSubroutineUniformLocation:case GlOperation::GetSubroutineIndex:
    case GlOperation::GetActiveSubroutineUniformiv:case GlOperation::GetActiveSubroutineUniformName:
    case GlOperation::GetActiveSubroutineName:case GlOperation::UniformSubroutinesuiv:
    case GlOperation::GetUniformSubroutineuiv:case GlOperation::GetProgramStageiv:
        return gl_subroutines_execute(op,args,data,output);
    case GlOperation::BindImageTexture:case GlOperation::BindImageTextures:case GlOperation::GetImageBinding:
        return gl_image_binding(op,args,data,output);
    case GlOperation::GetComputeLimits:return gl_compute_limits(args,output);
    case GlOperation::MemoryBarrier:return gl_memory_barrier(args,output);
    case GlOperation::ShaderStorageBlockBinding:{
        auto p=program();
        if(!p)return 0;
        if(!p->linked || u(1)>=p->storage_blocks.size() || u(2)>=gl_storage_binding_count){error(0x501);return 0;}
        p->storage_blocks[u(1)].binding=u(2);
        return 0;
    }
    case GlOperation::GenQueries:case GlOperation::DeleteQueries:case GlOperation::IsQuery:case GlOperation::CreateQueries:
    case GlOperation::GetQueryiv:case GlOperation::GetQueryObjectiv:case GlOperation::GetQueryObjectuiv:
    case GlOperation::GetQueryIndexediv:case GlOperation::GetQueryObjecti64v:case GlOperation::GetQueryObjectui64v:
        return gl_query(op,args,data,output);
    case GlOperation::Enable:case GlOperation::Disable:case GlOperation::IsEnabled:if(u(0)==0x8642 || (u(0)>=0x3000 && u(0)<0x3008)){if(op==GlOperation::IsEnabled)return state_.enabled.contains(u(0));if(op==GlOperation::Enable)state_.enabled.insert(u(0));else state_.enabled.erase(u(0));return 0;}return std::nullopt;
    case GlOperation::CreateShader:{if(!gl_supported_shader_stage(u(0))){error(0x500);return 0;}if(gl_.shaders.size()>=gl_max_shader_objects)throw std::bad_alloc{};const auto id=gl_.next_object++;auto s=std::make_shared<GlShader>();s->source.stage=u(0);gl_.shaders[id]=s;return id;}
#include "metal_gl_spirv.inc"
    case GlOperation::ShaderSource:if(auto s=shader()){s->source.source=text();s->spirv.reset();s->spirv_uniforms.clear();s->source_set=true;s->compiled=false;}return 0;
    case GlOperation::CompileShader:if(auto s=shader()){if(s->spirv){error(0x502);return 0;}const auto begin=std::chrono::steady_clock::now();auto result=validate_glsl(s->source);s->compiled=result.success;s->log=std::move(result.log);++gl_.compiles;gl_.compile_ns+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());}return 0;
    case GlOperation::GetShaderiv:if(auto s=shader()){if(const auto value=gl_shader_parameter(*s,u(1))){write(*value);return 1;}error(0x500);}return 0;
    case GlOperation::GetShaderInfoLog:if(auto s=shader())return 1+log(s->log);return 0;
    case GlOperation::GetShaderSource:if(auto s=shader())return 1+log(s->source_set?std::string_view(s->source.source):std::string_view{});return 0;
    case GlOperation::DeleteShader:case GlOperation::DeleteProgram:case GlOperation::DeleteShaderObject:{
        const auto name=u(0);
        if(!name)return 0;
        const auto s=gl_.shaders.find(name);
        const auto p=gl_.programs.find(name);
        if(s!=gl_.shaders.end() && op!=GlOperation::DeleteProgram){
            s->second->deleted=true;
            gl_release_deleted_shader(name);
        }else if(p!=gl_.programs.end() && op!=GlOperation::DeleteShader){
            p->second->deleted=true;
            gl_release_deleted_program(name);
        }else error(s!=gl_.shaders.end() || p!=gl_.programs.end()?0x502:0x501);
        return 0;
    }
    case GlOperation::GetShaderObjectHandle:
        return u(0)==0x8b40?gl_.program:0;

    case GlOperation::CreateProgram:{if(gl_.programs.size()>=4096)throw std::bad_alloc{};const auto id=gl_.next_object++;gl_.programs[id]=std::make_shared<GlProgram>();return id;}
    case GlOperation::AttachShader:case GlOperation::DetachShader:{
        const auto p=program();if(!p)return 0;
        const auto name=u(1);
        const auto s=gl_.shaders.find(name);
        if(s==gl_.shaders.end()){error(gl_.programs.contains(name)?0x502:0x501);return 0;}
        if(op==GlOperation::AttachShader){
            if(!p->attached.try_emplace(name,s->second).second)error(0x502);
        }else if(!p->attached.erase(name))error(0x502);
        else gl_release_deleted_shader(name);
        return 0;
    }

    case GlOperation::BindAttribLocation:if(u(1)>=16)error(0x501);else if(auto p=program()){auto name=text();if(name.starts_with("gl_"))error(0x502);else p->attribute_bindings[name]=u(1);}return 0;
    case GlOperation::BindFragDataLocationIndexed:{
        const auto p=program();if(!p)return 0;
        const auto location=u(1),index=u(2);
        const auto limit=index?gl_dual_source_draw_buffer_count:gl_draw_buffer_count;
        if(index>1 || location>=limit){error(0x501);return 0;}
        auto name=text();
        if(name.starts_with("gl_")){error(0x502);return 0;}
        p->fragment_bindings.insert_or_assign(std::move(name),GlslFragmentBinding{location,index});
        return 0;
    }
    case GlOperation::GetFragDataLocation:case GlOperation::GetFragDataIndex:{
        const auto p=program();if(!p)return UINT32_MAX;
        if(!p->linked){error(0x502);return UINT32_MAX;}
        if(const auto binding=gl_fragment_output(*p,text()))
            return op==GlOperation::GetFragDataLocation?binding->location:binding->index;
        return UINT32_MAX;
    }
    case GlOperation::TransformFeedbackVaryings:{
        const auto p=program();if(!p)return 0;
        GlslTransformFeedbackRequest requested;
        requested.mode=u(1);
        while(!data.empty()){
            const auto terminator=std::ranges::find(data,std::uint8_t{});
            if(terminator==data.end()){error(0x501);return 0;}
            const auto size=static_cast<std::size_t>(terminator-data.begin());
            requested.names.emplace_back(reinterpret_cast<const char*>(data.data()),size);
            data=data.subspan(size+1);
        }
        if(const auto failure=gl_transform_feedback_request_error(requested)){error(failure);return 0;}
        p->feedback_request=std::move(requested);
        return 1;
    }
    case GlOperation::GetTransformFeedbackVarying:{
        const auto p=program();if(!p)return 0;
        if(!p->linked){error(0x502);return 0;}
        if(u(1)>=p->feedback.varyings.size() || u(2)>INT32_MAX){error(0x501);return 0;}
        const auto& varying=p->feedback.varyings[u(1)];
        std::array<std::uint32_t,3> values{0,varying.count,varying.type};
        if(output.size()<sizeof(values))return 0;
        const auto space=std::min<std::size_t>(u(2),output.size()-sizeof(values));
        if(space){
            values[0]=static_cast<unsigned>(std::min(varying.name.size(),space-1));
            std::memcpy(output.data()+sizeof(values),varying.name.c_str(),values[0]);
            output[sizeof(values)+values[0]]=0;
        }
        std::memcpy(output.data(),values.data(),sizeof(values));
        return sizeof(values)+(space?values[0]+1:0);
    }
    case GlOperation::GenTransformFeedbacks:case GlOperation::CreateTransformFeedbacks:case GlOperation::DeleteTransformFeedbacks:
    case GlOperation::IsTransformFeedback:case GlOperation::BindTransformFeedback:case GlOperation::BeginTransformFeedback:
    case GlOperation::EndTransformFeedback:case GlOperation::PauseTransformFeedback:case GlOperation::ResumeTransformFeedback:
    case GlOperation::TransformFeedbackBuffer:case GlOperation::GetTransformFeedbackState:case GlOperation::GetTransformFeedbackDrawCount:
        return gl_transform_feedback(op,args,data,output);
    case GlOperation::GetProgramInterfaceiv:case GlOperation::GetProgramResourceIndex:
    case GlOperation::GetProgramResourceName:case GlOperation::GetProgramResourceiv:
    case GlOperation::GetProgramResourceLocation:case GlOperation::GetProgramResourceLocationIndex:
        if(const auto p=program())return gl_program_interface(*p,op,args,data,output);
        return gl_resource_scalar_query(op)?UINT32_MAX:0;
    case GlOperation::LinkProgram:if(auto p=program()){
        const auto begin=std::chrono::steady_clock::now();
        gl_link(*p);
        if(!p->linked && std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-link] %s\n",p->log.c_str());
        ++gl_.links;
        gl_.link_ns+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
    }return 0;
#include "metal_gl_program_binary_commands.inc"
    case GlOperation::GetProgramiv:if(auto p=program()){
        if(u(1)==gl_compute_program_workgroup_size){
            if(!p->linked || !gl_has_compute_executable(*p)){error(0x502);return 0;}
            const auto& size=p->stages.front().reflection.workgroup_size;
            if(output.size()<sizeof(size))return 0;
            std::memcpy(output.data(),size.data(),sizeof(size));
            return 1;
        }
        if(const auto value=gl_program_parameter(*p,u(1))){write(*value);return 1;}
        error(u(1)>=gl_tess_control_output_vertices && u(1)<=gl_tess_gen_point_mode?0x502:0x500);
    }return 0;
    case GlOperation::GetProgramInfoLog:if(auto p=program())return 1+log(p->log);return 0;
    case GlOperation::ValidateProgram:if(auto p=program()){
        const auto failure=p->linked?gl_program_validation_error(*p):std::string_view("Program has not linked successfully.");
        p->validated=failure.empty();p->log=failure;
    }return 0;
    case GlOperation::GetShaderPrecisionFormat:{
        if((u(0)!=0x8b31 && u(0)!=0x8b30) || u(1)<0x8df0 || u(1)>0x8df5){error(0x500);return 0;}
        // Metal GLSL 路徑以 32 位元數值承接 desktop GLSL 的精度限定詞。
        constexpr auto float_range=std::numeric_limits<float>::max_exponent-1;
        constexpr auto int_range=std::numeric_limits<std::int32_t>::digits;
        const std::array<std::int32_t,3> values=u(1)<=0x8df2?
            std::array<std::int32_t,3>{float_range,float_range,std::numeric_limits<float>::digits-1}:
            std::array<std::int32_t,3>{int_range,int_range-1,0};
        if(output.size()<sizeof(values))return 0;
        std::memcpy(output.data(),values.data(),sizeof(values));return 1;
    }
    case GlOperation::ReleaseShaderCompiler:release_glsl_compiler();return 0;
    case GlOperation::GetObjectInfoLog:{
        if(auto it=gl_.shaders.find(u(0));it!=gl_.shaders.end())return 1+log(it->second->log);
        if(auto it=gl_.programs.find(u(0));it!=gl_.programs.end())return 1+log(it->second->log);
        error(0x501);return 0;
    }
    case GlOperation::GetObjectParameteriv:case GlOperation::GetObjectParameterfv:{
        const auto s=gl_.shaders.find(u(0));const auto p=gl_.programs.find(u(0));
        if(s==gl_.shaders.end() && p==gl_.programs.end()){error(0x501);return 0;}
        const auto name=u(1);
        std::optional<unsigned> value;
        switch(name){
        case 0x8b4e:value=s!=gl_.shaders.end()?0x8b48U:0x8b40U;break;
        case 0x8b4f:case 0x8b80:case 0x8b81:case 0x8b82:case 0x8b83:case 0x8b84:
        case 0x8b85:case 0x8b86:case 0x8b87:case 0x8b88:case 0x8b89:case 0x8b8a:
            value=s!=gl_.shaders.end()?gl_shader_parameter(*s->second,name):gl_program_parameter(*p->second,name);break;
        default:error(0x500);return 0;
        }
        if(!value){error(0x502);return 0;}
        write(op==GlOperation::GetObjectParameterfv?std::bit_cast<std::uint32_t>(static_cast<float>(*value)):*value);
        return 1;
    }
    case GlOperation::GetAttachedShaders:{
        const auto p=program();if(!p)return 0;
        const auto count=std::min(p->attached.size(),output.size()/sizeof(std::uint32_t));
        auto attachment=p->attached.begin();
        for(std::size_t i=0;i<count;++i,++attachment){
            const auto name=static_cast<std::uint32_t>(attachment->first);
            std::memcpy(output.data()+i*sizeof(name),&name,sizeof(name));
        }
        return count+1;
    }
    case GlOperation::UseProgram:{
        const auto name=u(0);
        if(gl_.feedback().running()){error(0x502);return 0;}
        if(!name){gl_bind_program(0);return 1;}
        auto p=program();if(!p)return 0;
        if(!p->linked){error(0x502);return 0;}
        gl_bind_program(name,std::move(p));
        return 1;
    }
    case GlOperation::GetUniformLocation:if(auto p=program()){if(!p->linked)error(0x502);else if(auto it=p->locations.find(text());it!=p->locations.end())return static_cast<unsigned>(it->second);}return UINT32_MAX;
    case GlOperation::GetUniformIndices:case GlOperation::GetActiveUniformsiv:case GlOperation::GetActiveUniformName:
    case GlOperation::GetUniformBlockIndex:case GlOperation::GetActiveUniformBlockName:
    case GlOperation::GetActiveUniformBlockiv:case GlOperation::GetActiveAtomicCounterBufferiv:case GlOperation::UniformBlockBinding:{
        auto p=program();
        if(!p)return op==GlOperation::GetUniformBlockIndex?UINT32_MAX:0;
        return gl_uniform_block_query(*p,op,args,data,output);
    }
    case GlOperation::GetActiveUniform:case GlOperation::GetActiveAttrib:{
        const auto p=program();if(!p)return 0;
        const auto& variables=op==GlOperation::GetActiveUniform?p->active_uniforms:p->active_attributes;
        if(u(1)>=variables.size()){error(0x501);return 0;}
        constexpr auto header=2*sizeof(std::uint32_t);
        if(output.size()<header)return 0;
        const auto& variable=variables[u(1)];
        const std::array values{variable.count,variable.type};
        std::memcpy(output.data(),values.data(),header);
        if(output.size()==header)return 1;
        const auto length=std::min(output.size()-header-1,variable.name.size());
        std::memcpy(output.data()+header,variable.name.data(),length);output[header+length]=0;
        return length+1;
    }
    case GlOperation::GetUniformfv:case GlOperation::GetUniformiv:case GlOperation::GetUniformuiv:case GlOperation::GetUniformdv:{
        const auto p=program();if(!p)return 0;
        const auto* slot=p->linked?gl_uniform_location(*p,u(1)):nullptr;
        if(!slot){error(0x502);return 0;}
        const auto& location=*slot;const auto count=location.components*location.columns;
        const bool wide=op==GlOperation::GetUniformdv;
        if(output.size()<count*(wide?sizeof(double):sizeof(std::uint32_t)))return 0;
        const auto& target=location.targets.front();const auto& stage=p->stages[target.stage];
        const unsigned result_type=op==GlOperation::GetUniformfv?0x1406:op==GlOperation::GetUniformiv?0x1404:0x1405;
        const auto store=[&](unsigned index,std::uint64_t word,unsigned type){
            if(wide){
                const double value=gl_uniform_query_number(word,type);
                std::memcpy(output.data()+index*sizeof(value),&value,sizeof(value));
                return;
            }
            const auto value=gl_uniform_query_value(word,type,result_type);
            std::memcpy(output.data()+index*sizeof(value),&value,sizeof(value));
        };
        if(target.kind!=GlUniformKind::value){
            const auto& units=target.kind==GlUniformKind::image?stage.image_units:stage.units;
            store(0,static_cast<std::uint32_t>(units[target.index][target.element]),0x1404);
            return 1;
        }
        const auto& uniform=stage.reflection.uniforms[target.index];
        for(unsigned column=0;column<location.columns;++column)for(unsigned row=0;row<location.components;++row){
            std::uint64_t value=0;
            std::memcpy(&value,stage.uniforms.data()+gl_uniform_offset(uniform,target.element,column,row),gl_uniform_scalar_size(uniform.type));
            store(column*location.components+row,value,location.type);
        }
        return count;
    }
    case GlOperation::GenFramebuffers:{if(n(0)<0 || output.size()<static_cast<std::size_t>(u(0))*4){error(0x501);return 0;}for(unsigned i=0;i<u(0);++i){while(!gl_.next_framebuffer || gl_.framebuffers.contains(gl_.next_framebuffer))++gl_.next_framebuffer;const auto id=gl_.next_framebuffer++;auto fb=std::make_shared<GlFramebuffer>();fb->bound=args.size()>1 && u(1);gl_.framebuffers[id]=std::move(fb);std::memcpy(output.data()+i*4,&id,4);}return 1;}
    case GlOperation::IsFramebuffer:{const auto it=gl_.framebuffers.find(u(0));return u(0) && it!=gl_.framebuffers.end() && it->second && it->second->bound;}
    case GlOperation::GenRenderbuffers:{
        if(n(0)<0 || output.size()<static_cast<std::size_t>(u(0))*4){error(0x501);return 0;}
        const bool create=args.size()>1 && u(1);
        unsigned issued=0;
        try{
            for(;issued<u(0);++issued){
                while(!gl_.next_renderbuffer || gl_.renderbuffers.contains(gl_.next_renderbuffer))++gl_.next_renderbuffer;
                const unsigned id=gl_.next_renderbuffer++;
                if(create)gl_create_renderbuffer(id);
                else gl_.renderbuffers[id]=nullptr;
                std::memcpy(output.data()+issued*4,&id,4);
            }
        }catch(const std::bad_alloc&){
            for(unsigned i=0;i<issued;++i){
                unsigned id;std::memcpy(&id,output.data()+i*4,4);gl_.renderbuffers.erase(id);
            }
            throw;
        }
        return 1;
    }
    case GlOperation::BindRenderbuffer:{
        if(u(0)!=0x8d41){error(0x500);return 0;}
        if(u(1))gl_create_renderbuffer(u(1));
        gl_.renderbuffer=u(1);return 0;
    }
    case GlOperation::DeleteRenderbuffers:for(std::size_t i=0;i+4<=data.size();i+=4){unsigned id;std::memcpy(&id,data.data()+i,4);if(!id)continue;const auto found=gl_.renderbuffers.find(id);if(found==gl_.renderbuffers.end())continue;const auto object=found->second;
            if(gl_.renderbuffer==id)gl_.renderbuffer=0;
            // 附加在目前綁定的 framebuffer 上者先解除附加；其他 framebuffer 保留物件直到解除附加。
            if(object)for(const auto bound:{gl_.draw_framebuffer,gl_.read_framebuffer})if(bound){auto& attachments=gl_.framebuffers.at(bound)->attachments;for(auto it=attachments.begin();it!=attachments.end();)it=it->second.renderbuffer==object?attachments.erase(it):std::next(it);}
            gl_.renderbuffers.erase(found);}return 0;
    case GlOperation::IsRenderbuffer:{const auto it=gl_.renderbuffers.find(u(0));return u(0) && it!=gl_.renderbuffers.end() && it->second && it->second->bound;}
    case GlOperation::RenderbufferStorage:gl_renderbuffer_storage(args);return 0;
    case GlOperation::GetRenderbufferParameteriv:{
        const auto* object=gl_renderbuffer_for(u(0),u(2));if(!object)return 0;
        const auto format=gl_renderbuffer_format(object->format);unsigned value=0;
        switch(u(1)){case 0x8d42:value=object->width;break;case 0x8d43:value=object->height;break;case 0x8d44:value=object->format;break;
        case gl_rb_color_samples_nv:case gl_rb_storage_samples_amd:case 0x8cab:value=object->samples;break;
        case 0x8d50:case 0x8d51:case 0x8d52:case 0x8d53:case 0x8d54:case 0x8d55:value=object->texture.native && format?format->bits[u(1)-0x8d50]:0;break;default:error(0x500);return 0;}
        write(value);return 1;}
    case GlOperation::FramebufferRenderbuffer:
    case GlOperation::FramebufferParameter:case GlOperation::GetFramebufferParameter:
    case GlOperation::InvalidateFramebuffer:
    case GlOperation::ReadBuffer:case GlOperation::DrawBuffer:case GlOperation::DrawBuffers:
        return gl_framebuffer_control(op,args,data,output);
    case GlOperation::GetFramebufferAttachmentParameteriv:if(const auto value=gl_attachment_parameter(args)){write(*value);return 1;}return 0;
    case GlOperation::BlitFramebuffer:gl_blit(args);return 0;
    case GlOperation::GetAttribLocation:{
        // 客體屬性位置沿用連結完成的反射對應。
        auto p=program();if(!p)return UINT32_MAX;if(!p->linked){error(0x502);return UINT32_MAX;}const auto name=text();if(p->spirv || name.starts_with("gl_"))return UINT32_MAX;
        if(std::none_of(p->active_attributes.begin(),p->active_attributes.end(),[&](const auto& input){return input.name==name;}))return UINT32_MAX;
        for(const auto& stage:p->stages)if(stage.reflection.stage==0x8b31)for(const auto& input:stage.reflection.attributes)if(input.name==name){const auto binding=p->linked_attributes.find(name);return binding==p->linked_attributes.end()?input.location:binding->second;}
        return UINT32_MAX;}
    case GlOperation::IsShader:return u(0) && gl_.shaders.contains(u(0));
    case GlOperation::IsProgram:return u(0) && gl_.programs.contains(u(0));
    case GlOperation::GenerateMipmap:{
        auto target=u(0);
        const auto selector=args.size()>2?u(1):0U;
        auto* bound=gl_texture_for_command(selector,selector?u(2):0U,target);
        if(!bound)return 0;
        if(gl_is_multisample_target(target) || target==gl_texture_buffer){error(selector?0x502:0x500);return 0;}
        auto& t=*bound;
        if(target==0x806f){if(!generate_gl_volume_mips(t))error(0x502);return 0;}
        if(target==gl_texture_cube){if(!generate_gl_cube_mips(t))error(0x502);return 0;}
        try{if(gl_generate_compressed_mips(t,t.effective_base()))return 0;}
        catch(const std::invalid_argument&){error(0x502);return 0;}
        if(!gl_generate_texture_2d_mips(t))error(0x502);
        return 0;
    }
    case GlOperation::GenTextures:return std::nullopt;
    case GlOperation::BindFramebuffer:{if(u(0)!=0x8d40 && u(0)!=0x8ca8 && u(0)!=0x8ca9){error(0x500);return 0;}if(u(1)){auto& object=gl_.framebuffers[u(1)];if(!object)object=std::make_shared<GlFramebuffer>();object->bound=true;}if(u(0)!=0x8ca8)gl_.draw_framebuffer=u(1);if(u(0)!=0x8ca9)gl_.read_framebuffer=u(1);return 0;}
    case GlOperation::FramebufferTexture2D:gl_framebuffer_texture(args);return 0;
    case GlOperation::DeleteFramebuffers:for(std::size_t i=0;i+4<=data.size();i+=4){unsigned id;std::memcpy(&id,data.data()+i,4);if(gl_.draw_framebuffer==id)gl_.draw_framebuffer=0;if(gl_.read_framebuffer==id)gl_.read_framebuffer=0;gl_.framebuffers.erase(id);}return 0;
    case GlOperation::CheckFramebufferStatus:{
        if(u(0)!=0x8d40 && u(0)!=0x8ca8 && u(0)!=0x8ca9){error(0x500);return 0;}
        const bool read=u(0)==0x8ca8;
        const auto named=args.size()>2?u(2):0U;
        if(!named)return gl_framebuffer_status(read);
        if(u(1)){
            const auto found=gl_.framebuffers.find(u(1));
            if(found==gl_.framebuffers.end() || (named==1 && !found->second->bound)){error(0x502);return 0;}
        }
        return gl_framebuffer_status(u(1),read);
    }
    case GlOperation::PolygonMode:if(u(0)!=0x408 || (u(1)!=0x1b01 && u(1)!=0x1b02))error(0x500);else gl_.polygon_mode=u(1);return 0;
    case GlOperation::DrawArrays:case GlOperation::DrawElements:
    case GlOperation::DrawArraysInstanced:case GlOperation::DrawElementsInstanced:
        if(!gl_programmable_draw_bound()){
            if(u(0)==gl_patches){error(0x502);return 0;}
            return std::nullopt;
        }
        gl_draw(op,args,data);return 0;
    default:return std::nullopt;
    }
}
namespace {
struct GlTextureStorage {
    MTLPixelFormat format;
    unsigned channels,component;
    unsigned texel_size()const{return component?channels*component:4U;}
};
std::optional<GlTextureStorage> gl_texture_storage(unsigned internal){
    unsigned channels=4,component=1;MTLPixelFormat format=MTLPixelFormatRGBA8Unorm;
    switch(internal){
    case 3:case 4:case 0x1906:case 0x1907:case 0x1908:case 0x1909:case 0x190a:case 0x8049:case 0x8051:case 0x8058:break;
    case 0x8c41:case 0x8c43:format=MTLPixelFormatRGBA8Unorm_sRGB;break;
    case 0x1903:case 0x8229:channels=1;format=MTLPixelFormatR8Unorm;break;
    case 0x822b:channels=2;format=MTLPixelFormatRG8Unorm;break;
    case 0x8f94:channels=1;format=MTLPixelFormatR8Snorm;break;
    case 0x8f95:channels=2;format=MTLPixelFormatRG8Snorm;break;
    case 0x8f97:format=MTLPixelFormatRGBA8Snorm;break;
    case 0x8f98:channels=1;component=2;format=MTLPixelFormatR16Snorm;break;
    case 0x8f99:channels=2;component=2;format=MTLPixelFormatRG16Snorm;break;
    case 0x8f9b:component=2;format=MTLPixelFormatRGBA16Snorm;break;
    case 0x8059:component=0;format=MTLPixelFormatRGB10A2Unorm;break;
    case 0x822a:channels=1;component=2;format=MTLPixelFormatR16Unorm;break;
    case 0x822c:channels=2;component=2;format=MTLPixelFormatRG16Unorm;break;
    case 0x8054:case 0x805b:component=2;format=MTLPixelFormatRGBA16Unorm;break;
    case 0x8c3a:channels=3;component=0;format=MTLPixelFormatRG11B10Float;break;
    case 0x822d:channels=1;component=2;format=MTLPixelFormatR16Float;break;
    case 0x822e:channels=1;component=4;format=MTLPixelFormatR32Float;break;
    case 0x822f:channels=2;component=2;format=MTLPixelFormatRG16Float;break;
    case 0x8230:channels=2;component=4;format=MTLPixelFormatRG32Float;break;
    case 0x881b:case 0x881a:component=2;format=MTLPixelFormatRGBA16Float;break;
    case 0x8815:case 0x8814:component=4;format=MTLPixelFormatRGBA32Float;break;
    case 0x1902:case 0x81a5:case 0x81a6:case 0x81a7:case 0x8cac:channels=1;component=4;format=MTLPixelFormatDepth32Float;break;
    default:return std::nullopt;}
    return GlTextureStorage{format,channels,component};
}
std::optional<GlTextureStorage> gl_image_texture_storage(unsigned internal){
    if(const auto* integer=gl_integer_renderbuffer(internal))
        return GlTextureStorage{integer->format,integer->storage_components,integer->component_bytes};
    return gl_texture_storage(internal);
}
std::array<float,4> gl_texture_components(unsigned internal,std::array<float,4> values){
    if(internal==0x1906)values={0,0,0,values[3]};
    else if(internal==0x1909)values={values[0],values[0],values[0],1};
    else if(internal==0x190a)values={values[0],values[0],values[0],values[3]};
    else if(internal==0x8049)values={values[0],values[0],values[0],values[0]};
    if(internal==3 || internal==0x1907 || internal==0x8051 || internal==0x8054 || internal==0x881b || internal==0x8815 || internal==0x8c41)values[3]=1;
    return values;
}
void gl_store_texture_pixel(const GlTextureStorage& storage,unsigned internal,std::array<float,4> values,std::uint8_t* pixel){
    const auto [format,channels,component]=storage;
    const bool packed=format==MTLPixelFormatRG11B10Float;
    values=gl_texture_components(internal,values);
    if(packed){const auto word=pack_rg11b10(values[0],values[1],values[2]);std::memcpy(pixel,&word,4);}
    else if(format==MTLPixelFormatRGB10A2Unorm){
        unsigned word=0;
        for(unsigned i=0;i<4;++i){
            const auto value=std::clamp(std::isnan(values[i])?0.F:values[i],0.F,1.F);
            word|=static_cast<unsigned>(std::round(value*(i==3?3.F:1023.F)))<<(i*10);
        }
        std::memcpy(pixel,&word,4);
    }else if(internal==0x8f94 || internal==0x8f95 || internal==0x8f97 ||
             internal==0x8f98 || internal==0x8f99 || internal==0x8f9b){
        for(unsigned i=0;i<channels;++i){
            const auto value=std::clamp(std::isnan(values[i])?0.F:values[i],-1.F,1.F);
            if(component==1){
                const auto word=static_cast<std::int8_t>(std::round(value*127.F));
                std::memcpy(pixel+i,&word,1);
            }else{
                const auto word=static_cast<std::int16_t>(std::round(value*32767.F));
                std::memcpy(pixel+i*2,&word,2);
            }
        }
    }
    else for(unsigned c=0;c<channels;++c){const auto value=values[c];if(component==1)pixel[c]=static_cast<std::uint8_t>(std::clamp(value,0.F,1.F)*255.F+.5F);else if(component==4)std::memcpy(pixel+c*4,&value,4);else if(format==MTLPixelFormatR16Unorm || format==MTLPixelFormatRG16Unorm || format==MTLPixelFormatRGBA16Unorm){const auto word=static_cast<std::uint16_t>(std::clamp(std::isnan(value)?0.F:value,0.F,1.F)*65535.F+.5F);std::memcpy(pixel+c*2,&word,2);}else{const __fp16 half=static_cast<__fp16>(value);std::memcpy(pixel+c*2,&half,2);}}
}
}

void MetalGl::gl_texture(std::span<const std::uint64_t> supplied,std::span<const std::uint8_t> data,bool subimage,
                         Texture* object,bool probe,bool convolution,bool transfer){
    // 完整定義與局部更新共用格式轉換、UNPACK 版面及 GPU 同步。
    std::array<std::uint64_t,8> a{};for(unsigned i=0;i<a.size();++i)a[i]=static_cast<std::uint32_t>(supplied[i]);
    const unsigned target=static_cast<unsigned>(a[0]);const bool one_d=target==0xde0 || target==0x8063;
    if(gl_is_cube_face(target) || target==gl_proxy_cube){gl_cube_texture(a,data,subimage,object,true,probe);return;}
    if(target!=0xde0 && target!=0xde1 && target!=0x8063 && target!=0x8064){error(0x500);return;}
    const auto wi=subimage?4U:3U,hi=wi+1;
    const GlConvolutionExtent source{static_cast<unsigned>(a[wi]),static_cast<unsigned>(a[hi])};
    if(source.width>INT32_MAX || source.height>INT32_MAX){error(0x501);return;}
    auto* bound=object?object:bound_texture(target==0x8063?0xde0U:target==0x8064?0xde1U:target);
    if(!bound){error(0x500);return;}
    auto& t=*bound;
    const auto level=static_cast<unsigned>(a[1]);
    const auto proxy=!subimage && (target==0x8064 || target==0x8063);
    if(!subimage && !proxy && t.immutable_levels){error(0x502);return;}
    const auto* indexed=subimage?gl_indexed_image(t,target,level):nullptr;
    const auto index_format=subimage?(indexed?indexed->format:0U):static_cast<unsigned>(a[2]);
    if(gl_index_bits(index_format) || index_format==0x1900){
        if(one_d && (source.height!=1 || (subimage && a[3]))){error(0x501);return;}
        gl_index_texture(t,target,index_format,{level,subimage?static_cast<unsigned>(a[2]):0U,
            subimage?static_cast<unsigned>(a[3]):0U,0,source.width,source.height,1},
            static_cast<unsigned>(a[6]),static_cast<unsigned>(a[7]),data,!subimage,probe,subimage?0U:static_cast<unsigned>(a[5]));
        return;
    }
    const auto dimensions=convolution && transfer?(one_d?1U:2U):0U;
    const auto filter=gl_convolution_color_format(static_cast<unsigned>(a[6]))?active_convolution(dimensions):-1;
    if(filter>=0 && !(probe && compiling_ && !replaying_ && target!=0x8063 && target!=0x8064)){
        const auto result=convolution_extent(source,filter);
        a[wi]=result.width;
        a[hi]=result.height;
    }
    unsigned xoffset=0,yoffset=0;
    const auto compressed_level=subimage?gl_compressed_image(t,target,level):nullptr;
    unsigned compressed_format=compressed_level?compressed_level->format:0;
    if(!subimage){
        const auto internal=static_cast<unsigned>(a[2]);
        if(gl_compressed_block_bytes(internal)){
            if(one_d){error(0x501);return;}
            compressed_format=internal;
        }else if(internal>=0x84e9 && internal<=0x84ee){
            constexpr std::array<unsigned,6> bases{0x1906,0x1909,0x190a,0x8049,0x1907,0x1908};
            a[2]=bases[internal-0x84e9];
            if(!one_d && !a[5] && internal>=0x84ed)compressed_format=internal==0x84ed?0x83f0:0x83f3;
        }
    }
    if(compressed_format){
        const auto width=static_cast<unsigned>(a[subimage?4:3]),height=static_cast<unsigned>(a[subimage?5:4]);
        const auto format=static_cast<unsigned>(a[6]),type=static_cast<unsigned>(a[7]);
        if(const auto e=pixel_format_error(format,type)){error(e);return;}
        if(format==0x1902 || format==0x1901){error(0x502);return;}
        if(level>14 || width>INT32_MAX || height>INT32_MAX || (!subimage && a[5]>1)){error(0x501);return;}
        if(!subimage && a[5]){error(0x502);return;}
        if(proxy){
            if(probe)return;
            TextureLevelInfo info{};
            if(width<=(16384U>>level) && height<=(16384U>>level)){
                info=gl_level_info(width,height,1,compressed_format,MTLPixelFormatInvalid);
            }
            proxy_levels_[level]=info;
            return;
        }
        if(!subimage && (width>(16384U>>level) || height>(16384U>>level))){error(0x501);return;}
        if(probe)return;
        if(subimage){
            xoffset=static_cast<unsigned>(a[2]);yoffset=static_cast<unsigned>(a[3]);
            const auto& previous=*compressed_level;
            if(xoffset>previous.width || yoffset>previous.height || width>previous.width-xoffset || height>previous.height-yoffset){error(0x501);return;}
            if(!width || !height)return;
            if(((xoffset || yoffset) && !gl_compressed_region(previous,xoffset,yoffset,width,height)) || data.empty()){
                error(0x502);return;
            }
        }
        std::vector<std::uint8_t> compressed;
        if(width && height && !data.empty()){
            if(std::uint64_t{source.width}*source.height>32U*1024U*1024U)throw std::bad_alloc{};
            auto image=unpack_image(source.width,source.height,format,type,data,!transfer,true,transfer,dimensions);
            if(!image || image->kind!=1)return;
            if(image->discarded){
                if(!subimage)gl_store_compressed(t,level,compressed_format,width,height,{});
                return;
            }
            if(gl_s3tc_rgb(compressed_format))for(std::size_t i=3;i<image->values.size();i+=4)image->values[i]=1;
            const std::span rgba(reinterpret_cast<const std::uint8_t*>(image->values.data()),image->values.size()*sizeof(float));
            if(subimage)gl_update_compressed_pixels(t,{level,xoffset,yoffset,0,width,height,1},rgba,2,16);
            else compressed=gl_convert_blocks(rgba,2,width,height,compressed_format,width,height,1);
        }
        if(!subimage)gl_store_compressed(t,level,compressed_format,width,height,compressed);
        if(level==t.effective_base() && t.generate_mipmap && width && height)gl_generate_compressed_mips(t,level,true);
        return;
    }
    if(subimage){
        if(target!=0xde1 && target!=0xde0){error(0x500);return;}
        if(one_d && (a[3] || a[5]!=1)){error(0x501);return;}
        if(static_cast<unsigned>(a[1])>14 || static_cast<unsigned>(a[2])>INT32_MAX || static_cast<unsigned>(a[3])>INT32_MAX || static_cast<unsigned>(a[4])>16384 || static_cast<unsigned>(a[5])>16384){error(0x501);return;}
        if(!t.native || !t.formats.contains(level)){error(0x502);return;}
        xoffset=static_cast<unsigned>(a[2]);yoffset=static_cast<unsigned>(a[3]);
        const auto width=std::max<NSUInteger>(1,t.native.width>>level),height=std::max<NSUInteger>(1,t.native.height>>level);
        if(xoffset>width || yoffset>height || a[4]>width-xoffset || a[5]>height-yoffset){error(0x501);return;}
        a[2]=t.formats.at(level);a[3]=a[4];a[4]=a[5];a[5]=0;
    }
    const auto u=[&](unsigned i){return static_cast<unsigned>(a[i]);};
    if(u(0)!=0xde1 && u(0)!=0xde0 && !proxy){error(0x500);return;}if(!subimage && one_d && u(4)!=1){error(0x501);return;}if(u(1)>14 || u(3)>INT32_MAX || u(4)>INT32_MAX || u(5)>1 || (!proxy && (u(3)>16384 || u(4)>16384 || u(5)))){error(0x501);return;}
    const bool legacy_components=u(2)==0x1906 || u(2)==0x1909 || u(2)==0x190a || u(2)==0x8049;
    const unsigned source_channels=u(6)==0x1903 || u(6)==0x1902?1U:u(6)==0x8227?2U:u(6)==0x1907?3U:u(6)==0x1908?4U:0U;
    const bool source_packed=u(7)==0x8c3b;
    const unsigned source_unit=u(7)==0x1401?1U:u(7)==0x1406 || source_packed?4U:(u(7)==0x140b || u(7)==0x1403)?2U:0U;
    if(const auto e=pixel_format_error(u(6),u(7))){error(e);return;}
    const bool generic=!transfer || legacy_components || !source_channels || !source_unit || filter>=0 ||
        (u(6)!=0x1902 && (pixel_statistics_active() || color_table_lookup_flags()));
    const auto source_bytes=source_packed?4U:source_channels*source_unit;
    const auto storage=gl_texture_storage(u(2));if(!storage){error(0x501);return;}
    const auto [format,channels,component]=*storage;
    const bool depth_source=u(6)==0x1902;
    if(u(6)==0x1901 || depth_source!=(format==MTLPixelFormatDepth32Float)){error(0x502);return;}
    const bool packed=format==MTLPixelFormatRG11B10Float;const auto bytes_per_pixel=storage->texel_size();
    if(proxy){
        if(probe)return;
        TextureLevelInfo info{};
        // 依同一份格式映射及 Metal 的尺寸上限回報能力，不配置資源或讀取像素。
        if(!u(5) && u(3)<=(16384U>>u(1)) && u(4)<=(16384U>>u(1))){
            info.width=u(3);info.height=u(4);info.format=u(2);
            if(u(2)==0x1906)info.bits[3]=8;
            else if(u(2)==0x1909 || u(2)==0x190a){info.luminance=8;if(u(2)==0x190a)info.bits[3]=8;}
            else if(u(2)==0x8049)info.intensity=8;
            else if(format==MTLPixelFormatDepth32Float)info.depth=32;
            else for(unsigned i=0;i<channels;++i)info.bits[i]=packed?(i==2?10U:11U):component*8;
        }
        proxy_levels_[u(1)+(one_d?16U:0U)]=info;return;
    }
    const auto* indexed_base=!subimage && level && t.formats.empty()?gl_indexed_image(t,target,0):nullptr;
    if(!subimage && level && !(probe && compiling_ && !replaying_)){
        const auto base_width=indexed_base?indexed_base->width:t.native.width;
        const auto base_height=indexed_base?indexed_base->height:t.native.height;
        const auto levels=indexed_base?static_cast<NSUInteger>(std::bit_width(std::max(base_width,base_height))):
            t.native.mipmapLevelCount;
        if(!base_width || !base_height || level>=levels || (indexed_base?format==MTLPixelFormatDepth32Float:format!=t.native.pixelFormat) ||
           u(3)!=std::max<NSUInteger>(1,base_width>>level) || u(4)!=std::max<NSUInteger>(1,base_height>>level)){
            error(0x501);return;
        }
    }
    if(probe)return;
    std::optional<PixelImage> decoded;
    if(generic && !data.empty() && u(3) && u(4)){
        if(std::uint64_t{source.width}*source.height>32U*1024U*1024U)throw std::bad_alloc{};
        decoded=unpack_image(source.width,source.height,u(6),u(7),data,!transfer,false,transfer,dimensions);
        if(!decoded)return;
    }
    if(indexed_base){
        const auto levels=static_cast<unsigned>(std::bit_width(std::max(indexed_base->width,indexed_base->height)));
        auto image=make_gl_texture_2d(indexed_base->width,indexed_base->height,u(2),format,bytes_per_pixel,levels);
        t.native=image.native;
        t.lease=std::move(image.lease);
    }
    if(!subimage && u(1)==0){flush(true);if(!u(3) || !u(4)){t.native=nil;t.lease.reset();t.formats.clear();t.compressed.erase(0);gl_clear_indexed_image(t,target,0);return;}const bool mipmapped=format!=MTLPixelFormatDepth32Float;
        const auto levels=mipmapped?static_cast<unsigned>(std::bit_width(std::max(u(3),u(4)))):1U;
        auto image=make_gl_texture_2d(u(3),u(4),u(2),format,bytes_per_pixel,levels);
        t.native=image.native;t.lease=std::move(image.lease);t.formats.clear();
    }
    if(!subimage){t.formats[u(1)]=u(2);gl_clear_indexed_image(t,target,level);if(t.compressed.erase(level)){t.compressed_texture=nil;t.compressed_lease.reset();}}
    if(decoded && decoded->discarded)return;
    if(!u(3) || !u(4))return;
    if(data.empty()){if(subimage)error(0x502);return;}
    const auto [stride,start]=decoded?std::pair<std::size_t,std::size_t>{}:pixel_layout(u(3),source_bytes,false);
    if(!decoded && start+(u(4)-1)*stride+static_cast<std::size_t>(u(3))*source_bytes>data.size()){error(0x501);return;}
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(u(3))*u(4)*bytes_per_pixel);
    // 客體影像依規格先做像素傳輸（色彩縮放／偏移與 MAP_COLOR；深度來源為深度縮放／偏移），再換成內部格式。
    const auto& pixel_transfer=state_.transfer;
    const bool transfer_color=!depth_source && color_transfer_active();
    const bool transfer_depth=depth_source && (pixel_transfer.depth_scale!=1 || pixel_transfer.depth_bias!=0);
    for(unsigned y=0;y<u(4);++y)for(unsigned x=0;x<u(3);++x){std::array<float,4> values{0,0,0,1};
        if(decoded){
            const auto index=static_cast<std::size_t>(y)*u(3)+x;
            if(depth_source)values[0]=decoded->values[index];
            else std::copy_n(decoded->values.data()+index*4,4,values.begin());
        }
        else for(unsigned c=0;c<std::min(channels,source_channels);++c){const auto at=start+y*stride+x*source_bytes;
            if(source_packed){std::uint32_t word;std::memcpy(&word,data.data()+at,4);if(pixel_[0xcf0])word=__builtin_bswap32(word);values[c]=unpack_rg11b10(word,c);}
            else if(source_unit==1)values[c]=data[at+c]/255.F;
            else if(source_unit==4)std::memcpy(&values[c],data.data()+at+c*4,4);
            else if(u(7)==0x1403){std::uint16_t word;std::memcpy(&word,data.data()+at+c*2,2);if(pixel_[0xcf0])word=__builtin_bswap16(word);values[c]=word/65535.F;}
            else{__fp16 half;std::memcpy(&half,data.data()+at+c*2,2);values[c]=half;}}
        if(!decoded){if(transfer_color)color_transfer(values,true,0);else if(transfer_depth)values[0]=depth_transfer(values[0]);}
        auto* pixel=pixels.data()+(static_cast<std::size_t>(y)*u(3)+x)*bytes_per_pixel;
        gl_store_texture_pixel(*storage,u(2),values,pixel);
    }
    flush(true);[t.native replaceRegion:MTLRegionMake2D(xoffset,yoffset,u(3),u(4)) mipmapLevel:u(1) withBytes:pixels.data() bytesPerRow:u(3)*bytes_per_pixel];
    if(u(1)==t.effective_base() && t.generate_mipmap)gl_generate_texture_2d_mips(t,true);
}
namespace {
bool gl_layered_texture_target(unsigned target){
    return target==0x806f || target==gl_texture_2d_ms_array || target==gl_texture_cube || gl_is_texture_array(target);
}
void gl_target_plane(MTLRenderPassAttachmentDescriptor* target,const GlAttachment& attachment,
                     unsigned plane,bool layered=false){
    target.texture=attachment.texture.native;
    target.level=attachment.native_level;
    if(attachment.texture_target==0x806f)target.depthPlane=plane;
    else if(attachment.texture_target==gl_texture_cube || gl_is_texture_array(attachment.texture_target)){
        if(attachment.layered && !layered)target.texture=attachment.slice_view;
        else if(attachment.layered)target.slice=plane;
    }else if(attachment.texture_target==gl_texture_2d_ms_array){
        if(!layered && plane==attachment.layer && attachment.slice_view)target.texture=attachment.slice_view;
        else target.slice=plane;
    }
}
}

void MetalGl::gl_framebuffer_texture(std::span<const std::uint64_t> args){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const unsigned selector=u(0),slot=u(1),target=u(2),name=u(3),level=u(4),plane=u(5),flags=args.size()>6?u(6):0U;
    const bool named=flags&gl_fbo_named,whole=flags&gl_fbo_whole_level;
    const bool face=gl_is_cube_face(target),face_command=flags&gl_fbo_cube_face;
    if(!named && selector!=0x8d40 && selector!=0x8ca8 && selector!=0x8ca9){error(0x500);return;}
    const auto framebuffer=named?selector:selector==0x8ca8?gl_.read_framebuffer:gl_.draw_framebuffer;
    const auto object=gl_.framebuffers.find(framebuffer);
    if(!framebuffer || object==gl_.framebuffers.end() ||
       (named && !(flags&gl_fbo_ext_named) && !object->second->bound)){error(0x502);return;}
    if((slot<0x8ce0 || slot>=0x8ce8) && slot!=0x8d00 && slot!=0x8d20 && slot!=0x821a){error(0x500);return;}
    if((!face_command || name) && !face && (face_command ||
       (target && target!=0xde0 && target!=0xde1 && target!=0x806f && target!=gl_texture_2d_ms))){error(0x500);return;}
    if(name && level>14){error(0x501);return;}
    auto& attachments=object->second->attachments;
    const auto each_slot=[&](auto action){
        if(slot==0x821a){action(0x8d00);action(0x8d20);}
        else action(slot);
    };
    if(!name){each_slot([&](unsigned point){attachments.erase(point);});return;}
    const auto texture=textures_.find(name);
    if(texture==textures_.end() || (!target && !texture->second.created)){error(target?0x502:0x501);return;}
    const auto type=texture->second.target?texture->second.target:0xde1U;
    if(type==gl_texture_buffer){error(0x502);return;}
    const bool layered_type=gl_layered_texture_target(type);
    const bool layer_command=!target && !whole;
    if((target && (face?gl_texture_cube:target)!=type) || (layer_command &&
        (!layered_type || (type==gl_texture_cube && (!named || (flags&gl_fbo_ext_named)))))){error(0x502);return;}
    if((gl_is_multisample_target(type) && level) ||
       (type==0x806f && level>=std::bit_width(max_volume_size)) ||
       (layered_type && !whole && plane>=(type==gl_texture_cube?gl_cube_face_count:2048U))){error(0x501);return;}
    const auto layer=face?target-gl_cube_positive_x:layered_type&&!whole?plane:0U;
    const GlAttachment attached{name,level,texture->second,{},type,layer,whole&&layered_type};
    each_slot([&](unsigned point){attachments.insert_or_assign(point,attached);});
    if(named && (flags&gl_fbo_ext_named))object->second->bound=true;
}

bool MetalGl::gl_refresh_attachment(GlAttachment& attachment){
    if(attachment.renderbuffer)attachment.texture=attachment.renderbuffer->texture;
    else if(const auto it=textures_.find(attachment.name);it!=textures_.end())attachment.texture=it->second;
    attachment.native_level=attachment.level;
    attachment.layer_count=1;
    if(attachment.texture_target==0x806f){
        const auto image=attachment.texture.volume_levels.find(attachment.level);
        if(image==attachment.texture.volume_levels.end() || !image->second.native || attachment.layer>=image->second.depth)return false;
        attachment.texture.native=image->second.native;
        attachment.texture.lease=image->second.lease;
        attachment.native_level=image->second.level;
        if(attachment.layered)attachment.layer_count=image->second.depth;
    }else if(attachment.texture_target==gl_texture_cube){
        attachment.slice_view=nil;
        if(attachment.layered){
            const auto* level=gl_complete_cube_level(attachment.texture,attachment.level);
            if(!level)return false;
            attachment.texture.native=level->layered_view;
            attachment.texture.lease=level->cube.lease;
            attachment.native_level=0;
            attachment.layer_count=gl_cube_face_count;
            attachment.slice_view=level->faces[0].native;
        }else{
            const auto* face=gl_cube_face(attachment.texture.cube.get(),attachment.level,attachment.layer);
            if(!face || !face->native)return false;
            attachment.texture.native=face->native;
            attachment.texture.lease=face->lease;
            attachment.native_level=face->level;
        }
    }else if(gl_is_texture_array(attachment.texture_target)){
        auto& texture=attachment.texture;
        const auto image=gl_texture_array_layer(texture,attachment.level,attachment.layer);
        if(!image.native)return false;
        attachment.native_level=0;
        attachment.slice_view=image.native;
        if(attachment.layered){
            attachment.layer_count=texture.view.layers;
            texture.native=[texture.native newTextureViewWithPixelFormat:texture.native.pixelFormat textureType:MTLTextureType2DArray
                levels:NSMakeRange(attachment.level,1) slices:NSMakeRange(0,attachment.layer_count)];
        }else texture.native=image.native;
    }else if(attachment.texture_target==gl_texture_2d_ms_array){
        const auto& image=attachment.texture;
        if(!image.native || attachment.layer>=image.multisample.layers)return false;
        if(attachment.layered)attachment.layer_count=image.multisample.layers;
        if(attachment.slice_view.parentTexture!=image.native){
            attachment.slice_view=[image.native newTextureViewWithPixelFormat:image.native.pixelFormat
                textureType:MTLTextureType2DMultisample levels:NSMakeRange(0,1) slices:NSMakeRange(attachment.layer,1)];
        }
        if(!attachment.slice_view)return false;
    }
    const bool defined=attachment.renderbuffer || attachment.texture_target==0x806f ||
        attachment.texture_target==gl_texture_cube || attachment.texture.formats.contains(attachment.level);
    return defined && attachment.texture.native && attachment.native_level<attachment.texture.native.mipmapLevelCount &&
        !gl_compressed_image(attachment.texture,attachment.texture_target,attachment.level);
}

void MetalGl::gl_attachment_written(const GlAttachment& attachment){
    if(attachment.texture_target==gl_texture_cube && attachment.texture.cube)
        attachment.texture.cube->mip_chain={};
    if(attachment.texture_target!=0x806f)return;
    if(const auto found=textures_.find(attachment.name);found!=textures_.end())found->second.volume_mips={};
}

unsigned MetalGl::gl_framebuffer_status(bool read){
    return gl_framebuffer_status(read?gl_.read_framebuffer:gl_.draw_framebuffer,read);
}
unsigned MetalGl::gl_framebuffer_status(unsigned id,bool read){
    // 每次檢查都依名稱取回附件的最新內容（貼圖可能重新定義、renderbuffer 可能重新配置）；格式須符合附加點，所有附件的樣本數相同。
    if(!id)return 0x8cd5;
    auto& fb=*gl_.framebuffers.at(id);
    fb.layers=0;
    if(fb.attachments.empty()){
        fb.width=fb.defaults[0];
        fb.height=fb.defaults[1];
        fb.layers=fb.defaults[2];
        fb.samples=gl_raster_samples(fb.defaults[3]);
        return fb.width && fb.height?0x8cd5:0x8cd7;
    }
    fb.width=fb.height=UINT32_MAX;
    std::optional<NSUInteger> samples;
    std::optional<bool> fixed_locations;
    unsigned layered_count=0,min_layers=UINT32_MAX,layered_color_target=0;
    bool mixed_color_targets=false;
    for(auto& [slot,attachment]:fb.attachments){
        if(!gl_refresh_attachment(attachment))return 0x8cd6;
        const auto texture=attachment.texture.native;
        fb.width=std::min(fb.width,std::max(1U,static_cast<unsigned>(texture.width>>attachment.native_level)));
        fb.height=std::min(fb.height,std::max(1U,static_cast<unsigned>(texture.height>>attachment.native_level)));
        const auto format=texture.pixelFormat;const bool depth=format==MTLPixelFormatDepth32Float || format==MTLPixelFormatDepth32Float_Stencil8,stencil=format==MTLPixelFormatStencil8 || format==MTLPixelFormatDepth32Float_Stencil8;
        if(slot==0x8d00?!depth:slot==0x8d20?!stencil:(depth || stencil))return 0x8cd6;
        if(samples && *samples!=texture.sampleCount)return 0x8d56;samples=texture.sampleCount;
        const auto fixed=attachment.texture.multisample.fixed;
        if(fixed_locations && *fixed_locations!=fixed)return 0x8d56;
        fixed_locations=fixed;
        if(attachment.layered){
            ++layered_count;min_layers=std::min(min_layers,attachment.layer_count);
            if(slot>=0x8ce0 && slot<0x8ce8){
                mixed_color_targets|=layered_color_target && layered_color_target!=attachment.texture_target;
                layered_color_target=attachment.texture_target;
            }
        }
    }
    if(layered_count && (layered_count!=fb.attachments.size() || mixed_color_targets))return 0x8da8;
    if(layered_count)fb.layers=min_layers;
    fb.samples=static_cast<unsigned>(*samples);
    if(read){if(fb.read_buffer && !fb.attachments.contains(fb.read_buffer))return 0x8cdc;}else for(auto target:fb.draw_buffers)if(target && !fb.attachments.contains(target))return 0x8cdb;return 0x8cd5;
}
MTLRenderPassDescriptor* MetalGl::gl_pass(unsigned color_count,bool layered,GlDrawAttachments& outputs){
    auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
    const auto attach=[&](MTLRenderPassAttachmentDescriptor* target,id<MTLTexture> texture,unsigned level){
        target.texture=texture;
        target.level=level;
        target.loadAction=MTLLoadActionLoad;
        target.storeAction=MTLStoreActionStore;
    };
    if(!gl_.draw_framebuffer){
        const auto attach_window=[&](MTLRenderPassAttachmentDescriptor* target,id<MTLTexture> resolved){
            attach(target,gl_window_render_texture(resolved),0);
            gl_window_resolve_attachment(target);
        };
        for(unsigned i=0;i<color_count;++i){
            const auto selected=state_.window_draw_buffers[i];
            if(selected)attach_window(pass.colorAttachments[i],gl_front_color_buffer(selected)?front_:color_);
        }
        attach_window(pass.depthAttachment,depth_);
        attach_window(pass.stencilAttachment,depth_);
    }else{
        const auto& fb=*gl_.framebuffers.at(gl_.draw_framebuffer);
        pass.renderTargetWidth=fb.width;
        pass.renderTargetHeight=fb.height;
        pass.defaultRasterSampleCount=fb.samples;
        if(layered)pass.renderTargetArrayLength=fb.layers;
        const auto set=[&](MTLRenderPassAttachmentDescriptor* target,unsigned slot,unsigned index){
            if(const auto found=fb.attachments.find(slot);found!=fb.attachments.end()){
                const auto& attachment=found->second;
                gl_target_plane(target,attachment,attachment.layer,layered);
                target.loadAction=MTLLoadActionLoad;target.storeAction=MTLStoreActionStore;
                outputs[index]=&attachment;
            }
        };
        for(unsigned i=0;i<std::min<std::size_t>(fb.draw_buffers.size(),color_count);++i)set(pass.colorAttachments[i],fb.draw_buffers[i],i);
        set(pass.depthAttachment,0x8d00,gl_draw_buffer_count);
        set(pass.stencilAttachment,0x8d20,gl_draw_buffer_count+1);
    }
    return pass;
}
void MetalGl::fixed_gl_draw(GlOperation op,std::span<const std::uint64_t> args,
                            std::span<const std::uint8_t> data,const FixedArrays& arrays){
    if(state_.enabled.contains(gl_rasterizer_discard))return;
    if(!arrays[0].enabled)return;
    const bool indexed=op==GlOperation::DrawElements || op==GlOperation::DrawElementsInstanced;
    const bool instanced=op==GlOperation::DrawArraysInstanced || op==GlOperation::DrawElementsInstanced;
    const auto count=static_cast<unsigned>(args[indexed?1:2]);
    const auto instances=instanced?static_cast<unsigned>(args[indexed?4:3]):1U;
    if(count>1048576 || args[0]>9 || instances>INT32_MAX){error(0x501);return;}
    const auto type=static_cast<unsigned>(args[2]);
    const auto width=indexed?unit(type):0;
    if(indexed && data.size()/width<count){error(0x502);return;}
    const auto restart=indexed?(args.size()>7?gl_draw_restart(args):primitive_restart_token(type)):0;
    for(unsigned instance=0;instance<instances;++instance){
        primitive_=static_cast<unsigned>(args[0]);gl_clear_fixed_vertices();begun_=true;
        try{
            for(unsigned i=0;i<count;++i){
                const auto index=indexed?gl_index_at(data,std::size_t{i}*width,width):
                    static_cast<unsigned>(args[1])+i;
                if(gl_is_restart(index,restart)){
                    if(!vertices_.empty()){end_primitive();gl_clear_fixed_vertices();}
                    continue;
                }
                array_vertex(index,arrays);
            }
        }catch(...){begun_=false;gl_clear_fixed_vertices();throw;}
        begun_=false;
        end_primitive();
    }
}

static bool gl_uses_mapped_vertices(const GlVertexArray& vao,bool indexed){
    return (indexed && vao.elements && vao.elements->mapping.blocks_use()) ||
        std::any_of(vao.attributes.begin(),vao.attributes.end(),[&](const auto& attribute){
            const auto& buffer=vao.bindings[attribute.binding].buffer;
            return attribute.enabled && buffer && buffer->mapping.blocks_use();
        });
}

void MetalGl::capture_gl_draw(GlOperation op,std::span<const std::uint64_t> args,std::span<const std::uint8_t> data){
    const bool indexed=op==GlOperation::DrawElements;
    const bool external_indices=indexed && !gl_draw_array_indices(args);
    const auto count=static_cast<unsigned>(args[indexed?1:2]);
    if(!count)return;
    constexpr std::size_t max_list_bytes=32U*1024U*1024U;
    std::size_t remaining=max_list_bytes-std::min<std::uint64_t>(max_list_bytes,list_bytes_);
    const auto account=[&](std::size_t bytes){
        if(bytes>remaining)throw std::bad_alloc{};
        remaining-=bytes;
    };
    account(sizeof(Command)+sizeof(CapturedGlDraw)+std::max<std::size_t>(args.size(),indexed?8:0)*sizeof(args[0]));
    Command command{op,{args.begin(),args.end()},{},std::make_shared<CapturedGlDraw>()};
    if(indexed && args.size()<8){
        command.args.resize(8);
        command.args[7]=args[0]==gl_patches?0:primitive_restart_token(static_cast<unsigned>(args[2]));
    }
    auto& draw=*command.draw;
    draw.bytes=sizeof(CapturedGlDraw);
    if(args[0]==gl_patches || gl_programmable_draw_bound()){
        if(gl_uses_mapped_vertices(gl_.vao(),external_indices)){error(0x502);return;}
        draw.attributes=gl_.vao();
        auto& vao=*draw.attributes;
        std::uint64_t last=args[1]+count-1;
        if(indexed){
            const auto width=unit(static_cast<unsigned>(args[2]));
            const auto bytes=static_cast<std::uint64_t>(count)*width;
            if(external_indices && vao.elements){
                gl_wait_storage_write(vao.elements);
                const auto& elements=vao.elements->contents();
                const auto offset=args[3];
                if(offset>elements.size() || bytes>elements.size()-offset){error(0x502);return;}
                data=std::span(elements).subspan(static_cast<std::size_t>(offset),static_cast<std::size_t>(bytes));
            }
            if(bytes>data.size()){error(0x502);return;}
            data=data.first(static_cast<std::size_t>(bytes));
            const auto range=gl_index_range(data,width,gl_draw_base_vertex(args),gl_draw_restart(command.args));
            if(!range){error(0x502);return;}
            if(!range->has_vertices)return;
            last=range->adjusted.maximum;
            vao.elements.reset();
        }
        if(last>=16U*1024U*1024U){error(0x505);return;}
        std::array<std::uint64_t,gl_vertex_slots> extents{};
        for(const auto& attribute:vao.attributes){
            if(!attribute.enabled)continue;
            const auto& binding=vao.bindings[attribute.binding];
            auto& extent=extents[attribute.binding];
            extent=std::max(extent,(binding.divisor?0:last)*binding.stride+
                                   attribute.relative+gl_vertex_element_width(attribute));
        }
        for(unsigned i=0;i<vao.bindings.size();++i){
            auto& binding=vao.bindings[i];
            const auto source=binding.source();
            const auto offset=binding.source_offset(),extent=extents[i];
            binding.client=false;binding.offset=0;binding.buffer.reset();binding.client_data.reset();
            if(!extent)continue;
            if(!source || offset>source->contents().size() || extent>source->contents().size()-offset){error(0x502);return;}
            account(sizeof(GlBuffer)+static_cast<std::size_t>(extent));
            draw.bytes+=sizeof(GlBuffer)+static_cast<std::size_t>(extent);
            gl_wait_storage_write(source);
            const auto sample=source->contents().subspan(static_cast<std::size_t>(offset),static_cast<std::size_t>(extent));
            binding.buffer=std::make_shared<GlBuffer>();
            binding.buffer->bytes.assign(sample.begin(),sample.end());
        }
    }
    if(!draw.attributes || gl_draw_conventional_array_mask()){
        for(const auto& array:arrays_){account(array.bytes.size());draw.bytes+=array.bytes.size();}
        draw.fixed=arrays_;
    }
    account(data.size());
    command.data.assign(data.begin(),data.end());
    auto& list=lists_[compiling_].commands;
    const auto bytes=command.size();
    list.push_back(std::move(command));
    list_bytes_+=bytes;
}

void MetalGl::gl_draw(GlOperation op,std::span<const std::uint64_t> a,std::span<const std::uint8_t> supplied_indices,
                      const GlVertexArray* captured,std::span<const Vertex> fixed_vertices,std::span<const Material> back_materials,
                      const FixedArrays* captured_conventional,const GlBoundStage* raster_fragment){
    bool submitted=false;
    try{gl_draw_once(op,a,supplied_indices,submitted,captured,fixed_vertices,back_materials,captured_conventional,raster_fragment);}
    catch(const std::bad_alloc&){
        // 暫存 vertex／argument／uniform buffer 可能被尚未完成的批次占用。
        // encoder scope 已結束，先提交及回收，再重試尚未送出的這一次 draw。
        // 已送出的繪製絕不重播，以免混色等操作執行兩次。
        if(submitted)throw;
        flush(true);pending_leases_.clear();gl_draw_once(op,a,supplied_indices,submitted,captured,fixed_vertices,back_materials,captured_conventional,raster_fragment);
    }
}

GlBoundStage MetalGl::gl_current_graphics_stage(unsigned shader_type)const{
    const auto* pipeline=!gl_.current && gl_.pipeline?&gl_.pipelines.at(gl_.pipeline):nullptr;
    return gl_graphics_stage(pipeline,shader_type);
}

void MetalGl::gl_capture_immediate_vertex(Vec position,const GlCurrentVertexAttribute* attribute_zero){
    using GenericValue=std::array<double,4>;
    if(!gl_immediate_vertices_){
        const auto vertex=gl_current_graphics_stage(gl_vertex_shader);
        GlImmediateVertices batch;
        for(const auto& input:vertex.stage->reflection.attributes){
            if(input.conventional_array!=UINT32_MAX){
                auto& array=batch.conventional[input.conventional_array];
                array.size=4;
                array.type=0x1406;
                array.enabled=true;
                continue;
            }
            const auto binding=vertex.program->linked_attributes.find(input.name);
            const auto slot=binding==vertex.program->linked_attributes.end()?input.location:binding->second;
            auto& attribute=batch.generic.attributes[slot];
            if(attribute.enabled)continue;
            // 同一個泛用槽可對應浮點或整數輸入；double 保留全部 32 位元整數精度。
            attribute.type=0x140a;
            attribute.enabled=true;
            auto& source=batch.generic.bindings[slot];
            source.stride=sizeof(GenericValue);
            source.buffer=std::make_shared<GlBuffer>();
        }
        gl_immediate_vertices_.emplace(std::move(batch));
    }
    auto& batch=*gl_immediate_vertices_;
    if(batch.count>=1048576)throw std::bad_alloc{};
    const auto append=[](std::vector<std::uint8_t>& bytes,const auto& value){
        const auto start=bytes.size();
        bytes.resize(start+sizeof(value));
        std::memcpy(bytes.data()+start,&value,sizeof(value));
    };
    try{
        for(unsigned slot=0;slot<batch.generic.bindings.size();++slot){
            const auto& buffer=batch.generic.bindings[slot].buffer;
            if(!buffer)continue;
            const auto* current=slot?&gl_.attribute_values[slot]:attribute_zero;
            GenericValue value;
            for(unsigned i=0;i<value.size();++i)value[i]=current?current->value(i):position[i];
            append(buffer->bytes,value);
        }
        for(unsigned slot:gl_fixed_draw_arrays){
            auto& array=batch.conventional[slot];
            // 槽 0 共用位置，陣列繪製端在兩者皆存在時會採用泛用位置。
            if(array.enabled)append(array.bytes,slot?gl_current_conventional_value(slot):position);
        }
    }catch(...){
        for(const auto& binding:batch.generic.bindings)
            if(binding.buffer)binding.buffer->bytes.resize(batch.count*sizeof(GenericValue));
        for(auto& array:batch.conventional)
            if(array.enabled)array.bytes.resize(batch.count*sizeof(Vec));
        throw;
    }
    ++batch.count;
}

unsigned MetalGl::gl_draw_conventional_array_mask()const{
    const auto vertex=gl_current_graphics_stage(gl_vertex_shader);
    unsigned mask=0;
    if(vertex.stage)for(const auto& input:vertex.stage->reflection.attributes)
        if(input.conventional_array!=UINT32_MAX)mask|=1U<<input.conventional_array;
    return mask;
}
#include "metal_gl_feedback_draw.inc"
#include "metal_gl_tessellation_draw.inc"
static void gl_upload_legacy_matrices(GlProgramStage& stage,const Matrix& modelview,const Matrix& projection,
                                      const auto& texture_matrix,bool rescale){
    static_assert(glsl_legacy_texture_coordinates==gl_fixed_texture_units);
    std::optional<Matrix> combined;
    for(const auto& binding:stage.reflection.legacy_matrices){
        using State=GlslMatrixState;
        using Form=GlslMatrixForm;
        const auto& uniform=stage.reflection.uniforms[binding.uniform];
        auto* data=stage.uniforms.data()+uniform.offset;
        if(binding.state==State::normal_scale){
            const auto scale=rescale?normal_rescale(normal_matrix(modelview)):1.F;
            std::memcpy(data,&scale,sizeof(scale));
            continue;
        }
        for(unsigned element=0;element<uniform.count;++element){
            Matrix matrix;
            switch(binding.state){
            case State::modelview:matrix=modelview;break;
            case State::projection:matrix=projection;break;
            case State::modelview_projection:
                if(!combined)combined=multiply(projection,modelview);
                matrix=*combined;
                break;
            case State::texture:matrix=texture_matrix(element);break;
            case State::normal:
                // GLSL 的法線矩陣取自 modelview 左上 3×3，投影分量不參與反矩陣。
                matrix=modelview;
                matrix[3]=matrix[7]=matrix[11]=matrix[12]=matrix[13]=matrix[14]=0.F;
                matrix[15]=1.F;
                matrix=normal_matrix(matrix);
                break;
            case State::normal_scale:continue;
            }
            if(binding.form==Form::inverse || binding.form==Form::inverse_transpose)matrix=normal_matrix(matrix);
            if(binding.form==Form::inverse || binding.form==Form::transpose)matrix=gl_transpose_matrix(matrix);
            for(unsigned column=0;column<uniform.columns;++column)
                std::memcpy(data+element*uniform.array_stride+column*uniform.matrix_stride,
                            matrix.data()+column*4,uniform.components*sizeof(float));
        }
    }
}

static float gl_fragment_alpha_scale(MTLPixelFormat format){
    if(gl_float_color(format))return 0.F;
    const bool signed_normalized=format==MTLPixelFormatR8Snorm || format==MTLPixelFormatRG8Snorm ||
        format==MTLPixelFormatRGBA8Snorm || format==MTLPixelFormatR16Snorm ||
        format==MTLPixelFormatRG16Snorm || format==MTLPixelFormatRGBA16Snorm;
    const auto precision=format==MTLPixelFormatInvalid?8U:std::max(2U,gl_pixel_format_bits(format)[3]);
    const auto scale=static_cast<float>((1U<<(precision-static_cast<unsigned>(signed_normalized)))-1U);
    return signed_normalized?-scale:scale;
}

GlProgramStage* MetalGl::gl_raster_fragment(const GlBoundStage& fragment){
    const auto& reflection=fragment.stage->reflection;
    if(reflection.fixed_vertex || reflection.varyings.empty())return fragment.stage;
    auto& adapter=fragment.program->raster_fragment;
    if(adapter)return adapter.get();
    auto result=link_glsl_raster_fragment(reflection);
    if(!result.success || result.stages.empty()){
        if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-raster-fragment] %s\n",result.log.c_str());
        return nullptr;
    }
    auto stage=std::make_shared<GlProgramStage>();
    stage->reflection=std::move(result.stages.front());
    NSError* failure=nil;
    const auto library=gl_new_stage_library(device_,stage->reflection.msl,reflection,&failure);
    stage->function=[library newFunctionWithName:[NSString stringWithUTF8String:stage->reflection.entry.c_str()]];
    if(!stage->function){
        if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-raster-fragment] %s\n",
            failure.localizedDescription.UTF8String ?: "Metal 缺少像素片段入口");
        return nullptr;
    }
    adapter=std::move(stage);
    return adapter.get();
}

void MetalGl::gl_draw_once(GlOperation op,std::span<const std::uint64_t> a,std::span<const std::uint8_t> supplied_indices,
                           bool& submitted,const GlVertexArray* captured,std::span<const Vertex> fixed_vertices,
                           std::span<const Material> back_materials,const FixedArrays* captured_conventional,
                           const GlBoundStage* raster_fragment){
    const auto mode_value=static_cast<unsigned>(a[0]);
    const bool fixed_vertex=!fixed_vertices.empty();
    const bool pixel_rectangle=raster_fragment && pixel_draw_.image;
    const bool tessellating=mode_value==gl_patches;
    const auto& feedback=gl_.feedback();
    const bool capturing=!raster_fragment && feedback.running();
    const bool discard=state_.enabled.contains(gl_rasterizer_discard);
    auto* pipeline_object=!raster_fragment && !gl_.current && gl_.pipeline?&gl_.pipelines.at(gl_.pipeline):nullptr;
    auto stages=raster_fragment?std::array{GlBoundStage{},*raster_fragment}:gl_graphics_stages(pipeline_object);
    const bool fixed_fragment=stages[0].stage && stages[0].stage->reflection.fixed_fragment && !stages[1].stage;
    std::optional<GlProgramStage> fixed_stage;
    if(fixed_vertex){
        if(!raster_fragment && (!gl_fixed_vertex_program() || fixed_vertices.size()!=back_materials.size() || capturing)){
            error(0x502);return;
        }
        fixed_stage.emplace();
        fixed_stage->reflection.stage=gl_vertex_shader;
        stages[0]={raster_fragment?raster_fragment->program:gl_.current.get(),&*fixed_stage};
    }else if(fixed_fragment){
        fixed_stage.emplace();
        fixed_stage->reflection.stage=gl_fragment_shader;
        stages[1]={stages[0].program,&*fixed_stage};
    }
    auto tess_control=raster_fragment?GlBoundStage{}:gl_graphics_stage(pipeline_object,gl_tess_control_shader);
    auto tess_evaluation=raster_fragment?GlBoundStage{}:gl_graphics_stage(pipeline_object,gl_tess_evaluation_shader);
    if(tessellating!=bool(tess_evaluation.stage) || (tess_control.stage && !tess_evaluation.stage)){error(0x502);return;}
    const auto* tess_layout=tessellating?&tess_evaluation.program->tessellation:nullptr;
    auto* tess_native=tessellating?&tess_evaluation.program->tessellation_native:nullptr;
    const bool expanded_tessellation=tess_layout && tess_layout->expands_primitives();
    const auto tess_mode=tess_layout?gl_tess_primitive_mode(tess_layout->domain,tess_layout->point_mode):0U;
    const bool polygons=!raster_fragment && (tess_layout?tess_mode==4:mode_value>=4);
    const bool rasterizing=!discard && !(polygons && state_.enabled.contains(0xb44) && state_.cull_face==0x408);
    if(!stages[0].stage || (!discard && !stages[1].stage)){
        error(0x502);return;
    }
    const auto validation=raster_fragment?gl_validate_program_samplers(*raster_fragment->program,raster_fragment->index):
        pipeline_object?gl_pipeline_validation_error({stages[0],tess_control,tess_evaluation,stages[1]},!discard):
        (tessellating || !discard)?gl_program_validation_error(*gl_.current):std::string_view{};
    if(!validation.empty()){
        if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-pipeline] %.*s\n",static_cast<int>(validation.size()),validation.data());
        error(0x502);return;
    }
    if(!discard && gl_framebuffer_status()!=0x8cd5){error(0x506);return;}
    if(!discard && gl_dual_source_draw_conflict()){error(0x502);return;}
    if(!rasterizing && !capturing && !tessellating)return;
    if(pipeline_object && tessellating &&
       (stages[0].program!=tess_evaluation.program || (tess_control.stage && tess_control.program!=tess_evaluation.program))){
        std::string reason;
        auto* adapter=gl_pipeline_tessellation(*pipeline_object,stages[0],tess_control,tess_evaluation,reason);
        if(!adapter){
            if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-pipeline] %s\n",reason.c_str());
            error(0x502);return;
        }
        stages[0].adapter=&adapter->stages[0];
        if(tess_control.stage)tess_control.adapter=&adapter->stages[1];
        tess_evaluation.adapter=&adapter->stages[2];
        tess_layout=&adapter->layout;
        tess_native=&adapter->native;
    }
    auto* vertex=stages[0].stage;
    auto* fragment=stages[1].stage;
    auto* raster_vertex=tessellating?tess_evaluation.stage:vertex;
    auto* raster_code=tessellating?tess_evaluation.executable():vertex;
    auto* fragment_functions=fragment;
    if(raster_fragment && rasterizing){
        fragment_functions=gl_raster_fragment(*raster_fragment);
        if(!fragment_functions){error(0x502);return;}
    }else if(pipeline_object && rasterizing){
        std::string reason;
        const auto raster_stages=tessellating?std::array{tess_evaluation,stages[1]}:stages;
        fragment_functions=gl_pipeline_fragment(*pipeline_object,raster_stages,reason);
        if(!fragment_functions){
            if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-pipeline] %s\n",reason.c_str());
            error(0x502);return;
        }
    }
    const auto& vertex_program=*stages[0].program;
    const auto& feedback_program=tessellating?*tess_evaluation.program:vertex_program;
    const auto& feedback_layout=feedback_program.feedback;
    const bool dual_source=rasterizing && stages[1].program->dual_source;
    const bool indexed=op==GlOperation::DrawElements || op==GlOperation::DrawElementsInstanced,instanced=op==GlOperation::DrawArraysInstanced || op==GlOperation::DrawElementsInstanced;
    const bool external_indices=indexed && !gl_draw_array_indices(a);
    const auto requested_count=static_cast<unsigned>(a[indexed?1:2]);
    const auto count=tessellating?gl_complete_patch_vertices(requested_count,gl_.patch.vertices):requested_count;
    const auto first=indexed?0U:static_cast<unsigned>(a[1]),instances=instanced?static_cast<unsigned>(a[indexed?4:3]):1U;
    const auto base_vertex=gl_draw_base_vertex(a);
    const auto base_instance=gl_draw_base_instance(a);
    unsigned mode=mode_value;
    const bool independent_primitives=mode==0 || mode==1 || mode==4;
    const bool flat=!raster_fragment && rasterizing && (fixed_fragment || fragment->reflection.flat_inputs) &&
        (!(fixed_vertex || fixed_fragment) || state_.shade_model==0x1d00);
    const bool last_vertex=state_.provoking_vertex==gl_last_vertex_convention;
    const bool reorder=!tessellating && flat && mode!=0 && (last_vertex || mode==5);
    if(requested_count>INT32_MAX || first>INT32_MAX || instances>INT32_MAX){error(0x501);return;}
    if(a[0]>9 && !tessellating){error(0x500);return;}
    if(capturing && ((tessellating?tess_mode:gl_feedback_primitive(mode))!=feedback.mode ||
       feedback.generation!=feedback_program.pipeline_generation)){
        error(0x502);return;
    }
    if(!count || !instances)return;
    const auto writable=[](const auto& item){return item.writable;};
    const bool vertex_side_effects=std::ranges::any_of(vertex->storage,writable) ||
       std::ranges::any_of(vertex->reflection.atomic_counter_buffers,writable) ||
       std::ranges::any_of(vertex->reflection.images,[](const auto& image){return image.access&gl_image_write;});
    if(discard && !capturing && !tessellating){
        if(vertex_side_effects)error(0x502);
        return;
    }
    if(capturing && !tessellating && rasterizing && vertex_side_effects){
        // 同時擷取與繪製不可讓具有副作用的頂點程式執行兩次。
        error(0x502);return;
    }
    const auto& vao=captured?*captured:gl_.vao();
    if(!fixed_vertex && gl_uses_mapped_vertices(vao,external_indices)){error(0x502);return;}
    std::vector<std::uint32_t> indices;std::uint64_t last=static_cast<std::uint64_t>(first)+count-1;
    bool has_restart=false;
    std::shared_ptr<GraphicsResource> index_resource;
    id<MTLBuffer> direct_indices=nil;MTLIndexType direct_index_type=MTLIndexTypeUInt16;
    if(indexed){const auto type=static_cast<unsigned>(a[2]);if(type!=0x1401 && type!=0x1403 && type!=0x1405){error(0x500);return;}const auto size=unit(type);std::span<const std::uint8_t> bytes=supplied_indices;
        const auto restart=tessellating?0U:a.size()>7?gl_draw_restart(a):primitive_restart_token(type);
        if(const auto element=external_indices?vao.elements:nullptr){gl_wait_storage_write(element);const auto b=element->contents();if(a[3]>b.size() || static_cast<std::uint64_t>(count)*size>b.size()-a[3]){error(0x502);return;}bytes=std::span(b).subspan(static_cast<std::size_t>(a[3]),static_cast<std::size_t>(count)*size);}
        const auto length=static_cast<std::uint64_t>(count)*size;
        if(bytes.size()<length){error(0x502);return;}
        bytes=bytes.first(static_cast<std::size_t>(length));
        const auto range=gl_index_range(bytes,size,base_vertex,restart);
        if(!range){error(0x502);return;}
        if(!range->has_vertices)return;
        has_restart=range->has_restart;
        last=range->adjusted.maximum;
        if(last>=16U*1024U*1024U){error(0x505);return;}
        if(!tessellating && !capturing && !reorder && gl_shared_buffers_enabled() && external_indices && vao.elements && range->native_indices && a[3]%size==0 &&
           (mode==3 || mode==5 || (independent_primitives && !has_restart))){
            index_resource=gl_buffer_resource(vao.elements);
            direct_indices=metal_resource(index_resource).buffer;
            direct_index_type=size==2?MTLIndexTypeUInt16:MTLIndexTypeUInt32;
        }else{
            indices.resize(count);
            for(unsigned i=0;i<count;++i){
                const auto raw=gl_index_at(bytes,std::size_t{i}*size,size);
                indices[i]=gl_is_restart(raw,restart)?UINT32_MAX:raw+static_cast<std::uint32_t>(base_vertex);
            }
        }
    }
    if(last>=16U*1024U*1024U){error(0x505);return;}const unsigned vertex_count=static_cast<unsigned>(last+1);
    if(tessellating && !indexed){
        indices.resize(count);
        std::iota(indices.begin(),indices.end(),first);
    }
    GlFeedbackDrawPlan feedback_plan;
    if(capturing){
        if(!tessellating)feedback_plan=gl_feedback_draw_plan(mode,first,count,indices);
        for(unsigned binding=0;binding<feedback.buffers.size();++binding){
            if(!feedback_layout.captures_binding(binding))continue;
            const auto& buffer=feedback.buffers[binding].buffer;
            if(!buffer || buffer->mapping.blocks_use()){error(0x502);return;}
            if(!buffer->contents().empty())gl_make_storage_writable(buffer);
        }
    }
    if(rasterizing && !tessellating && (reorder || mode==2 || mode>=6 || (independent_primitives && has_restart))){
        std::vector<std::uint32_t> expanded;
        expanded.reserve(count);
        const auto append=[&](unsigned i){expanded.push_back(indexed?indices[i]:first+i);};
        const auto expand=[&](unsigned begin,unsigned end){
            gl_visit_primitives(mode,begin,end,last_vertex,[&](std::span<const unsigned> corners,unsigned provoking){
                gl_emit_raster_vertices(corners,provoking,flat,append);
            });
        };
        unsigned begin=0;
        if(has_restart)for(unsigned i=0;i<count;++i){
            if(indices[i]==UINT32_MAX){expand(begin,i);begin=i+1;}
        }
        expand(begin,count);
        if(expanded.empty())return;
        mode=mode==0?0U:mode<=3?1U:4U;
        indices=std::move(expanded);
    }
    std::array<GlStageBuffers,4> stage_buffers;
    std::array<GlBoundStage,4> active_storage{stages[0],{},{},{}};
    unsigned active_count=1;
    if(rasterizing)active_storage[active_count++]=stages[1];
    const auto evaluation_slot=active_count;
    if(tessellating)active_storage[active_count++]=tess_evaluation;
    const auto control_slot=active_count;
    if(tess_control.stage)active_storage[active_count++]=tess_control;
    const auto active_stages=std::span(active_storage).first(active_count);
    auto active_buffers=std::span(stage_buffers).first(active_count);
    if(!gl_prepare_stage_images(active_stages,active_buffers))return;
    if(!gl_prepare_stage_buffers(active_stages,active_buffers))return;
    std::shared_ptr<GraphicsResource> indirect_resource;
    const auto indirect_offset=gl_draw_indirect_offset(a);
    // 非零實例基址由共用路徑偏移頂點來源，維持 GLSL 的 gl_InstanceID 從零開始。
    if(indirect_offset && !base_instance && !captured && gl_shared_buffers_enabled() &&
       (direct_indices || (!indexed && indices.empty()))){
        if(const auto source=gl_buffer(gl_draw_indirect_buffer))indirect_resource=gl_buffer_resource(source);
    }
    auto descriptor=[MTLRenderPipelineDescriptor new];auto layout=[MTLVertexDescriptor vertexDescriptor];std::vector<id<MTLBuffer>> vertex_buffers(16);std::array<NSUInteger,16> vertex_offsets{};std::string key=gl_.draw_framebuffer?"f":"d";
    std::array<std::shared_ptr<GraphicsResource>,16> vertex_resources{};
    std::array<std::shared_ptr<GpuMemoryReservation>,16> vertex_leases{};
    const bool layered=!tessellating && vertex->layered && gl_.draw_framebuffer && gl_.framebuffers.at(gl_.draw_framebuffer)->layers;
    const bool layered_points=layered && mode==0;
    descriptor.vertexFunction=layered_points?vertex->layered_points:layered?vertex->layered:
        gl_.draw_framebuffer?raster_code->flipped:raster_code->function;
    if(pixel_rectangle){
        if(!gl_legacy_pixel_vertex_)gl_legacy_pixel_vertex_=[library_ newFunctionWithName:@"legacy_pixel_vertex"];
        if(!gl_legacy_pixel_vertex_){error(0x502);return;}
        descriptor.vertexFunction=gl_legacy_pixel_vertex_;
    }else if(fixed_vertex){
        const bool clamp=!raster_fragment && gl_vertex_clamp_enabled();
        auto& function=gl_legacy_vertex_functions_[clamp];
        if(!function){
            const bool disabled=false;
            auto constants=[MTLFunctionConstantValues new];
            [constants setConstantValue:&disabled type:MTLDataTypeBool atIndex:0];
            [constants setConstantValue:&disabled type:MTLDataTypeBool atIndex:1];
            [constants setConstantValue:&clamp type:MTLDataTypeBool atIndex:2];
            NSError* failure=nil;
            function=[library_ newFunctionWithName:@"legacy_vertex_main" constantValues:constants error:&failure];
            if(!function)throw std::runtime_error(failure.localizedDescription.UTF8String ?: "Metal 缺少固定頂點入口");
        }
        descriptor.vertexFunction=function;
        key+=clamp?":fixed:1":":fixed:0";
    }
    if(raster_fragment)key+=pixel_rectangle?":pixels":":bitmap";
    if(rasterizing && !fixed_fragment)descriptor.fragmentFunction=fragment_functions->function;
    if(tessellating){
        const auto& tess=*tess_layout;
        if(expanded_tessellation)descriptor.inputPrimitiveTopology=tess_mode==0?MTLPrimitiveTopologyClassPoint:
            tess_mode==1?MTLPrimitiveTopologyClassLine:MTLPrimitiveTopologyClassTriangle;
        else{
            descriptor.inputPrimitiveTopology=MTLPrimitiveTopologyClassTriangle;
            descriptor.tessellationPartitionMode=tess.spacing==GlTessellationSpacing::fractional_even?MTLTessellationPartitionModeFractionalEven:
                tess.spacing==GlTessellationSpacing::fractional_odd?MTLTessellationPartitionModeFractionalOdd:MTLTessellationPartitionModeInteger;
            descriptor.tessellationOutputWindingOrder=tess.counterclockwise?MTLWindingCounterClockwise:MTLWindingClockwise;
            descriptor.maxTessellationFactor=gl_tessellation_generation_limit;
            descriptor.tessellationFactorFormat=MTLTessellationFactorFormatHalf;
            descriptor.tessellationFactorStepFunction=MTLTessellationFactorStepFunctionPerPatch;
            descriptor.tessellationControlPointIndexType=MTLTessellationControlPointIndexTypeNone;
            descriptor.tessellationFactorScaleEnabled=NO;
        }
        descriptor.rasterizationEnabled=rasterizing;
        key+=":patch:"+std::to_string(rasterizing)+":"+std::to_string(tess_evaluation.program->pipeline_generation)+":"+
            std::to_string(tess_control.program?tess_control.program->pipeline_generation:0);
    }else if(layered){
        descriptor.inputPrimitiveTopology=mode==0?MTLPrimitiveTopologyClassPoint:mode<=3?MTLPrimitiveTopologyClassLine:MTLPrimitiveTopologyClassTriangle;
        key+="l"+std::to_string(descriptor.inputPrimitiveTopology);
    }
    const auto& conventional_arrays=captured_conventional?*captured_conventional:arrays_;
    for(const auto& input:vertex->reflection.attributes){
        if(input.location>=16 || input.columns!=1){error(0x502);return;}
        const auto binding=vertex_program.linked_attributes.find(input.name);
        const auto index=binding==vertex_program.linked_attributes.end()?input.location:binding->second;
        if(index>=16){error(0x502);return;}
        const bool position=input.conventional_array==0;
        const bool conventional=input.conventional_array!=UINT32_MAX && (!position || !vao.attributes[0].enabled);
        auto attr=layout.attributes[input.location];auto l=layout.layouts[15+input.location];
        if(conventional){
            const auto slot=input.conventional_array;
            const auto& source=conventional_arrays[slot];
            const auto elements=source.enabled?vertex_count:1U;
            if(source.enabled && source.bytes.size()/(static_cast<unsigned>(source.size)*unit(source.type))<elements){error(0x502);return;}
            std::vector<Vec> values(elements);
            if(source.enabled)for(unsigned i=0;i<elements;++i)values[i]=gl_fixed_array_value(source,slot,i);
            else values.front()=gl_current_conventional_value(slot);
            auto lease=reserve_gpu_memory(values.size()*sizeof(Vec));
            auto buffer=[device_ newBufferWithBytes:values.data() length:values.size()*sizeof(Vec) options:MTLResourceStorageModeShared];
            if(!buffer)throw std::bad_alloc{};
            vertex_leases[input.location]=std::move(lease);vertex_buffers[input.location]=buffer;
            ++gl_.buffer_uploads;gl_.buffer_upload_bytes+=values.size()*sizeof(Vec);
            attr.format=MTLVertexFormatFloat4;attr.bufferIndex=15+input.location;attr.offset=0;
            l.stride=sizeof(Vec);l.stepFunction=source.enabled?MTLVertexStepFunctionPerVertex:MTLVertexStepFunctionConstant;
            l.stepRate=source.enabled?1:0;
            key+=":conventional:"+std::to_string(input.location)+","+std::to_string(static_cast<unsigned>(l.stepFunction));
            continue;
        }
        const auto& attribute=vao.attributes[position?0U:index];
        if(input.scalar_type!=0x1406 && input.scalar_type!=0x1404 && input.scalar_type!=0x1405){error(0x502);return;}
        const auto& source_binding=vao.bindings[attribute.binding];
        const auto divisor=source_binding.divisor,stride=source_binding.stride;
        const auto elements=!attribute.enabled?1U:divisor?(instances-1)/divisor+1:vertex_count;
        const auto size=gl_vertex_scalar_width(attribute.type);
        const auto element=gl_vertex_element_width(attribute);
        const auto& source_buffer=source_binding.source();
        const auto buffer_offset=source_binding.source_offset();
        // 在除數運算後套用 instance 基址；繪製和顯示清單共用 binding 與相對位移。
        const auto instance_offset=divisor?std::uint64_t{base_instance}*stride:0;
        if(attribute.enabled && (buffer_offset>UINT64_MAX-instance_offset ||
           buffer_offset+instance_offset>UINT64_MAX-attribute.relative)){error(0x502);return;}
        const auto source_offset=buffer_offset+instance_offset+attribute.relative;
        if(attribute.enabled){
            if(!source_buffer){error(0x502);return;}
            const auto source=source_buffer->contents();
            const auto extent=std::uint64_t{elements-1}*stride+element;
            if(source_offset>source.size() || extent>source.size()-source_offset){error(0x502);return;}
        }
        const auto format=gl_shared_vertex_format(attribute,input);
        if(gl_shared_buffers_enabled() && attribute.enabled && format && stride%4==0 && stride<=gl_max_vertex_stride &&
           source_offset%size==0 && source_offset%4+element<=stride && ((!capturing && !tessellating) || source_offset%4==0)){
            auto& resource=vertex_resources[input.location];
            resource=gl_buffer_resource(source_buffer);vertex_buffers[input.location]=metal_resource(resource).buffer;
            vertex_offsets[input.location]=static_cast<NSUInteger>(source_offset&~UINT64_C(3));attr.offset=static_cast<NSUInteger>(source_offset%4);attr.format=*format;l.stride=stride;
            ++gl_.direct_vertex_bindings;
        }else{
            const auto scalar=input.scalar_type;
            const std::array<std::uint32_t,4> defaults{0,0,0,gl_vertex_word(1.,scalar)};
            std::vector<std::array<std::uint32_t,4>> values(elements,
                attribute.enabled?defaults:gl_current_vertex_words(gl_.attribute_values[index],scalar));
            if(attribute.enabled){
                gl_wait_storage_write(source_buffer);
                const auto source=source_buffer->contents();
                for(unsigned i=0;i<elements;++i){
                    const auto offset=static_cast<std::size_t>(source_offset)+i*stride;
                    const auto decoded=gl_vertex_array_values(attribute,source.subspan(offset,element));
                    for(unsigned c=0;c<attribute.components();++c)values[i][c]=gl_vertex_word(decoded[c],scalar);
                }
                gl_.converted_vertices+=elements;
            }
            auto lease=reserve_gpu_memory(values.size()*16);auto buffer=[device_ newBufferWithBytes:values.data() length:values.size()*16 options:MTLResourceStorageModeShared];if(!buffer)throw std::bad_alloc{};vertex_leases[input.location]=std::move(lease);vertex_buffers[input.location]=buffer;
            ++gl_.buffer_uploads;gl_.buffer_upload_bytes+=values.size()*16;
            attr.format=scalar==0x1404?MTLVertexFormatInt4:scalar==0x1405?MTLVertexFormatUInt4:MTLVertexFormatFloat4;
            attr.offset=0;l.stride=16;
        }
        attr.bufferIndex=15+input.location;l.stepFunction=!attribute.enabled?MTLVertexStepFunctionConstant:divisor?MTLVertexStepFunctionPerInstance:MTLVertexStepFunctionPerVertex;l.stepRate=!attribute.enabled?0:divisor?divisor:1;
        key+=":"+std::to_string(input.location)+","+std::to_string(attr.format)+","+std::to_string(attr.offset)+","+std::to_string(l.stride)+","+std::to_string(static_cast<unsigned>(l.stepFunction))+","+std::to_string(l.stepRate);
    }
    if(!tessellating)descriptor.vertexDescriptor=layout;
    const auto tessellation_vertex_key=tessellating?key:std::string{};
    const GlVertexCaptureInputs inputs{layout,vertex_buffers,vertex_offsets,vertex_resources,vertex_leases,
        tessellating?tessellation_vertex_key:key};
    if(capturing && !tessellating){
        std::array<GlDrawTexture,gl_texture_unit_count> sampled{};
        std::vector<GlTextureSnapshot> snapshots;
        if(!gl_prepare_stage_textures(std::span(stages).first(1),sampled,{},snapshots))return;
        const std::array draw_values{gl_draw_id(a),static_cast<std::uint32_t>(base_vertex),base_instance};
        for(const auto& uniform:vertex->reflection.uniforms){
            unsigned value=gl_feedback_raw_vertex;
            if(uniform.name!=vertex->reflection.clip_control){
                const auto& parameters=vertex->reflection.draw_parameters;
                const auto found=std::ranges::find(parameters,uniform.name);
                if(found==parameters.end())continue;
                value=draw_values[static_cast<std::size_t>(found-parameters.begin())];
            }
            std::memcpy(vertex->uniforms.data()+uniform.offset,&value,sizeof(value));
        }
        if(!gl_feedback_draw(stages[0],feedback_plan,instances,inputs,stage_buffers[0],sampled,submitted))return;
    }
    if(!rasterizing && !tessellating)return;
    const auto color_count=dual_source?gl_dual_source_draw_buffer_count:gl_draw_buffer_count;
    GlDrawAttachments written{};
    auto pass=rasterizing?gl_pass(color_count,layered,written):[MTLRenderPassDescriptor renderPassDescriptor];
    unsigned fixed_color_outputs=0,fixed_color_fetch=0;
    auto fixed_alpha_format=MTLPixelFormatInvalid;
    if(!rasterizing){
        pass.renderTargetWidth=pass.renderTargetHeight=pass.defaultRasterSampleCount=1;
    }
    MetalPipelineKey color_key;
    std::uint32_t color_clamp_mask=0;
    bool float_blend=false;
    NSUInteger width=pass.renderTargetWidth?pass.renderTargetWidth:NSUIntegerMax;
    NSUInteger height=pass.renderTargetHeight?pass.renderTargetHeight:NSUIntegerMax;
    for(unsigned i=0;i<color_count;++i){
        auto target=pass.colorAttachments[i];
        const auto format=target.texture?target.texture.pixelFormat:MTLPixelFormatInvalid;
        auto color=descriptor.colorAttachments[i];
        color.pixelFormat=format;
        color_key<<format;
        if(!target.texture)continue;
        width=std::min(width,std::max<NSUInteger>(1,target.texture.width>>target.level));
        height=std::min(height,std::max<NSUInteger>(1,target.texture.height>>target.level));
        const auto& buffer=state_.draw_buffers[i];
        const bool floating=gl_float_color(format);
        const bool integer=gl_integer_color(format)!=nullptr;
        const bool fixed_logical_target=fixed_fragment && !floating && !integer && state_.enabled.contains(0xbf2);
        if(fixed_fragment && !integer){
            fixed_color_outputs|=1U<<i;
            if(fixed_alpha_format==MTLPixelFormatInvalid)fixed_alpha_format=format;
            if(fixed_logical_target && logic_active(false,false))fixed_color_fetch|=1U<<i;
        }
        const bool blending=buffer.blend_enabled && !integer && !fixed_logical_target && (!floating || !state_.enabled.contains(0xbf2)) &&
            (dual_source || !gl_uses_second_blend_source(buffer));
        float_blend|=blending && floating;
        if(!integer && (gl_clamps_color(state_.clamp_fragment,!floating) || (blending && !floating)))
            color_clamp_mask|=1U<<i;
        gl_color_state_key(color_key,buffer,blending,buffer.color_mask);
        gl_apply_color_state(color,buffer,blending,buffer.color_mask);
    }
    if(pass.depthAttachment.texture){auto texture=pass.depthAttachment.texture;descriptor.depthAttachmentPixelFormat=texture.pixelFormat;width=std::min(width,std::max<NSUInteger>(1,texture.width>>pass.depthAttachment.level));height=std::min(height,std::max<NSUInteger>(1,texture.height>>pass.depthAttachment.level));}
    if(pass.stencilAttachment.texture)descriptor.stencilAttachmentPixelFormat=pass.stencilAttachment.texture.pixelFormat;
    if(width==NSUIntegerMax || height==NSUIntegerMax){error(0x506);return;}
    if(layered){pass.renderTargetWidth=width;pass.renderTargetHeight=height;}
    // 管線與附件共用樣本數。覆蓋遮罩的內容隨 draw 傳入，管線快取只區分使用哪個片段入口。
    NSUInteger samples=std::max<NSUInteger>(1,pass.defaultRasterSampleCount);
    for(unsigned i=0;i<8;++i)if(auto texture=pass.colorAttachments[i].texture){samples=texture.sampleCount;break;}
    if(samples==1 && pass.depthAttachment.texture)samples=pass.depthAttachment.texture.sampleCount;
    if(samples==1 && pass.stencilAttachment.texture)samples=pass.stencilAttachment.texture.sampleCount;
    descriptor.rasterSampleCount=samples;
    const bool multisample=samples>1 && state_.enabled.contains(0x809d);
    const bool centered=samples>1 && !multisample && device_.programmableSamplePositionsSupported;
    if(centered)gl_center_multisample(pass,static_cast<unsigned>(samples));
    descriptor.alphaToCoverageEnabled=multisample && state_.enabled.contains(0x809e);
    descriptor.alphaToOneEnabled=multisample && state_.enabled.contains(0x809f);
    const auto sample_coverage=multisample?gl_effective_sample_coverage(static_cast<unsigned>(samples)):UINT32_MAX;
    // Metal 提供每像素或每樣本兩種取樣率。需要超過一次評估時選逐樣本，
    // 維持 OpenGL 最低取樣比例與各樣本的內插位置。
    const bool sample_rate=!fixed_fragment && multisample && state_.enabled.contains(gl_sample_shading) &&
        static_cast<double>(state_.min_sample_shading)*static_cast<double>(samples)>1.;
    const bool coverage_variant=rasterizing && !fixed_fragment && (sample_rate || sample_coverage!=UINT32_MAX ||
        (samples>1 && !multisample && fragment->reflection.coverage_input));
    const auto alpha_format=fixed_fragment?fixed_alpha_format:descriptor.colorAttachments[0].pixelFormat;
    const bool alpha_test=rasterizing && state_.enabled.contains(0xbc0) && state_.alpha_func!=0x207 && !gl_integer_color(alpha_format);
    const unsigned fragment_variant=sample_rate?2U:coverage_variant?1U:0U;
    if(!fixed_fragment && (coverage_variant || alpha_test)){
        auto& function=alpha_test?fragment_functions->alpha_test[fragment_variant].shader:
            sample_rate?fragment_functions->sample:fragment_functions->coverage;
        if(!function){
            const auto& reflection=fragment_functions->reflection;
            const auto& msl=sample_rate?reflection.sample_msl:coverage_variant?reflection.coverage_msl:reflection.msl;
            if(msl.empty()){error(0x502);return;}
            NSError* failure=nil;
            std::string alpha_source;
            if(alpha_test)alpha_source="#define "+std::string(gl_fragment_alpha_test_macro)+" 1\n"+msl;
            auto library=gl_new_stage_library(device_,alpha_test?alpha_source:msl,fragment->reflection,&failure);
            function=[library newFunctionWithName:[NSString stringWithUTF8String:reflection.entry.c_str()]];
            if(!function){
                if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-fragment] %s\n",failure.localizedDescription.UTF8String ?: "片段入口不存在");
                error(0x502);return;
            }
        }
        descriptor.fragmentFunction=function;
    }
    std::optional<GlFixedFragmentTextures> fixed_textures;
    const bool fixed_point_sprite=fixed_fragment && mode==0 && state_.enabled.contains(0x8861);
    const bool fixed_clamp_fragment=rasterizing && fixed_fragment && gl_fragment_query_clamp();
    bool fixed_point_entry=false;
    if(rasterizing && fixed_fragment){
        fixed_textures=gl_fixed_fragment_textures(true,true,fixed_point_sprite);
        fixed_point_entry=fixed_point_sprite && (state_.environments[0].point_coord_replace || fixed_textures->point_replace_extra);
        if(fixed_point_entry)descriptor.inputPrimitiveTopology=MTLPrimitiveTopologyClassPoint;
        key+=":fixed-fragment:"+std::to_string(fixed_point_entry)+":"+std::to_string(fixed_textures->multitexture)+":"+
            std::to_string(flat)+":"+std::to_string(fixed_color_outputs)+":"+std::to_string(fixed_color_fetch)+":"+
            std::to_string(fixed_clamp_fragment)+":"+std::to_string(sample_coverage!=UINT32_MAX);
    }
    key+=":s"+std::to_string(samples)+":"+std::to_string(coverage_variant)+":"+std::to_string(sample_rate)+":"+std::to_string(descriptor.alphaToCoverageEnabled)+":"+std::to_string(descriptor.alphaToOneEnabled)+":"+std::to_string(alpha_test);
    key+=":"+std::to_string(descriptor.stencilAttachmentPixelFormat)+":"+std::to_string(descriptor.depthAttachmentPixelFormat)+":"+color_key.str();
    key="p"+std::to_string(vertex_program.pipeline_generation)+":"+
        std::to_string(rasterizing?stages[1].program->pipeline_generation:0)+":"+key;
    id<MTLRenderPipelineState> pipeline;
    if(const auto found=gl_pipelines_.get(key))pipeline=*found;
    else{
        if(fixed_textures){
            NSString* name=fixed_point_entry?(fixed_color_fetch?@"legacy_fragment_point_logic":@"legacy_fragment_point"):
                fixed_color_fetch?@"legacy_fragment_logic":@"legacy_fragment_main";
            descriptor.fragmentFunction=gl_specialize_fixed_shader(name,fixed_textures->multitexture,flat,false,
                fixed_clamp_fragment,false,sample_coverage!=UINT32_MAX,fixed_color_outputs,fixed_color_fetch);
        }
        NSError* failure=nil;
        pipeline=[device_ newRenderPipelineStateWithDescriptor:descriptor error:&failure];
        if(!pipeline){
            const auto* reason=failure.localizedDescription.UTF8String ?: "Metal render pipeline 建立失敗";
            if(!pipeline_object && !raster_fragment)throw std::runtime_error(std::string("OpenGL Metal pipeline: ")+reason);
            if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-pipeline] %s\n",reason);
            error(0x502);
            return;
        }
        gl_pipelines_.put(key,pipeline);
    }
    auto depth=[MTLDepthStencilDescriptor new];depth.depthCompareFunction=state_.enabled.contains(0xb71)?static_cast<MTLCompareFunction>(state_.depth_func-0x200):MTLCompareFunctionAlways;depth.depthWriteEnabled=state_.enabled.contains(0xb71)&&state_.depth_write;
    if(pass.stencilAttachment.texture)gl_stencil(depth,polygons);
    // 連續的可程式化繪製沿用同一個 render encoder（與 D3D 路徑共用 open_render_）：附件、層級與 load action 相同時不換 pass，
    // 每次繪製的固定功能狀態一律重設。鍵以 GL 標記開頭，不會與 D3D 路徑的 encoder 互相沿用。X64ARM_GL_COALESCE=0 關閉。
    static const bool coalesce=[] {const auto* value=std::getenv("X64ARM_GL_COALESCE");return !value || std::string_view(value)!="0";}();
    const auto visibility=rasterizing?gl_visibility_slot():decltype(gl_visibility_slot()){};
    if(visibility.buffer)pass.visibilityResultBuffer=metal_resource(visibility.buffer).buffer;
    std::vector<std::uintptr_t> pass_key;
    {const auto object=[](id value){return reinterpret_cast<std::uintptr_t>((__bridge void*)value);};pass_key.reserve(56);
        pass_key.insert(pass_key.end(),{0x474c,centered,pass.renderTargetArrayLength,pass.renderTargetWidth,pass.renderTargetHeight,pass.defaultRasterSampleCount});
        const auto append=[&](MTLRenderPassAttachmentDescriptor* t){
            pass_key.insert(pass_key.end(),{object(t.texture),t.level,t.slice,t.depthPlane,static_cast<std::uintptr_t>(t.loadAction)});
        };
        for(unsigned i=0;i<8;++i)append(pass.colorAttachments[i]);
        append(pass.depthAttachment);append(pass.stencilAttachment);pass_key.push_back(object(pass.visibilityResultBuffer));}
    const auto roots=gl_attachment_roots(written);
    std::array<GlDrawTexture,gl_texture_unit_count> sampled_textures{};
    std::vector<GlTextureSnapshot> snapshots;
    if(!gl_prepare_stage_textures(active_stages,sampled_textures,roots,snapshots))return;
    if(fixed_textures){
        const auto snapshot=[&](GlFixedTextureBinding& texture){
            GlDrawTexture draw;
            draw.native=texture.image;draw.lease=texture.lease;
            gl_snapshot_feedback(draw,roots,snapshots);
            texture.image=draw.native;texture.lease=std::move(draw.lease);
        };
        snapshot(fixed_textures->base);
        for(auto& texture:fixed_textures->extra)snapshot(texture);
    }
    const std::array draw_values{gl_draw_id(a),static_cast<std::uint32_t>(base_vertex),base_instance};
    const auto draw_uniforms=[&](GlProgramStage& stage){
        if(!stage.reflection.legacy_matrices.empty())
            gl_upload_legacy_matrices(stage,matrices_[0].back(),matrices_[1].back(),
                [&](unsigned unit)->const Matrix&{return texture_matrix(unit);},state_.enabled.contains(gl_rescale_normal));
        for(const auto& uniform:stage.reflection.uniforms){
            std::uint32_t value=0;
            if(uniform.name==stage.reflection.clip_mask){
                for(unsigned i=0;i<8;++i)if(state_.enabled.contains(0x3000+i))value|=1U<<i;
            }else if(uniform.name==stage.reflection.point_size_enabled)value=state_.enabled.contains(0x8642);
            else if(uniform.name==stage.reflection.point_size_value)value=std::bit_cast<std::uint32_t>(state_.point_size);
            else if(uniform.name==stage.reflection.clip_control)value=state_.clip_control;
            else if(uniform.name==stage.reflection.num_samples)value=static_cast<std::uint32_t>(samples);
            else if(uniform.name==stage.reflection.fixed_flat_colors)value=state_.shade_model==0x1d00;
            else if(uniform.name==stage.reflection.fixed_vertex_clamp)value=gl_vertex_clamp_enabled();
            else{
                const auto& parameters=stage.reflection.draw_parameters;
                const auto found=std::ranges::find(parameters,uniform.name);
                if(found==parameters.end())continue;
                value=draw_values[static_cast<std::size_t>(found-parameters.begin())];
            }
            std::memcpy(stage.uniforms.data()+uniform.offset,&value,sizeof(value));
        }
    };
    std::optional<GlTessellatedPatches> patches;
    GlTessellationReplay tess_replay;
    if(tessellating){
        draw_uniforms(*vertex);
        if(tess_control.stage)draw_uniforms(*tess_control.stage);
        patches=gl_tessellate_draw(stages[0],tess_control,*tess_layout,*tess_native,inputs,indices,instances,stage_buffers[0],
            tess_control.stage?&stage_buffers[control_slot]:nullptr,sampled_textures,submitted);
        if(!patches)return;
        if(tess_layout->feedback){
            draw_uniforms(*tess_evaluation.stage);
            const bool flipped=bool(gl_.draw_framebuffer);
            tess_replay=gl_tessellation_replay(tess_evaluation,tess_native->evaluation[flipped],*patches,
                stage_buffers[evaluation_slot],sampled_textures,capturing,flipped);
            if(!tess_replay.output || !rasterizing)return;
        }
    }
    id<MTLBuffer> fixed_vertex_buffer=nil,back_material_buffer=nil;
    std::shared_ptr<GpuMemoryReservation> fixed_vertex_lease;
    if(fixed_vertex && !pixel_rectangle){
        fixed_vertex_lease=reserve_gpu_memory(fixed_vertices.size_bytes()+back_materials.size_bytes());
        fixed_vertex_buffer=[device_ newBufferWithBytes:fixed_vertices.data() length:fixed_vertices.size_bytes() options:MTLResourceStorageModeShared];
        if(!raster_fragment)
            back_material_buffer=[device_ newBufferWithBytes:back_materials.data() length:back_materials.size_bytes() options:MTLResourceStorageModeShared];
        if(!fixed_vertex_buffer || (!raster_fragment && !back_material_buffer))throw std::bad_alloc{};
    }
    id<MTLRenderCommandEncoder> encoder=nil;std::optional<MetalEncoderScope> encoder_scope;
    if(coalesce && open_render_ && pending_clears_.empty() && pass_key==open_render_key_){encoder=open_render_;++coalesced_draws_;}
    else{begin_commands(true,"draw_gl");encoder=[commands_ renderCommandEncoderWithDescriptor:pass];if(!encoder)throw std::runtime_error("Metal GL draw encoder 建立失敗");++render_encoders_;
        if(coalesce){metal_chain_wait(encoder);open_render_=encoder;open_render_key_=std::move(pass_key);}else encoder_scope.emplace(encoder);}
    for(const auto* attachment:written)if(attachment)pending_leases_.push_back(attachment->texture.lease);
    if(index_resource)graphics_pending_.push_back(index_resource);
    if(visibility.buffer){
        graphics_pending_.push_back(visibility.buffer);
        [encoder setVisibilityResultMode:visibility.mode offset:visibility.offset];
    }
    [encoder setRenderPipelineState:pipeline];[encoder setDepthStencilState:cached_depth_state(depth)];
    if(pixel_rectangle){
        const auto& pixels=pixel_draw_.params;
        const unsigned flags=(gl_.draw_framebuffer?1U:0U)|(multisample?2U:0U);
        const std::array<Vec,2> parameters{{{pixels[0],pixels[1],pixels[2],pixels[3]},
            {static_cast<float>(width),static_cast<float>(height),static_cast<float>(pixel_draw_.kind),static_cast<float>(flags)}}};
        [encoder setVertexBytes:fixed_vertices.data() length:sizeof(Vertex) atIndex:0];
        [encoder setVertexBytes:parameters.data() length:sizeof(parameters) atIndex:1];
        [encoder setVertexTexture:pixel_draw_.image atIndex:0];
    }else if(fixed_vertex){
        pending_leases_.push_back(std::move(fixed_vertex_lease));
        [encoder setVertexBuffer:fixed_vertex_buffer offset:0 atIndex:0];
        if(raster_fragment){
            // 光柵屬性已求值，像素命令不再執行頂點光照。
            const Material unused{};
            [encoder setVertexBytes:&unused length:sizeof(unused) atIndex:8];
        }else [encoder setVertexBuffer:back_material_buffer offset:0 atIndex:8];
        const bool points=mode==0;
        const auto clip_control=(raster_fragment?0U:state_.clip_control)^(gl_.draw_framebuffer?gl_clip_upper_origin:0U);
        gl_bind_fixed_vertex_state(encoder,raster_fragment!=nullptr,clip_control,points,points && state_.enabled.contains(0x8861),false);
    }
    const std::array<MTLPrimitiveType,7> modes{MTLPrimitiveTypePoint,MTLPrimitiveTypeLine,MTLPrimitiveTypeLine,MTLPrimitiveTypeLineStrip,MTLPrimitiveTypeTriangle,MTLPrimitiveTypeTriangleStrip,MTLPrimitiveTypeTriangle};
    if(fixed_textures){
        // 三角形帶與扇形也使用多邊形點畫狀態。
        const auto primitive=polygons?MTLPrimitiveTypeTriangle:modes[mode];
        gl_bind_fixed_fragment_state(encoder,*fixed_textures,{.primitive=primitive,.height=static_cast<unsigned>(height),
            .sample_coverage=sample_coverage,.output_clamp_mask=color_clamp_mask,.point_sprite=fixed_point_sprite,.logic=fixed_color_fetch!=0,.programmable_vertex=true,
            .alpha_test=alpha_test,.alpha_to_one=descriptor.alphaToOneEnabled,.alpha_scale=alpha_test?gl_fragment_alpha_scale(alpha_format):0.F});
    }
    if(rasterizing && !fixed_fragment && (fragment->reflection.color_clamp || alpha_test)){
        const auto alpha_scale=alpha_test?gl_fragment_alpha_scale(alpha_format):0.F;
        const auto alpha_function=state_.alpha_func|(descriptor.alphaToOneEnabled?gl_fragment_alpha_to_one:0U);
        const std::array output_state{color_clamp_mask,alpha_function,std::bit_cast<std::uint32_t>(state_.alpha_ref),
            std::bit_cast<std::uint32_t>(alpha_scale)};
        [encoder setFragmentBytes:output_state.data() length:sizeof(output_state) atIndex:gl_fragment_output_state_buffer];
    }
    if(coverage_variant){
        const std::array<std::uint32_t,2> masks{sample_coverage,multisample?sample_coverage:1U};
        [encoder setFragmentBytes:masks.data() length:sizeof(masks) atIndex:gl_sample_coverage_buffer];
    }
    if(rasterizing && fragment->reflection.sample_builtins){
        const std::uint32_t flags=(multisample?1U:0U)|(gl_.draw_framebuffer?0U:2U);
        [encoder setFragmentBytes:&flags length:sizeof(flags) atIndex:gl_sample_builtin_buffer];
    }
    if(rasterizing && fragment->reflection.point_coord_input){
        const std::uint32_t flip=(state_.point.sprite_origin==0x8ca1)!=bool(gl_.draw_framebuffer);
        [encoder setFragmentBytes:&flip length:sizeof(flip) atIndex:gl_point_coord_buffer];
    }
    if(pass.stencilAttachment.texture)gl_stencil_references(encoder,polygons);
    {const auto k=float_blend?state_.blend_color:clamp_rgba(state_.blend_color);
        [encoder setBlendColorRed:k[0] green:k[1] blue:k[2] alpha:k[3]];}
    gl_encode_viewports(encoder,raster_vertex->reflection.viewport_index,width,height,gl_.draw_framebuffer!=0);
    [encoder setCullMode:state_.enabled.contains(0xb44)?(state_.cull_face==0x404?MTLCullModeFront:MTLCullModeBack):MTLCullModeNone];
    const bool ccw=((raster_fragment || state_.front_face==0x901)!=bool(gl_.draw_framebuffer))!=
        (!raster_fragment && bool(state_.clip_control&gl_clip_upper_origin));
    [encoder setFrontFacingWinding:ccw?MTLWindingCounterClockwise:MTLWindingClockwise];
    [encoder setTriangleFillMode:!raster_fragment && gl_.polygon_mode==0x1b01?MTLTriangleFillModeLines:MTLTriangleFillModeFill];
    if(polygons && state_.enabled.contains(gl_.polygon_mode==0x1b01?0x2a02:0x8037))[encoder setDepthBias:state_.polygon_offset[1] slopeScale:state_.polygon_offset[0] clamp:0];else [encoder setDepthBias:0 slopeScale:0 clamp:0];
    if(!tessellating)for(unsigned i=0;i<vertex_buffers.size();++i){
        if(!vertex_buffers[i])continue;
        if(vertex_resources[i])graphics_pending_.push_back(vertex_resources[i]);
        if(vertex_leases[i])pending_leases_.push_back(std::move(vertex_leases[i]));
        [encoder setVertexBuffer:vertex_buffers[i] offset:vertex_offsets[i] atIndex:15+i];
    }
    const auto render_vertex_slot=tessellating?evaluation_slot:0U;
    const std::array render_slots{render_vertex_slot,1U};
    const auto render_resources=std::span(render_slots).first(rasterizing?2:1).subspan(tess_replay.output?1:0);
    for(const auto stage_index:render_resources){
        auto& stage=*active_stages[stage_index].stage;
        const bool vertex_stage=stage_index==render_vertex_slot;
        if(vertex_stage?fixed_vertex:fixed_fragment)continue;
        auto& functions=vertex_stage?*active_stages[stage_index].executable():*fragment_functions;
        // 每種 Metal 入口第一次使用時建立對應的 argument encoder。
        const bool flipped=vertex_stage && gl_.draw_framebuffer,coverage=!vertex_stage && coverage_variant;
        const bool layer_function=vertex_stage && layered,point_function=vertex_stage && layered_points;
        const bool sample_function=coverage && sample_rate;
        auto function=!vertex_stage?descriptor.fragmentFunction:point_function?functions.layered_points:
            layer_function?functions.layered:flipped?functions.flipped:functions.function;
        auto& cached=point_function?functions.layered_point_arguments:layer_function?functions.layered_arguments:flipped?functions.flipped_arguments:
            !vertex_stage && alpha_test?functions.alpha_test[fragment_variant].arguments:
            sample_function?functions.sample_arguments:coverage?functions.coverage_arguments:functions.arguments;
        draw_uniforms(stage);
        gl_bind_stage_resources(stage,function,cached,stage_buffers[stage_index],sampled_textures,encoder,nil,
                                active_stages[stage_index].has_default_uniforms());
    }
    if(tess_replay.output){
        graphics_pending_.push_back(tess_replay.output);
        pending_leases_.push_back(tess_replay.lease);
        const auto* arguments=static_cast<const MTLDrawPrimitivesIndirectArguments*>(patches->expanded_arguments.contents);
        const auto batches=std::uint64_t{gl_tess_batches(patches->patches)}*patches->instances;
        const auto primitive=gl_metal_tessellation_primitive(patches->primitive_mode);
        std::uint64_t first_vertex=0;
        for(std::uint64_t batch=0;batch<batches;++batch){
            const auto batch_vertices=arguments[batch].vertexCount;
            if(!batch_vertices)continue;
            [encoder setVertexBuffer:tess_replay.output->buffer offset:first_vertex*tess_replay.stride atIndex:gl_feedback_capture_argument];
            [encoder drawPrimitives:primitive vertexStart:0 vertexCount:batch_vertices];
            first_vertex+=batch_vertices;
        }
    }else if(patches){
        // 運算和繪製可能因 GPU 剖析而分批提交，兩批皆持有暫存緩衝。
        graphics_pending_.push_back(patches->scratch);
        submitted=true;
        gl_encode_tessellated_patches(encoder,*patches,flat && last_vertex);
    }
    else if(indirect_resource){
        const auto buffer=metal_resource(indirect_resource).buffer;
        graphics_pending_.push_back(std::move(indirect_resource));
        submitted=true;
        ++gl_native_indirect_draws_[indexed];
        if(indexed)[encoder drawIndexedPrimitives:modes[mode] indexType:direct_index_type indexBuffer:direct_indices
                              indexBufferOffset:0 indirectBuffer:buffer indirectBufferOffset:indirect_offset-1];
        else [encoder drawPrimitives:modes[mode] indirectBuffer:buffer indirectBufferOffset:indirect_offset-1];
    }
    else if(direct_indices){submitted=true;++gl_.direct_index_draws;[encoder drawIndexedPrimitives:modes[mode] indexCount:count indexType:direct_index_type indexBuffer:direct_indices indexBufferOffset:a[3] instanceCount:instances baseVertex:base_vertex baseInstance:0];}
    else if(!indices.empty()){auto lease=reserve_gpu_memory(indices.size()*4);auto buffer=[device_ newBufferWithBytes:indices.data() length:indices.size()*4 options:MTLResourceStorageModeShared];if(!buffer)throw std::bad_alloc{};pending_leases_.push_back(std::move(lease));++gl_.buffer_uploads;gl_.buffer_upload_bytes+=indices.size()*4;submitted=true;[encoder drawIndexedPrimitives:modes[mode] indexCount:indices.size() indexType:MTLIndexTypeUInt32 indexBuffer:buffer indexBufferOffset:0 instanceCount:instances];}
    else {submitted=true;[encoder drawPrimitives:modes[mode] vertexStart:first vertexCount:count instanceCount:instances];}
    for(const auto stage_index:render_resources){
        gl_mark_stage_buffer_writes(std::span(&stage_buffers[stage_index],1));
        gl_mark_stage_image_writes(std::span(&stage_buffers[stage_index],1));
    }
    for(const auto* attachment:written)if(attachment)gl_attachment_written(*attachment);
    if(encoder_scope)encoder_scope->end();
    ++draws_;
    if(++pending_>=128)flush(false);
}

bool MetalGl::gl_read_pixels(std::span<const std::uint64_t> args,std::span<std::uint8_t> output){
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};const auto n=[&](unsigned i){return std::bit_cast<int>(u(i));};
    if(n(2)<0 || n(3)<0){error(0x501);return false;}if(gl_framebuffer_status(true)!=0x8cd5){error(0x506);return false;}
    // 格式：DEPTH_COMPONENT 讀深度附件、STENCIL_INDEX 讀模板附件，其餘讀 glReadBuffer 選定的色彩附件；BGRA 只交換紅藍通道。
    const auto format=u(4),type=u(5);
    const bool stencil_index=format==0x1901;
    const bool integer_format=(format>=0x8d94 && format<=0x8d9b) || format==0x8228;
    if(integer_format && (type==0x1406 || type==0x140b)){error(0x502);return false;}
    const unsigned components=(format>=0x1901 && format<=0x1906) || format==0x1909 ||
        (format>=0x8d94 && format<=0x8d97)?1U:
        format==0x8227 || format==0x8228 || format==0x190a?2U:
        format==0x1907 || format==0x80e0 || format==0x8d98 || format==0x8d9a?3U:
        format==0x1908 || format==0x80e1 || format==0x8d99 || format==0x8d9b?4U:0U;
    const bool packed=type==0x8c3b;
    const unsigned size=integer_format?(type>=0x1400 && type<=0x1405?1U<<((type-0x1400)/2):0U):
        type==0x1401?1U:type==0x1406 || packed?4U:type==0x140b?2U:0U;
    if(!components || !size || (packed && format!=0x1907)){error(0x500);return false;}
    auto& fb=*gl_.framebuffers.at(gl_.read_framebuffer);const auto slot=u(4)==0x1902?0x8d00U:stencil_index?0x8d20U:fb.read_buffer;const auto attachment=fb.attachments.find(slot);if(attachment==fb.attachments.end()){error(0x502);return false;}
    const auto& image=attachment->second;
    const auto texture=image.texture_target==gl_texture_cube && image.layered?image.slice_view:image.texture.native;
    const auto level=image.native_level;const auto width=std::max<NSUInteger>(1,texture.width>>level),height=std::max<NSUInteger>(1,texture.height>>level);
    const auto* integer=attachment->second.renderbuffer?gl_integer_renderbuffer(attachment->second.renderbuffer->format):
        gl_integer_color(texture.pixelFormat);
    if(integer_format!=(integer!=nullptr)){error(0x502);return false;}
    const bool reading_color=!integer && format!=0x1902 && !stencil_index;
    const auto imaging=reading_color?color_table_lookup_flags():0U;
    const bool transfer=reading_color && color_transfer_active();
    const bool statistics=reading_color && pixel_statistics_active();
    const bool clamp_read=reading_color && (gl_clamps_color(state_.clamp_read,!gl_float_color(texture.pixelFormat)) ||
        !gl_float_read_type(type));
    const auto logical_texture_format=image.texture.formats.find(image.level);
    const auto internal=logical_texture_format==image.texture.formats.end()?0U:logical_texture_format->second;
    const auto renderbuffer_format=image.renderbuffer?gl_renderbuffer_format(image.renderbuffer->format):std::nullopt;
    const bool swap_bytes=pixel_[0xd00];
    // 多重取樣的讀取 framebuffer 不可直接讀回（須先 glBlitFramebuffer 解析）。
    if(texture.sampleCount>1){error(0x502);return false;}
    const bool source_packed=texture.pixelFormat==MTLPixelFormatRG11B10Float;bool unorm16=false,source_stencil=false;MTLBlitOption option=MTLBlitOptionNone;
    unsigned source_components=4,source_size=1;switch(texture.pixelFormat){case MTLPixelFormatRG11B10Float:source_components=3;break;case MTLPixelFormatR8Unorm:source_components=1;break;case MTLPixelFormatRG8Unorm:source_components=2;break;case MTLPixelFormatR16Float:source_components=1;source_size=2;break;case MTLPixelFormatRG16Float:source_components=2;source_size=2;break;case MTLPixelFormatRGBA16Float:source_size=2;break;case MTLPixelFormatR32Float:case MTLPixelFormatDepth32Float:source_components=1;source_size=4;break;case MTLPixelFormatRG32Float:source_components=2;source_size=4;break;case MTLPixelFormatRGBA32Float:source_size=4;break;
    case MTLPixelFormatR16Unorm:source_components=1;source_size=2;unorm16=true;break;case MTLPixelFormatRG16Unorm:source_components=2;source_size=2;unorm16=true;break;case MTLPixelFormatRGBA16Unorm:source_size=2;unorm16=true;break;
    case MTLPixelFormatStencil8:source_components=1;source_stencil=true;break;
    case MTLPixelFormatDepth32Float_Stencil8:source_components=1;if(stencil_index){source_stencil=true;option=MTLBlitOptionStencilFromDepthStencil;}else{source_size=4;option=MTLBlitOptionDepthFromDepthStencil;}break;default:break;}
    const auto target_bytes=packed?4U:components*size,source_bytes=integer?integer->bytes():source_packed?4U:source_components*source_size;
    const auto [stride,offset]=pixel_layout(u(2),target_bytes,true);if(u(2) && u(3) && offset+(u(3)-1)*stride+std::size_t{u(2)}*target_bytes>output.size())throw std::invalid_argument("FBO read pixels bounds");
    // 一次讀回涵蓋的各列；私有貼圖（深度模板 renderbuffer）由 gl_texture_bytes 經 blit 複製。
    const auto first=std::clamp<std::int64_t>(n(1),0,static_cast<std::int64_t>(height)),last=std::clamp<std::int64_t>(static_cast<std::int64_t>(n(1))+u(3),0,static_cast<std::int64_t>(height));if(last<=first)return true;
    const auto row_bytes=width*source_bytes;
    const auto plane=attachment->second.texture_target==0x806f?attachment->second.layer:0U;
    const auto rows=gl_texture_bytes(texture,level,MTLRegionMake3D(0,static_cast<NSUInteger>(first),plane,width,static_cast<NSUInteger>(last-first),1),row_bytes,option);
    bool discarded=false;
    for(unsigned y=0;y<u(3);++y){const auto sy=static_cast<std::int64_t>(n(1))+y;if(sy<first || sy>=last)continue;const auto* row=rows.data()+static_cast<std::size_t>(sy-first)*row_bytes;
        for(unsigned x=0;x<u(2);++x){const auto sx=static_cast<std::int64_t>(n(0))+x;if(sx<0 || static_cast<NSUInteger>(sx)>=width)continue;
            const auto pixel=static_cast<std::size_t>(sx)*source_bytes;
            const auto at=offset+y*stride+x*target_bytes;
            if(integer){
                std::array<std::int64_t,4> values{0,0,0,1};
                for(unsigned c=0;c<integer->components;++c){
                    std::uint32_t raw=0;
                    const auto bits=integer->bits(c);
                    if(integer->component_bytes)std::memcpy(&raw,row+pixel+c*integer->component_bytes,integer->component_bytes);
                    else{
                        std::memcpy(&raw,row+pixel,4);
                        raw=(raw>>(10*c))&((1U<<bits)-1);
                    }
                    const auto sign=integer->signed_values?std::int64_t{1}<<(bits-1):0;
                    values[c]=(static_cast<std::int64_t>(raw)^sign)-sign;
                }
                if(format==0x8d9a || format==0x8d9b)std::swap(values[0],values[2]);
                if(format>=0x8d94 && format<=0x8d97)values[0]=values[format-0x8d94];
                const auto signed_type=(type&1U)==0;
                const auto limit=std::int64_t{1}<<(size*8-(signed_type?1:0));
                for(unsigned c=0;c<components;++c){
                    auto word=static_cast<std::uint32_t>(std::clamp(values[c],signed_type?-limit:0,limit-1));
                    if(swap_bytes){
                        if(size==2)word=__builtin_bswap16(static_cast<std::uint16_t>(word));
                        if(size==4)word=__builtin_bswap32(word);
                    }
                    std::memcpy(output.data()+at+c*size,&word,size);
                }
                continue;
            }
            std::array<float,4> values{0,0,0,1};
            for(unsigned c=0;c<source_components;++c){
                if(source_packed){std::uint32_t word;std::memcpy(&word,row+pixel,4);values[c]=unpack_rg11b10(word,c);}
                else if(source_stencil)values[c]=size==1?row[pixel]/255.F:static_cast<float>(row[pixel]);
                else if(source_size==1)values[c]=row[pixel+c]/255.F;else if(source_size==2){if(unorm16){std::uint16_t word;std::memcpy(&word,row+pixel+c*2,2);values[c]=word/65535.F;}else{__fp16 half;std::memcpy(&half,row+pixel+c*2,2);values[c]=half;}}else std::memcpy(&values[c],row+pixel+c*4,4);}
            // 先對 RGBA 做像素傳輸及讀取箝位，再依呼叫端格式選通道、打包。
            if(reading_color){
                if(renderbuffer_format && !renderbuffer_format->bits[3])values[3]=1.F;
                else if(!image.renderbuffer)values=gl_texture_components(internal,values);
            }
            if(transfer)color_transfer(values,false,imaging);
            if(statistics && observe_pixel_statistics(values)){discarded=true;continue;}
            if(reading_color)values=gl_pack_color_components(values,format,true);
            if(clamp_read)values=clamp_rgba(values);
            if(packed){auto word=pack_rg11b10(values[0],values[1],values[2]);if(swap_bytes)word=__builtin_bswap32(word);std::memcpy(output.data()+at,&word,4);}
            else for(unsigned c=0;c<components;++c){
                const auto value=values[c];
                if(size==1)output[at+c]=static_cast<std::uint8_t>(std::clamp(std::isnan(value)?0.F:value,0.F,1.F)*255.F+.5F);
                else if(size==2){
                    const __fp16 half=static_cast<__fp16>(value);std::uint16_t word;
                    std::memcpy(&word,&half,2);if(swap_bytes)word=__builtin_bswap16(word);
                    std::memcpy(output.data()+at+c*2,&word,2);
                }else{
                    auto word=std::bit_cast<std::uint32_t>(value);if(swap_bytes)word=__builtin_bswap32(word);
                    std::memcpy(output.data()+at+c*4,&word,4);
                }
            }
        }
    }
    return !discarded;
}
std::vector<std::uint8_t> MetalGl::gl_texture_bytes(id<MTLTexture> texture,unsigned level,MTLRegion region,NSUInteger row_bytes,MTLBlitOption option){
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(row_bytes)*region.size.height);if(bytes.empty())return bytes;
    if(texture.storageMode!=MTLStorageModePrivate && option==MTLBlitOptionNone){
        flush(true);
        if(texture.textureType==MTLTextureType3D)[texture getBytes:bytes.data() bytesPerRow:row_bytes bytesPerImage:bytes.size() fromRegion:region mipmapLevel:level slice:0];
        else [texture getBytes:bytes.data() bytesPerRow:row_bytes fromRegion:region mipmapLevel:level];
        return bytes;
    }
    auto lease=reserve_gpu_memory(bytes.size());auto buffer=[device_ newBufferWithLength:bytes.size() options:MTLResourceStorageModeShared];if(!buffer)throw std::bad_alloc{};
    begin_commands(true,"copy_texture_buffer");auto encoder=[commands_ blitCommandEncoder];MetalEncoderScope encoder_scope{encoder};
    [encoder copyFromTexture:texture sourceSlice:0 sourceLevel:level sourceOrigin:region.origin sourceSize:region.size toBuffer:buffer destinationOffset:0 destinationBytesPerRow:row_bytes destinationBytesPerImage:bytes.size() options:option];
    encoder_scope.end();pending_leases_.push_back(std::move(lease));flush(true);std::memcpy(bytes.data(),buffer.contents,bytes.size());return bytes;
}

void MetalGl::texture_level(GlOperation op,std::span<const std::uint64_t> args,std::span<std::uint8_t> output){
    auto target=static_cast<unsigned>(args[0]);
    const auto level=static_cast<unsigned>(args[1]),pname=static_cast<unsigned>(args[2]);
    const auto selector=args.size()>5?static_cast<unsigned>(args[4]):0U;
    const Texture* object=nullptr;
    if(selector){
        object=gl_texture_for_command(selector,static_cast<unsigned>(args[5]),target,true);
        if(!object)return;
    }
    if(target==gl_texture_buffer){
        if(level){error(0x501);return;}
        const auto value=gl_texture_buffer_level_parameter(*(object?object:bound_texture(target)),pname);
        if(!value){error(pname==0x86a0?0x502:0x500);return;}
        const auto word=op==GlOperation::GetTexLevelParameterfv?std::bit_cast<unsigned>(static_cast<float>(*value)):*value;
        if(output.size()>=sizeof(word))std::memcpy(output.data(),&word,sizeof(word));
        return;
    }
    const bool volume=target==0x806f || target==0x8070;
    const bool array=gl_is_texture_array(target),one_d_array=target==gl_texture_1d_array;
    const bool cube=gl_is_cube_face(target);
    const bool multisample=gl_is_multisample_target(target) || gl_is_multisample_proxy(target);
    if(!array && !multisample && !volume && !cube && target!=gl_proxy_cube &&
       target!=0xde1 && target!=0x8064 && target!=0xde0 && target!=0x8063){error(0x500);return;}
    if(level>(multisample?0U:volume?static_cast<unsigned>(std::bit_width(max_volume_size)-1):14U)){error(0x501);return;}
    TextureLevelInfo info{};
    if(gl_is_multisample_proxy(target))info=multisample_proxy_[target==gl_proxy_2d_ms_array];
    else if(multisample){
        const auto& texture=*(object?object:bound_texture(target));
        const auto& image=texture.multisample;
        info.width=image.width;info.height=image.height;info.volume_depth=image.layers;
        info.samples=image.samples;info.fixed_samples=image.fixed;
        if(texture.formats.contains(0)){
            info.format=texture.formats.at(0);
            if(const auto format=gl_renderbuffer_format(info.format)){
                std::copy_n(format->bits.begin(),info.bits.size(),info.bits.begin());info.depth=format->bits[4];
            }else if(info.format==0x8c41 || info.format==0x8c43)info.bits={8,8,8,info.format==0x8c43?8U:0U};
        }
    }
    else if(target==0x8064 || target==0x8063 || target==0x8070 || target==gl_proxy_cube){
        if(const auto found=proxy_levels_.find(level+(target==gl_proxy_cube?48U:target==0x8070?32U:target==0x8063?16U:0U));
           found!=proxy_levels_.end())info=found->second;
    }
    else if(cube){
        const auto* texture=object?object:bound_texture(gl_texture_cube);
        const auto* image=gl_cube_face(texture->cube.get(),level,target-gl_cube_positive_x);
        if(const auto* indexed=gl_indexed_image(*texture,target,level))
            info=gl_level_info(indexed->width,indexed->height,1,indexed->format,MTLPixelFormatInvalid);
        else if(const auto blocks=gl_compressed_image(*texture,target,level))
            info=gl_level_info(blocks->width,blocks->height,1,blocks->format,MTLPixelFormatInvalid);
        else if(image && image->format){
            const auto storage=gl_texture_storage(image->format);
            info=gl_level_info(image->width,image->height,1,image->format,storage?storage->format:MTLPixelFormatInvalid);
        }
    }
    else if(volume){
        const auto& texture=*(object?object:bound_texture(target));
        if(const auto* indexed=gl_indexed_image(texture,target,level)){
            info=gl_level_info(indexed->width,indexed->height,indexed->depth,indexed->format,MTLPixelFormatInvalid);
        }else if(const auto found=gl_compressed_image(texture,target,level)){
            const auto& image=*found;
            info=gl_level_info(image.width,image.height,image.depth,image.format,MTLPixelFormatInvalid);
        }else if(const auto native=texture.volume_levels.find(level);native!=texture.volume_levels.end()){
            const auto& image=native->second;
            if(const auto storage=gl_texture_storage(image.format))
                info=gl_level_info(image.width,image.height,image.depth,image.format,storage->format);
        }
    }else{
        const auto& texture=*(object?object:bound_texture(target));
        if(const auto* indexed=gl_indexed_image(texture,target,level)){
            info=gl_level_info(indexed->width,indexed->height,1,indexed->format,MTLPixelFormatInvalid);
        }else if(const auto found=gl_compressed_image(texture,target,level)){
            const auto& mip=*found;
            info=gl_level_info(mip.width,mip.height,mip.depth,mip.format,MTLPixelFormatInvalid);
        }else if(texture.native && texture.formats.contains(level)){
            const auto width=static_cast<unsigned>(std::max<NSUInteger>(1,texture.native.width>>level));
            const auto height=static_cast<unsigned>(std::max<NSUInteger>(1,texture.native.height>>level));
            info=gl_level_info(width,one_d_array?texture.view.layers:height,array?texture.view.layers:1U,
                               texture.formats.at(level),texture.native.pixelFormat);
        }
    }
    unsigned value=0;
    switch(pname){case 0x1000:value=info.width;break;case 0x1001:value=info.height;break;case 0x1003:value=info.format;break;case 0x8071:value=volume || (array && !one_d_array) || target==gl_texture_2d_ms_array || target==gl_proxy_2d_ms_array?info.volume_depth:1U;break;
    case 0x9106:value=info.samples;break;case 0x9107:value=info.fixed_samples;break;
    case 0x1005:break;case 0x8060:value=info.luminance;break;case 0x8061:value=info.intensity;break;
    case 0x86a0:if(!info.compressed || target==0x8064 || target==0x8063 || target==0x8070 || target==gl_proxy_cube){error(0x502);return;}value=static_cast<unsigned>(info.compressed_bytes);break;
    case 0x86a1:value=info.compressed?1U:0U;break;
    case gl_texture_index_size:value=gl_index_bits(info.format);break;
    case 0x805c:case 0x805d:case 0x805e:case 0x805f:value=info.bits[pname-0x805c];break;case 0x884a:value=info.depth;break;default:error(0x500);return;}
    if(op==GlOperation::GetTexLevelParameterfv)value=std::bit_cast<unsigned>(static_cast<float>(value));
    if(output.size()>=4)std::memcpy(output.data(),&value,4);
}

// 只列出入口與語義都已實作的擴充（wglGetProcAddress 可取得名稱完全相符的入口）；版本字串維持 1.1，其餘功能以擴充公開。
std::string MetalGl::gl_extensions()const{
    const std::string extensions="GL_ARB_base_instance GL_ARB_blend_func_extended GL_ARB_clip_control GL_ARB_conditional_render_inverted GL_ARB_copy_buffer GL_ARB_draw_buffers_blend GL_ARB_draw_elements_base_vertex GL_ARB_framebuffer_object GL_ARB_instanced_arrays GL_ARB_map_buffer_range GL_ARB_multitexture GL_ARB_texture_compression GL_ARB_texture_non_power_of_two GL_ARB_vertex_array_object GL_ARB_vertex_attrib_binding GL_ARB_vertex_buffer_object GL_ARB_uniform_buffer_object "
           "GL_ARB_color_buffer_float GL_ARB_occlusion_query GL_ARB_occlusion_query2 GL_ARB_point_parameters GL_ARB_point_sprite GL_ARB_provoking_vertex GL_ARB_sync GL_ARB_transpose_matrix GL_ARB_window_pos GL_MESA_window_pos "
           "GL_AMD_draw_buffers_blend GL_EXT_draw_buffers2 GL_EXT_blend_color GL_EXT_blend_equation_separate GL_EXT_blend_func_separate GL_EXT_blend_minmax GL_EXT_blend_subtract "
           "GL_EXT_draw_range_elements GL_EXT_fog_coord GL_EXT_map_buffer_range GL_EXT_multi_draw_arrays GL_EXT_point_parameters GL_EXT_provoking_vertex GL_EXT_secondary_color "
           "GL_ATI_separate_stencil GL_EXT_framebuffer_blit GL_EXT_framebuffer_multisample GL_EXT_framebuffer_object GL_EXT_histogram "
           "GL_EXT_stencil_two_side GL_EXT_texture_compression_s3tc GL_EXT_texture_filter_anisotropic GL_NV_conditional_render GL_NVX_conditional_render GL_NV_point_sprite GL_NV_primitive_restart GL_SGIS_point_parameters "
           "GL_EXT_color_subtable GL_SGI_color_table GL_SGI_color_matrix GL_EXT_convolution GL_HP_convolution_border_modes GL_ARB_imaging ";
    const std::string palettes="GL_EXT_paletted_texture GL_EXT_shared_texture_palette";
    auto supported=extensions+palettes+" GL_ARB_texture_storage GL_EXT_texture_storage GL_ARB_texture_swizzle GL_ARB_texture_mirror_clamp_to_edge GL_ARB_get_texture_sub_image GL_ARB_sampler_objects GL_ARB_clear_texture GL_ARB_invalidate_subdata GL_ARB_copy_image GL_ARB_internalformat_query GL_ARB_internalformat_query2 GL_ARB_texture_barrier GL_NV_texture_barrier";
    if(graphics_timestamp_supported())supported+=" GL_ARB_timer_query GL_EXT_timer_query";
    if(gl_multisample_array_supported() && gl_max_samples())supported+=" GL_ARB_texture_multisample GL_ARB_texture_storage_multisample";
    if(gl_max_samples())supported+=" GL_ARB_multisample GL_ARB_sample_shading GL_NV_framebuffer_multisample_coverage GL_NV_internalformat_sample_query";
    if(gl_max_samples()>=4 && gl_multisample_array_supported())supported+=" GL_AMD_framebuffer_multisample_advanced";
    return supported+" GL_ARB_shader_objects GL_ARB_vertex_type_2_10_10_10_rev GL_KHR_debug GL_ARB_debug_output GL_EXT_debug_label"
        " GL_ARB_robustness GL_KHR_robustness GL_EXT_robustness GL_ARB_gl_spirv GL_ARB_spirv_extensions GL_ARB_get_program_binary"
        " GL_ARB_program_interface_query GL_ARB_shader_storage_buffer_object GL_ARB_texture_buffer_object GL_ARB_texture_buffer_range"
        " GL_ARB_texture_buffer_object_rgb32 GL_ARB_draw_indirect GL_ARB_multi_draw_indirect"
        " GL_ARB_indirect_parameters GL_AMD_multi_draw_indirect GL_EXT_multi_draw_indirect GL_ARB_shader_draw_parameters"
        " GL_ARB_shader_subroutine";
}
unsigned MetalGl::gl_max_samples()const{
    // 色彩、深度與深度模板格式共用同一組樣本數；取裝置支援的最大值。
    for(auto it=gl_renderbuffer_sample_counts.rbegin();it!=gl_renderbuffer_sample_counts.rend();++it)
        if([device_ supportsTextureSampleCount:*it])return *it;
    return 0;
}
unsigned MetalGl::gl_raster_samples(unsigned requested)const{
    if(requested)for(unsigned count:gl_renderbuffer_sample_counts)
        if(count>=requested && [device_ supportsTextureSampleCount:count])return count;
    return 1;
}
bool MetalGl::gl_supports_format_samples(const GlRenderbufferFormat& format,unsigned count)const{
    const auto color_end=format.bits.begin()+4;
    const bool wide_color=std::find(format.bits.begin(),color_end,32U)!=color_end;
    return (!wide_color || device_.supports32BitMSAA) && [device_ supportsTextureSampleCount:count];
}
unsigned MetalGl::gl_format_samples(const GlRenderbufferFormat& format,unsigned requested)const{
    for(unsigned count:gl_renderbuffer_sample_counts)
        if(count>=requested && gl_supports_format_samples(format,count))return count;
    return 0;
}
unsigned MetalGl::gl_framebuffer_samples(bool read){
    const auto id=read?gl_.read_framebuffer:gl_.draw_framebuffer;if(!id)return window_samples_;if(gl_framebuffer_status(read)!=0x8cd5)return 0;
    return gl_.framebuffers.at(id)->samples;
}
GlRenderbuffer* MetalGl::gl_create_renderbuffer(unsigned name){
    const auto found=gl_.renderbuffers.find(name);
    if(found!=gl_.renderbuffers.end() && found->second)return found->second.get();
    auto object=std::make_shared<GlRenderbuffer>();
    object->bound=true;
    auto* result=object.get();
    gl_.renderbuffers[name]=std::move(object);
    return result;
}
GlRenderbuffer* MetalGl::gl_renderbuffer_for(unsigned reference,unsigned selector){
    if(selector==gl_rb_bound && reference!=0x8d41){error(0x500);return nullptr;}
    const auto name=selector==gl_rb_bound?gl_.renderbuffer:reference;
    if(name){
        if(selector==gl_rb_named_ext)return gl_create_renderbuffer(name);
        const auto found=gl_.renderbuffers.find(name);
        if(found!=gl_.renderbuffers.end() && found->second)return found->second.get();
    }
    error(0x502);
    return nullptr;
}
void MetalGl::gl_renderbuffer_storage(std::span<const std::uint64_t> a){
    const auto u=[&](unsigned i){return static_cast<unsigned>(a[i]);};const auto n=[&](unsigned i){return std::bit_cast<int>(u(i));};
    auto* object=gl_renderbuffer_for(u(0),u(5));if(!object)return;
    const auto format=gl_renderbuffer_format(u(2));if(!format){error(0x500);return;}
    if(n(1)<0 || n(3)<0 || n(4)<0 || n(6)<0 || n(3)>16384 || n(4)>16384){error(0x501);return;}
    const auto mode=u(7);
    if(u(1)>gl_max_samples()){error(mode==gl_rb_samples_advanced?0x502:0x501);return;}
    if(mode!=gl_rb_samples_standard && u(6)>u(1)){error(0x502);return;}
    if(mode==gl_rb_samples_advanced && (format->bits[4] || format->bits[5]) && u(6)!=u(1)){error(0x502);return;}
    // 取最小的 Metal 樣本數來滿足請求。覆蓋、色彩儲存與深度樣本共用這組實體模式。
    const unsigned samples=u(1)?gl_format_samples(*format,u(1)):0;
    if(u(1) && !samples){error(0x502);return;}
    Texture image;
    if(u(3) && u(4)){
        auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format->format width:u(3) height:u(4) mipmapped:NO];
        desc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead|MTLTextureUsagePixelFormatView;
        // 色彩單樣本儲存可直接讀回，多重取樣與含模板格式使用私有儲存。
        const bool private_storage=samples || format->bits[5];
        desc.storageMode=private_storage?MTLStorageModePrivate:MTLStorageModeShared;
        if(samples){desc.textureType=MTLTextureType2DMultisample;desc.sampleCount=samples;}
        image.lease=reserve_gpu_memory(static_cast<std::uint64_t>(u(3))*u(4)*format->bytes*std::max(1U,samples));
        image.native=[device_ newTextureWithDescriptor:desc];if(!image.native)throw std::bad_alloc{};
        image.created=true;
        image.formats[0]=u(2);
    }
    // 成功後才替換舊配置；已附加的 framebuffer 下次使用時從同一個物件取得新儲存。
    object->texture=std::move(image);
    object->format=u(2);object->width=u(3);object->height=u(4);object->samples=samples;
}
std::optional<unsigned> MetalGl::gl_attachment_parameter(std::span<const std::uint64_t> a){
    const auto u=[&](unsigned i){return static_cast<unsigned>(a[i]);};
    const auto named=a.size()>4?u(4):0U;
    if(!named && u(0)!=0x8d40 && u(0)!=0x8ca8 && u(0)!=0x8ca9){error(0x500);return std::nullopt;}
    const bool read=!named && u(0)==0x8ca8;
    const auto id=named?u(0):read?gl_.read_framebuffer:gl_.draw_framebuffer;const auto slot=u(1),pname=u(2);
    if(!id){
        // 預設 framebuffer：FRONT_LEFT、BACK_LEFT、DEPTH、STENCIL 存在（RGBA8、24 位元深度、8 位元模板），右眼緩衝不存在。
        if(slot<0x400 || (slot>0x403 && slot!=0x1801 && slot!=0x1802)){error(0x500);return std::nullopt;}
        const bool exists=slot==0x400 || slot==0x402 || slot==0x1801 || slot==0x1802;if(pname==0x8cd0)return exists?0x8218U:0U;
        if(!exists){error(0x500);return std::nullopt;}
        const bool color=slot<0x1801;
        switch(pname){case 0x8da7:return 0U;case 0x8210:return 0x2601U;case 0x8211:return slot==0x1802?0x1405U:0x8c17U;
        case 0x8212:case 0x8213:case 0x8214:case 0x8215:return color?8U:0U;case 0x8216:return slot==0x1801?24U:0U;case 0x8217:return slot==0x1802?8U:0U;default:error(0x500);return std::nullopt;}
    }
    if((slot<0x8ce0 || slot>=0x8ce8) && slot!=0x8d00 && slot!=0x8d20 && slot!=0x821a){error(0x500);return std::nullopt;}
    const auto framebuffer=gl_.framebuffers.find(id);
    if(framebuffer==gl_.framebuffers.end() || (named==1 && !framebuffer->second->bound)){error(0x502);return std::nullopt;}
    gl_framebuffer_status(id,read);auto& fb=*framebuffer->second;const GlAttachment* attachment=nullptr;
    if(slot==0x821a){
        // DEPTH_STENCIL_ATTACHMENT：深度與模板附件必須是同一個物件。
        const auto depth=fb.attachments.find(0x8d00),stencil=fb.attachments.find(0x8d20);
        if(depth!=fb.attachments.end() && stencil!=fb.attachments.end()){
            const auto& d=depth->second;const auto& s=stencil->second;
            if(d.name!=s.name || d.renderbuffer!=s.renderbuffer || d.level!=s.level || d.layer!=s.layer || d.layered!=s.layered){error(0x502);return std::nullopt;}
        }
        attachment=depth!=fb.attachments.end()?&depth->second:stencil!=fb.attachments.end()?&stencil->second:nullptr;
    }else if(const auto it=fb.attachments.find(slot);it!=fb.attachments.end())attachment=&it->second;
    if(!attachment){if(pname==0x8cd0 || pname==0x8cd1)return 0U;error(0x500);return std::nullopt;}
    const bool renderbuffer=attachment->renderbuffer!=nullptr;const auto texture=attachment->texture.native;
    const auto bits=renderbuffer?[&]{const auto format=gl_renderbuffer_format(attachment->renderbuffer->format);return format?format->bits:std::array<unsigned,6>{};}():gl_pixel_format_bits(texture?texture.pixelFormat:MTLPixelFormatInvalid);
    switch(pname){
    case 0x8cd0:return renderbuffer?0x8d41U:0x1702U;case 0x8cd1:return attachment->name;
    case 0x8cd2:case 0x8cd3:case 0x8cd4:
        if(renderbuffer){error(0x500);return std::nullopt;}
        if(pname==0x8cd2)return attachment->level;
        if(attachment->texture_target==gl_texture_cube)
            return pname==0x8cd3 && !attachment->layered?gl_cube_positive_x+attachment->layer:0U;
        return pname==0x8cd4?attachment->layer:0U;
    case 0x8da7:return attachment->layered;
    case 0x8210:return 0x2601U;
    case 0x8211:{
        if(slot==0x821a){error(0x502);return std::nullopt;}if(slot==0x8d20)return 0x1405U;
        const auto format=texture?texture.pixelFormat:MTLPixelFormatInvalid;
        if(const auto* integer=gl_integer_color(format))return integer->signed_values?0x1404U:0x1405U;
        const bool floating=gl_float_color(format) || format==MTLPixelFormatDepth32Float || format==MTLPixelFormatDepth32Float_Stencil8;
        return floating?0x1406U:0x8c17U;}
    case 0x8212:case 0x8213:case 0x8214:case 0x8215:case 0x8216:case 0x8217:
        if(slot==0x821a && pname!=0x8216 && pname!=0x8217){error(0x502);return std::nullopt;}
        // 單一附加點只回報該點用到的平面（深度附件不回報模板位元，反之亦然）。
        if((slot==0x8d00 && pname==0x8217) || (slot==0x8d20 && pname==0x8216))return 0U;return bits[pname-0x8212];
    default:error(0x500);return std::nullopt;}
}
void MetalGl::gl_blit(std::span<const std::uint64_t> a){@autoreleasepool{
    const auto n=[&](unsigned i){return std::bit_cast<int>(static_cast<unsigned>(a[i]));};const auto mask=static_cast<unsigned>(a[8]),filter=static_cast<unsigned>(a[9]);
    if(mask&~0x4500U){error(0x501);return;}if(filter!=0x2600 && filter!=0x2601){error(0x500);return;}if((mask&0x500U) && filter!=0x2600){error(0x502);return;}
    const bool named=a.size()==12;
    const auto read_id=named?static_cast<unsigned>(a[10]):gl_.read_framebuffer;
    const auto draw_id=named?static_cast<unsigned>(a[11]):gl_.draw_framebuffer;
    for(const auto id:{read_id,draw_id}){
        if(!id)continue;
        const auto found=gl_.framebuffers.find(id);
        if(found==gl_.framebuffers.end() || !found->second->bound){error(0x502);return;}
    }
    if(gl_framebuffer_status(read_id,true)!=0x8cd5 ||
       gl_framebuffer_status(draw_id,false)!=0x8cd5){error(0x506);return;}
    const std::int64_t sx0=n(0),sy0=n(1),sx1=n(2),sy1=n(3),dx0=n(4),dy0=n(5),dx1=n(6),dy1=n(7);
    if(!mask || sx0==sx1 || sy0==sy1 || dx0==dx1 || dy0==dy1)return;
    // 表面：window 為預設 framebuffer（Metal 列序上下顛倒）；framebuffer 物件的列序與 GL 相同。
    struct Surface {id<MTLTexture> texture;unsigned level{};std::shared_ptr<GpuMemoryReservation> lease;bool window{};unsigned depth_plane{};};
    auto* read_fb=read_id?gl_.framebuffers.at(read_id).get():nullptr;
    auto* draw_fb=draw_id?gl_.framebuffers.at(draw_id).get():nullptr;
    const auto attachment=[&](GlFramebuffer* fb,unsigned slot,bool write=false)->std::optional<Surface>{
        const auto it=fb->attachments.find(slot);if(it==fb->attachments.end())return std::nullopt;
        const auto& binding=it->second;
        if(write)gl_attachment_written(binding);
        return Surface{binding.slice_view?binding.slice_view:binding.texture.native,binding.native_level,binding.texture.lease,false,
            binding.texture_target==0x806f?binding.layer:0U};
    };
    std::optional<Surface> source_color,source_depth,source_stencil;std::vector<Surface> target_colors;std::optional<Surface> target_depth,target_stencil;
    if(read_fb){if(read_fb->read_buffer)source_color=attachment(read_fb,read_fb->read_buffer);source_depth=attachment(read_fb,0x8d00);source_stencil=attachment(read_fb,0x8d20);}
    else{
        const auto b=state_.read_buffer;
        if(b)source_color=Surface{gl_window_render_texture(gl_front_color_buffer(b)?front_:color_),0,{},true};
        source_depth=source_stencil=Surface{gl_window_render_texture(depth_),0,{},true};
    }
    if(draw_fb){for(const auto target:draw_fb->draw_buffers)if(target)if(auto surface=attachment(draw_fb,target,true))target_colors.push_back(*surface);target_depth=attachment(draw_fb,0x8d00,true);target_stencil=attachment(draw_fb,0x8d20,true);}
    else{
        for(const auto selected:state_.window_draw_buffers){
            if(gl_front_color_buffer(selected))target_colors.push_back({gl_window_render_texture(front_),0,{},true});
            if(gl_back_color_buffer(selected))target_colors.push_back({gl_window_render_texture(color_),0,{},true});
        }
        target_depth=target_stencil=Surface{gl_window_render_texture(depth_),0,{},true};
    }
    // 遮罩中的緩衝在讀或寫任一方不存在時，該位元直接忽略。
    const bool color=(mask&0x4000U) && source_color && !target_colors.empty(),depth=(mask&0x100U) && source_depth && target_depth,stencil=(mask&0x400U) && source_stencil && target_stencil;
    if(!color && !depth && !stencil)return;
    // 多重取樣：任一方為多重取樣時兩個矩形必須相同、格式必須相同；雙方樣本數不同時為 INVALID_OPERATION。
    const auto check=[&](const Surface& source,const Surface& target){
        const auto s=source.texture.sampleCount,t=target.texture.sampleCount;if(s==1 && t==1)return true;
        if((s>1 && t>1 && s!=t) || sx1-sx0!=dx1-dx0 || sy1-sy0!=dy1-dy0 || source.texture.pixelFormat!=target.texture.pixelFormat)return false;return true;};
    if(color)for(const auto& target:target_colors)if(!check(*source_color,target)){error(0x502);return;}
    if(depth && (source_depth->texture.pixelFormat!=target_depth->texture.pixelFormat || !check(*source_depth,*target_depth))){error(0x502);return;}
    if(stencil && (source_stencil->texture.pixelFormat!=target_stencil->texture.pixelFormat || !check(*source_stencil,*target_stencil))){error(0x502);return;}
    const auto level_size=[](const Surface& s){return std::array<std::int64_t,2>{static_cast<std::int64_t>(std::max<NSUInteger>(1,s.texture.width>>s.level)),static_cast<std::int64_t>(std::max<NSUInteger>(1,s.texture.height>>s.level))};};
    // 目的矩形與剪裁框（GL 座標）交集；空集合時不寫入。
    const auto clipped=[&](const Surface& target)->std::optional<std::array<std::int64_t,4>>{
        const auto [w,h]=level_size(target);std::int64_t x0=std::max<std::int64_t>(std::min(dx0,dx1),0),y0=std::max<std::int64_t>(std::min(dy0,dy1),0),x1=std::min(std::max(dx0,dx1),w),y1=std::min(std::max(dy0,dy1),h);
        if(state_.viewports[0].scissor_enabled){const auto& r=state_.viewports[0].scissor;x0=std::max<std::int64_t>(x0,r[0]);y0=std::max<std::int64_t>(y0,r[1]);x1=std::min<std::int64_t>(x1,static_cast<std::int64_t>(r[0])+r[2]);y1=std::min<std::int64_t>(y1,static_cast<std::int64_t>(r[1])+r[3]);}
        if(x1<=x0 || y1<=y0)return std::nullopt;return std::array<std::int64_t,4>{x0,y0,x1,y1};};
    const auto keep=[&](const Surface& s){if(s.lease)pending_leases_.push_back(s.lease);};
    // 暫存可讀副本：來源沒有 ShaderRead／PixelFormatView 用途、與目的是同一張貼圖，或為多重取樣（色彩取平均、深度模板取第 0 個樣本）。
    const auto readable=[&](Surface& s,bool resolve_color,bool resolve_depth,bool resolve_stencil){
        const auto [width,height]=level_size(s);
        auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:s.texture.pixelFormat width:static_cast<NSUInteger>(width) height:static_cast<NSUInteger>(height) mipmapped:NO];
        desc.storageMode=MTLStorageModePrivate;desc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead|MTLTextureUsagePixelFormatView;
        const auto bits=gl_pixel_format_bits(s.texture.pixelFormat);unsigned bytes=0;for(auto b:bits)bytes+=b;
        auto lease=reserve_gpu_memory(static_cast<std::uint64_t>(width)*static_cast<std::uint64_t>(height)*std::max(4U,bytes/8U));auto copy=[device_ newTextureWithDescriptor:desc];if(!copy)throw std::bad_alloc{};keep(s);
        if(s.texture.sampleCount>1){
            auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
            if(resolve_color){auto c=pass.colorAttachments[0];c.texture=s.texture;c.loadAction=MTLLoadActionLoad;c.storeAction=MTLStoreActionStoreAndMultisampleResolve;c.resolveTexture=copy;}
            if(resolve_depth){auto d=pass.depthAttachment;d.texture=s.texture;d.loadAction=MTLLoadActionLoad;d.storeAction=MTLStoreActionStoreAndMultisampleResolve;d.resolveTexture=copy;d.depthResolveFilter=MTLMultisampleDepthResolveFilterSample0;}
            if(resolve_stencil){auto t=pass.stencilAttachment;t.texture=s.texture;t.loadAction=MTLLoadActionLoad;t.storeAction=MTLStoreActionStoreAndMultisampleResolve;t.resolveTexture=copy;t.stencilResolveFilter=MTLMultisampleStencilResolveFilterSample0;}
            begin_commands(true,"resolve");auto encoder=[commands_ renderCommandEncoderWithDescriptor:pass];MetalEncoderScope encoder_scope{encoder};encoder_scope.end();
        }else{
            begin_commands(true,"copy");auto encoder=[commands_ blitCommandEncoder];MetalEncoderScope encoder_scope{encoder};
            [encoder copyFromTexture:s.texture sourceSlice:0 sourceLevel:s.level sourceOrigin:MTLOriginMake(0,0,s.depth_plane)
                          sourceSize:MTLSizeMake(static_cast<NSUInteger>(width),static_cast<NSUInteger>(height),1)
                          toTexture:copy destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
            encoder_scope.end();
        }
        pending_leases_.push_back(lease);s=Surface{copy,0,lease,s.window};};
    const auto same=[&](const Surface& s,std::initializer_list<const Surface*> targets){for(const auto* t:targets)if(t && t->texture==s.texture)return true;return false;};
    // 參數：目的起點與每像素來源步長、來源起點、來源／目的視窗翻轉高度、來源層寬高與層級（fixed_gl.metal 的 blit_source）。
    const auto params=[&](const Surface& source,const Surface& target){
        const auto [sw,sh]=level_size(source);const auto [tw,th]=level_size(target);(void)tw;
        return std::array<float,12>{static_cast<float>(dx0),static_cast<float>(dy0),static_cast<float>(sx1-sx0)/static_cast<float>(dx1-dx0),static_cast<float>(sy1-sy0)/static_cast<float>(dy1-dy0),
            static_cast<float>(sx0),static_cast<float>(sy0),source.window?static_cast<float>(sh):0.F,target.window?static_cast<float>(th):0.F,static_cast<float>(sw),static_cast<float>(sh),0.F,static_cast<float>(source.level)};};
    const auto pipeline=[&](NSString* fragment,MTLPixelFormat color_format,MTLPixelFormat depth_format,MTLPixelFormat stencil_format,NSUInteger samples)->id<MTLRenderPipelineState>{
        const auto key="blit:"+std::string(fragment.UTF8String)+":"+std::to_string(color_format)+":"+std::to_string(depth_format)+":"+std::to_string(stencil_format)+":"+std::to_string(samples);
        if(const auto found=gl_pipelines_.get(key))return *found;
        auto desc=[MTLRenderPipelineDescriptor new];desc.vertexFunction=[library_ newFunctionWithName:@"blit_vertex"];desc.fragmentFunction=[library_ newFunctionWithName:fragment];
        desc.colorAttachments[0].pixelFormat=color_format;desc.depthAttachmentPixelFormat=depth_format;desc.stencilAttachmentPixelFormat=stencil_format;desc.rasterSampleCount=samples;
        NSError* failure=nil;id<MTLRenderPipelineState> state=[device_ newRenderPipelineStateWithDescriptor:desc error:&failure];if(!state)throw std::runtime_error(std::string("OpenGL blit pipeline: ")+failure.localizedDescription.UTF8String);
        gl_pipelines_.put(key,state);return state;};
    const auto scissor=[&](const Surface& target,const std::array<std::int64_t,4>& r){const auto [w,h]=level_size(target);(void)w;
        return MTLScissorRect{static_cast<NSUInteger>(r[0]),static_cast<NSUInteger>(target.window?h-r[3]:r[1]),static_cast<NSUInteger>(r[2]-r[0]),static_cast<NSUInteger>(r[3]-r[1])};};
    // 離屏 FBO 的列序相同，直接以 Metal blit 複製原本的逐樣本資料。
    const auto copy_samples=[&](const Surface& source,const Surface& target){
        const auto r=clipped(target);if(!r)return;const auto [sw,sh]=level_size(source);const auto ox=sx0-dx0,oy=sy0-dy0;
        const auto x0=std::max((*r)[0],-ox),y0=std::max((*r)[1],-oy),x1=std::min((*r)[2],sw-ox),y1=std::min((*r)[3],sh-oy);if(x1<=x0 || y1<=y0)return;
        begin_commands(true,"copy");auto encoder=[commands_ blitCommandEncoder];MetalEncoderScope encoder_scope{encoder};
        [encoder copyFromTexture:source.texture sourceSlice:0 sourceLevel:source.level sourceOrigin:MTLOriginMake(static_cast<NSUInteger>(x0+ox),static_cast<NSUInteger>(y0+oy),0) sourceSize:MTLSizeMake(static_cast<NSUInteger>(x1-x0),static_cast<NSUInteger>(y1-y0),1)
            toTexture:target.texture destinationSlice:0 destinationLevel:target.level destinationOrigin:MTLOriginMake(static_cast<NSUInteger>(x0),static_cast<NSUInteger>(y0),0)];
        encoder_scope.end();keep(source);keep(target);};
    const auto copy_window_samples=[&](Surface source,const Surface& target,bool write_depth,bool write_stencil){
        auto rect=clipped(target);if(!rect)return;
        const auto [sw,sh]=level_size(source);
        const auto ox=sx0-dx0,oy=sy0-dy0;
        auto& [x0,y0,x1,y1]=*rect;
        x0=std::max(x0,-ox);y0=std::max(y0,-oy);
        x1=std::min(x1,sw-ox);y1=std::min(y1,sh-oy);
        if(x1<=x0 || y1<=y0)return;
        const bool write_color=!write_depth && !write_stencil;
        const auto format=target.texture.pixelFormat;
        NSString* fragment=write_color?@"blit_color_ms":write_depth && write_stencil?@"blit_depth_stencil_ms":
            write_depth?@"blit_depth_ms":@"blit_stencil_ms";
        auto state=pipeline(fragment,write_color?format:MTLPixelFormatInvalid,
            write_depth?format:MTLPixelFormatInvalid,write_stencil?format:MTLPixelFormatInvalid,target.texture.sampleCount);
        auto ds=[MTLDepthStencilDescriptor new];
        ds.depthCompareFunction=MTLCompareFunctionAlways;ds.depthWriteEnabled=write_depth;
        if(write_stencil){
            auto face=make_metal_stencil(MTLCompareFunctionAlways,MTLStencilOperationKeep,MTLStencilOperationKeep,MTLStencilOperationReplace,0xff,0xff);
            ds.frontFaceStencil=ds.backFaceStencil=face;
        }
        const auto render=[&](const Surface& src,const Surface& dst,const std::array<float,12>& p,MTLScissorRect clip,bool preserve){
            auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
            const auto attach=[&](MTLRenderPassAttachmentDescriptor* plane){
                plane.texture=dst.texture;plane.level=dst.level;
                plane.loadAction=preserve?MTLLoadActionLoad:MTLLoadActionDontCare;
                plane.storeAction=MTLStoreActionStore;
                gl_window_resolve_attachment(plane);
            };
            if(write_color)attach(pass.colorAttachments[0]);
            if(write_depth)attach(pass.depthAttachment);
            if(write_stencil)attach(pass.stencilAttachment);
            id<MTLTexture> stencil_view=nil;
            if(write_stencil){
                stencil_view=format==MTLPixelFormatDepth32Float_Stencil8?
                    [src.texture newTextureViewWithPixelFormat:MTLPixelFormatX32_Stencil8]:src.texture;
                if(!stencil_view)throw std::bad_alloc{};
            }
            const auto [w,h]=level_size(dst);
            begin_commands(true,"blit");
            auto encoder=[commands_ renderCommandEncoderWithDescriptor:pass];MetalEncoderScope scope{encoder};
            [encoder setRenderPipelineState:state];[encoder setDepthStencilState:cached_depth_state(ds)];
            [encoder setViewport:MTLViewport{0,0,static_cast<double>(w),static_cast<double>(h),0,1}];[encoder setScissorRect:clip];
            if(write_color || write_depth)[encoder setFragmentTexture:src.texture atIndex:0];
            if(write_stencil)[encoder setFragmentTexture:stencil_view atIndex:1];
            [encoder setFragmentBytes:p.data() length:sizeof(p) atIndex:0];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            scope.end();keep(src);keep(dst);
        };
        if(source.texture==target.texture){
            // 同一附件的非重疊矩形可複製。先在 GPU 建立逐樣本快照，避免同時綁定成讀取與繪製目標。
            auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:static_cast<NSUInteger>(sw)
                height:static_cast<NSUInteger>(sh) mipmapped:NO];
            desc.textureType=MTLTextureType2DMultisample;desc.sampleCount=source.texture.sampleCount;
            desc.storageMode=MTLStorageModePrivate;
            desc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead|MTLTextureUsagePixelFormatView;
            auto lease=reserve_gpu_memory(std::uint64_t{desc.width}*desc.height*desc.sampleCount*(write_color?4U:8U));
            auto texture=[device_ newTextureWithDescriptor:desc];if(!texture)throw std::bad_alloc{};
            Surface snapshot{texture,0,std::move(lease),source.window};
            const std::array<float,12> identity{0,0,1,1,0,0,0,0,static_cast<float>(sw),static_cast<float>(sh),0,0};
            const std::array<std::int64_t,4> source_rect{x0+ox,y0+oy,x1+ox,y1+oy};
            render(source,snapshot,identity,scissor(source,source_rect),false);
            source=std::move(snapshot);
        }
        render(source,target,params(source,target),scissor(target,*rect),true);
    };
    if(color){
        auto source=*source_color;
        const bool both_multisample=source.texture.sampleCount>1 && std::all_of(target_colors.begin(),target_colors.end(),[](const Surface& t){return t.texture.sampleCount>1;});
        if(both_multisample){
            for(const auto& target:target_colors){
                if(source.window || target.window)copy_window_samples(source,target,false,false);
                else copy_samples(source,target);
            }
        }
        else{
            std::vector<const Surface*> targets;for(const auto& t:target_colors)targets.push_back(&t);
            if(source.texture.sampleCount>1 || source.texture.textureType==MTLTextureType3D || !(source.texture.usage&MTLTextureUsageShaderRead) || std::any_of(targets.begin(),targets.end(),[&](const Surface* t){return t->texture==source.texture;}))readable(source,true,false,false);
            auto sampler_desc=[MTLSamplerDescriptor new];sampler_desc.minFilter=sampler_desc.magFilter=filter==0x2601?MTLSamplerMinMagFilterLinear:MTLSamplerMinMagFilterNearest;sampler_desc.mipFilter=MTLSamplerMipFilterNearest;
            sampler_desc.sAddressMode=sampler_desc.tAddressMode=MTLSamplerAddressModeClampToEdge;auto sampler=cached_sampler(sampler_desc);graphics_pending_.push_back(sampler);
            for(const auto& target:target_colors){const auto r=clipped(target);if(!r)continue;const auto p=params(source,target);const auto [w,h]=level_size(target);
                auto pass=[MTLRenderPassDescriptor renderPassDescriptor];auto c=pass.colorAttachments[0];c.texture=target.texture;c.level=target.level;c.depthPlane=target.depth_plane;c.loadAction=MTLLoadActionLoad;c.storeAction=MTLStoreActionStore;
                gl_window_resolve_attachment(c);
                auto state=pipeline(@"blit_color",target.texture.pixelFormat,MTLPixelFormatInvalid,MTLPixelFormatInvalid,target.texture.sampleCount);
                begin_commands(true,"blit");auto encoder=[commands_ renderCommandEncoderWithDescriptor:pass];MetalEncoderScope encoder_scope{encoder};
                [encoder setRenderPipelineState:state];[encoder setViewport:MTLViewport{0,0,static_cast<double>(w),static_cast<double>(h),0,1}];[encoder setScissorRect:scissor(target,*r)];
                [encoder setFragmentTexture:source.texture atIndex:0];[encoder setFragmentSamplerState:sampler->sampler atIndex:0];[encoder setFragmentBytes:p.data() length:sizeof(p) atIndex:0];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];encoder_scope.end();keep(target);}
            keep(source);
        }
    }
    if(depth || stencil){
        // 深度與模板：同一張深度模板貼圖時一次畫完；多重取樣雙方逐樣本複製。
        auto target=depth?*target_depth:*target_stencil;auto source=depth?*source_depth:*source_stencil;
        const bool combined=depth && stencil && target_depth->texture==target_stencil->texture && source_depth->texture==source_stencil->texture;
        const auto run=[&](bool write_depth,bool write_stencil,Surface src,const Surface& dst){
            if(src.texture.sampleCount>1 && dst.texture.sampleCount>1){
                if(src.window || dst.window)copy_window_samples(src,dst,write_depth,write_stencil);
                else copy_samples(src,dst);
                return;
            }
            const auto r=clipped(dst);if(!r)return;
            if(src.texture.sampleCount>1 || !(src.texture.usage&MTLTextureUsageShaderRead) || !(src.texture.usage&MTLTextureUsagePixelFormatView) || same(src,{&dst}))readable(src,false,write_depth,write_stencil);
            const auto p=params(src,dst);const auto [w,h]=level_size(dst);
            auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
            if(write_depth){auto d=pass.depthAttachment;d.texture=dst.texture;d.level=dst.level;d.loadAction=MTLLoadActionLoad;d.storeAction=MTLStoreActionStore;gl_window_resolve_attachment(d);}
            if(write_stencil){auto t=pass.stencilAttachment;t.texture=dst.texture;t.level=dst.level;t.loadAction=MTLLoadActionLoad;t.storeAction=MTLStoreActionStore;gl_window_resolve_attachment(t);}
            auto state=pipeline(write_depth && write_stencil?@"blit_depth_stencil":write_depth?@"blit_depth":@"blit_stencil",MTLPixelFormatInvalid,write_depth?dst.texture.pixelFormat:MTLPixelFormatInvalid,write_stencil?dst.texture.pixelFormat:MTLPixelFormatInvalid,dst.texture.sampleCount);
            auto ds=[MTLDepthStencilDescriptor new];ds.depthCompareFunction=MTLCompareFunctionAlways;ds.depthWriteEnabled=write_depth;
            if(write_stencil){auto stencil_state=make_metal_stencil(MTLCompareFunctionAlways,MTLStencilOperationKeep,MTLStencilOperationKeep,MTLStencilOperationReplace,0xff,0xff);ds.frontFaceStencil=stencil_state;ds.backFaceStencil=stencil_state;}
            id<MTLTexture> stencil_view=nil;if(write_stencil){stencil_view=src.texture.pixelFormat==MTLPixelFormatDepth32Float_Stencil8?[src.texture newTextureViewWithPixelFormat:MTLPixelFormatX32_Stencil8]:src.texture;if(!stencil_view)throw std::bad_alloc{};}
            begin_commands(true,"blit");auto encoder=[commands_ renderCommandEncoderWithDescriptor:pass];MetalEncoderScope encoder_scope{encoder};
            [encoder setRenderPipelineState:state];[encoder setDepthStencilState:cached_depth_state(ds)];[encoder setViewport:MTLViewport{0,0,static_cast<double>(w),static_cast<double>(h),0,1}];[encoder setScissorRect:scissor(dst,*r)];
            if(write_depth)[encoder setFragmentTexture:src.texture atIndex:0];if(write_stencil)[encoder setFragmentTexture:stencil_view atIndex:1];[encoder setFragmentBytes:p.data() length:sizeof(p) atIndex:0];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];encoder_scope.end();keep(src);keep(dst);};
        if(combined || !(depth && stencil))run(depth,stencil && (combined || !depth),source,target);
        else{run(true,false,*source_depth,*target_depth);run(false,true,*source_stencil,*target_stencil);}
    }
}}
