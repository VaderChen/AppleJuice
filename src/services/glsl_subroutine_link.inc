struct GlSubroutineSignature {
    std::string result;
    std::vector<std::pair<std::string,glslang::TStorageQualifier>> parameters;
    bool operator==(const GlSubroutineSignature&)const=default;
};

class GlSubroutineMetadata final:public glslang::TIntermTraverser {
public:
    explicit GlSubroutineMetadata(std::string_view prefix):prefix_(prefix){}
    std::map<std::string,int,std::less<>> constants;
    std::map<std::string,std::vector<unsigned>,std::less<>> dimensions;
    std::map<std::string,std::vector<GlSubroutineSignature>,std::less<>> signatures;
    void visitSymbol(glslang::TIntermSymbol* value)override{
        const std::string_view name=value->getName().c_str();
        if(!name.starts_with(prefix_))return;
        const auto& type=value->getType();
        if(type.getBasicType()==glslang::EbtInt && !value->getConstArray().empty())
            constants.try_emplace(std::string(name),value->getConstArray()[0].getIConst());
        auto& extent=dimensions[std::string(name)];
        if(type.isArray() && extent.empty())for(int dim=0;dim<type.getArraySizes()->getNumDims();++dim)
            extent.push_back(static_cast<unsigned>(type.getArraySizes()->getDimSize(dim)));
    }
    bool visitAggregate(glslang::TVisit visit,glslang::TIntermAggregate* function)override{
        if(visit!=glslang::EvPreVisit || function->getOp()!=glslang::EOpFunction)return true;
        const auto type_name=[](const glslang::TType& type){glslang::TString name;type.appendMangledName(name);return std::string(name.c_str());};
        const std::string_view signature=function->getName().c_str();
        const auto name=signature.substr(0,signature.find('('));
        GlSubroutineSignature result{type_name(function->getType()),{}};
        const auto* parameters=function->getSequence().empty()?nullptr:function->getSequence().front()->getAsAggregate();
        if(parameters && parameters->getOp()==glslang::EOpParameters)for(auto* parameter:parameters->getSequence()){
            const auto* symbol=parameter->getAsSymbolNode();
            if(!symbol)continue;
            auto storage=symbol->getQualifier().storage;
            if(storage==glslang::EvqConstReadOnly)storage=glslang::EvqIn;
            result.parameters.emplace_back(type_name(symbol->getType()),storage);
        }
        signatures[std::string(name)].push_back(std::move(result));
        return true;
    }
private:
    std::string_view prefix_;
};

std::vector<GlSubroutineEdit> gl_subroutine_call_edits(const GlSubroutineUnit& unit){
    std::map<std::string,const GlSubroutineDeclaration*,std::less<>> uniforms;
    for(const auto& group:unit.groups)for(const auto& declaration:group.uniforms)
        if(!uniforms.try_emplace(declaration.name,&declaration).second)
            throw std::invalid_argument("重複的 GLSL subroutine uniform 宣告 "+declaration.name);
    auto edits=unit.edits;
    const auto& text=unit.text;
    for(std::size_t i=0;i<text.tokens.size();++i){
        if((i && text.token(i-1)==".") || !gl_subroutine_identifier(text.token(i)))continue;
        const auto next=text.token(i+1);
        if(next!="(" && next!="[")continue;
        const auto candidate=uniforms.find(text.token(i));
        if(candidate==uniforms.end())continue;
        if(std::ranges::any_of(unit.declaration_ranges,[i](const auto& range){return i>=range.first && i<range.second;}))continue;
        const auto& variable=*candidate->second;
        std::vector<std::pair<std::size_t,std::size_t>> indices;
        auto at=i+1;
        while(text.token(at)=="["){
            const auto end=text.close(at,"[","]");
            indices.emplace_back(at,end);
            at=end+1;
        }
        if(text.token(at)!="(")continue;
        if(indices.size()!=variable.dimension_expressions.size())
            throw std::invalid_argument("GLSL subroutine 呼叫的陣列索引維度不符 "+variable.name);
        edits.push_back({i,i+1,variable.dispatch});
        if(indices.empty())continue;
        edits.push_back({indices.front().first,indices.front().first+1,"(int("});
        for(unsigned index=1;index<indices.size();++index)
            edits.push_back({indices[index-1].second,indices[index].first+1,"), int("});
        edits.push_back({indices.back().second,at+1,text.token(at+1)==")"?")":"), "});
    }
    return edits;
}

