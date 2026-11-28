// _Getcat 僅在輸出槽為空時走到此處；物件與虛擬表就緒後才發布位址。
if(service.family=="x64arm.msvc" && service.symbol=="CreateNumericFacet"){
    const unsigned ver=static_cast<unsigned>(call(0)),type=static_cast<unsigned>(call(1)),p=x86_?4:8;
    const auto cell=call(2),locale=call(3);
    const bool money=ver<=90 && type>=6 && type<12;
    const bool messages=ver<=90 && type>=12 && type<15;
    const bool collate=ver<=90 && type>=15 && type<18;
    const unsigned category_number=collate?1:messages?6:money?3:4;
    if(ver==60 || std::ranges::find(msvcp_numeric_lifetime::versions,ver)==msvcp_numeric_lifetime::versions.end() ||
       (!money && !messages && !collate && type>=msvcp_numeric_lifetime::types(ver)))throw HostCallFault("不支援的數值 facet 版面");
    const auto bits=static_cast<std::uint8_t>(8*p);
    const auto ptr=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    if(!cell || ptr(cell)){call.return_to(state,category_number);return {};}
    memory.check(GuestAddress{cell},p,Access::Write);
    const auto dll="msvcp"+std::to_string(ver)+".dll";
    const auto money_base=msvcp_numeric_lifetime::money_image_address(x86_);
    const auto row=static_cast<unsigned>(std::ranges::find(msvcp_numeric_lifetime::versions,ver)-msvcp_numeric_lifetime::versions.begin());
    const auto numeric_base=msvcp_numeric_lifetime::image_address(x86_);
    const auto table=collate?builtin_constant_address(dll,msvcp_collate::tables[type-15]):
        messages?GuestAddress{numeric_base+runtime_.builtin_images.at(numeric_base).export_names.at("message_tables")+((row*4+type-12)*5+1)*p}:
        money?GuestAddress{money_base+runtime_.builtin_images.at(money_base).export_names.at(type<9?"money_tables":"money_input_tables")+((row*3+type%3)*4+1)*p}:
        builtin_constant_address(dll,msvcp_numeric_lifetime::vtables[type]);
    if(!memory.mapped(table)){
        std::vector<std::uint64_t> loaded;
        load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(dll),0,loaded,{},&state);
    }
    const bool conversion=collate || (!messages && ver>=71 && ver<=100);
    CrtLocaleCategory category{};
    if(ver>=90 && locale && !messages && !collate){
        const auto imp=ptr(locale);
        if(imp){
            const auto field=imp+4*p+8;
            // VC9 的名稱為 basic_string，VC10 起改用 _Yarn。相容層的共用 C 語系沒有 VC9 字串。
            const auto name=ver!=90 || imp==msvcp100_->global?ptr(field):
                (ptr(field+p+16+p)<16?field+p:ptr(field+p));
            if(name && conversion){
                auto text=ansi_to_utf16(read_ansi(memory,name,4095));
                if(text.starts_with(u"LC_")){
                    const auto start=text.find(u"LC_CTYPE=");
                    if(start!=text.npos){const auto end=text.find(u';',start);text=text.substr(start+9,end==text.npos?end:end-start-9);}
                }
                if(const auto value=windows_crt_locale(text))category=*value;
                else{select_crt_locale_context(memory,crt_time::runtime(ver));category=current_crt_locale(state,memory).categories[2];}
            }
        }
    }
    const unsigned size=2*p+(conversion?8:0);
    const auto object=allocate_heap(memory,size);
    if(!object){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
    try{
        memory.fill(GuestAddress{object},0,size);
        memory.store(GuestAddress{object},bits,table.value);
        if(conversion)memory.store(GuestAddress{object+2*p},64,collate?memory.load(GuestAddress{locale},64):msvcp_locale_vectors::packed(category));
        memory.store(GuestAddress{cell},bits,object);
    }catch(...){(void)free_heap(memory,object,state);throw;}
    call.return_to(state,category_number);return {};
}
