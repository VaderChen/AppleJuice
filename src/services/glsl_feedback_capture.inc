struct GlFeedbackSemantic {
    std::string name;
    std::vector<std::string> members;
    unsigned type{};
    std::vector<unsigned> member_types;
};

std::map<unsigned,GlFeedbackSemantic> gl_feedback_semantics(GlRasterCompiler& compiler,
                                                            const spirv_cross::ShaderResources& resources){
    std::map<unsigned,GlFeedbackSemantic> result;
    for(const auto& output:resources.stage_outputs){
        auto& semantic=result[output.id];
        const auto& type=compiler.get_type(output.base_type_id);
        const bool block=compiler.has_decoration(type.self,spv::DecorationBlock);
        semantic.name=block?compiler.get_name(type.self):compiler.get_name(output.id);
        semantic.type=output.type_id;
        for(unsigned i=0;i<type.member_types.size();++i)
            semantic.members.push_back(std::string(compiler.get_member_name(type.self,i)));
        semantic.member_types.assign(type.member_types.begin(),type.member_types.end());
    }
    return result;
}

struct GlFeedbackField {
    std::string expression;
    const spirv_cross::SPIRType* type{};
    std::vector<std::string> flattened;
};

void gl_feedback_flatten_type(GlRasterCompiler& compiler,std::map<std::string,GlFeedbackField,std::less<>>& fields,
                              const std::string& name,const std::string& expression,const spirv_cross::SPIRType& type){
    if(type.basetype!=spirv_cross::SPIRType::Struct){fields.try_emplace(name,GlFeedbackField{expression,&type,{}});return;}
    if(!type.array.empty())return;
    for(unsigned i=0;i<type.member_types.size();++i){
        const auto member=compiler.get_member_name(type.self,i);
        gl_feedback_flatten_type(compiler,fields,name+"."+member,expression+"."+member,compiler.get_type(type.member_types[i]));
    }
}

std::map<std::string,GlFeedbackField,std::less<>> gl_feedback_capture_fields(GlRasterCompiler& compiler,
    const spirv_cross::SPIRType& stage,std::map<unsigned,GlFeedbackSemantic> semantics){
    std::map<std::string,GlFeedbackField,std::less<>> fields;
    for(unsigned i=0;i<stage.member_types.size();++i){
        const auto member_name=compiler.get_member_name(stage.self,i);
        const auto& type=compiler.get_type(stage.member_types[i]);
        const auto [original,member]=compiler.feedback_member_origin(stage.self,i);
        if(compiler.has_member_decoration(stage.self,i,spv::DecorationBuiltIn)){
            fields.try_emplace(member_name,GlFeedbackField{"value."+member_name,&type,{}});
        }else if(const auto found=semantics.find(original);found!=semantics.end()){
            const auto& origin=found->second;
            auto semantic=origin.name;
            auto original_type=origin.type;
            if(member<origin.members.size()){
                semantic+="."+origin.members[member];
                original_type=origin.member_types[member];
            }
            const auto& logical=compiler.get_type(original_type);
            if(logical.basetype!=spirv_cross::SPIRType::Struct &&
               (type.columns!=logical.columns || !std::ranges::equal(type.array,logical.array))){
                // 光柵階段依位置拆開矩陣和陣列。按原始欄位順序攤平成向量供客體緩衝使用。
                auto& field=fields.try_emplace(semantic,GlFeedbackField{{},&logical,{}}).first->second;
                field.flattened.push_back("value."+member_name);
            }else gl_feedback_flatten_type(compiler,fields,semantic,"value."+member_name,type);
        }
    }
    return fields;
}

void gl_feedback_local_interfaces(std::string& msl,const GlRasterCompiler& compiler,
                                  const spirv_cross::ShaderResources& resources){
    for(const auto& output:resources.stage_outputs){
        const auto& type=compiler.get_type(output.base_type_id);
        if(!compiler.has_decoration(type.self,spv::DecorationBlock) || compiler.get_name(output.id).empty())continue;
        bool builtin=false;
        for(unsigned i=0;i<type.member_types.size();++i)
            builtin|=compiler.has_member_decoration(type.self,i,spv::DecorationBuiltIn);
        if(builtin)continue;
        // SPIRV-Cross 的擷取模式將介面區塊展開到裝置輸出，原區塊暫存在執行緒區域。
        // 傳給使用者函式的區塊參考必須沿用暫存物件的位址空間。
        const auto spelling="device "+compiler.get_name(type.self)+"&";
        for(std::size_t at=0;(at=msl.find(spelling,at))!=std::string::npos;at+=spelling.size())
            msl.replace(at,6,"thread");
    }
}

