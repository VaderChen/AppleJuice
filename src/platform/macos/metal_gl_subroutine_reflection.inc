static constexpr std::array gl_subroutine_shader_stages{0x8b31U,0x8e88U,0x8e87U,0x8dd9U,0x8b30U,0x91b9U};

struct GlSubroutineResource {
    const GlslSubroutineUniform* uniform{};
    unsigned element{};
    unsigned array_size()const{return uniform->dimensions.empty()?1:uniform->dimensions.back();}
    unsigned location()const{return uniform->location+element;}
    std::string name()const{
        auto result=uniform->name;
        auto remaining=element;
        auto stride=uniform->count;
        for(const auto extent:uniform->dimensions){
            stride/=extent;
            result+="["+std::to_string(remaining/stride)+"]";
            remaining%=stride;
        }
        return result;
    }
};

static unsigned gl_subroutine_resource_count(const GlslSubroutineLayout& layout){
    unsigned count=0;
    for(const auto& uniform:layout.uniforms)
        count+=uniform.dimensions.empty()?1:uniform.count/uniform.dimensions.back();
    return count;
}

static GlSubroutineResource gl_subroutine_resource(const GlslSubroutineLayout& layout,unsigned index){
    for(const auto& uniform:layout.uniforms){
        const auto extent=uniform.dimensions.empty()?1:uniform.dimensions.back();
        const auto count=uniform.count/extent;
        if(index<count)return {&uniform,index*extent};
        index-=count;
    }
    return {};
}

static std::optional<unsigned> gl_subroutine_element(const GlslSubroutineUniform& uniform,std::string_view name){
    if(!name.starts_with(uniform.name))return {};
    name.remove_prefix(uniform.name.size());
    unsigned element=0;
    for(std::size_t i=0;i<uniform.dimensions.size();++i){
        const auto extent=uniform.dimensions[i];
        if(name.empty() && i+1==uniform.dimensions.size())return element*extent;
        if(name.size()<3 || name.front()!='[')return {};
        const auto end=name.find(']');
        if(end==std::string_view::npos || (end>2 && name[1]=='0'))return {};
        unsigned index{};
        const auto parsed=std::from_chars(name.data()+1,name.data()+end,index);
        if(parsed.ec!=std::errc{} || parsed.ptr!=name.data()+end || index>=extent)return {};
        element=element*extent+index;
        name.remove_prefix(end+1);
    }
    if(!name.empty())return {};
    return element;
}

static const GlslSubroutineLayout& gl_subroutine_layout(const GlProgram& program,unsigned type){
    static const GlslSubroutineLayout empty;
    if(!program.linked)return empty;
    const auto stage=std::ranges::find_if(program.stages,[type](const auto& item){return item.reflection.stage==type;});
    return stage==program.stages.end()?empty:stage->reflection.subroutines;
}
