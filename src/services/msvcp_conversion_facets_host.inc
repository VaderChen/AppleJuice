{
    namespace cv=msvcp_conversion_facets;
    const unsigned ver=msvcp_detail::stream_version(service.family);
    if(const auto* entry=cv::find(ver,service.symbol,x86_)){
        const unsigned p=x86_?4U:8U;
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*p)};
        const auto kind=entry->kind;
        const auto op=entry->op;
        const bool factory=op==cv::Op::Category;
        const auto self=factory?0:(x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0));
        const auto arg=[&](unsigned i){return call(i+unsigned(!factory && !x86_));};
        const auto result=[&](std::uint64_t v)->std::optional<std::uint32_t>{call.return_to(state,v);return {};};
        if(kind>=cv::Kind::Ushort && cv::transfer(op)){
            const auto vector=self+2*p;
            const auto head=mem.count(vector);
            const auto page=ver==100?(head?mem.count(vector+4):0):(mem.count(vector+8)?0:head);
            msvcp_legacy_cvt::ConversionMemory access{mem,static_cast<std::uint32_t>(page),runtime_.errno_cell,{}};
            if(op==cv::Op::In)return result(static_cast<std::uint32_t>(msvcp_legacy_cvt::read_units(access,arg(0),arg(1),arg(2),arg(3),arg(4),arg(5),arg(6))));
            if(op==cv::Op::Out)return result(static_cast<std::uint32_t>(msvcp_legacy_cvt::write_units(access,arg(1),arg(2),arg(3),arg(4),arg(5),arg(6))));
            if(op==cv::Op::Unshift){mem.put_pointer(arg(3),arg(1));return result(0);}
            if(page)access.scratch=mem.count(arg(0));
            return result(static_cast<std::uint32_t>(msvcp_legacy_cvt::measure_bytes(access,arg(0),arg(1),arg(2),arg(3))));
        }
        if(const auto routine=cv::routine(ver,kind,op);!routine.empty()){
            const auto base=cv::image_address(routine,x86_);
            state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(routine)};
            return {};
        }
        if(factory && (!arg(0) || mem.pointer(arg(0))))return result(2);
        const auto& active=current_crt_locale(state,memory).categories[2];
        CrtLocaleCategory category=active;
        if(factory){
            memory.check(GuestAddress{arg(0)},p,Access::Write);
            category={};
            const auto imp=arg(1)?mem.pointer(arg(1)):0;
            if(imp)category=legacy_ctype_category(memory,mem.pointer(imp+4*p+8),active);
        }
        const auto size=cv::size(ver,kind,p);
        const auto facet=factory?allocate_heap(memory,size):self;
        if(factory && !facet){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
        try{
            memory.check(GuestAddress{facet},size,Access::Write);
            if(op!=cv::Op::Init){
                const auto symbol=msvcp_legacy_cvt::tables[static_cast<unsigned>(kind)];
                mem.put_pointer(facet,builtin_constant_address(service.family,symbol).value);
                memory.store(GuestAddress{facet+p},ver==110?32:mem.bits,factory?0:arg(1));
            }
            if(kind>=cv::Kind::Ushort){
                const GuestAddress vector{facet+2*p};
                if(ver==100)memory.store(vector,64,msvcp_locale_vectors::packed(category));
                else memory.write(vector,msvcp_locale_vectors::conversion(category));
            }
            if(factory)mem.put_pointer(arg(0),facet);
        }catch(...){if(factory)(void)free_heap(memory,facet,state);throw;}
        return result(factory?2:op==cv::Op::Init?0:facet);
    }
}
