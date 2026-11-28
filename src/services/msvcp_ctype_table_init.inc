const auto& classic_image=runtime_.builtin_images.at(msvcp_classic::image_address(x86_));
const auto classic_base=msvcp_classic::image_address(x86_);
const auto binding=[&](std::string_view name,unsigned slot,std::uint64_t value){
    const auto at=classic_base+classic_image.export_names.at(std::string(name))+slot*l.p;
    const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(value);
    memory.initialize_readonly(GuestAddress{at},std::span(bytes).first(l.p));
};
if(ver==60){
    s.ctype60_cell=x86_?runtime_allocate(memory,{},l.p):builtin_constant_address(dll,msvcp_ctype_lifetime::cltab[1]).value;
    binding("ctype60_conversions",0,resolve("msvcrt.dll","btowc").value);
    binding("ctype60_conversions",1,resolve("msvcrt.dll","wctob").value);
}
for(unsigned k=0;k<msvcp_ctype_lifetime::kinds(ver);++k){
    using namespace msvcp_ctype_lifetime;
    const auto kind=static_cast<Kind>(k);
    const auto count=slots(ver,kind);
    const auto tab=runtime_allocate(memory,{},(1+count)*l.p)+l.p;
    s.ctype_tables[ver][k]=tab;
    if(ver>=110){
        const auto& modern=s.runtimes[ver!=140];
        const auto& types=modern.tables14[k>=2];
        const auto original=k==0?modern.ctype_base14:k==2?types.ctype16:types.ctype;
        memory.move(GuestAddress{tab},GuestAddress{original},count*l.p);
        put(tab,resolve(deleters[k][!x86_],dll).value);
        const auto type=k==0?std::string(".?AUctype_base@std@@"):std::string(".?AV?$ctype@")+(k==1?"D":k==2?"G":"_W")+"@std@@";
        const auto shape=k==0?msvcp_detail::facet_shape(type,l.p):msvcp_detail::facet_shape(type,l.p,".?AUctype_base@std@@");
        rtti_tables.emplace_back(tab-l.p,rtti.add(shape));
        continue;
    }
    put(tab,resolve(deleters[k][!x86_],dll).value);
    msvc_rtti::Shape shape;
    if(kind!=Kind::Base)shape.bases.push_back({std::string(".?AV?$ctype@")+(k==1?"D":k==2?"G":"_W")+"@std@@",2});
    shape.bases.push_back({".?AUctype_base@std@@",1});shape.bases.push_back({".?AVfacet@locale@std@@",0});
    rtti_tables.emplace_back(tab-l.p,rtti.add(shape));
    if(kind==Kind::Base)continue;
    if(ver!=60){
        const auto it=std::ranges::find_if(entries,[&](const Entry& e){return e.kind==kind && e.op==Op::Category && ver>=e.first && ver<=e.last;});
        binding("ctype_factories",(msvcp_classic::row(ver)-1)*3+k-1,host_service_stub(dll,x86_?it->win32:it->win64).value);
    }
    const auto wide=msvcp_ctype_lifetime::wide(kind);
    if(wide)set_classification(tab+l.p,true);
    auto slot=wide?5U:1U;
    const std::string prefix=wide?"guest_ctype_wide_do_":"guest_ctype_byte_do_";
    const auto set=[&](std::string name){put(tab+slot++*l.p,ctype_entry(prefix+name));};
    for(auto method:{"lower_range_old","lower_old","upper_range_old","upper_old"})set(method);
    if(ver==60 && !wide)continue;
    for(const std::string_view op:{"widen","narrow"}){
        if(ver==60){
            const auto root="ctype60_do_"+std::string(op);
            for(const auto& method:{root+"_range",root})put(tab+slot++*l.p,classic_base+classic_image.export_names.at(method));
        }else{
            const std::string suffix=wide?"_old":"_plain";
            set(std::string(op)+"_range"+suffix);set(std::string(op)+suffix);
            if(ver==80 || ver==90)set(std::string(op)+"_s");
        }
    }
}