// Native MSL 結構只在 GPU 內讀取。輸出到客體緩衝區時依 GL 所要求的緊密步幅逐分量寫入。
void gl_feedback_pack_varying(std::ostream& text,const GlslFeedbackVarying& varying,unsigned stride,
    const std::map<std::string,GlFeedbackField,std::less<>>& fields,std::string_view buffer="destination"){
    auto field=fields.find(varying.name);
    unsigned first=0;
    if(field==fields.end() && varying.name.ends_with(']')){
        const auto open=varying.name.rfind('[');
        if(open!=std::string::npos){
            const auto* end=varying.name.data()+varying.name.size()-1;
            const auto [ptr,status]=std::from_chars(varying.name.data()+open+1,end,first);
            if(status==std::errc{} && ptr==end)field=fields.find(std::string_view(varying.name).substr(0,open));
            // 明確 xfb 配置的陣列反射名稱含有 [0]，範圍由 count 決定。
        }
    }
    if(field==fields.end())throw std::invalid_argument("Metal 擷取缺少輸出 "+varying.name);
    const auto& type=*field->second.type;
    using Type=spirv_cross::SPIRType;
    const bool wide=type.width==64 && (type.basetype==Type::Int64 || type.basetype==Type::UInt64);
    const bool single=type.width==32 && (type.basetype==Type::Float || type.basetype==Type::Int || type.basetype==Type::UInt);
    if(!wide && !single)throw std::invalid_argument("Metal 擷取輸出型別未支援："+varying.name);
    const auto elements=array_count(type);
    if(first>=elements || varying.count>elements-first || (varying.offset%4) || varying.offset>=stride ||
       std::uint64_t{varying.count}*type.columns*type.vecsize*(type.width/8)>stride-varying.offset ||
       (!field->second.flattened.empty() && field->second.flattened.size()!=std::uint64_t{elements}*type.columns))
        throw std::invalid_argument("Metal 擷取輸出範圍和 OpenGL 配置不符："+varying.name);
    auto destination=varying.offset/4;
    for(unsigned element=first;element<first+varying.count;++element){
        auto expression=field->second.expression;
        unsigned remaining=elements,index=element;
        for(auto dimension=type.array.size();dimension>0;--dimension){
            remaining/=type.array[dimension-1];
            expression+="["+std::to_string(index/remaining)+"]";
            index%=remaining;
        }
        for(unsigned column=0;column<type.columns;++column){
            const auto vector=!field->second.flattened.empty()?field->second.flattened[element*type.columns+column]:
                type.columns==1?expression:expression+"["+std::to_string(column)+"]";
            for(unsigned lane=0;lane<type.vecsize;++lane){
                const auto scalar=type.vecsize==1?vector:vector+"["+std::to_string(lane)+"]";
                if(wide){
                    // 雙精度已保存在等寬整數中。分成兩個字寫入，保留位元與客體的緊密排列。
                    text<<"    {\n        const uint2 words = as_type<uint2>("<<scalar<<");\n"
                        <<"        "<<buffer<<"[base + "<<destination++<<"u] = words.x;\n"
                        <<"        "<<buffer<<"[base + "<<destination++<<"u] = words.y;\n    }\n";
                }else text<<"    "<<buffer<<"[base + "<<destination++<<"u] = as_type<uint>("<<scalar<<");\n";
            }
        }
    }
}

std::string_view glsl_feedback_builtin_name(std::string_view name){
    constexpr std::string_view block="gl_PerVertex.";
    if(name.starts_with(block))name.remove_prefix(block.size());
    return name;
}

