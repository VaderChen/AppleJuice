// 舊版 numpunct 的成員版面相同，寬字元轉碼、預設千分位及 _Getcat ABI 隨版本變化。
if(const auto* e=version && version<=90?msvcp_numpunct::binding(name,x86_):nullptr;e || msvcp_numpunct::deleting(service.family)){
    using msvcp_numpunct::Op;
    const unsigned size=6*l.p;
    const auto destroy=[&](std::uint64_t facet){
        for(const auto offset:{2U,4U,5U})if(const auto block=ptr(facet+offset*l.p))(void)free_heap(memory,block,state);
        put(facet,s.old_facet_table);
    };
    if(!e){
        const auto flags=a(0),allocation=object-((flags&2U)?l.p:0U),count=(flags&2U)?ptr(allocation):1;
        if(count>GuestMemory::maximum_capacity/size)throw HostCallFault("數值標點 facet 陣列長度無效");
        if(count)memory.check(GuestAddress{object},count*size,Access::Write);
        for(auto i=count;i;--i)destroy(object+(i-1)*size);
        if((flags&1U) && !free_heap(memory,allocation,state))throw HostCallFault("數值標點 facet 陣列配置無效");
        return done(object);
    }
    if(e->op==Op::Destroy){destroy(object);return done(0);}
    const bool create=e->op==Op::Category;
    if(create && (version==60 || !a(0) || ptr(a(0))))return done(4);
    if(create)memory.check(GuestAddress{a(0)},l.p,Access::Write);
    const bool info=e->op==Op::Info || e->op==Op::Init;
    const auto& active=current_crt_locale(state,memory).categories;
    auto numeric=info?active[4]:CrtLocaleCategory{},conversion=info?active[2]:CrtLocaleCategory{};
    std::uint64_t label_address=0;
    if(e->op==Op::Named){
        if(!a(0)){throw_msvc_exception(state,memory,service,MsvcExceptionKind::RuntimeError);return {};}
        label_address=a(0);
    }else if(create && version==90 && a(1)){
        const auto imp=ptr(a(1));
        if(imp && imp!=s.global){
            const auto storage=imp+5*l.p+8;
            label_address=ptr(storage+16+l.p)<16?storage:ptr(storage);
        }
    }
    if(label_address){
        const auto label=ansi_to_utf16(read_ansi(memory,label_address,4095));
        const auto category=[&](std::u16string_view key,const CrtLocaleCategory& fallback){
            std::u16string_view text=label;
            if(text.starts_with(u"LC_")){
                while(!text.starts_with(key)){
                    const auto split=text.find(u';');if(split==text.npos)return fallback;
                    text.remove_prefix(split+1);
                }
                text.remove_prefix(key.size());text=text.substr(0,text.find(u';'));
            }
            return windows_crt_locale(text).value_or(fallback);
        };
        numeric=category(u"LC_NUMERIC=",active[4]);conversion=category(u"LC_CTYPE=",active[2]);
    }
    const bool defaults=version==90 && (create || ((info || e->op==Op::Named) && (a(e->op==Op::Init?1:2)&255)));
    const auto values=defaults?CrtNumericData{}:windows_crt_numeric(numeric);
    const auto character=[&](std::u16string_view text)->std::uint16_t{
        if(text.empty())return 0;
        const auto encoded=windows_crt_encode(text,numeric.codepage);
        const std::uint8_t byte=encoded && !encoded->empty()?encoded->front():static_cast<std::uint8_t>('?');
        if(e->kind==0 || (e->kind==1 && version!=60))return byte;
        if(version<=70 && byte>=128)return 0xffff;
        const auto decoded=windows_crt_decode(std::span(&byte,1),conversion.codepage);
        if(decoded.status!=CrtDecodedCharacter::Status::Complete || decoded.character>0xffff)return version<=70?0xffff:0;
        return static_cast<std::uint16_t>(decoded.character);
    };
    const auto decimal=character(values.decimal);
    const auto thousands=character(values.thousands);
    const bool comma=defaults || (version>=80 && (e->op==Op::Construct || e->op==Op::Closure || create) && !thousands);
    const auto table=builtin_constant_address(service.family,msvcp_numpunct::vtables[e->kind]);
    if(e->op!=Op::Init && !memory.mapped(table)){
        std::vector<std::uint64_t> loaded;
        load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(service.family),0,loaded,{},&state);
    }
    const auto facet=create?allocate_heap(memory,size):object;
    try{
        if(create && !facet)throw std::bad_alloc{};
        memory.check(GuestAddress{facet},size,Access::Write);
        if(e->op!=Op::Init){
            put(facet,table.value);
            put(facet+l.p,e->op==Op::Construct?a(0):e->op==Op::Info || e->op==Op::Named?a(1):0);
        }
        initialize_msvcp_punctuation(memory,state,facet,e->kind?2U:1U,values.grouping,decimal,comma?',':thousands);
        if(create)put(a(0),facet);
    }catch(const std::bad_alloc&){
        if(create && facet)(void)free_heap(memory,facet,state);
        throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};
    }catch(...){if(create && facet)(void)free_heap(memory,facet,state);throw;}
    return done(create?4:e->op==Op::Init || e->op==Op::Closure?0:facet);
}
