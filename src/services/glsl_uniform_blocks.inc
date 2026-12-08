// OpenGL 的名稱、活躍索引及初始 binding 取自原始連結。記憶體版面則取自轉成 SPIR-V 的
// std140（包含 shared／packed 的實作選擇），和 Metal 著色器讀到的位移使用同一來源。
constexpr int glsl_reflection_options=EShReflectionBasicArraySuffix|EShReflectionSharedStd140UBO|
    EShReflectionSeparateBuffers|EShReflectionSharedStd140SSBO;

unsigned glsl_stage_flags(EShLanguageMask mask){
    unsigned flags=0;
    if(mask&EShLangVertexMask)flags|=GlslActiveVariable::vertex;
    if(mask&EShLangFragmentMask)flags|=GlslActiveVariable::fragment;
    if(mask&EShLangComputeMask)flags|=GlslActiveVariable::compute;
    if(mask&EShLangTessControlMask)flags|=GlslActiveVariable::tess_control;
    if(mask&EShLangTessEvaluationMask)flags|=GlslActiveVariable::tess_evaluation;
    return flags;
}
std::string glsl_block_element(std::string_view name,unsigned count,unsigned element){
    std::string result(name);
    if(count>1)result+="["+std::to_string(element)+"]";
    return result;
}
void glsl_uniform_block_reflection(GlslResult& result,const glslang::TProgram& original,glslang::TProgram& lowered){
    if(!original.getNumUniformBlocks())return;
    std::map<std::string_view,const glslang::TObjectReflection*,std::less<>> blocks,uniforms;
    for(int i=0;i<lowered.getNumUniformBlocks();++i){
        const auto& block=lowered.getUniformBlock(i);
        blocks.emplace(block.name,&block);
    }
    for(int i=0;i<lowered.getNumUniformVariables();++i){
        const auto& uniform=lowered.getUniform(i);
        if(uniform.index>=0)uniforms.emplace(uniform.name,&uniform);
    }
    std::map<std::string_view,unsigned,std::less<>> indices;
    std::vector<unsigned> group;
    unsigned first_binding=0,first_index=0;
    for(int i=0;i<original.getNumUniformBlocks();++i){
        const auto& origin=original.getUniformBlock(i);
        const auto found=blocks.find(origin.name);
        if(found==blocks.end())throw std::invalid_argument("SPIR-V uniform block 名稱不符："+origin.name);
        const auto& lowered_block=*found->second;
        const auto& type=*lowered_block.getType();
        const auto row_major=type.getQualifier().layoutMatrix==glslang::ElmRowMajor;
        int padded=0,stride=0;
        glslang::TIntermediate::getBaseAlignment(type,padded,stride,glslang::ElpStd140,row_major);
        const auto size=std::max(lowered_block.size,padded);
        if(size<0 || static_cast<unsigned>(size)>gl_uniform_block_limit)
            throw std::invalid_argument("GLSL uniform block 長度超過上限："+origin.name);

        const auto bracket=origin.name.rfind('[');
        const bool element=bracket!=std::string::npos && origin.name.ends_with(']');
        const auto index=static_cast<unsigned>(i);
        if(!element || origin.name.ends_with("[0]")){
            first_index=index;
            first_binding=static_cast<unsigned>(std::max(0,origin.getBinding()));
        }
        // 預設索引皆為 0。僅顯式 layout(binding) 的 block 陣列連續分配索引。
        const auto binding=first_binding+(element && origin.getBinding()>=0?index-first_index:0U);
        if(binding>=gl_uniform_binding_count)throw std::invalid_argument("GLSL uniform block 綁定索引超過上限："+origin.name);
        indices.emplace(origin.name,index);
        group.push_back(first_index);
        result.uniform_blocks.push_back({origin.name,static_cast<unsigned>(size),binding,glsl_stage_flags(origin.stages),{}});
    }
    for(unsigned index=0;index<result.active_uniforms.size();++index){
        auto& member=result.active_uniforms[index];
        if(member.block<0)continue;
        const auto found=uniforms.find(member.name);
        if(found==uniforms.end())throw std::invalid_argument("SPIR-V uniform block 欄位名稱不符："+member.name);
        const auto& lowered_member=*found->second;
        member.offset=lowered_member.offset;
        member.array_stride=lowered_member.arrayStride;
        const auto& item=*lowered_member.getType();
        member.matrix_stride=0;
        if(item.isMatrix()){
            const auto& parent=*lowered.getUniformBlock(lowered_member.index).getType();
            const auto& qualifier=item.getQualifier();
            const auto matrix_layout=qualifier.layoutMatrix==glslang::ElmNone?parent.getQualifier().layoutMatrix:qualifier.layoutMatrix;
            glslang::TType matrix;
            matrix.shallowCopy(item);
            matrix.clearArraySizes();
            int size=0;
            glslang::TIntermediate::getBaseAlignment(matrix,size,member.matrix_stride,glslang::ElpStd140,matrix_layout==glslang::ElmRowMajor);
            member.row_major=matrix_layout==glslang::ElmRowMajor;
        }
        const auto block_index=static_cast<unsigned>(member.block);
        if(block_index>=group.size())throw std::invalid_argument("GLSL uniform block 索引不符");
        for(unsigned i=group[block_index];i<group.size() && group[i]==group[block_index];++i)
            result.uniform_blocks[i].uniforms.push_back(index);
    }
    // 使用端以公開名稱查詢綁定。SPIR-V 可能保留沒有被讀取的 block，仍需配置安全的預設資源。
    for(auto& stage:result.stages)for(auto& resource:stage.uniform_blocks){
        for(unsigned i=0;i<resource.count;++i){
            auto match=indices.find(glsl_block_element(resource.name,resource.count,i));
            if(match==indices.end() && resource.count==1)match=indices.find(resource.name+"[0]");
            if(match==indices.end())continue;
            auto& block=result.uniform_blocks[match->second];
            block.data_size=std::max(block.data_size,resource.data_size);
        }
    }
}