void glsl_tess_feedback_raw_outputs(const GlslTransformFeedbackLayout& layout,unsigned clip_count,
                                    std::string& declarations,std::string& assignments){
    // 擷取內建值時保留進入深度、點大小與裁切轉換之前的資料。
    for(const auto& [builtin,type]:std::array{
        std::pair{"gl_Position","vec4"},std::pair{"gl_PointSize","float"},std::pair{"gl_ClipDistance","float"}}){
        const std::string_view name=builtin;
        const bool clip=name=="gl_ClipDistance";
        if(!std::ranges::any_of(layout.varyings,[&](const auto& varying){
            const auto match=glsl_feedback_builtin_name(varying.name);
            return match==name || (clip && match.starts_with("gl_ClipDistance["));
        }))continue;
        const auto raw=layout.tessellation_raw_prefix+std::string(name.substr(3));
        declarations+=std::string("out ")+type+" "+raw;
        if(clip){
            if(!clip_count)throw std::invalid_argument("Metal 細分擷取缺少裁切距離宣告");
            declarations+="["+std::to_string(clip_count)+"]";
            for(unsigned i=0;i<clip_count;++i){
                const auto element="["+std::to_string(i)+"]";
                assignments+=raw+element+"="+builtin+element+";";
            }
        }else assignments+=raw+"="+builtin+";";
        declarations+=";\n";
    }
}

void glsl_tess_feedback_capture(std::string& msl,std::string_view entry,GlRasterCompiler& compiler,
    const spirv_cross::ShaderResources& resources,std::map<unsigned,GlFeedbackSemantic> semantics,
    GlslTransformFeedbackLayout& layout){
    const auto* output=compiler.feedback_output_type();
    if(!output)throw std::invalid_argument("Metal 細分擷取缺少求值輸出");
    auto fields=gl_feedback_capture_fields(compiler,*output,std::move(semantics));
    for(const std::string_view builtin:{"gl_Position","gl_PointSize","gl_ClipDistance"}){
        const auto raw=fields.find(layout.tessellation_raw_prefix+std::string(builtin.substr(3)));
        if(raw!=fields.end())fields.insert_or_assign(std::string(builtin),raw->second);
    }
    const auto variable=compiler.feedback_output_name();
    const auto declaration=msl.find(std::string(entry)+"(");
    const auto parameters_end=msl.find(")\n{",declaration);
    const auto return_at=msl.rfind("    return "+variable+";\n");
    if(declaration==msl.npos || parameters_end==msl.npos || return_at==msl.npos || return_at<=parameters_end)
        throw std::invalid_argument("Metal 細分擷取缺少求值入口的回傳值");

    const auto prefix=layout.tessellation_raw_prefix;
    const auto params=prefix+"params";
    const auto type=compiler.get_name(output->self);
    const auto replay=prefix+"replay";
    const auto replay_slot=std::to_string(gl_feedback_capture_argument);
    const auto vertex=msl.rfind("vertex "+type+" ",declaration);
    const auto index=msl.find("[[vertex_id]]",declaration);
    if(vertex==msl.npos || index>=parameters_end)
        throw std::invalid_argument("Metal 細分擷取缺少展開求值入口");
    std::string arguments=", constant uint* "+params+" [[buffer("+std::to_string(gl_tess_feedback_parameters)+")]], device "+
        type+"* "+replay+" [[buffer("+replay_slot+")]]";
    std::ostringstream writes;
    writes<<"    if (x64arm_gl_tess_vertex < "<<params<<"[0]) {\n"
          <<"    const thread auto& value = "<<variable<<";\n";
    for(unsigned binding=0;binding<layout.strides.size();++binding){
        const auto active=[binding](const auto& varying){return varying.type && varying.binding==binding;};
        if(!std::ranges::any_of(layout.varyings,active))continue;
        layout.tessellation_bindings|=1U<<binding;
        const auto destination=prefix+"buffer"+std::to_string(binding);
        arguments+=", device uint* "+destination+" [[buffer("+std::to_string(gl_tess_feedback_buffer+binding)+")]]";
        const auto stride=layout.strides[binding];
        writes<<"    {\n    const uint base = "<<params<<"["<<binding+1<<"] + x64arm_gl_tess_vertex * "<<stride/4<<"u;\n";
        for(auto varying:layout.varyings)if(active(varying)){
            varying.name=std::string(glsl_feedback_builtin_name(varying.name));
            gl_feedback_pack_varying(writes,varying,stride,fields,destination);
        }
        writes<<"    }\n";
    }
    writes<<"    }\n";
    writes<<"    "<<replay<<"[x64arm_gl_tess_vertex] = "<<variable<<";\n";
    msl.replace(return_at,std::string("    return "+variable+";\n").size(),writes.str());
    msl.insert(parameters_end,arguments);
    msl.replace(index,sizeof("[[vertex_id]]")-1,"[[thread_position_in_grid]]");
    msl.replace(vertex,declaration+entry.size()-vertex,"kernel void "+prefix+"evaluate");
    msl+="\nvertex "+type+" "+std::string(entry)+"(uint index [[vertex_id]], const device "+type+"* "+replay+
        " [[buffer("+replay_slot+")]]) { return "+replay+"[index]; }\n";

    // 求值搬到 compute 後，恢復 SPIRV-Cross 為光柵頂點入口加上的唯讀限制。
    std::set<std::string> writable_types;
    for(const auto& block:resources.storage_buffers){
        if(compiler.get_buffer_block_flags(block.id).get(spv::DecorationNonWritable))continue;
        const auto name=compiler.get_name(block.base_type_id);
        if(!name.empty())writable_types.insert(name);
    }
    if(!writable_types.empty()){
        writable_types.insert("atomic_int");
        writable_types.insert("atomic_uint");
        for(const auto& name:writable_types){
            const std::regex qualifier("\\bconst device (?="+name+"\\b)");
            msl=std::regex_replace(msl,qualifier,"device ");
        }
    }
}

