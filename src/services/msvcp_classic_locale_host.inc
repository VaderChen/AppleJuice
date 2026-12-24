{
    using msvcp_classic::Op;
    const bool deleting=service.family==msvcp_classic::deletion[!x86_];
    const bool shutdown=service.family==msvcp_classic::cleanup;
    const bool default_compact=service.family==msvcp_classic::compact_default;
    const auto dll=deleting || shutdown || default_compact?service.symbol:service.family;
    const auto ver=msvcp_detail::stream_version(dll);
    const auto* entry=msvcp_classic::find(ver,service.symbol,x86_);
    const bool compact=ver>=100;
    const auto symbol=service.symbol;
    const bool compact_set=(ver==100 || ver==110) && symbol.starts_with("?_Setgloballocale@locale@std@@");
    const bool compact_init=(ver==100 || ver==110) && symbol.starts_with("?_Init@locale@std@@");
    const bool compact_classic=(ver==100 || ver==110) && symbol.starts_with("?classic@locale@std@@");
    if(entry || deleting || shutdown || default_compact || compact_set || compact_init || compact_classic){
        const auto op=entry?entry->op:default_compact?Op::Default:compact_set?Op::Set:compact_init?Op::Init:compact_classic?Op::Classic:shutdown?Op::Tidy:Op::Destroy;
        const unsigned p=x86_?4U:8U;
        const auto bits=static_cast<std::uint8_t>(p*8);
        const msvcp_streambuf::HostMemory access{memory,bits};
        const bool member=deleting || (entry && entry->member);
        const auto self=default_compact?call(0):member?(x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0)):0;
        const auto value=deleting || compact_set || (entry && entry->arguments)?call(!x86_ && member?1:0):0;
        const Layout locale_abi(x86_,ver>=110,1,ver<100,ver<140,ver);
        const auto copy_source=op==Op::CopyBody?call(1):value;
        const bool fallback=op!=Op::Find60 || static_cast<std::uint8_t>(call(x86_?1:2))!=0;
        auto& profile=msvcp100_->classic[msvcp_classic::row(ver)];
        if(op==Op::Cell || op==Op::Current || (op==Op::Find && ver!=60)){
            struct Lookup : msvcp_streambuf::HostMemory {unsigned byte(Word at)const{return read_unit(at,1);}};
            const auto result=op==Op::Cell?profile.cell:op==Op::Current?access.pointer(profile.current):
                msvcp_classic::find_facet(Lookup{access},self,value,profile.current,p,true);
            call.return_to(state,result);return {};
        }
        const auto object_size=4*p+8+(compact?2*p:ver==60?4*p:3*p+16);
        const auto lock=ver==60?resolve(dll,x86_?"??0_Lockit@std@@QAE@XZ":"??0_Lockit@std@@QEAA@XZ").value:
                                  resolve("crt","_lock_locales").value;
        const auto unlock=ver==60?resolve(dll,x86_?"??1_Lockit@std@@QAE@XZ":"??1_Lockit@std@@QEAA@XZ").value:
                                    resolve("crt","_unlock_locales").value;
        const auto imp_table=ver>=120?msvcp100_->runtimes[ver==120].locimp_table14:
            ver>=80?builtin_constant_address(dll,msvcp_classic::vtable).value:profile.table;
        // VC10／VC11 的 locale::_Init()／classic()：全域 locale 已建立時只回傳現有指標（官方實作在 _Lockit 內做同一個讀取）。服務本身已由
        // 協調者序列化，不必為了取鎖啟動客體回呼與巢狀續行（每次約 45 µs；Tales of Symphonia 每幀約 210 次，占每幀近 10 ms）。
        // 尚未建立、要調整引用計數或其他操作照舊走完整路徑。X64ARM_MSVCP_LOCALE_INIT_FAST=0 關閉。
        if(compact && (op==Op::Init || op==Op::Classic)){
            static const bool fast=[] {const auto* value=std::getenv("X64ARM_MSVCP_LOCALE_INIT_FAST");return !value || std::string_view(value)!="0";}();
            const auto global=ver==100?msvcp100_->global:msvcp100_->stream_global11;
            if(fast && global){call.return_to(state,op==Op::Classic?profile.object:global);return {};}
        }
        return nested_continuation(state,memory,"classic locale",
            [=,this,&profile](GuestState& cpu,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                struct Lookup : msvcp_streambuf::HostMemory {unsigned byte(Word at)const{return read_unit(at,1);}};
                const Lookup mem{{m,bits}};
                const auto lock_call=[&](std::uint64_t target){
                    // VC6 的 _Lockit 不存取 this，仍傳入一塊有效的對齊儲存區。
                    GuestCallback cb{target,{}};
                    if(ver==60){cb.arguments={profile.object+p};cb.x86_register_arguments=x86_?1:0;}
                    return service_callback::call_native(std::move(cb));
                };
                const auto retire=[&](std::uint64_t facet)->service_callback::Task<bool>{
                    if(!facet)co_return true;
                    if(ver>=110){
                        GuestCallback cb{mem.pointer(mem.pointer(facet)+2*p),{facet}};
                        cb.x86_register_arguments=x86_?1:0;cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
                        facet=co_await service_callback::call_native(std::move(cb));
                    }else if(!msvcp_streambuf::adjust_legacy_reference(mem,facet,false))co_return true;
                    if(facet){
                        GuestCallback cb{mem.pointer(mem.pointer(facet)),{facet,1}};
                        cb.x86_register_arguments=x86_?1:0;cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
                        (void)co_await service_callback::call_native(std::move(cb));
                    }
                    co_return true;
                };
                const auto construct=[&](std::uint64_t imp,bool transparent,bool classic){
                    construct_msvcp_locimp(cpu,m,ver,imp,imp_table,transparent,classic);
                };
                const auto make=[&](bool classic){
                    const auto imp=allocate_heap(m,object_size);if(!imp)throw std::bad_alloc{};
                    try{
                        if(ver>=120)msvcp100_->owned_locale_imps.insert(imp);
                        construct(imp,!classic,classic);
                    }catch(...){
                        if(ver>=120)msvcp100_->owned_locale_imps.erase(imp);
                        (void)free_heap(m,imp,cpu);
                        throw;
                    }
                    return imp;
                };
                const auto ensure_cleanup=[&]{
                    register_msvcp_classic_cleanup(cpu,m,dll,ver);
                };
                auto& modern=msvcp100_->runtimes[locale_abi.variant()];
                auto& compact_global=ver==100?msvcp100_->global:ver==110?msvcp100_->stream_global11:modern.global14;
                const auto current=[&]{return compact?compact_global:mem.pointer(profile.current);};
                const auto publish=[&](std::uint64_t pointer){
                    if(compact){compact_global=pointer;msvcp100_->publish_stream_globals(m,x86_);}
                    else mem.put_pointer(profile.current,pointer);
                };
                std::uint64_t result=0;
                std::exception_ptr fault;
                bool no_memory=false;
                (void)co_await lock_call(lock);
                try{
                    if(op==Op::Init || op==Op::InitRef || op==Op::Classic || op==Op::Default || op==Op::Empty){
                        if(op==Op::Empty)m.check(GuestAddress{value},locale_abi.locale_size(),Access::Write);
                        if(ver>=120 && !compact_global)publish(modern.classic14);
                        auto imp=current();
                        if(!imp){
                            ensure_cleanup();imp=make(true);
                            mem.put_pointer(profile.cell,imp);mem.put_pointer(profile.object,imp);publish(imp);
                        }
                        if(op==Op::Default || (op==Op::InitRef && static_cast<std::uint8_t>(value))){
                            if(ver>=110){
                                GuestCallback cb{mem.pointer(mem.pointer(imp)+p),{imp}};
                                cb.x86_register_arguments=x86_?1:0;cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
                                (void)co_await service_callback::call_native(std::move(cb));
                            }else msvcp_streambuf::adjust_legacy_reference(mem,imp,true);
                        }
                        if(op==Op::Default){mem.put_pointer(self,imp);result=self;}
                        else if(op==Op::Empty){
                            const auto empty=make(false);
                            m.fill(GuestAddress{value},0,locale_abi.locale_size());
                            mem.put_pointer(value+locale_abi.locale_pointer(),empty);
                            result=value;
                        }
                        else result=op==Op::Classic?profile.object:imp;
                    }else if(op==Op::Set){
                        ensure_cleanup();publish(value);
                    }else if(op==Op::Find60){
                        result=msvcp_classic::find_facet(mem,self,value,profile.current,p,fallback);
                    }else if(op==Op::IsClassic){
                        const auto imp=mem.pointer(self),classic=mem.pointer(profile.cell);
                        result=imp==classic || (mem.byte(imp+4*p+4) && mem.pointer(profile.current)==classic);
                    }else if(op==Op::Construct || op==Op::Closure){
                        construct(self,static_cast<std::uint8_t>(value)!=0,false);result=op==Op::Construct?self:0;
                    }else if(op==Op::Copy || op==Op::CopyBody || op==Op::NewCopy){
#include "msvcp_locimp_copy.inc"
                    }else if(op==Op::Tidy){
                        if(shutdown)profile.cleanup_registered=false;
                        (void)co_await retire(current());
                        if(ver>=80)publish(0);
                    }else{
                        const auto obj=op==Op::DestroyBody?value:self;
                        const auto flags=deleting?static_cast<unsigned>(value):0U;
                        const auto allocation=obj-((flags&2U)?p:0);
                        auto remaining=(flags&2U)?mem.pointer(allocation):1;
                        while(remaining){
                            const auto imp=obj+(--remaining)*object_size;
                            if(op!=Op::DestroyBody)mem.put_pointer(imp,imp_table);
                            for(auto i=mem.pointer(imp+3*p);i;){
                                const auto array=mem.pointer(imp+2*p);
                                (void)co_await retire(mem.pointer(array+(--i)*p));
                            }
                            if(const auto array=mem.pointer(imp+2*p))(void)free_heap(m,array,cpu);
                            if(op!=Op::DestroyBody){
                                MsvcpStringMemory strings{*this,m,cpu,p,1,x86_?UINT32_MAX:UINT64_MAX};
                                const auto at=imp+4*p+8;
                                if(compact){if(auto text=mem.pointer(at))(void)free_heap(m,text,cpu);}
                                else if(ver==60)msvcp_string_storage::String<true,MsvcpStringMemory>{strings,at}.tidy(true);
                                else msvcp_string_storage::String<false,MsvcpStringMemory>{strings,at}.tidy(true);
                                mem.put_pointer(imp,msvcp100_->old_facet_table);
                            }
                        }
                        if(flags&1U)(void)free_heap(m,allocation,cpu);
                        result=deleting?obj:0;
                    }
                }catch(const std::bad_alloc&){no_memory=true;}
                catch(MsvcExceptionKind type){if(type==MsvcExceptionKind::BadAlloc)no_memory=true;else fault=std::current_exception();}
                catch(...){fault=std::current_exception();}
                (void)co_await lock_call(unlock);
                if(fault)std::rethrow_exception(fault);
                if(no_memory)throw_msvc_exception(cpu,m,service,MsvcExceptionKind::BadAlloc);
                else WindowsCall(cpu,m,service).return_to(cpu,result);
                co_return std::nullopt;
            });
    }
}
