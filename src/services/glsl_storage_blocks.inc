static std::string_view glsl_storage_block_base(std::string_view name){
    if(name.ends_with(']'))name=name.substr(0,name.rfind('['));
    return name;
}

static std::pair<int,int> glsl_storage_top_level_array(const glslang::TObjectReflection& block,
                                                       std::string_view name,glslang::TLayoutPacking packing){
    const auto base=glsl_storage_block_base(block.name);
    if(name.starts_with(base) && name.size()>base.size() && name[base.size()]=='.')name.remove_prefix(base.size()+1);
    const auto field=name.substr(0,name.find_first_of("[."));
    for(const auto& member:*block.getType()->getStruct()){
        const auto& type=*member.type;
        if(field!=type.getFieldName().c_str())continue;
        if(!type.isArray() || (!type.isStruct() && type.getArraySizes()->getNumDims()<2))return {1,0};
        int size=0,stride=0;
        const auto layout=type.getQualifier().layoutMatrix;
        const bool row_major=layout==glslang::ElmRowMajor ||
            (layout==glslang::ElmNone && block.getType()->getQualifier().layoutMatrix==glslang::ElmRowMajor);
        glslang::TIntermediate::getBaseAlignment(type,size,stride,packing,row_major);
        return {type.isUnsizedArray()?0:type.getOuterArraySize(),stride};
    }
    return {1,0};
}

void glsl_storage_block_reflection(GlslResult& result,const glslang::TProgram& original,const glslang::TProgram& lowered){
    if(!original.getNumBufferBlocks())return;
    std::map<std::string_view,const glslang::TObjectReflection*,std::less<>> lowered_blocks,lowered_members;
    for(int i=0;i<lowered.getNumBufferBlocks();++i){
        const auto& block=lowered.getBufferBlock(i);
        lowered_blocks.emplace(block.name,&block);
    }
    for(int i=0;i<lowered.getNumBufferVariables();++i){
        const auto& member=lowered.getBufferVariable(i);
        lowered_members.emplace(member.name,&member);
    }
    std::map<std::string_view,std::vector<unsigned>,std::less<>> groups;
    for(int i=0;i<original.getNumBufferBlocks();++i){
        const auto& block=original.getBufferBlock(i);
        const auto driver=lowered_blocks.find(block.name);
        if(driver==lowered_blocks.end())throw std::invalid_argument("GLSL shader storage block 名稱與 SPIR-V 不符："+block.name);
        const auto size=driver->second->size;
        if(size<0 || static_cast<unsigned>(size)>gl_storage_block_limit)
            throw std::invalid_argument("GLSL shader storage block 的最小資料大小不支援："+block.name);
        const auto base=glsl_storage_block_base(block.name);
        auto& group=groups[base];
        const auto first=group.empty()?static_cast<unsigned>(std::max(0,block.getBinding())):
            result.storage_blocks[group.front()].binding;
        const auto element=group.empty()?0U:static_cast<unsigned>(group.size());
        const auto binding=first+(block.getBinding()<0?0U:element);
        if(binding>=gl_storage_binding_count)throw std::invalid_argument("GLSL shader storage block 綁定索引超過上限");
        group.push_back(static_cast<unsigned>(result.storage_blocks.size()));
        result.storage_blocks.push_back({block.name,static_cast<unsigned>(size),binding,glsl_stage_flags(block.stages),{}});
    }
    for(int i=0;i<original.getNumBufferVariables();++i){
        const auto& origin=original.getBufferVariable(i);
        if(origin.glDefineType<=0)continue;
        const auto found=lowered_members.find(origin.name);
        if(found==lowered_members.end() || origin.index<0 || origin.index>=original.getNumBufferBlocks())
            throw std::invalid_argument("GLSL shader storage block 成員與 SPIR-V 不符："+origin.name);
        const auto& member=*found->second;
        if(member.index<0 || member.index>=lowered.getNumBufferBlocks())
            throw std::invalid_argument("SPIR-V buffer variable 的 block 索引不合法");
        const auto& type=*member.getType();
        const auto& block=lowered.getBufferBlock(member.index);
        const auto& block_type=*block.getType();
        const auto packing=block_type.getQualifier().layoutPacking==glslang::ElpStd430?glslang::ElpStd430:glslang::ElpStd140;
        const auto [top_size,top_stride]=glsl_storage_top_level_array(block,member.name,packing);
        GlslBufferVariable variable{{origin.name,static_cast<unsigned>(origin.glDefineType),
            type.isUnsizedArray()?0U:static_cast<unsigned>(std::max(1,origin.size)),glsl_stage_flags(origin.stages),
            origin.index,member.offset,member.arrayStride,0,0},
            top_size,top_stride};
        if(type.isMatrix()){
            const auto matrix=type.getQualifier().layoutMatrix;
            const auto order=matrix==glslang::ElmNone?block_type.getQualifier().layoutMatrix:matrix;
            glslang::TType element;
            element.shallowCopy(type);
            element.clearArraySizes();
            int size=0;
            variable.member.row_major=order==glslang::ElmRowMajor;
            glslang::TIntermediate::getBaseAlignment(element,size,variable.member.matrix_stride,packing,variable.member.row_major!=0);
        }
        const auto& name=result.storage_blocks[static_cast<unsigned>(origin.index)].name;
        const auto base=glsl_storage_block_base(name);
        const auto& group=groups.at(base);
        const auto index=static_cast<unsigned>(result.buffer_variables.size());
        for(auto block:group)result.storage_blocks[block].uniforms.push_back(index);
        result.buffer_variables.push_back(std::move(variable));
    }
}
