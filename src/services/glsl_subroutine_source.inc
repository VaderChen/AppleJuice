struct GlSubroutineToken {
    std::size_t begin{},end{};
};

bool gl_subroutine_word(char c){return std::isalnum(static_cast<unsigned char>(c)) || c=='_';}
bool gl_subroutine_identifier(std::string_view token){
    return !token.empty() && (std::isalpha(static_cast<unsigned char>(token.front())) || token.front()=='_');
}

struct GlSubroutineText {
    GlslSource source;
    std::vector<GlSubroutineToken> tokens;
    std::string_view token(std::size_t index)const{
        return index<tokens.size()?std::string_view(source.source).substr(tokens[index].begin,tokens[index].end-tokens[index].begin):std::string_view{};
    }
    std::string_view slice(std::size_t begin,std::size_t end)const{
        if(begin==end)return {};
        if(end>tokens.size() || begin>end)throw std::invalid_argument("GLSL subroutine 宣告未完成");
        return std::string_view(source.source).substr(tokens[begin].begin,tokens[end-1].end-tokens[begin].begin);
    }
    std::size_t close(std::size_t open,std::string_view left,std::string_view right)const{
        unsigned depth=1;
        for(auto index=open+1;index<tokens.size();++index){
            if(token(index)==left)++depth;
            else if(token(index)==right && !--depth)return index;
        }
        throw std::invalid_argument("GLSL subroutine 宣告的括號未閉合");
    }
};

GlSubroutineText gl_subroutine_tokens(GlslSource source){
    GlSubroutineText result{std::move(source),{}};
    const auto& text=result.source.source;
    std::size_t at=0;
    while(at<text.size()){
        if(std::isspace(static_cast<unsigned char>(text[at]))){++at;continue;}
        if(text[at]=='#'){
            at=text.find('\n',at);
            if(at==std::string::npos)break;
            continue;
        }
        if(text.compare(at,2,"//")==0){
            at=text.find('\n',at);
            if(at==std::string::npos)break;
            continue;
        }
        if(text.compare(at,2,"/*")==0){
            at=text.find("*/",at+2);
            if(at==std::string::npos)break;
            at+=2;
            continue;
        }
        const auto begin=at++;
        if(gl_subroutine_word(text[begin]))while(at<text.size() && gl_subroutine_word(text[at]))++at;
        result.tokens.push_back({begin,at});
    }
    return result;
}

struct GlSubroutineEdit {
    std::size_t begin{},end{};
    std::string text;
};

std::string gl_subroutine_edit_source(const GlSubroutineText& unit,std::vector<GlSubroutineEdit> edits){
    std::ranges::sort(edits,{},&GlSubroutineEdit::begin);
    std::string output;
    std::size_t start=0;
    for(const auto& edit:edits){
        if(edit.end<=edit.begin || edit.end>unit.tokens.size())
            throw std::invalid_argument("GLSL subroutine 宣告範圍重疊");
        const auto begin=unit.tokens[edit.begin].begin;
        const auto end=unit.tokens[edit.end-1].end;
        if(begin<start)throw std::invalid_argument("GLSL subroutine 宣告範圍重疊");
        output.append(unit.source.source,start,begin-start);
        output+=edit.text;
        start=end;
    }
    output.append(unit.source.source,start);
    return output;
}

struct GlSubroutinePrototype {
    std::string result;
    std::vector<std::string> parameters;
    std::string declaration(std::string_view name,unsigned dimensions=0)const{
        std::string text=result+" "+std::string(name)+"(";
        for(unsigned i=0;i<dimensions;++i){
            if(i)text+=", ";
            text+="int sub_index_"+std::to_string(i);
        }
        for(unsigned i=0;i<parameters.size();++i){
            if(dimensions || i)text+=", ";
            text+=parameters[i];
        }
        return text+")";
    }
};

GlSubroutinePrototype gl_subroutine_prototype(const GlSubroutineText& unit,std::size_t begin,
                                              std::size_t name,std::size_t end){
    GlSubroutinePrototype proto{std::string(unit.slice(begin,name)),{}};
    auto at=name+2;
    if(at+1==end && unit.token(at)=="void")return proto;
    while(at<end){
        constexpr std::string_view qualifiers[]{"in","out","inout","const","precise","lowp","mediump","highp",
                                                "coherent","volatile","restrict","readonly","writeonly"};
        auto type=at;
        while(std::ranges::find(qualifiers,unit.token(type))!=std::end(qualifiers))++type;
        if(!gl_subroutine_identifier(unit.token(type)))throw std::invalid_argument("GLSL subroutine 參數缺少型別");
        auto cursor=type+1;
        const auto collect_arrays=[&](std::string& suffix){
            while(unit.token(cursor)=="["){
                const auto close=unit.close(cursor,"[","]");
                suffix+=unit.slice(cursor,close+1);
                cursor=close+1;
            }
        };
        std::string suffix;
        collect_arrays(suffix);
        if(gl_subroutine_identifier(unit.token(cursor)))++cursor;
        collect_arrays(suffix);
        if(cursor!=end && unit.token(cursor)!=",")throw std::invalid_argument("GLSL subroutine 參數宣告不合法");
        if(cursor>end)throw std::invalid_argument("GLSL subroutine 參數超出宣告範圍");
        proto.parameters.push_back(std::string(unit.slice(at,type+1))+" sub_arg_"+std::to_string(proto.parameters.size())+suffix);
        at=cursor+(cursor!=end);
    }
    return proto;
}