unsigned gl_feedback_capture_locations(const GlRasterCompiler& compiler,const spirv_cross::SPIRType& type){
    if(type.basetype!=spirv_cross::SPIRType::Struct)
        return array_count(type)*type.columns*(type.width==64 && type.vecsize>2?2U:1U);
    unsigned count=0;
    for(const auto member:type.member_types)count+=gl_feedback_capture_locations(compiler,compiler.get_type(member));
    return array_count(type)*count;
}

void gl_feedback_capture_split_outputs(GlRasterCompiler& compiler,const spirv_cross::ShaderResources& resources){
    // 擷取緩衝與光柵輸出各自有布局。暫存緩衝分開每個變數，保留原型別與名稱供後續封裝。
    unsigned location=0;
    for(const auto& output:resources.stage_outputs){
        if(compiler.has_decoration(output.id,spv::DecorationBuiltIn))continue;
        const auto& type=compiler.get_type(output.type_id);
        const auto& base=compiler.get_type(output.base_type_id);
        if(!base.member_types.empty()){
            unsigned offset=0;
            bool user=false;
            for(unsigned member=0;member<base.member_types.size();++member){
                if(compiler.has_member_decoration(base.self,member,spv::DecorationBuiltIn))continue;
                user=true;
                compiler.set_member_decoration(base.self,member,spv::DecorationLocation,location+offset);
                compiler.unset_member_decoration(base.self,member,spv::DecorationComponent);
                offset+=gl_feedback_capture_locations(compiler,compiler.get_type(base.member_types[member]));
            }
            if(!user)continue;
        }
        compiler.set_decoration(output.id,spv::DecorationLocation,location);
        compiler.unset_decoration(output.id,spv::DecorationComponent);
        location+=gl_feedback_capture_locations(compiler,type);
    }
}