const GlSubroutinePrototype& gl_subroutine_type(const GlSubroutineUnit& unit,const std::string& name){
    if(const auto found=unit.types.find(name);found!=unit.types.end())return found->second.prototype;
    throw std::invalid_argument("未宣告的 GLSL subroutine 型別 "+name);
}

std::string gl_subroutine_declaration(const GlSubroutineUnit& unit,const GlSubroutineDeclaration& uniform,bool probe){
    const auto& prototype=gl_subroutine_type(unit,uniform.type);
    std::string text;
    if(probe && !uniform.location_expression.empty())
        text+="uniform int "+unit.prefix+"location_"+uniform.name+" = int("+uniform.location_expression+");\n";
    text+="uniform uint "+uniform.selector;
    if(probe)for(const auto& dimension:uniform.dimension_expressions)text+="["+dimension+"]";
    else if(!uniform.dimensions.empty())text+="["+std::to_string(uniform.count)+"]";
    return text+";\n"+prototype.declaration(uniform.dispatch,static_cast<unsigned>(uniform.dimension_expressions.size()))+";\n";
}

GlslSource gl_subroutine_lower_unit(const GlSubroutineUnit& unit,bool probe){
    auto edits=gl_subroutine_call_edits(unit);
    for(const auto& [name,type]:unit.types){
        std::string text;
        if(probe){
            const auto& prototype=type.prototype;
            text=prototype.declaration(unit.prefix+"signature_"+name)+"{";
            if(prototype.result!="void")text+=prototype.result+" sub_result; return sub_result;";
            text+="}\n";
        }
        edits.push_back({type.begin,type.end,std::move(text)});
    }
    for(const auto& definition:unit.definitions){
        std::string text;
        if(probe && !definition.index_expression.empty())
            text="uniform int "+unit.prefix+"index_"+definition.name+" = int("+definition.index_expression+");\n";
        edits.push_back({definition.begin,definition.end,std::move(text)});
    }
    for(const auto& group:unit.groups){
        std::string text;
        for(const auto& uniform:group.uniforms)text+=gl_subroutine_declaration(unit,uniform,probe);
        edits.push_back({group.begin,group.end,std::move(text)});
    }
    return {unit.text.source.stage,gl_subroutine_edit_source(unit.text,std::move(edits)),{}};
}

struct GlSubroutineLinkedFunction {
    std::string name;
    std::vector<std::string> types;
    unsigned index{UINT32_MAX};
    std::size_t unit{};
};
struct GlSubroutineStagePlan {
    GlslSubroutineLayout reflected;
    std::vector<GlSubroutineLinkedFunction> functions;
    std::map<std::string,GlSubroutineSignature,std::less<>> types;
    std::map<std::string,unsigned,std::less<>> overloads;
    std::map<std::string,GlSubroutineDeclaration,std::less<>> uniforms;
};
struct GlSubroutineLinkPlan {
    std::vector<GlslSource> sources;
    std::array<GlSubroutineStagePlan,gl_shader_stage_count> stages;
};

unsigned gl_subroutine_explicit_value(const GlSubroutineMetadata& metadata,const std::string& name,unsigned limit){
    const auto found=metadata.constants.find(name);
    if(found==metadata.constants.end() || found->second<0 || static_cast<unsigned>(found->second)>=limit)
        throw std::invalid_argument("GLSL subroutine 明確位置超出限制");
    return static_cast<unsigned>(found->second);
}

