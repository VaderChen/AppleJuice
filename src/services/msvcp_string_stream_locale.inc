if(service.family==msvcp_cvt_links::lookup || service.family==msvcp_string_stream::lookup || service.family==msvcp_string_stream::release){
    const bool codecvt=service.family==msvcp_cvt_links::lookup;
    const bool release=service.family==msvcp_string_stream::release;
    const auto dll=service.symbol;
    const auto ver=msvcp_detail::stream_version(dll);
    const unsigned p=x86_?4:8,kind=release?0:static_cast<unsigned>(call(1));
    if(!release && ver>=100 && kind<3){
        const auto bits=static_cast<std::uint8_t>(8*p);
        const auto loc=memory.load(GuestAddress{call(0)+msvcp_ios::Layout{p,ver}.locale()},bits);
        const auto imp=memory.load(GuestAddress{loc+(ver==140?p:0)},bits);
        const auto lock=resolve("crt","_lock_locales"),unlock=resolve("crt","_unlock_locales");
        return nested_continuation(state,memory,"basic_ios ctype",
            [=,this](GuestState& cpu,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                (void)co_await service_callback::call_value(lock.value,{});
                std::exception_ptr fault;
                std::uint64_t facet{};
                try{facet=co_await service_callback::call_value(resolve("x64arm.msvc","LookupCtype").value,{ver,kind,imp});}
                catch(...){fault=std::current_exception();}
                (void)co_await service_callback::call_value(unlock.value,{});
                if(fault)std::rethrow_exception(fault);
                if(facet<=1)throw_msvc_exception(cpu,m,service,facet?MsvcExceptionKind::RuntimeError:MsvcExceptionKind::BadAlloc);
                else WindowsCall(cpu,m,service).return_to(cpu,facet);
                co_return std::nullopt;
            });
    }
    if(!ver || ver>90 || kind>=(ver==60?2U:3U))throw HostCallFault("未知的舊版串流 ctype");
    const auto source=release?0:call(0);
    const Layout layout(x86_,false,kind?2:1,true,false,ver);
    auto& profile=msvcp100_->classic[msvcp_classic::row(ver)];
    const auto lock=ver==60?resolve(dll,x86_?"??0_Lockit@std@@QAE@XZ":"??0_Lockit@std@@QEAA@XZ"):resolve("crt","_lock_locales");
    const auto unlock=ver==60?resolve(dll,x86_?"??1_Lockit@std@@QAE@XZ":"??1_Lockit@std@@QEAA@XZ"):resolve("crt","_unlock_locales");
    return nested_continuation(state,memory,"string stream ctype",
        [=,this,&profile](GuestState& cpu,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const auto bits=static_cast<std::uint8_t>(8*p);
            struct Lookup : msvcp_streambuf::HostMemory {unsigned byte(Word at)const{return read_unit(at,1);}};
            const Lookup mem{{m,bits}};
            const auto ptr=[&](std::uint64_t at){return mem.pointer(at);};
            const auto lock_call=[&](GuestAddress fn){
                GuestCallback cb{fn.value,{}};
                if(ver==60){cb.arguments={profile.object+p};cb.x86_register_arguments=x86_?1:0;}
                return service_callback::call_native(std::move(cb));
            };
            std::exception_ptr fault;
            std::optional<MsvcExceptionKind> error;
            std::uint64_t facet=0;
            (void)co_await lock_call(lock);
            try{
                if(release){
                    profile.stream_facet_cleanup=false;
                    for(auto& cell:profile.stream_facets){
                        const auto old=std::exchange(cell,0);
                        if(!old || !msvcp_streambuf::adjust_legacy_reference(mem,old,false))continue;
                        GuestCallback cb{ptr(ptr(old)),{old,1}};
                        cb.x86_register_arguments=x86_?1:0;cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
                        (void)co_await service_callback::call_native(std::move(cb));
                    }
                }else{
                    const auto loc=codecvt?source:ver==60?source+layout.locale:ptr(source+layout.locale);
                    const auto imp=loc?ptr(loc):0,global=ptr(profile.current),classic=ptr(profile.cell);
                    const auto cell=codecvt?builtin_constant_address(dll,kind?msvcp_cvt_links::ids[kind-1].cell:"?id@?$codecvt@DDH@std@@2V0locale@2@A"):msvcp_ctype_id(ver,kind);
                    const auto id=msvcp_locale_ids::facet_id(m,cell,
                        builtin_constant_address(dll,msvcp_locale_ids::counter),bits);
                    if(imp)facet=msvcp_classic::find_facet(mem,loc,id,profile.current,p,global!=0);
                    if(!facet){
                        if(!codecvt && ver==60 && imp && imp!=classic && !(mem.byte(imp+4*p+4) && global==classic))
                            throw MsvcExceptionKind::LegacyBadCast;
                        auto& cached=profile.stream_facets[(codecvt?3U:0U)+kind];
                        if(!cached){
                            const auto label=ver>=90?layout.legacy_locimp_name(loc,classic,ptr):0;
                            const auto category=legacy_ctype_category(m,label,current_crt_locale(cpu,m).categories[2]);
                            if(!profile.stream_facet_cleanup){
                                const auto crt=ver==60?"msvcrt.dll":"msvcr"+std::to_string(ver)+".dll";
                                const auto exit=legacy_crt_exit_state(cpu,m,crt);
                                const auto hook=resolve(msvcp_string_stream::release,dll);
                                if(nested_service(cpu,m,"crt","_register_onexit_function",{exit.value,hook.value}))
                                    throw std::bad_alloc{};
                                profile.stream_facet_cleanup=true;
                            }
                            if(codecvt){
                                const auto type=static_cast<msvcp_legacy_cvt::Kind>(kind+1);
                                const bool vector=msvcp_legacy_cvt::has_vector(ver,type);
                                const auto table=builtin_constant_address(dll,msvcp_legacy_cvt::tables[kind+1]);
                                const auto object=allocate_heap(m,2*p+(vector?8:0));
                                if(!object)throw std::bad_alloc{};
                                try{
                                    msvcp_legacy_cvt::construct_facet(mem,object,p,table.value,1);
                                    if(vector)m.store(GuestAddress{object+2*p},64,msvcp_locale_vectors::packed(category));
                                }catch(...){(void)free_heap(m,object,cpu);throw;}
                                cached=object;
                            }else cached=create_msvcp_ctype(cpu,m,ver,kind,category,1);
                        }
                        facet=cached;
                    }
                }
            }catch(MsvcExceptionKind type){error=type;}
            catch(const std::bad_alloc&){error=MsvcExceptionKind::BadAlloc;}
            catch(...){fault=std::current_exception();}
            (void)co_await lock_call(unlock);
            if(fault)std::rethrow_exception(fault);
            if(error)throw_msvc_exception(cpu,m,service,*error);
            else WindowsCall(cpu,m,service).return_to(cpu,facet);
            co_return std::nullopt;
        });
}