void glsl_feedback_capture(const std::vector<unsigned>& words,GlRasterCompiler& raster,const GlslStage& vertex,
    spirv_cross::CompilerMSL::Options options,const spirv_cross::ShaderResources& resources,
    std::string_view default_block,GlslTransformFeedbackLayout& layout){
    if(std::ranges::none_of(layout.varyings,[](const auto& item){return item.type!=0;}))return;
    std::array<bool,31> occupied{};
    occupied[0]=true;
    occupied[gl_feedback_capture_argument]=true;
    occupied[gl_storage_length_argument]=vertex.storage_lengths;
    for(const auto& buffer:vertex.storage_blocks)std::fill_n(occupied.begin()+buffer.argument,buffer.count,true);
    for(const auto& buffer:vertex.atomic_counter_buffers)occupied[buffer.argument]=true;
    for(const auto& attribute:vertex.attributes){
        if(attribute.location>=16 || attribute.columns!=1)throw std::invalid_argument("Metal 擷取不支援該頂點輸入配置");
        occupied[15+attribute.location]=true;
    }
    const auto spare=std::ranges::find(occupied,false);
    if(spare==occupied.end())throw std::invalid_argument("Metal 擷取缺少索引緩衝槽位");
    const auto index_slot=static_cast<unsigned>(spare-occupied.begin());
    options.capture_output_to_buffer=true;
    options.vertex_for_tessellation=true;
    options.vertex_index_type=spirv_cross::CompilerMSL::Options::IndexType::UInt32;
    options.shader_output_buffer_index=gl_feedback_capture_argument;
    options.shader_index_buffer_index=index_slot;
    GlRasterCompiler capture(words);
    const auto capture_resources=capture.get_shader_resources();
    auto semantics=gl_feedback_semantics(capture,capture_resources);
    gl_feedback_capture_split_outputs(capture,capture_resources);
    capture.set_msl_options(options);
    assign_argument_resources(capture,capture_resources,default_block);
    assign_storage_resources(capture,capture_resources);
    assign_image_resources(capture,capture_resources);
    auto msl=capture.compile();
    gl_feedback_local_interfaces(msl,capture,capture_resources);
    const auto check_bindings=[&](const auto& group,bool sampler){
        for(const auto& item:group){
            if(raster.get_automatic_msl_resource_binding(item.id)!=capture.get_automatic_msl_resource_binding(item.id) ||
               (sampler && raster.get_automatic_msl_resource_binding_secondary(item.id)!=capture.get_automatic_msl_resource_binding_secondary(item.id)))
                throw std::invalid_argument("Metal 擷取與繪製著色器的資源配置不一致");
        }
    };
    check_bindings(resources.uniform_buffers,false);
    check_bindings(resources.storage_buffers,false);
    check_bindings(resources.sampled_images,true);
    check_bindings(resources.storage_images,false);
    if(capture.needs_buffer_size_buffer()!=vertex.storage_lengths || capture.device_buffer_fence!=vertex.device_buffer_fence)
        throw std::invalid_argument("Metal 擷取與繪製著色器的緩衝區條件不一致");
    const auto* output=capture.feedback_output_type();
    if(!output)throw std::invalid_argument("Metal 擷取沒有頂點輸出");
    const auto fields=gl_feedback_capture_fields(capture,*output,std::move(semantics));
    auto prefix=std::string("x64arm_gl_feedback_pack_");
    while(msl.find(prefix)!=std::string::npos)prefix+="x";
    std::ostringstream code;
    std::array<std::string,gl_feedback_buffer_count> entries;
    for(unsigned binding=0;binding<entries.size();++binding){
        const auto active=[binding](const auto& varying){return varying.type && varying.binding==binding;};
        if(std::ranges::none_of(layout.varyings,active))continue;
        auto& entry=entries[binding];
        entry=prefix+std::to_string(binding);
        const auto stride=layout.strides[binding];
        code<<"\nkernel void "<<entry<<"(const device "<<capture.get_name(output->self)<<"* vertices [[buffer(0)]],\n"
            "    device uint* destination [[buffer(1)]], const device uint* gather [[buffer(2)]],\n"
            "    constant uint4& params [[buffer(3)]], uint record_index [[thread_position_in_grid]])\n{\n"
            "    if (record_index >= params.z) return;\n"
            "    const uint source = (record_index / params.y) * params.x + gather[record_index % params.y];\n"
            "    const device auto& value = vertices[source];\n"
            "    const uint base = params.w + record_index * "<<stride/4<<"u;\n";
        for(const auto& varying:layout.varyings)if(active(varying))gl_feedback_pack_varying(code,varying,stride,fields);
        code<<"}\n";
    }
    layout.capture_msl=std::move(msl)+code.str();
    layout.capture_entry=capture.get_cleansed_entry_point_name("main",spv::ExecutionModelVertex);
    layout.pack_entries=std::move(entries);
    layout.index_argument=index_slot;
}
