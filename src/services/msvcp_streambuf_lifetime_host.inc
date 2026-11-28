// 使用與 PE 匯出相同的虛擬表；配置、鎖及可覆寫的語系作業交給共用的堆積與客體回呼。
{
    using namespace msvcp_streambuf;
    const bool vector=service.family==delete_family;
    auto dll=service.family;
    unsigned unit=lifetime_unit(service.symbol);
    if(vector){
        const auto& entry=vector_deletes().at(std::string(service.symbol));
        dll=entry.dll;unit=entry.unit;
    }
    const unsigned ver=msvcp_detail::stream_version(dll);
    if(vector || (ver && service.symbol.find("?$basic_streambuf@")!=service.symbol.npos &&
                  lifetime_bindings().contains({ver,std::string(service.symbol)}))){
        const unsigned p=x86_?4U:8U;
        const auto bits=static_cast<std::uint8_t>(8*p);
        const HostMemory mem{memory,bits};
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const auto arg=[&](unsigned i){return call(i+unsigned(!x86_));};
        const Cursor<HostMemory> cursor{mem,self,{p,has_lock(ver)},unit==0?1U:2U};
        const auto layout=cursor.layout;
        const unsigned offset=ver>=140?p:0,size=offset+p;
        const auto holder=[&](std::uint64_t object){return ver==60?object+layout.locale():mem.pointer(object+layout.locale());};
        const auto contents=[&](std::uint64_t object){return mem.pointer(holder(object)+offset);};
        const auto finish=[&](std::uint64_t value)->std::optional<std::uint32_t>{call.return_to(state,value);return {};};
        const auto symbol=service.symbol;
        auto& shared=*msvcp100_;
        const bool swap=symbol.starts_with("?swap@");
        if(swap && ver>=110){
            cursor.swap({mem,arg(0),layout,cursor.width});
            return finish(0);
        }
        if(symbol.starts_with("?imbue@"))return finish(0);
        if(symbol.starts_with("?_Lock@") || symbol.starts_with("?_Unlock@")){
            if(!layout.lock)return finish(0);
            const auto lock=mem.pointer(self+p);
            start_callbacks(state,memory,{{resolve("kernel32.dll",symbol.starts_with("?_Lock@")?"EnterCriticalSection":"LeaveCriticalSection").value,{lock}}},Continuation::Return,0);
            return {};
        }
        if(symbol.starts_with("?getloc@")){
            const auto result=arg(0),imp=contents(self);
            memory.check(GuestAddress{result},size,Access::Write);
            if(offset)mem.put_pointer(result,0);
            mem.put_pointer(result+offset,imp);
            if(ver<110){adjust_legacy_reference(mem,imp,true);return finish(result);}
            GuestCallback cb{mem.pointer(mem.pointer(imp)+p),{imp}};
            cb.x86_register_arguments=x86_?1U:0U;cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
            start_callbacks(state,memory,{std::move(cb)},Continuation::Return,result);return {};
        }
        const bool assign=symbol.starts_with("??4");
        if(assign || swap || symbol.starts_with("?pubimbue@")){
            if((assign || swap) && self==arg(0))return finish(self);
            Operation op;op.kind="streambuf_locale";op.service=service;op.object=self;
            op.stream_version=ver;op.modern=ver>=110;op.element=cursor.width;
            op.stream_assign=assign || swap;
            if(assign || swap){
                const auto rhs=arg(0);
                if(ver==60){
                    // VC6 的公開隱式指派複製資料成員，也複製間接槽指標。內嵌 locale 另做指派。
                    memory.move(GuestAddress{self+p},GuestAddress{rhs+p},layout.locale()-p);
                    op.stream_argument=rhs+layout.locale();op.phase=3;
                }else{
                    const Cursor<HostMemory> other{mem,rhs,layout,cursor.width};
                    if(swap){cursor.swap_areas(other,false);op.stream_swap_other=rhs;}
                    else cursor.copy_areas(other);
                    op.stream_source=contents(rhs);
                    op.scratch=allocate_heap(memory,size);
                    if(!op.scratch){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
                    op.stream_argument=op.scratch;
                    if(offset)mem.put_pointer(op.scratch,0);
                    mem.put_pointer(op.scratch+offset,op.stream_source);
                }
            }else{
                op.output=arg(0);op.stream_argument=arg(1);
                memory.check(GuestAddress{op.output},size,Access::Write);
            }
            const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
            return resume_msvcp100(state,memory,token,0);
        }
        const auto provider=table_provider(dll);
        const auto table=builtin_constant_address(provider,table_symbols[unit]);
        if(!table.value)throw HostCallFault("串流物件缺少對應 PE 資料");
        if(!memory.mapped(table)){
            std::vector<std::uint64_t> created;
            load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(provider),0,created,{},&state);
        }
        if(vector || symbol.starts_with("??1")){
            Operation op;op.service=service;op.service.family=dll;op.kind="streambuf_destroy";
            op.object=self;op.buffer=self;op.modern=ver>=110;op.element=cursor.width;op.stream_version=ver;
            op.stream_table=table.value;op.output=vector?arg(0):0;op.final_result=vector?self:0;
            if(op.output&2U){
                const auto n=mem.pointer(self-p);const auto stride=layout.locale()+p;
                if(n>GuestMemory::maximum_capacity/stride)throw HostCallFault("串流陣列長度超出客體位址範圍");
                if(n)memory.check(GuestAddress{self},static_cast<std::size_t>(n*stride),Access::Write);
                op.limit=n;
            }else op.limit=1;
            const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
            return resume_msvcp100(state,memory,token,0);
        }
        const bool bare=symbol.find("W4_Uninitialized@")!=symbol.npos;
        const bool copy=symbol.find("BV01@@Z")!=symbol.npos;
        const auto rhs=copy?arg(0):0;
        memory.check(GuestAddress{self},layout.locale()+p,Access::Write);
        if(copy)memory.check(GuestAddress{rhs},layout.locale()+p,Access::Read);
        const auto context=ver>=120?static_cast<unsigned>(ver==120):0U;
        const auto global=ver==110?shared.stream_global11:ver>=120?
            (shared.runtimes[context].global14?shared.runtimes[context].global14:shared.runtimes[context].classic14):shared.global;
        // 舊版的預設 locale 經同一 CRT 的建構子取得全域值，也涵蓋首次初始化。
        const bool construct_locale=!bare && !copy && ver<=110;
        const auto imp=bare || construct_locale?0:copy?contents(rhs):global;
        const auto incref=!bare && !construct_locale && ver>=110?mem.pointer(mem.pointer(imp)+p):0;
        if(!bare && !construct_locale && ver<110 && mem.pointer(imp+p)!=(x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX))
            memory.check(GuestAddress{imp+p},p,Access::Write);
        Cursor<HostMemory>::Area output{},input{};
        if(copy && ver!=60){
            const Cursor<HostMemory> source{mem,rhs,layout,cursor.width};
            output=source.area(true);input=source.area(false);
        }
        const bool make_lock=layout.lock && !(bare && ver==100);
        const auto lock=make_lock?allocate_heap(memory,x86_?24:40):0;
        const auto loc=bare?0:ver==60?self+layout.locale():allocate_heap(memory,size);
        if((make_lock && !lock) || (!bare && !loc)){
            if(lock)(void)free_heap(memory,lock,state);
            if(loc && ver!=60)(void)free_heap(memory,loc,state);
            throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};
        }
        std::vector<GuestCallback> init;
        mem.put_pointer(self,table.value);
        if(lock){mem.put_pointer(self+p,lock);init.push_back({resolve("kernel32.dll","InitializeCriticalSection").value,{lock}});}
        if(!bare){
            if(copy && ver==60)memory.move(GuestAddress{self+p},GuestAddress{rhs+p},layout.locale()-p);
            else{
                cursor.reset();
                if(copy){cursor.write_area(true,output);cursor.write_area(false,input);}
            }
            if(ver!=60)mem.put_pointer(self+layout.locale(),loc);
            if(offset)mem.put_pointer(loc,0);
            mem.put_pointer(loc+offset,imp);
            if(construct_locale){
                const auto ctor=ver>=100?resolve(msvcp_classic::compact_default,dll):resolve(dll,x86_?"??0locale@std@@QAE@XZ":"??0locale@std@@QEAA@XZ");
                GuestCallback cb{ctor.value,{loc}};
                cb.x86_register_arguments=x86_ && ver<100?1U:0U;
                init.push_back(std::move(cb));
            }else if(ver<110)adjust_legacy_reference(mem,imp,true);
            else{
                GuestCallback cb{incref,{imp}};
                cb.x86_register_arguments=x86_?1U:0U;cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
                init.push_back(std::move(cb));
            }
        }
        if(init.empty())return finish(self);
        start_callbacks(state,memory,std::move(init),Continuation::Return,self);return {};
    }
}
