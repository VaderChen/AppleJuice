if(const auto* e=msvcp_legacy_cvt::find(version,name);e || msvcp_legacy_cvt::deleting(service.family,x86_)>=0){
    using namespace msvcp_legacy_cvt;
    const auto ver=e?version:msvcp_detail::stream_version(name);
    const auto kind=e?e->kind:static_cast<Kind>(deleting(service.family,x86_));
    const auto size=2*l.p+(has_vector(ver,kind)?8:0);
    if(!e){
        const auto flags=a(0),allocation=object-((flags&2U)?l.p:0),count=(flags&2U)?ptr(allocation):1;
        if(count>(x86_?UINT32_MAX:UINT64_MAX)/size)throw HostCallFault("codecvt 陣列過大");
        if(count)memory.check(GuestAddress{object},count*size,Access::Write);
        for(auto i=count;i;--i)put(object+(i-1)*size,s.old_facet_table);
        if((flags&1U) && !free_heap(memory,allocation,state))throw HostCallFault("codecvt 配置無效");
        return done(object);
    }
    if(e->op==Op::Destroy){put(object,s.old_facet_table);return done(0);}
    if(e->op==Op::Max)return done(5);
    if(e->op==Op::Noconv || e->op==Op::Encoding)return done(0);
    if(!routine(e->op,ver).empty()){
        const auto vector=object+2*l.p;
        const auto page=memory.load(GuestAddress{vector},32)?static_cast<std::uint32_t>(memory.load(GuestAddress{vector+4},32)):0U;
        ConversionMemory access{{memory,bits},page,runtime_.errno_cell,{}};
        if(e->op==Op::In)return done(static_cast<std::uint32_t>(read_units(access,a(0),a(1),a(2),a(3),a(4),a(5),a(6))));
        if(e->op==Op::Out)return done(static_cast<std::uint32_t>(write_units(access,a(1),a(2),a(3),a(4),a(5),a(6))));
        if(e->op==Op::Length){
            if(ver==60)return done(static_cast<std::uint32_t>(measure_units(access,a(1),a(2),a(3))));
            if(page)access.scratch=static_cast<std::uint32_t>(memory.load(GuestAddress{a(0)},32));
            return done(static_cast<std::uint32_t>(measure_bytes(access,a(0),a(1),a(2),a(3))));
        }
        // Windows 碼頁無移位狀態。只輸出將轉換器復位所需的位元組，結尾的 NUL 不寫入。
        put(a(3),a(1));
        unsigned char bytes_out[8];
        const auto width=access.encode(0,bytes_out);
        if(!width)return done(2);
        if(a(2)<a(1) || a(2)-a(1)<width-1)return done(1);
        for(unsigned i=0;i+1<width;++i)access.write_byte(a(1)+i,bytes_out[i]);
        put(a(3),a(1)+width-1);return done(0);
    }
    const bool category=e->op==Op::Category;
    if(category && (ver==60 || !a(0) || ptr(a(0))))return done(2);
    const bool info=e->op==Op::Info || e->op==Op::Init;
    CrtLocaleCategory conversion;
    if(has_vector(ver,kind)){
        const auto& active=current_crt_locale(state,memory).categories[2];
        if(info)conversion=active;
        std::uint64_t label=0;
        if(e->op==Op::Named){
            label=a(0);
            if(!label){throw_msvc_exception(state,memory,service,MsvcExceptionKind::RuntimeError);return {};}
        }else if(category && ver==90 && a(1)){
            const auto imp=ptr(a(1));
            if(imp && imp!=s.global){
                const auto storage=imp+5*l.p+8;
                label=ptr(storage+16+l.p)<16?storage:ptr(storage);
            }
        }
        if(label){
            const auto text=ansi_to_utf16(read_ansi(memory,label,4095));
            auto value=std::u16string_view(text);
            if(value.starts_with(u"LC_")){
                const auto pos=value.find(u"LC_CTYPE=");
                value=pos==value.npos?std::u16string_view{}:value.substr(pos+9);
                value=value.substr(0,value.find(u';'));
            }
            conversion=windows_crt_locale(value).value_or(active);
        }
    }
    const auto table=builtin_constant_address(service.family,msvcp_legacy_cvt::tables[static_cast<unsigned>(kind)]);
    if(category)memory.check(GuestAddress{a(0)},l.p,Access::Write);
    const auto facet=category?allocate_heap(memory,size):object;
    if(!facet && category){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
    try{
        if(e->op!=Op::Init){
            memory.check(GuestAddress{facet},size,Access::Write);
            construct_facet(msvcp_streambuf::HostMemory{memory,bits},facet,l.p,table.value,
                e->op==Op::Construct?a(0):e->op==Op::Info || e->op==Op::Named?a(1):0);
        }
        if(has_vector(ver,kind))memory.store(GuestAddress{facet+2*l.p},64,msvcp_locale_vectors::packed(conversion));
        if(category)put(a(0),facet);
    }catch(...){if(category)(void)free_heap(memory,facet,state);throw;}
    return done(category?2:e->op==Op::Init || e->op==Op::Closure?0:facet);
}