void gl_subroutine_read_metadata(GlSubroutineUnit& unit,GlSubroutineStagePlan& stage,std::size_t unit_index,std::string& log){
    const auto preview=gl_subroutine_lower_unit(unit,true);
    const auto shader=parse(preview,false,log);
    if(!shader)throw std::invalid_argument("GLSL subroutine 宣告驗證失敗");
    GlSubroutineMetadata metadata(unit.prefix);
    if(auto* tree=shader->getIntermediate()->getTreeRoot())tree->traverse(&metadata);
    for(const auto& [name,signatures]:metadata.signatures){
        if(!name.starts_with(unit.prefix))stage.overloads[name]+=static_cast<unsigned>(signatures.size());
    }
    for(const auto& [name,type]:unit.types){
        (void)type;
        const auto formal=metadata.signatures.find(unit.prefix+"signature_"+name);
        if(formal==metadata.signatures.end() || formal->second.size()!=1)
            throw std::invalid_argument("GLSL subroutine 型別簽名不合法 "+name);
        const auto [previous,added]=stage.types.try_emplace(name,formal->second.front());
        if(!added && previous->second!=formal->second.front())
            throw std::invalid_argument("GLSL subroutine 型別的跨單元簽名不一致 "+name);
    }
    for(const auto& definition:unit.definitions){
        const auto actual=metadata.signatures.find(definition.name);
        if(actual==metadata.signatures.end() || actual->second.size()!=1)
            throw std::invalid_argument("GLSL subroutine 函式缺少定義或具有多載 "+definition.name);
        for(const auto& type:definition.types){
            const auto formal=metadata.signatures.find(unit.prefix+"signature_"+type);
            if(formal==metadata.signatures.end() || formal->second.size()!=1 || formal->second[0]!=actual->second[0])
                throw std::invalid_argument("GLSL subroutine 函式簽名不符 "+definition.name+" / "+type);
        }
        if(std::ranges::find(stage.functions,definition.name,&GlSubroutineLinkedFunction::name)!=stage.functions.end())
            throw std::invalid_argument("重複的 GLSL subroutine 函式 "+definition.name);
        const auto index=definition.index_expression.empty()?UINT32_MAX:
            gl_subroutine_explicit_value(metadata,unit.prefix+"index_"+definition.name,gl_subroutine_function_limit);
        stage.functions.push_back({definition.name,definition.types,index,unit_index});
    }
    for(auto& group:unit.groups)for(auto& uniform:group.uniforms){
        if(const auto found=metadata.dimensions.find(uniform.selector);found!=metadata.dimensions.end())uniform.dimensions=found->second;
        if(uniform.dimensions.size()!=uniform.dimension_expressions.size())
            throw std::invalid_argument("無法取得 GLSL subroutine 陣列大小");
        for(const auto size:uniform.dimensions){
            if(!size || size>gl_subroutine_location_limit/uniform.count)
                throw std::invalid_argument("GLSL subroutine uniform 陣列超出限制");
            uniform.count*=size;
        }
        if(!uniform.location_expression.empty())uniform.location=gl_subroutine_explicit_value(metadata,
            unit.prefix+"location_"+uniform.name,gl_subroutine_location_limit);
        const auto [found,added]=stage.uniforms.try_emplace(uniform.name,uniform);
        if(!added){
            auto& prior=found->second;
            if(prior.type!=uniform.type || prior.dimensions!=uniform.dimensions ||
               (prior.location!=UINT32_MAX && uniform.location!=UINT32_MAX && prior.location!=uniform.location))
                throw std::invalid_argument("GLSL subroutine uniform 跨單元宣告不一致 "+uniform.name);
            if(prior.location==UINT32_MAX)prior.location=uniform.location;
        }
    }
}

