unsigned glsl_feedback_scalar_size(const glslang::TType& type){
    const auto base=type.getBasicType();
    return base==glslang::EbtDouble || base==glslang::EbtInt64 || base==glslang::EbtUint64?8U:4U;
}

std::uint64_t glsl_feedback_size(const glslang::TType& type,unsigned count){
    const auto components=type.isMatrix()?type.getMatrixCols()*type.getMatrixRows():type.getVectorSize();
    return std::uint64_t{count}*static_cast<unsigned>(components)*glsl_feedback_scalar_size(type);
}

GlslTransformFeedbackLayout glsl_feedback_layout(const glslang::TIntermediate* vertex,
                                                   const GlslTransformFeedbackRequest& request){
    GlslTransformFeedbackLayout layout;
    layout.mode=request.mode;
    if(gl_transform_feedback_request_error(request))throw std::invalid_argument("無效的 GLSL transform feedback 宣告");
    const bool explicit_layout=vertex && vertex->getXfbMode();
    if(request.names.empty() && !explicit_layout)return layout;
    if(!vertex)throw std::invalid_argument("Transform feedback 需要頂點著色器");

    // 只反射最後的前光柵化階段。即使片段著色器未讀取，連結器仍須保留客體指定的輸出。
    const auto stage=vertex->getStage();
    glslang::TReflection outputs(static_cast<EShReflectionOptions>(EShReflectionUnwrapIOBlocks|
        EShReflectionAllIOVariables|EShReflectionBasicArraySuffix),stage,stage);
    if(!outputs.addStage(stage,*vertex))throw std::invalid_argument("無法反射 transform feedback 的圖元輸出");
    constexpr auto limit=gl_feedback_buffer_components*sizeof(std::uint32_t);
    if(explicit_layout){
        layout.mode=gl_feedback_interleaved;
        for(int index=0;index<outputs.getNumPipeOutputs();++index){
            const auto& output=outputs.getPipeOutput(index);
            if(output.glDefineType<=0 || output.size<=0)continue;
            const auto& qualifier=output.getType()->getQualifier();
            if(!qualifier.hasXfbOffset() || !qualifier.hasXfbBuffer())continue;
            const auto binding=static_cast<unsigned>(qualifier.layoutXfbBuffer);
            if(binding>=gl_feedback_buffer_count)throw std::invalid_argument("Transform feedback 繫結超出限制");
            const auto stride=vertex->getXfbStride(binding);
            const auto alignment=glsl_feedback_scalar_size(*output.getType());
            const auto offset=qualifier.layoutXfbOffset;
            if(stride>limit || stride%alignment || offset%alignment || offset>=stride ||
               glsl_feedback_size(*output.getType(),output.size)>stride-offset)
                throw std::invalid_argument("Transform feedback 的明確位移或步幅超出限制");
            layout.strides[binding]=stride;
            layout.varyings.push_back({output.name,static_cast<unsigned>(output.glDefineType),
                static_cast<unsigned>(output.size),binding,qualifier.layoutXfbOffset});
        }
        return layout;
    }
    std::map<std::string_view,std::vector<std::pair<unsigned,unsigned>>,std::less<>> captured;
    unsigned binding=0;
    for(const auto& name:request.names){
        if(name=="gl_NextBuffer"){
            layout.varyings.push_back({name,0,0,binding,layout.strides[binding]});
            ++binding;
            continue;
        }
        auto& stride=layout.strides[binding];
        if(const auto skip=gl_feedback_skipped_components(name)){
            layout.varyings.push_back({name,0,skip,binding,stride});
            stride+=skip*sizeof(std::uint32_t);
        }else{
            const glslang::TObjectReflection* output=nullptr;
            unsigned first=0,count=0;
            for(int index=0;index<outputs.getNumPipeOutputs();++index){
                const auto& item=outputs.getPipeOutput(index);
                if(item.glDefineType<=0 || item.size<=0)continue;
                const auto& type=*item.getType();
                std::string_view base=item.name;
                if(base.starts_with("gl_PerVertex."))base.remove_prefix(sizeof("gl_PerVertex.")-1);
                if(type.isArray() && base.ends_with("[0]"))base.remove_suffix(3);
                if(name==base){output=&item;first=0;count=static_cast<unsigned>(item.size);break;}
                const std::string_view requested=name;
                if(!type.isArray() || !requested.starts_with(base) || requested.size()<=base.size()+2 ||
                   requested[base.size()]!='[' || requested.back()!=']')continue;
                const auto element=requested.substr(base.size()+1,requested.size()-base.size()-2);
                if(element.size()>1 && element.front()=='0')continue;
                const auto [end,status]=std::from_chars(element.data(),element.data()+element.size(),first);
                if(status!=std::errc{} || end!=element.data()+element.size() || first>=static_cast<unsigned>(item.size))continue;
                output=&item;count=1;break;
            }
            if(!output)throw std::invalid_argument("Transform feedback 找不到頂點輸出 "+name);
            const auto& type=*output->getType();
            auto& ranges=captured[output->name];
            const auto last=first+count;
            if(std::ranges::any_of(ranges,[&](const auto& range){return first<range.second && range.first<last;}))
                throw std::invalid_argument("Transform feedback 重複擷取輸出 "+name);
            ranges.emplace_back(first,last);

            const auto bytes=glsl_feedback_size(type,count);
            if(bytes>limit)throw std::invalid_argument("Transform feedback 的欄位大小超出限制");
            layout.varyings.push_back({name,static_cast<unsigned>(output->glDefineType),count,binding,stride});
            stride+=static_cast<unsigned>(bytes);
        }
        if(stride>limit)throw std::invalid_argument("Transform feedback 緩衝區每筆資料超出限制");
        if(request.mode==gl_feedback_separate)++binding;
    }
    return layout;
}
