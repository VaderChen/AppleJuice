auto& profile=s.classic[msvcp_classic::row(ver)];
profile.object=runtime_allocate(memory,{},2*l.p);
profile.current=ver==60?builtin_constant_address(dll,msvcp_classic::current_cell[!x86_]).value:profile.object+l.p;
profile.cell=builtin_constant_address(dll,msvcp_classic::classic_cell[!x86_]).value;
profile.table=runtime_allocate(memory,{},2*l.p)+l.p;
put(profile.table,resolve(msvcp_classic::deletion[!x86_],dll).value);
msvc_rtti::Shape locimp_shape;
locimp_shape.bases={{".?AV_Locimp@locale@std@@",1},{".?AVfacet@locale@std@@",0}};
rtti_tables.emplace_back(profile.table-l.p,rtti.add(locimp_shape));
const auto image=msvcp_classic::image_address(x86_);
const auto bindings=image+runtime_.builtin_images.at(image).export_names.at("classic_contexts");
const auto init_name=x86_?"?_Init@locale@std@@CAPAV_Locimp@12@XZ":"?_Init@locale@std@@CAPEAV_Locimp@12@XZ";
const std::array<std::uint64_t,6> links{profile.current,profile.object,profile.cell,host_service_stub(dll,init_name).value,
    ver==60?resolve(dll,x86_?"??0_Lockit@std@@QAE@XZ":"??0_Lockit@std@@QEAA@XZ").value:0,
    ver==60?resolve(dll,x86_?"??1_Lockit@std@@QAE@XZ":"??1_Lockit@std@@QEAA@XZ").value:0};
for(unsigned i=0;i<links.size();++i){
    const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(links[i]);
    memory.initialize_readonly(GuestAddress{bindings+(msvcp_classic::row(ver)*links.size()+i)*l.p},std::span(bytes).first(l.p));
}
