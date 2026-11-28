// 從同版 streambuf 複製繼承槽，只替換 stringbuf 自身覆寫的方法。
for(const auto& module:msvcp_lockit::modules){
    const auto symbols=msvcp_stringbuf::own_tables(module.name);
    if(symbols.empty() || (!x86_ && (module.version==70 || module.version==71)))continue;
    const auto ver=module.version,words=msvcp_streambuf::virtual_slot(ver,14)+1;
    const auto& inherited=s.stream_tables.at(ver==80?90:ver);
    for(unsigned unit=0;unit<msvcp_stringbuf::unit_count(ver);++unit){
        const auto target=runtime_allocate(memory,{},(words+1)*l.p)+l.p;
        s.stringbuf_tables[ver][unit]=target;
        const std::string element(msvcp_streambuf::unit_codes[unit]);
        const auto type=std::string(symbols[unit].substr(4,symbols[unit].size()-7));
        msvc_rtti::Shape shape;
        shape.bases={{".?AV"+type,1},{msvcp_detail::typed_stream("streambuf",element),0}};
        rtti_tables.emplace_back(target-l.p,rtti.add(shape));
        put(target,resolve(msvcp_stringbuf::deleters[unit][!x86_],module.name).value);
        for(unsigned slot=1;slot<words;++slot)put(target+slot*l.p,inherited[unit][slot+1]);
        for(const auto& method:msvcp_stringbuf::entries()){
            if(method.win32!=x86_ || method.version!=ver || method.owner!=msvcp_stringbuf::Owner::Buffer ||
               method.name.find("?$basic_stringbuf@"+element+"U?")==std::string::npos)continue;
            using msvcp_stringbuf::Method;
            unsigned slot;
            switch(method.method){
            case Method::Overflow:slot=3;break;
            case Method::Putback:slot=4;break;
            case Method::Underflow:slot=6;break;
            case Method::Seekoff:slot=10;break;
            case Method::Seekpos:slot=11;break;
            default:continue;
            }
            put(target+msvcp_streambuf::virtual_slot(ver,slot)*l.p,resolve(module.name,method.name).value);
        }
    }
    const unsigned units=msvcp_stringbuf::unit_count(ver);
    const auto stream_table=[&](unsigned index,std::string_view symbol,bool file){
        const auto owner=static_cast<msvcp_stringbuf::Owner>(index/units);
        const auto unit=msvcp_streambuf::unit_codes[index%units];
        const auto root=std::string(".?AV")+std::string(symbol.substr(4,symbol.size()-7));
        const bool both=owner==msvcp_stringbuf::Owner::Both;
        msvc_rtti::Shape shape;
        shape.offset=file?msvcp_fstream::ios_displacement(owner,false,ver,l.p):msvcp_stringbuf::ios_offset(owner,ver,l.p);
        shape.flags=both?3U:0U;
        shape.bases.push_back({root});
        if(both)shape.bases.push_back({msvcp_detail::typed_stream("iostream",std::string(unit))});
        const auto side=[&](std::string_view name,unsigned member){
            const unsigned ios_children=ver==60?1:2;
            shape.bases.push_back({msvcp_detail::typed_stream(name,std::string(unit)),1+ios_children,static_cast<int>(member)});
            shape.bases.push_back({msvcp_detail::typed_stream("ios",std::string(unit)),ios_children,0,0,4,80});
            shape.bases.push_back({".?AVios_base@std@@",ios_children-1,0,0,4});
            if(ver!=60)shape.bases.push_back({".?AV?$_Iosb@H@std@@",0,static_cast<int>(l.p),0,4});
        };
        if(owner!=msvcp_stringbuf::Owner::Output)side("istream",0);
        if(owner!=msvcp_stringbuf::Owner::Input)side("ostream",both?2*l.p:0);
        shape.bases[0].children=static_cast<unsigned>(shape.bases.size()-1);
        if(both)shape.bases[1].children=shape.bases[0].children-1;
        const auto target=runtime_allocate(memory,{},2*l.p)+l.p;
        if(file)s.fstream_tables[ver][index-units]=target;
        else s.stringbuf_tables[ver][index]=target;
        rtti_tables.emplace_back(target-l.p,rtti.add(shape));
        put(target,resolve(file?msvcp_fstream::deleters[!x86_]:msvcp_stringbuf::stream_delete[!x86_],module.name).value);
    };
    for(unsigned i=units;i<symbols.size();++i)stream_table(i,symbols[i],false);
    const auto files=msvcp_fstream::tables(module.name);
    for(unsigned i=0;i<files.size();++i)stream_table(i+units,files[i],true);
}