struct GlSubroutineDefinition {
    std::string name,index_expression;
    std::vector<std::string> types;
    std::size_t begin{},end{};
};
struct GlSubroutineDeclaration {
    std::string name,type,selector,dispatch,location_expression;
    std::vector<std::string> dimension_expressions;
    std::vector<unsigned> dimensions;
    unsigned count{1},location{UINT32_MAX};
};
struct GlSubroutineGroup {
    std::size_t begin{},end{};
    std::vector<GlSubroutineDeclaration> uniforms;
};
struct GlSubroutineType {
    GlSubroutinePrototype prototype;
    std::size_t begin{},end{};
};
struct GlSubroutineUnit {
    GlSubroutineText text;
    std::vector<GlSubroutineEdit> edits;
    std::map<std::string,GlSubroutineType,std::less<>> types;
    std::vector<GlSubroutineDefinition> definitions;
    std::vector<GlSubroutineGroup> groups;
    std::vector<std::pair<std::size_t,std::size_t>> declaration_ranges;
    std::string prefix;
};

GlSubroutineText gl_subroutine_preprocess(const GlslSource& source,std::string_view marker,std::string& log){
    std::string text;
    std::string_view input=source.source;
    while(!input.empty()){
        const auto end=input.find('\n');
        const auto line=input.substr(0,end);
        auto rest=line;
        const auto trim=[&]{while(!rest.empty() && std::isspace(static_cast<unsigned char>(rest.front())))rest.remove_prefix(1);};
        const auto word=[&]{
            trim();std::size_t length=0;
            while(length<rest.size() && gl_subroutine_word(rest[length]))++length;
            const auto result=rest.substr(0,length);rest.remove_prefix(length);return result;
        };
        const auto consume=[&](char c){trim();if(rest.empty() || rest.front()!=c)return false;rest.remove_prefix(1);return true;};
        const bool subroutine=consume('#') && word()=="extension" && word()=="GL_ARB_shader_subroutine" && consume(':');
        const auto mode=word();
        if(subroutine &&
           (mode=="require" || mode=="enable" || mode=="warn" || mode=="disable"))
            text+=std::string(marker)+(mode=="disable"?"_disabled":"_enabled");
        else text+=line;
        text+='\n';
        if(end==std::string_view::npos)break;
        input.remove_prefix(end+1);
    }
    glslang::TShader shader(language(source.stage));
    const auto* start=text.c_str();
    const auto size=static_cast<int>(text.size());
    const auto preamble="#define GL_ARB_shader_subroutine 1\n"+source.preamble;
    shader.setStringsWithLengths(&start,&size,1);
    shader.setPreamble(preamble.c_str());
    glslang::TShader::ForbidIncluder includer;
    GlslSource output{source.stage,{},{}};
    if(!shader.preprocess(glsl_resource_limits(),110,ENoProfile,false,false,EShMsgDefault,&output.source,includer)){
        log+=shader.getInfoLog();
        throw std::invalid_argument("GLSL subroutine 的前置處理失敗");
    }
    return gl_subroutine_tokens(std::move(output));
}

