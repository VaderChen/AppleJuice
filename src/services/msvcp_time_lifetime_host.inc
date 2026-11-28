// time_get 的物件版面、虛擬表與 _Getcat 引數隨 CRT 版本變化。
const auto* time_entry=msvcp_time_lifetime::binding(name,x86_);
const bool time_delete=msvcp_time_lifetime::deleting(service.family);
if((time_entry && time_entry->op!=msvcp_time_lifetime::Op::Format) || time_delete){
    using namespace msvcp_time_lifetime;
    const auto dll=time_delete?name:service.family;
    const bool writing=time_delete?service.family.starts_with("internal-msvcp-time-put-delete"):output(name);
    const unsigned ver=msvcp_detail::stream_version(dll);
    const auto& deleters=x86_?put_delete32:put_delete64;
    const unsigned kind=time_entry?time_entry->kind:writing?static_cast<unsigned>(std::ranges::find(deleters,service.family)-deleters.begin()):0;
    const unsigned size=writing?put_size(ver,kind,l.p):object_size(ver,l.p),name_count=writing?1:ver>=110?3:2;
    const bool wide_values=time_entry && time_entry->op==Op::WideValues;
    const auto time_category_from_name=[&](std::uint64_t address,unsigned category){
        if(!address)return CrtLocaleCategory{};
        const auto text=ansi_to_utf16(read_ansi(memory,address,4095));
        std::u16string_view selected=text;
        if(selected.starts_with(u"LC_")){
            const std::u16string_view prefix=category==5?u"LC_TIME=":u"LC_CTYPE=";
            while(!selected.empty() && !selected.starts_with(prefix)){
                const auto end=selected.find(u';');if(end==selected.npos)break;
                selected.remove_prefix(end+1);
            }
            if(selected.starts_with(prefix)){selected.remove_prefix(prefix.size());selected=selected.substr(0,selected.find(u';'));}
        }
        if(const auto found=windows_crt_locale(selected))return *found;
        return current_crt_locale(state,memory).categories[category];
    };
    const auto initialize_time_names=[&](std::uint64_t facet,const CrtLocaleCategory& calendar,const CrtLocaleCategory& conversion){
        const auto data=windows_crt_time_data(calendar);
        if(writing){
            // _Timevec 擁有可獨立修改的狹／寬字元時間資料；_Cvtvec 隨 VC 版號與字元特化而異。
            memory.check(GuestAddress{facet},size,Access::Write);
            auto image=crt_time::encode(data,calendar,l.p,crt_time::layout(crt_time::runtime(ver)));
            const auto prior=ptr(facet+2*l.p);
            const auto storage=allocate_heap(memory,image.bytes.size());
            if(!storage)throw std::bad_alloc{};
            try{
                image.relocate(storage);memory.write(GuestAddress{storage},image.bytes);
                if(put_conversion(ver,kind))memory.store(GuestAddress{facet+3*l.p},64,msvcp_locale_vectors::packed(conversion));
                put(facet+2*l.p,storage);
            }catch(...){(void)free_heap(memory,storage,state);throw;}
            if(prior)(void)free_heap(memory,prior,state);
            return;
        }
        const auto order=windows_crt_date_order(calendar);
        Msvcp100State::FacetLocale replacement{calendar,{}};
        replacement.resources.reserve(name_count);
        memory.check(GuestAddress{facet},size,Access::Write);
        try{
            for(unsigned i=0;i<name_count;++i){
                const auto text=i==2?std::u16string{u":AM:am:PM:pm"}:crt_time::name_list(data,i==0);
                std::vector<std::uint8_t> bytes;
                if(wide_values || (ver>=110 && kind==2))bytes=utf16_bytes(text);
                else{
                    auto encoded=windows_crt_encode(text,calendar.codepage);
                    if(!encoded)throw HostCallFault("無法轉換時間名稱的字碼頁");
                    if(kind==1 && ver<100){
                        // VC6 的 wchar_t 是 unsigned short，逐一把有號 char 傳給 btowc。
                        // VC7～9 的獨立 unsigned short 特化逐一零擴充輸入位元組。
                        std::u16string wide;
                        for(auto byte:*encoded)wide.push_back(ver==60 && byte>=0x80?char16_t{0xffff}:static_cast<char16_t>(byte));
                        bytes=utf16_bytes(wide);
                    }else if(kind){
                        // unsigned short 特化先取窄字串，再依 _Cvtvec 逐字轉換，遇到無效序列即結束。
                        std::u16string wide;
                        std::span<const std::uint8_t> remaining=*encoded;
                        while(!remaining.empty()){
                            const auto c=windows_crt_decode(remaining,conversion.codepage);
                            if(c.status!=CrtDecodedCharacter::Status::Complete || c.character>0xffff)break;
                            wide.push_back(static_cast<char16_t>(c.character));remaining=remaining.subspan(c.bytes);
                        }
                        bytes=utf16_bytes(wide);
                    }else{bytes=std::move(*encoded);bytes.push_back(0);}
                }
                const auto storage=allocate_heap(memory,bytes.size());
                if(!storage)throw std::bad_alloc{};
                replacement.resources.push_back(storage);memory.write(GuestAddress{storage},bytes);
            }
            auto& record=s.facet_locales[facet];
            for(unsigned i=0;i<name_count;++i)put(facet+(i+2)*l.p,replacement.resources[i]);
            const auto field=facet+(2+name_count)*l.p;
            if(ver!=60 && !wide_values)memory.store(GuestAddress{field},32,order);
            if(ver>=110)memory.write(GuestAddress{field+4},msvcp_locale_vectors::conversion(conversion));
            else if(ver>=71)memory.store(GuestAddress{field+4},64,msvcp_locale_vectors::packed(conversion));
            std::swap(record,replacement);
        }catch(...){
            for(const auto storage:replacement.resources)(void)free_heap(memory,storage,state);
            throw;
        }
        for(const auto storage:replacement.resources)(void)free_heap(memory,storage,state);
    };
    const auto tidy_time_names=[&](std::uint64_t facet){
        for(unsigned i=2;i<2+name_count;++i){
            const auto cell=facet+i*l.p;
            if(const auto storage=ptr(cell))(void)free_heap(memory,storage,state);
            put(cell,0);
        }
        s.facet_locales.erase(facet);
    };
    const auto base_facet=ver>=110?s.runtimes[ver<140].facet_table14:s.old_facet_table;
    const auto destroy=[&](std::uint64_t self){tidy_time_names(self);put(self,base_facet);};
    if(time_delete){
        const auto flags=a(0);
        const auto allocation=object-((flags&2U)?l.p:0);
        const auto n=(flags&2U)?ptr(allocation):1U;
        if(n>GuestMemory::maximum_capacity/size)throw HostCallFault("時間 facet 陣列長度超出客體範圍");
        if(n)memory.check(GuestAddress{object},n*size,Access::Write);
        for(auto i=n;i>0;--i)destroy(object+(i-1)*size);
        if((flags&1U) && !free_heap(memory,allocation,state))throw HostCallFault("時間 facet 配置無效");
        return done(object);
    }
    const auto op=time_entry->op;
    if(op==Op::Destroy){destroy(object);return done(0);}
    if(op==Op::Tidy){tidy_time_names(object);return done(0);}
    if(writing)select_crt_locale_context(memory,crt_time::runtime(ver));
    const auto& cats=current_crt_locale(state,memory).categories;
    if(op==Op::Init || wide_values){
        try{initialize_time_names(object,cats[5],cats[2]);}
        catch(const std::bad_alloc&){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
        return done(0);
    }
    if(op==Op::Category && (ver==60 || !a(0) || ptr(a(0))))return done(5);
    std::uint64_t label=0;
    if(op==Op::Named){
        label=a(0);
        if(!label){throw_msvc_exception(state,memory,service,MsvcExceptionKind::RuntimeError);return {};}
    }else if(op==Op::Category && ver>=90 && a(1)){
        const auto imp=ptr(a(1)+(ver==140?l.p:0U));
        if(imp){
            const auto locname=imp+4*l.p+8;
            if(ver!=90)label=ptr(locname);
            else if(imp!=s.global){
                const auto storage=locname+l.p;
                label=ptr(storage+16+l.p)<16?storage:ptr(storage);
            }
        }
    }
    const auto symbol=writing?put_vtables[kind]:vtables[kind==0?0:kind==2?1:2];
    auto provider=dll;
    if(dll=="msvcp120_app.dll")provider="msvcp120.dll";
    if(dll=="msvcp_win.dll" && (writing || kind!=1))provider="msvcp140.dll";
    const auto published=builtin_constant_address(provider,symbol);
    if(published.value && !memory.mapped(published)){
        std::vector<std::uint64_t> created;
        load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(provider),0,created,{},&state);
    }
    const auto table=published.value?published.value:(writing?s.put_time_tables:s.time_tables).at(ver)[kind];
    const auto refcount=op==Op::Info || op==Op::Named?a(1):op==Op::Construct?a(0):0;
    const auto calendar=op==Op::Info?cats[5]:time_category_from_name(label,5);
    const auto conversion=op==Op::Info?cats[2]:time_category_from_name(label,2);
    const bool allocate=op==Op::Category;
    if(allocate)memory.check(GuestAddress{a(0)},l.p,Access::Write);
    const auto facet=allocate?allocate_heap(memory,size):object;
    try{
        if(allocate && !facet)throw std::bad_alloc{};
        memory.check(GuestAddress{facet},size,Access::Write);
        if(allocate)memory.fill(GuestAddress{facet},0,size);
        put(facet,table);memory.store(GuestAddress{facet+l.p},ver>=110?32:bits,refcount);
        if(writing)put(facet+2*l.p,0);
        initialize_time_names(facet,calendar,conversion);
        if(allocate)put(a(0),facet);
    }catch(const std::bad_alloc&){
        if(allocate && facet)(void)free_heap(memory,facet,state);
        throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};
    }catch(...){
        if(allocate && facet)(void)free_heap(memory,facet,state);
        throw;
    }
    return done(allocate?5:op==Op::Closure?0:facet);
}