void gl_subroutine_assign_functions(GlSubroutineStagePlan& stage){
    if(stage.functions.empty())return;
    std::array<bool,gl_subroutine_function_limit> occupied{};
    for(const auto& function:stage.functions)if(function.index!=UINT32_MAX){
        if(occupied[function.index])throw std::invalid_argument("重複的 GLSL subroutine 函式 index");
        occupied[function.index]=true;
    }
    auto& reflected=stage.reflected.functions;
    for(auto& function:stage.functions){
        if(function.index==UINT32_MAX){
            const auto found=std::ranges::find(occupied,false);
            if(found==occupied.end())throw std::invalid_argument("GLSL subroutine 函式超過上限");
            function.index=static_cast<unsigned>(found-occupied.begin());
            *found=true;
        }
        if(reflected.size()<=function.index)reflected.resize(function.index+1);
        reflected[function.index]=function.name;
    }
}

std::string gl_subroutine_dispatch(const GlSubroutineUnit& unit,const GlSubroutineDeclaration& uniform,
    std::span<const GlSubroutineLinkedFunction* const> compatible,std::size_t unit_index){
    const auto& prototype=gl_subroutine_type(unit,uniform.type);
    const auto dimensions=static_cast<unsigned>(uniform.dimensions.size());
    std::string arguments;
    for(unsigned i=0;i<prototype.parameters.size();++i){
        if(i)arguments+=", ";
        arguments+="sub_arg_"+std::to_string(i);
    }
    std::string text;
    for(const auto* function:compatible)if(function->unit!=unit_index)text+=prototype.declaration(function->name)+";\n";
    text+=prototype.declaration(uniform.dispatch,dimensions)+"{\n    switch ("+uniform.selector;
    if(dimensions){
        std::string index="sub_index_0";
        for(unsigned dim=1;dim<dimensions;++dim)
            index="("+index+") * "+std::to_string(uniform.dimensions[dim])+" + sub_index_"+std::to_string(dim);
        text+="["+index+"]";
    }
    text+=") {\n";
    for(std::size_t i=0;i<compatible.size();++i){
        const auto* function=compatible[i];
        text+=i?"    case "+std::to_string(function->index)+"u: ":"    default: ";
        if(prototype.result=="void")text+=function->name+"("+arguments+"); return;\n";
        else text+="return "+function->name+"("+arguments+");\n";
    }
    return text+"    }\n}\n";
}

