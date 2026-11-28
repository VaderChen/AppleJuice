// 舊版 _Ctypevec 由物件本身記錄所有權，客體可以直接更換遮罩表和釋放旗標。
void WindowsServices::init_legacy_ctype(GuestState& cpu,GuestMemory& memory,
        std::uint64_t facet,unsigned ver,msvcp_ctype_lifetime::Kind kind,const CrtLocaleCategory& category,
        bool table_ctor,std::uint64_t replacement,bool take_ownership){
    using namespace msvcp_ctype_lifetime;
    const auto ctype60_cell=msvcp100_->ctype60_cell;
    const unsigned p=x86_?4:8;
    const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*p)};
    const auto vec=facet+2*p,table_at=vec+8;
    if(category==current_crt_locale(cpu,memory).categories[2]){
        msvcp_ctype_vector(cpu,memory,vec,true);
    }else{
        const auto& masks=windows_crt_character_table(category).masks;
        const auto table=allocate_heap(memory,512);
        if(!table)throw std::bad_alloc{};
        memory.write(GuestAddress{table},std::span(reinterpret_cast<const std::uint8_t*>(masks.data()+1),512));
        memory.store(GuestAddress{vec},64,msvcp_locale_vectors::packed(category));
        mem.put_pointer(table_at,table);mem.put_count(table_at+p,1);
    }
    if(ver!=60 && wide(kind))memory.store(GuestAddress{table_at+2*p},64,msvcp_locale_vectors::packed(category));
    if(kind!=Kind::Char)return;
    if(ver==60 && !mem.pointer(ctype60_cell)){
        const auto hook=resolve("msvcp60.dll","?_Term@?$ctype@D@std@@KAXXZ").value;
        const auto registry=legacy_crt_exit_state(cpu,memory,"msvcrt.dll");
        if(nested_service(cpu,memory,"crt","_register_onexit_function",{registry.value,hook})){
            if(mem.count(table_at+p))(void)free_heap(memory,mem.pointer(table_at),cpu);
            throw std::bad_alloc{};
        }
        mem.put_pointer(ctype60_cell,mem.pointer(table_at));mem.put_count(table_at+p,0);
    }
    if(table_ctor && (replacement || ver==60)){
        if(mem.count(table_at+p))(void)free_heap(memory,mem.pointer(table_at),cpu);
        mem.put_pointer(table_at,replacement?replacement:mem.pointer(ctype60_cell));
        mem.put_count(table_at+p,replacement && take_ownership?(ver==60?1U:UINT32_MAX):0U);
    }
}
