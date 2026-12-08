// 客體交由既有 GLSL／Metal 編譯器處理之前，先限制模組大小、ID 表及指令邊界。
bool validate_gl_spirv_module(std::span<const std::uint32_t> words)noexcept{
    constexpr std::uint32_t max_ids=1U<<20;
    if(words.size()<5 || words[0]!=spv::MagicNumber || words[1]!=0x00010000 ||
       words[3]<2 || words[3]>max_ids || words[4])return false;
    bool memory_model=false,entry=false;
    for(std::size_t at=5;at<words.size();){
        const auto count=words[at]>>16;
        if(!count || count>words.size()-at)return false;
        switch(words[at]&0xffffU){
        case spv::OpMemoryModel:
            if(count!=3 || memory_model || words[at+1]!=spv::AddressingModelLogical ||
               words[at+2]!=spv::MemoryModelGLSL450)return false;
            memory_model=true;
            break;
        case spv::OpEntryPoint:
            if(count<4 || !words[at+2] || words[at+2]>=words[3])return false;
            if(!std::memchr(words.data()+at+3,0,(count-3)*sizeof(words[0])))return false;
            entry=true;
            break;
        default:break;
        }
        at+=count;
    }
    return memory_model && entry;
}

namespace {
class GlSpirvCompiler final: public spirv_cross::CompilerGLSL {
public:
    using CompilerGLSL::CompilerGLSL;

    void normalize_feedback(std::span<const spirv_cross::VariableID> interface){
        if(!get_execution_mode_bitset().get(spv::ExecutionModeXfb))return;
        if(get_execution_model()!=spv::ExecutionModelVertex && get_execution_model()!=spv::ExecutionModelTessellationEvaluation)
            throw std::invalid_argument("SPIR-V Xfb 需要頂點或細分求值入口");

        struct Field {unsigned offset,size,alignment;};
        struct Buffer {unsigned stride{};std::vector<Field> fields;};
        std::array<Buffer,gl_feedback_buffer_count> buffers;
        std::vector<std::pair<spirv_cross::VariableID,unsigned>> captured;
        constexpr unsigned capacity=gl_feedback_buffer_components*sizeof(std::uint32_t);
        const auto set_stride=[&](Buffer& buffer,unsigned stride){
            if(!stride || stride%4 || stride>capacity || (buffer.stride && buffer.stride!=stride))
                throw std::invalid_argument("SPIR-V Xfb 的緩衝步距無效或彼此不一致");
            buffer.stride=stride;
        };
        const auto add_field=[&](Buffer& buffer, const spirv_cross::SPIRType& type,unsigned offset){
            using Type=spirv_cross::SPIRType;
            const auto scalar=type.basetype;
            const bool numeric=scalar==Type::Float || scalar==Type::Double || scalar==Type::Int ||
                scalar==Type::UInt || scalar==Type::Int64 || scalar==Type::UInt64;
            if(!numeric || (type.width!=32 && type.width!=64) || !type.vecsize || type.vecsize>4 || !type.columns || type.columns>4)
                throw std::invalid_argument("SPIR-V Xfb 的欄位必須是數值純量、向量、矩陣或其陣列");
            const auto alignment=type.width/8;
            auto size=alignment*type.vecsize*type.columns;
            for(unsigned dimension=0;dimension<type.array.size();++dimension){
                const auto array_value=type.array[dimension];
                const auto length=type.array_size_literal[dimension]?array_value:evaluate_constant_u32(array_value);
                if(!length || length>capacity/size)throw std::invalid_argument("SPIR-V Xfb 的陣列超出緩衝上限");
                size*=length;
            }
            if(offset%alignment || offset>capacity || size>capacity-offset)
                throw std::invalid_argument("SPIR-V Xfb 的欄位位移或大小超出限制");
            buffer.fields.push_back({offset,size,alignment});
        };
        for(const auto variable:interface){
            if(get_storage_class(variable)!=spv::StorageClassOutput)continue;
            const auto& type=get_type_from_variable(variable);
            const bool structure=type.basetype==spirv_cross::SPIRType::Struct;
            const bool has_offset=has_decoration(variable,spv::DecorationOffset);
            bool has_member_offset=false;
            for(unsigned member=0;member<type.member_types.size();++member)
                has_member_offset|=has_member_decoration(type.self,member,spv::DecorationOffset);
            if(!has_offset && !has_member_offset)continue;
            if((structure && has_offset) || !has_decoration(variable,spv::DecorationXfbBuffer))
                throw std::invalid_argument("SPIR-V Xfb 輸出缺少緩衝繫結或結構成員位移");
            const auto binding=get_decoration(variable,spv::DecorationXfbBuffer);
            if(binding>=buffers.size())throw std::invalid_argument("SPIR-V Xfb 繫結超出限制");
            auto& buffer=buffers[binding];
            if(has_decoration(variable,spv::DecorationXfbStride))
                set_stride(buffer,get_decoration(variable,spv::DecorationXfbStride));
            if(structure){
                for(unsigned member=0;member<type.member_types.size();++member){
                    if(!has_member_decoration(type.self,member,spv::DecorationOffset))continue;
                    if(has_member_decoration(type.self,member,spv::DecorationXfbBuffer) &&
                       get_member_decoration(type.self,member,spv::DecorationXfbBuffer)!=binding)
                        throw std::invalid_argument("SPIR-V Xfb 區塊成員的緩衝繫結不一致");
                    if(has_member_decoration(type.self,member,spv::DecorationXfbStride))
                        set_stride(buffer,get_member_decoration(type.self,member,spv::DecorationXfbStride));
                    add_field(buffer,get_type(type.member_types[member]),get_member_decoration(type.self,member,spv::DecorationOffset));
                }
            }else add_field(buffer,type,get_decoration(variable,spv::DecorationOffset));
            captured.emplace_back(variable,binding);
        }
        for(auto& buffer:buffers){
            if(buffer.fields.empty())continue;
            const auto alignment=std::ranges::max(buffer.fields,{},&Field::alignment).alignment;
            if(!buffer.stride || buffer.stride%alignment)
                throw std::invalid_argument("SPIR-V Xfb 緩衝缺少有效步距或未對齊");
            std::ranges::sort(buffer.fields,{},&Field::offset);
            unsigned previous_end=0;
            for(const auto& field:buffer.fields){
                if(field.offset%alignment || field.offset<previous_end || field.offset+field.size>buffer.stride)
                    throw std::invalid_argument("SPIR-V Xfb 欄位重疊、未對齊或超出步距");
                previous_end=field.offset+field.size;
            }
        }
        // SPIR-V 每個繫結只需要一份步距。GLSL 中介表示的每個擷取變數需要完整的裝飾。
        for(const auto& [variable,binding]:captured)set_decoration(variable,spv::DecorationXfbStride,buffers[binding].stride);
    }
};

std::string gl_spirv_without_feedback(std::string source){
    if(source.find("xfb_")==source.npos)return source;
    // 裝飾可能同時出現在多個入口共用的變數。只保留本次入口啟用的擷取布局。
    // 在中介 GLSL 清除 xfb 欄位，避免修改同一個 SPIR-V 型別用於 uniform 或儲存緩衝的 Offset。
    static const std::regex layout(R"(layout\s*\(([^()]*)\))");
    std::string result;
    std::size_t first=0;
    for(std::sregex_iterator it(source.begin(),source.end(),layout),end;it!=end;++it){
        const auto& match=*it;
        const auto start=static_cast<std::size_t>(match.position());
        result.append(source,first,start-first);
        first=start+match.length();
        const auto attributes=match[1].str();
        std::string kept;
        std::string_view remaining(attributes);
        while(!remaining.empty()){
            const auto comma=remaining.find(',');
            auto attribute=remaining.substr(0,comma);
            attribute.remove_prefix(std::min(attribute.find_first_not_of(" \t\r\n"),attribute.size()));
            if(!attribute.starts_with("xfb_")){
                if(!kept.empty())kept+=", ";
                kept+=attribute;
            }
            if(comma==remaining.npos)break;
            remaining.remove_prefix(comma+1);
        }
        if(!kept.empty())result+="layout("+kept+")";
    }
    result.append(source,first);
    return result;
}
}

