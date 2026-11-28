{
    namespace ct=msvcp_ctype_lifetime;
    const int deleted=ct::deletion(service.family,x86_);
    const auto dll=deleted>=0?service.symbol:service.family;
    const auto ver=msvcp_detail::stream_version(dll);
    const auto* entry=ct::find(ver,service.symbol,x86_);
    if(entry || deleted>=0){
        using ct::Kind;using ct::Op;
        const unsigned p=x86_?4:8;
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*p)};
        auto& shared=*msvcp100_;
        const bool member=deleted>=0 || entry->member;
        const auto self=member?(x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0)):0;
        const auto arg=[&](unsigned i){return call(i+unsigned(member && !x86_));};
        const auto result=[&](std::uint64_t v)->std::optional<std::uint32_t>{call.return_to(state,v);return {};};
        const auto kind=entry?entry->kind:static_cast<Kind>(deleted);
        const auto op=entry?entry->op:Op::Destroy;
        const auto size=ct::size(kind,p,ver);
        if(op==Op::Term){
            if(auto table=mem.pointer(shared.ctype60_cell))(void)free_heap(memory,table,state);
            return result(0);
        }
        if(op==Op::Classic && mem.pointer(shared.ctype60_cell))return result(mem.pointer(shared.ctype60_cell));
        if(op==Op::Category && (ver==60 || !arg(0) || mem.pointer(arg(0))))return result(2);
        const auto tidy=[&](std::uint64_t facet){
            if(ver>=110){
                if(kind!=Kind::Base)ct::tidy_modern(mem,facet,p,shared.runtimes[ver!=140].ctype_masks14,
                        [&](std::uint64_t resource){(void)free_heap(memory,resource,state);});
                shared.facet_locales.erase(facet);
            }else if(kind!=Kind::Base){
                const auto table=facet+2*p+8;
                if(mem.count(table+p)){
                    (void)free_heap(memory,mem.pointer(table),state);
                    mem.put_count(table+p,0);
                }
            }
        };
        if(op==Op::Tidy){tidy(self);return result(0);}
        if(op==Op::Destroy){
            const unsigned flags=deleted>=0?static_cast<unsigned>(arg(0)):0;
            const auto allocation=self-((flags&2U)?p:0);
            const auto count=flags&2U?mem.pointer(allocation):1;
            if(count>GuestMemory::maximum_capacity/size)throw HostCallFault("ctype 物件陣列長度無效");
            if(count)memory.check(GuestAddress{self},count*size,Access::Write);
            for(auto n=count;n;){
                const auto object=self+(--n)*size;
                tidy(object);mem.put_pointer(object,ver>=110?shared.runtimes[ver!=140].facet_table14:shared.old_facet_table);
            }
            if(flags&1U)(void)free_heap(memory,allocation,state);
            return result(deleted>=0?self:0);
        }
        CrtLocaleCategory category;
        const auto& active=current_crt_locale(state,memory).categories[2];
        if(op==Op::Info || op==Op::Init)category=active;
        if(op==Op::Named || (op==Op::Category && ver>=90 && arg(1))){
            std::uint64_t label;
            if(op==Op::Named){
                label=arg(0);
                if(!label){throw_msvc_exception(state,memory,service,MsvcExceptionKind::RuntimeError);return {};}
            }else{
                const auto imp=mem.pointer(arg(1));
                if(ver==100)label=imp?mem.pointer(imp+4*p+8):0;
                else{
                    const auto storage=imp+5*p+8;
                    label=mem.pointer(storage+16+p)<16?storage:mem.pointer(storage);
                }
            }
            category=legacy_ctype_category(memory,label,active);
        }
        if(op==Op::Category)memory.check(GuestAddress{arg(0)},p,Access::Write);
        const bool factory=op==Op::Category;
        const bool classic=op==Op::Classic;
        const auto facet=factory || classic?allocate_heap(memory,size):self;
        try{
            if((factory || classic) && !facet)throw std::bad_alloc{};
            memory.check(GuestAddress{facet},size,Access::Write);
            if(op!=Op::Init){
                mem.put_pointer(facet,builtin_constant_address(dll,ct::tables[static_cast<unsigned>(kind)]).value);
                const bool with_table=op==Op::Construct && kind==Kind::Char;
                const auto refs=op==Op::Info || op==Op::Named?arg(1):op==Op::Construct?arg(with_table?2:0):0;
                mem.put_pointer(facet+p,refs);
            }
            if(kind!=Kind::Base){
                const bool table_ctor=kind==Kind::Char && (op==Op::Construct || op==Op::Closure);
                init_legacy_ctype(state,memory,facet,ver,kind,category,table_ctor,
                    table_ctor && op==Op::Construct?arg(0):0,table_ctor && op==Op::Construct && (arg(1)&255));
            }
            if(factory)mem.put_pointer(arg(0),facet);
            if(classic){
                tidy(facet);(void)free_heap(memory,facet,state);
                return result(mem.pointer(shared.ctype60_cell));
            }
        }catch(const std::bad_alloc&){
            if((factory || classic) && facet)(void)free_heap(memory,facet,state);
            throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};
        }catch(...){if((factory || classic) && facet)(void)free_heap(memory,facet,state);throw;}
        return result(factory?2:op==Op::Closure || op==Op::Init?0:facet);
    }
}