GlSubroutineLinkPlan gl_subroutine_lower(std::span<const GlslSource> sources,bool link,std::string& log){
    const auto needs_lower=[](const auto& source){
        return source.source.find("subroutine")!=std::string::npos || source.preamble.find("subroutine")!=std::string::npos ||
            source.source.find("##")!=std::string::npos || source.preamble.find("##")!=std::string::npos;
    };
    GlSubroutineLinkPlan plan;
    if(!std::ranges::any_of(sources,needs_lower))return plan;
    if(std::ranges::any_of(sources,[](const auto& source){return !gl_supported_shader_stage(source.stage);}))
        throw std::invalid_argument("尚未支援此 GLSL shader stage");
    std::string prefix="x64arm_gl_subroutine_";
    while(std::ranges::any_of(sources,[&](const auto& source){
        return source.source.find(prefix)!=std::string::npos || source.preamble.find(prefix)!=std::string::npos;
    }))prefix+="x";
    std::vector<std::optional<GlSubroutineUnit>> units(sources.size());
    plan.sources.assign(sources.begin(),sources.end());
    for(std::size_t index=0;index<sources.size();++index){
        if(!needs_lower(sources[index]))continue;
        auto& unit=units[index].emplace(gl_subroutine_parse_source(sources[index],prefix,log));
        auto& stage=plan.stages[gl_shader_stage_index(unit.text.source.stage)];
        stage.reflected.selector_prefix=unit.prefix+"selector_";
        gl_subroutine_read_metadata(unit,stage,index,log);
        plan.sources[index]=gl_subroutine_lower_unit(unit,false);
    }
    if(!link)return plan;
    for(std::size_t index=0;index<units.size();++index){
        if(units[index])continue;
        auto& stage=plan.stages[gl_shader_stage_index(sources[index].stage)];
        if(stage.functions.empty())continue;
        const auto shader=parse(sources[index],false,log);
        if(!shader)throw std::invalid_argument("GLSL subroutine 同階段的來源驗證失敗");
        auto* tree=shader->getIntermediate()->getTreeRoot();
        if(!tree)continue;
        GlSubroutineMetadata metadata(prefix);
        tree->traverse(&metadata);
        for(const auto& function:stage.functions)
            if(metadata.signatures.contains(function.name))
                throw std::invalid_argument("GLSL subroutine 函式不可跨單元多載 "+function.name);
    }
    for(auto& stage:plan.stages){
        for(const auto& function:stage.functions)
            if(stage.overloads.at(function.name)!=1)
                throw std::invalid_argument("GLSL subroutine 函式不可跨單元多載 "+function.name);
        gl_subroutine_assign_functions(stage);
    }
    std::array<std::set<std::string,std::less<>>,gl_shader_stage_count> generated;
    for(std::size_t index=0;index<units.size();++index){
        if(!units[index])continue;
        const auto& unit=*units[index];
        const auto stage_index=gl_shader_stage_index(unit.text.source.stage);
        const auto& stage=plan.stages[stage_index];
        for(const auto& group:unit.groups)for(const auto& uniform:group.uniforms){
            if(!generated[stage_index].insert(uniform.name).second)continue;
            std::vector<const GlSubroutineLinkedFunction*> compatible;
            for(const auto& function:stage.functions)
                if(std::ranges::find(function.types,uniform.type)!=function.types.end())compatible.push_back(&function);
            if(compatible.empty())throw std::invalid_argument("GLSL subroutine uniform 未定義相容函式 "+uniform.name);
            plan.sources[index].source+="\n"+gl_subroutine_dispatch(unit,uniform,compatible,index);
        }
    }
    return plan;
}

void gl_subroutine_reflect(GlSubroutineStagePlan& stage,const std::set<std::string,std::less<>>& active){
    std::array<bool,gl_subroutine_location_limit> occupied{};
    for(const auto& [name,uniform]:stage.uniforms){
        (void)name;
        if(uniform.location==UINT32_MAX)continue;
        if(uniform.count>occupied.size()-uniform.location ||
           std::ranges::any_of(std::span(occupied).subspan(uniform.location,uniform.count),[](bool value){return value;}))
            throw std::invalid_argument("GLSL subroutine uniform 位置重疊或超出上限");
        std::fill_n(occupied.begin()+uniform.location,uniform.count,true);
        stage.reflected.locations=std::max(stage.reflected.locations,uniform.location+uniform.count);
    }
    for(const auto& [name,uniform]:stage.uniforms){
        if(!active.contains(uniform.selector))continue;
        auto location=uniform.location;
        if(location==UINT32_MAX){
            const auto slot=std::search_n(occupied.begin(),occupied.end(),uniform.count,false);
            if(slot==occupied.end())throw std::invalid_argument("GLSL subroutine uniform 沒有連續的位置");
            location=static_cast<unsigned>(slot-occupied.begin());
            std::fill_n(slot,uniform.count,true);
        }
        GlslSubroutineUniform reflected{name,uniform.selector,location,uniform.count,uniform.dimensions,{}};
        for(const auto& function:stage.functions)
            if(std::ranges::find(function.types,uniform.type)!=function.types.end())reflected.compatible.push_back(function.index);
        if(reflected.compatible.empty())throw std::invalid_argument("GLSL subroutine uniform 未定義相容函式 "+name);
        std::ranges::sort(reflected.compatible);
        stage.reflected.locations=std::max(stage.reflected.locations,location+uniform.count);
        stage.reflected.uniforms.push_back(std::move(reflected));
    }
}