GlSubroutineUnit gl_subroutine_parse_source(const GlslSource& source,const std::string& prefix,std::string& log){
    GlSubroutineUnit unit;
    unit.prefix=prefix+std::to_string(source.stage)+"_";
    const auto enabled_marker=unit.prefix+"_enabled",disabled_marker=unit.prefix+"_disabled";
    unit.text=gl_subroutine_preprocess(source,unit.prefix,log);
    const auto& text=unit.text;
    bool extension=false;
    int version=110;
    std::string profile;
    const auto& source_text=text.source.source;
    if(const auto version_start=source_text.find("#version");version_start!=std::string::npos){
        std::istringstream directive(source_text.substr(version_start+8,source_text.find('\n',version_start)-version_start-8));
        directive>>version>>profile;
    }
    const auto remove=[&](std::size_t begin,std::size_t end){
        unit.edits.push_back({begin,end,{}});
        unit.declaration_ranges.emplace_back(begin,end);
    };
    for(std::size_t i=0;i<text.tokens.size();++i){
        if(text.token(i)==enabled_marker || text.token(i)==disabled_marker){
            extension=text.token(i)==enabled_marker;
            remove(i,i+1);
            continue;
        }
        if(text.token(i)!="subroutine")continue;
        if(profile=="es" || (version<400 && !extension))throw std::invalid_argument("GLSL 版本未啟用 subroutine");
        auto begin=i,at=i+1;
        std::string_view layout_name,layout_value;
        if(i && text.token(i-1)==")"){
            for(auto left=i-1;left>0;--left)if(text.token(left)=="(" && text.token(left-1)=="layout" &&
                text.close(left,"(",")")==i-1){
                begin=left-1;
                layout_name=text.token(left+1);
                if(text.token(left+2)!="=" || left+3>=i-1)throw std::invalid_argument("GLSL subroutine layout 不合法");
                layout_value=text.slice(left+3,i-1);
                break;
            }
        }
        if(text.token(at)=="uniform"){
            if(!layout_name.empty() && layout_name!="location")throw std::invalid_argument("GLSL subroutine uniform 的 layout 需要 location");
            const auto type=text.token(++at);
            auto& group=unit.groups.emplace_back();
            group.begin=begin;
            do{
                const auto name=text.token(++at);
                if(!gl_subroutine_identifier(type) || !gl_subroutine_identifier(name))
                    throw std::invalid_argument("GLSL subroutine uniform 缺少型別或名稱");
                GlSubroutineDeclaration declaration;
                declaration.name=name;declaration.type=type;declaration.location_expression=layout_value;
                declaration.selector=unit.prefix+"selector_"+declaration.name;
                declaration.dispatch=unit.prefix+"dispatch_"+declaration.name;
                ++at;
                while(text.token(at)=="["){
                    const auto close=text.close(at,"[","]");
                    if(at+1==close)throw std::invalid_argument("GLSL subroutine uniform 陣列需要指定大小");
                    declaration.dimension_expressions.emplace_back(text.slice(at+1,close));
                    at=close+1;
                }
                group.uniforms.push_back(std::move(declaration));
            }while(text.token(at)==",");
            if(text.token(at)!=";")throw std::invalid_argument("GLSL subroutine uniform 宣告未完整結束");
            group.end=at+1;
            unit.declaration_ranges.emplace_back(begin,at+1);
            i=at;
            continue;
        }
        GlSubroutineDefinition definition;
        definition.begin=begin;
        if(text.token(at)=="("){
            const auto end=text.close(at,"(",")");
            for(++at;at<end;){
                if(!gl_subroutine_identifier(text.token(at)))throw std::invalid_argument("GLSL subroutine 函式缺少型別關聯");
                definition.types.emplace_back(text.token(at++));
                if(at==end)break;
                if(text.token(at++)!="," || at==end)throw std::invalid_argument("GLSL subroutine 型別清單不合法");
            }
            if(definition.types.empty() || (!layout_name.empty() && layout_name!="index"))
                throw std::invalid_argument("GLSL subroutine 函式關聯或 index 不合法");
            at=end+1;
            definition.end=at;
            definition.index_expression=layout_value;
        }
        const auto signature_begin=at;
        for(;at<text.tokens.size() && text.token(at)!="(" && text.token(at)!=";" && text.token(at)!="{";++at)
            if(text.token(at)=="[")at=text.close(at,"[","]");
        if(at<=signature_begin+1 || text.token(at)!="(" || !gl_subroutine_identifier(text.token(at-1)))
            throw std::invalid_argument("GLSL subroutine 缺少函式簽名");
        const auto end=text.close(at,"(",")");
        const auto name=std::string(text.token(at-1));
        if(!definition.types.empty()){
            if(text.token(end+1)!="{")throw std::invalid_argument("GLSL subroutine 只能標註函式定義");
            definition.name=name;
            unit.definitions.push_back(std::move(definition));
            unit.declaration_ranges.emplace_back(begin,signature_begin);
            i=end;
        }else{
            if(!layout_name.empty() || text.token(end+1)!=";" ||
               !unit.types.try_emplace(name,GlSubroutineType{gl_subroutine_prototype(text,signature_begin,at-1,end),begin,end+2}).second)
                throw std::invalid_argument("GLSL subroutine 型別宣告不合法或重複");
            // 型別宣告在驗證階段改成可讓 glslang 反射完整簽名的普通函式。
            unit.declaration_ranges.emplace_back(begin,end+2);
            i=end+1;
        }
    }
    return unit;
}