GlSpirvSpecialization specialize_gl_spirv(std::span<const std::uint32_t> words,
    std::uint32_t stage,std::string_view entry,std::span<const std::uint32_t> indices,
    std::span<const std::uint32_t> values){
    GlSpirvSpecialization result;
    result.source.stage=stage;
    try{
        if(!validate_gl_spirv_module(words) || indices.size()!=values.size()){
            result.error=0x501;
            return result;
        }
        GlSpirvCompiler compiler(words.data(),words.size());
        const auto model=execution_model(stage);
        const auto entries=compiler.get_entry_points_and_stages();
        const auto matches_name=[&](const auto& candidate){return candidate.name==entry;};
        if(!std::ranges::any_of(entries,matches_name)){
            result.error=0x501;
            return result;
        }
        if(!std::ranges::any_of(entries,[&](const auto& candidate){return matches_name(candidate) && candidate.execution_model==model;})){
            result.error=0x502;
            return result;
        }
        compiler.set_entry_point(std::string(entry),model);
        const auto constants=compiler.get_specialization_constants();
        std::map<std::uint32_t,spirv_cross::ConstantID> constant_ids;
        for(const auto& constant:constants)constant_ids.emplace(constant.constant_id,constant.id);
        for(std::size_t i=0;i<indices.size();++i){
            const auto found=constant_ids.find(indices[i]);
            if(found==constant_ids.end()){
                result.error=0x501;
                return result;
            }
            auto& constant=compiler.get_constant(found->second);
            const auto& type=compiler.get_type(constant.constant_type);
            if((type.width!=32 && type.basetype!=spirv_cross::SPIRType::Boolean) ||
               type.vecsize!=1 || type.columns!=1){
                result.log="此 Metal 著色器路徑只支援布林與 32 位元純量的 SPIR-V 特化常數";
                return result;
            }
            constant.m.c[0].r[0].u32=type.basetype==spirv_cross::SPIRType::Boolean?values[i]!=0:values[i];
        }
        if(!compiler.get_declared_extensions().empty()){
            result.log="SPIR-V 模組需要目前未提供的擴充";
            return result;
        }

        const auto& selected=compiler.get_entry_point(std::string(entry),model);
        compiler.normalize_feedback({selected.interface_variables.data(),selected.interface_variables.size()});

        auto options=compiler.get_common_options();
        options.version=450;
        options.es=false;
        options.vulkan_semantics=false;
        options.separate_shader_objects=true;
        compiler.set_common_options(options);
        auto active=compiler.get_active_interface_variables();
        const auto resources=compiler.get_shader_resources(active);
        compiler.set_enabled_interface_variables(std::move(active));

        // SPIR-V 的跨 stage 介面依裝飾位置連結。為 GLSL 中介表示建立一致的名稱。
        const auto apply_locations=[&](const auto& variables,std::string_view prefix){
            for(const auto& variable:variables){
                if(!compiler.has_decoration(variable.id,spv::DecorationLocation))continue;
                const auto location=compiler.get_decoration(variable.id,spv::DecorationLocation);
                const auto component=compiler.get_decoration(variable.id,spv::DecorationComponent);
                const auto index=compiler.get_decoration(variable.id,spv::DecorationIndex);
                const auto name=std::string(prefix)+std::to_string(location)+"_"+std::to_string(component)+"_"+std::to_string(index);
                compiler.set_name(variable.id,name);
                if(compiler.has_decoration(variable.base_type_id,spv::DecorationBlock)){
                    compiler.set_name(variable.base_type_id,name+"_block");
                    const auto& type=compiler.get_type(variable.base_type_id);
                    for(std::uint32_t i=0;i<type.member_types.size();++i)
                        compiler.set_member_name(variable.base_type_id,i,"member_"+std::to_string(i));
                }
            }
        };
        const bool vertex=stage==gl_vertex_shader;
        const auto stage_name=stage==gl_compute_shader?"compute":vertex?"vertex":stage==gl_tess_control_shader?"tess_control":
            stage==gl_tess_evaluation_shader?"tess_evaluation":"fragment";
        apply_locations(resources.stage_inputs,vertex?"x64arm_spv_attribute_":"x64arm_spv_varying_");
        apply_locations(resources.stage_outputs,stage==gl_fragment_shader?"x64arm_spv_output_":"x64arm_spv_varying_");
        std::vector<std::pair<spirv_cross::VariableID,GlSpirvUniform>> uniforms;
        const auto capture_uniforms=[&](const auto& variables,bool sampler){
            for(const auto& variable:variables){
                GlSpirvUniform uniform;
                std::string name;
                if(compiler.has_decoration(variable.id,spv::DecorationLocation)){
                    uniform.location=compiler.get_decoration(variable.id,spv::DecorationLocation);
                    name="x64arm_spv_uniform_"+std::to_string(*uniform.location);
                    // 公開位置由 program 狀態映射。內部的 GLSL 編譯器可重新安排 backing。
                    compiler.unset_decoration(variable.id,spv::DecorationLocation);
                }else{
                    name=std::string("x64arm_spv_")+stage_name+"_uniform_";
                    name+=std::to_string(static_cast<std::uint32_t>(variable.id));
                }
                if(sampler && compiler.has_decoration(variable.id,spv::DecorationBinding)){
                    uniform.texture_unit=compiler.get_decoration(variable.id,spv::DecorationBinding);
                    compiler.unset_decoration(variable.id,spv::DecorationBinding);
                }
                compiler.set_name(variable.id,name);
                uniforms.emplace_back(variable.id,uniform);
            }
        };
        capture_uniforms(resources.gl_plain_uniforms,false);
        capture_uniforms(resources.sampled_images,true);
        capture_uniforms(resources.storage_images,true);
        // 同一個客體 binding 可供不同 stage 的區塊以各自的配置解讀。
        for(const auto& resource:resources.uniform_buffers){
            const auto prefix=std::string("x64arm_spv_")+stage_name+"_block_";
            compiler.set_name(resource.base_type_id,prefix+std::to_string(static_cast<std::uint32_t>(resource.base_type_id)));
            compiler.set_name(resource.id,prefix+std::to_string(static_cast<std::uint32_t>(resource.id))+"_instance");
        }
        const bool feedback=compiler.get_execution_mode_bitset().get(spv::ExecutionModeXfb);
        auto source=compiler.compile();
        if(!feedback)source=gl_spirv_without_feedback(std::move(source));
        result.source={stage,std::move(source),{}};
        for(const auto& [id,uniform]:uniforms)result.uniforms.emplace(compiler.get_name(id),uniform);
        auto validation=validate_glsl(result.source);
        result.compiled=validation.success;
        result.log=std::move(validation.log);
    }catch(const std::bad_alloc&){
        throw;
    }catch(const std::exception& failure){
        result.log=failure.what();
    }
    return result;
}
