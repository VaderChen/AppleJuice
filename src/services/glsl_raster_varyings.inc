using GlWideVaryingGroups=std::map<unsigned,std::vector<GlslVarying>>;

struct GlFragmentDistanceLimits {
    unsigned clip{UINT32_MAX},cull{UINT32_MAX};
    bool constrained()const{return clip!=UINT32_MAX || cull!=UINT32_MAX;}
    unsigned count(unsigned builtin)const{
        if(builtin==spv::BuiltInClipDistance)return clip;
        if(builtin==spv::BuiltInCullDistance)return cull;
        return UINT32_MAX;
    }
};

void glsl_raster_varying_copy(std::ostream& code,std::string_view member,const spirv_cross::SPIRType& type){
    std::string suffix;
    for(std::size_t dimension=0;dimension<type.array.size();++dimension){
        const auto index="i"+std::to_string(dimension);
        code<<"    for (uint "<<index<<" = 0; "<<index<<" < "<<type.array[type.array.size()-1-dimension]<<"u; ++"<<index<<")\n";
        suffix+="["+index+"]";
    }
    code<<"    result."<<member<<suffix<<" = value."<<member<<suffix<<";\n";
}

void glsl_raster_varyings(std::string& source,GlRasterCompiler& compiler,const GlWideVaryingGroups& groups,
                          std::string_view entry,bool output,const GlFragmentDistanceLimits& distances={}){
    if(source.empty() || (groups.empty() && !distances.constrained()))return;
    const auto* type=output?compiler.feedback_output_type():compiler.tessellation_input_type(false);
    if(!type || (!distances.constrained() &&
       std::ranges::none_of(type->member_types,[&](unsigned id){return compiler.get_type(id).width==64;})))return;
    const auto native=compiler.get_name(type->self);
    auto prefix=std::string("x64arm_gl_wide_");
    while(source.find(prefix)!=source.npos)prefix+='x';
    const auto packed=prefix+"stage",convert=prefix+"convert";
    const auto native_head="struct "+native+"\n{\n";
    const auto begin=source.find(native_head);
    const auto start=source.find(std::string(entry)+"(");
    if(begin==source.npos || start==source.npos)throw std::invalid_argument("Metal 缺少光柵介面或入口");
    auto field=begin+native_head.size();
    const auto end=source.find("};",field);
    if(end==source.npos || end>=start)throw std::invalid_argument("Metal 光柵介面定義不完整");

    static const std::regex attribute(R"(\s*\[\[[^\]]+\]\])");
    static const std::regex location(R"(user\(locn[0-9]+(?:_[0-9]+)?\))");
    std::map<unsigned,std::size_t> next_slot;
    std::ostringstream plain,wire,transfer;
    plain<<native_head;
    wire<<"struct "<<packed<<"\n{\n";
    bool has_wire_fields=false;
    for(unsigned i=0;i<type->member_types.size();++i){
        const auto eol=source.find('\n',field);
        if(eol==source.npos || eol>=end)throw std::invalid_argument("Metal 光柵欄位定義不完整");
        const auto declaration=source.substr(field,eol-field);
        field=eol+1;
        const auto& value=compiler.get_type(type->member_types[i]);
        const auto name=compiler.get_member_name(type->self,i);
        plain<<std::regex_replace(declaration,attribute,"")<<'\n';
        if(!output && compiler.has_member_decoration(type->self,i,spv::DecorationBuiltIn)){
            const auto builtin=compiler.get_member_decoration(type->self,i,spv::DecorationBuiltIn);
            const auto index=compiler.get_member_decoration(type->self,i,spv::DecorationIndex);
            // Metal 只要求已提供的距離欄位。片段著色器的本地陣列仍保有原型別與長度。
            if(index>=distances.count(builtin))continue;
        }
        has_wire_fields=true;
        const auto original=compiler.feedback_member_origin(type->self,i).first;
        // SPIRV-Cross 部分複合型別只以一個位置推進；以原 GLSL 位置計算光柵化傳輸。
        const auto group=groups.find(original);
        const GlslVarying* slot=nullptr;
        if(group!=groups.end()){
            auto& next=next_slot[original];
            if(next>=group->second.size())throw std::invalid_argument("Metal 光柵欄位超出 GLSL 宣告");
            slot=&group->second[next++];
        }
        if(value.width!=64){
            if(slot)wire<<std::regex_replace(declaration,location,"user(locn"+std::to_string(slot->location)+
                (slot->component?"_"+std::to_string(slot->component):"")+")")<<'\n';
            else wire<<declaration<<'\n';
            glsl_raster_varying_copy(transfer,name,value);
            continue;
        }
        using Type=spirv_cross::SPIRType;
        std::smatch user;
        if(!slot || slot->width!=64 || slot->components!=value.vecsize || value.columns!=1 || !value.array.empty() ||
           (value.basetype!=Type::UInt64 && value.basetype!=Type::Int64) || !std::regex_search(declaration,user,location))
            throw std::invalid_argument("Metal 無法封裝 64 位元光柵欄位 "+name);
        const auto scalar=value.basetype==Type::Int64?"long":"ulong";
        const auto qualifier=declaration.find("[[");
        if(qualifier==declaration.npos || user.position()<static_cast<std::ptrdiff_t>(qualifier))
            throw std::invalid_argument("Metal 缺少 64 位元光柵欄位的位置");
        for(unsigned lane=0;lane<value.vecsize;lane+=2){
            const auto loc=slot->location+lane/2;
            const auto component=lane?0:slot->component;
            auto decoration=declaration.substr(qualifier);
            decoration.replace(static_cast<std::size_t>(user.position())-qualifier,static_cast<std::size_t>(user.length()),
                "user(locn"+std::to_string(loc)+(component?"_"+std::to_string(component):"")+")");
            const auto packed_name=prefix+std::to_string(i)+"_"+std::to_string(lane/2);
            const bool pair=lane+1<value.vecsize;
            wire<<"    "<<(pair?"uint4":"uint2")<<' '<<packed_name<<' '<<decoration<<'\n';
            const auto component_name=[&](unsigned index){
                return name+(value.vecsize>1?"["+std::to_string(index)+"]":"");
            };
            if(output){
                const auto low="as_type<uint2>(value."+component_name(lane)+")";
                transfer<<"    result."<<packed_name<<" = ";
                if(pair)transfer<<"uint4("<<low<<", as_type<uint2>(value."<<component_name(lane+1)<<"))";
                else transfer<<low;
                transfer<<";\n";
            }else{
                transfer<<"    result."<<component_name(lane)<<" = as_type<"<<scalar<<">(value."<<packed_name
                    <<(pair?".xy":"")<<");\n";
                if(pair)transfer<<"    result."<<component_name(lane+1)<<" = as_type<"<<scalar<<">(value."
                    <<packed_name<<".zw);\n";
            }
        }
    }
    if(field!=end)throw std::invalid_argument("Metal 光柵介面有額外欄位");

    const auto body=source.find('{',start);
    if(body==source.npos)throw std::invalid_argument("Metal 光柵入口缺少函式主體");
    if(output){
        const auto declaration="vertex "+native+" "+std::string(entry)+"(";
        const auto at=source.rfind(declaration,start);
        const auto last=source.rfind("return ");
        const auto semicolon=source.find(';',last);
        if(at==source.npos || last==source.npos || last<body || semicolon==source.npos)
            throw std::invalid_argument("Metal 64 位元圖元缺少光柵輸出");
        source.insert(semicolon,")");
        source.insert(last+sizeof("return ")-1,convert+"(");
        source.replace(at+sizeof("vertex ")-1,native.size(),packed);
    }else{
        const auto input=compiler.raster_input_name();
        const auto declaration=native+" "+input+" [[stage_in]]";
        const auto at=source.find(declaration,start);
        if(at==source.npos || at>=body)throw std::invalid_argument("Metal 片段缺少光柵輸入");
        if(has_wire_fields){
            source.insert(body+1,"\n    "+native+" "+input+" = "+convert+"("+prefix+"in);\n");
            source.replace(at,declaration.size(),packed+" "+prefix+"in [[stage_in]]");
        }else{
            source.insert(body+1,"\n    "+native+" "+input+"{};\n");
            const auto after=at+declaration.size();
            if(source.compare(after,2,", ")==0)source.erase(at,declaration.size()+2);
            else if(at>=2 && source.compare(at-2,2,", ")==0)source.erase(at-2,declaration.size()+2);
            else source.erase(at,declaration.size());
        }
    }
    const auto& argument=output?native:packed;
    const auto& result=output?packed:native;
    const auto helper="static inline "+result+" "+convert+"(const "+argument+" value)\n{\n    "+
        result+" result{};\n"+transfer.str()+"    return result;\n}\n";
    source.replace(begin,end+2-begin,plain.str()+"};\n\n"+(has_wire_fields?wire.str()+"};\n\n"+helper:std::string{}));
}
