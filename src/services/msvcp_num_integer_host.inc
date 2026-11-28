if(service.family=="x64arm.msvc" && service.symbol=="ReadNumericField"){
    const auto ver=static_cast<unsigned>(call(0)),kind=static_cast<unsigned>(call(1)),slot=static_cast<unsigned>(call(2));
    const auto provider=std::ranges::find_if(msvcp_lockit::modules,[&](const auto& mod){return mod.version==ver && !mod.managed;});
    if(provider==std::end(msvcp_lockit::modules) || kind>=(ver==60?2U:3U) || ((slot<2 || slot>4) && slot!=11))
        throw HostCallFault("數值輸入 facet 的版本或槽號無效");
    Operation op;op.service=service;op.kind="number_field";op.started=true;
    op.stream_version=ver;op.number_kind=kind;op.element=kind?2:1;op.number_dll=provider->name;
    const unsigned p=x86_?4:8;const auto bits=static_cast<std::uint8_t>(8*p);
    const auto read=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto first=call(3),last=call(4);
    op.output=first;op.buffer=read(first);op.limit=read(last);
    op.time_cache=read(first+p);op.time_last_ready=!op.limit || (read(last+p)&255U);
    if(op.time_cache&255U)op.time_look=op.buffer?static_cast<int>((op.time_cache>>(op.element*8))&(kind?65535:255)):msvcp_time_get::end_of_input;
    op.ios=call(5);op.time_state=call(6);op.input_value=call(7);
    using Type=msvcp_detail::NumberType;
    op.numeric_value.type=slot==11?Type::Boolean:slot==4?Type::Floating32:Type::Floating64;
    op.scratch=allocate_heap(memory,160);
    if(!op.scratch){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
    memory.fill(GuestAddress{op.scratch},0,160);
    auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
    return resume_msvcp100(state,memory,token,0);
}
if(service.family=="x64arm.msvc" && service.symbol=="ThrowFieldBadCast"){
    throw_msvc_exception(state,memory,service,MsvcExceptionKind::LegacyBadCast);return {};
}
if(service.family=="x64arm.msvc" && (service.symbol=="LookupMoneyCtype" || service.symbol=="LookupFieldPunct" || (service.symbol=="LookupCtype" && call(0)==60))){
    const bool classification=service.symbol!="LookupFieldPunct";
    // 呼叫端持有 locale 鎖，直接使用該模組真正匯出的 id 與計數器。
    const auto ver=static_cast<unsigned>(call(0)),kind=static_cast<unsigned>(call(1));
    const auto imp=call(2);
    const auto family=std::ranges::find_if(msvcp_lockit::modules,[&](const auto& mod){return mod.version==ver && !mod.managed;});
    if(family==std::end(msvcp_lockit::modules) || kind>=3 || (ver==60 && kind==2))throw HostCallFault("數值語系 ABI 無效");
    const unsigned p=x86_?4:8;
    const auto bits=static_cast<std::uint8_t>(p*8);
    const auto ptr=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    static constexpr const char* names[]{"?id@?$numpunct@D@std@@2V0locale@2@A","?id@?$numpunct@G@std@@2V0locale@2@A","?id@?$numpunct@_W@std@@2V0locale@2@A"};
    auto& s=*msvcp100_;auto& runtime=s.runtimes[ver==120];
    const auto dll=family->name;
    auto id_cell=classification?msvcp_ctype_id(ver,kind):builtin_constant_address(dll,names[kind]);
    if(!id_cell.value && ver>=120)id_cell=GuestAddress{runtime.data14.at(names[kind])};
    const auto count=ver>=120?GuestAddress{runtime.id_count14}:builtin_constant_address(dll,msvcp_locale_ids::counter);
    if(!id_cell.value || !count.value)throw HostCallFault("找不到數值 facet 的 locale::id");
    if(!memory.mapped(id_cell) || !memory.mapped(count)){
        std::vector<std::uint64_t> loaded;
        load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(dll),0,loaded,{},&state);
    }
    const auto id=msvcp_locale_ids::facet_id(memory,id_cell,count,bits);
    const auto facet_at=[&](std::uint64_t loc){
        return id<ptr(loc+3*p)?ptr(ptr(loc+2*p)+id*p):std::uint64_t{};
    };
    auto facet=facet_at(imp);
    const auto global=ver<100?ptr(s.classic[msvcp_classic::row(ver)].current):ver==100?s.global:ver==110?s.stream_global11:runtime.global14;
    if(!facet && memory.load(GuestAddress{imp+4*p+4},8) && global && imp!=global)facet=facet_at(global);
    if(!facet){
        const auto classic=ver==60?ptr(s.classic[0].cell):0;
        const bool is_classic=imp==classic || (global==classic && memory.load(GuestAddress{imp+4*p+4},8));
        call.return_to(state,ver==60 && !is_classic?1:0);return {};
    }
    if(classification || (call(3)&255)){call.return_to(state,facet);return {};} // 浮點欄位即使不分組仍需要小數點。
    // 內建空分組不需建立暫時字串。舊版即使 grouping 為空仍可吃到分隔符，須另查欄位。
    const auto table=ptr(facet);
    bool builtin=false;
    if(ver<=90)builtin=table==builtin_constant_address(dll,msvcp_numpunct::vtables[kind]).value || table==s.punct_tables.at(ver)[kind];
    else if(ver>=110){
        const auto& tables=s.runtimes[ver<140].tables14[kind!=0];
        builtin=table==tables.numpunct || table==tables.numpunct_byname;
    }
    if(builtin){
        const auto group=ptr(facet+2*p);
        const unsigned width=kind?2U:1U;
        if(group && !memory.load(GuestAddress{group},8) && (ver>=80 || !memory.load(GuestAddress{facet+3*p+width},static_cast<std::uint8_t>(width*8))))facet=0;
    }
    call.return_to(state,facet);return {};
}
if(service.family=="x64arm.msvc" && service.symbol=="WithOutputStorage"){
    Operation op;op.service=service;op.kind="numeric_output_storage";op.output=call(0);op.count=call(1);op.floating=call(2)&255;
    const auto token=msvcp100_->next++;msvcp100_->operations.emplace(token,std::move(op));
    return resume_msvcp100(state,memory,token,0);
}
if(service.family=="x64arm.msvc" && (service.symbol=="WithFieldGrouping" || service.symbol=="WithOutputGrouping" || service.symbol=="WithOutputName")){
    Operation op;op.service=service;op.kind=service.symbol=="WithOutputGrouping"?"numeric_output_group":"integer_field";op.stream_version=static_cast<unsigned>(call(0));
    if(service.symbol=="WithOutputName"){
        op.kind="numeric_output_name";op.numeric_value.value=call(4)&255;
    }
    op.floating=service.symbol=="WithOutputGrouping" && (call(4)&255);
    op.element=call(1)?2:1;op.numeric_punct=call(2);op.output=call(3);op.numeric_allocations.reserve(2);
    const auto token=msvcp100_->next++;msvcp100_->operations.emplace(token,std::move(op));
    return resume_msvcp100(state,memory,token,0);
}
