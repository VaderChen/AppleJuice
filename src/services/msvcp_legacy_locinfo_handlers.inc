// VC6 的四個字串各有共享計數。VC7～VC9 在四個短字串前另有一個 _Lockit。
if(const auto* entry=msvcp_locinfo_lifetime::legacy_binding(service.family,name,x86_)){
    using namespace msvcp_locinfo_lifetime;
    const bool cow=legacy_version(service.family)==60;
    const bool destroy=name.starts_with("??1") || method=="_Locinfo_dtor";
    const bool construct=name.starts_with("??0") || name.starts_with("??_F") || method=="_Locinfo_ctor";
    const bool categories=name.find("@HP")!=name.npos;
    const bool closure=name.starts_with("??_F");
    const bool string_input=entry==&legacy_string || entry==&legacy_static_string;
    const bool copy_fields=entry==&legacy_copy || entry==&legacy_assign;
    const bool query=entry==&legacy_name,member=!entry->is_static;
    const auto info=member?object:a(0);
    const unsigned first=member?0:1;
    const auto category=categories?static_cast<unsigned>(a(first)):63U;
    const auto input=(destroy || closure)?0:a(first+(categories?1:0));
    const unsigned unit=l.p,stride=cow?4*unit:16+3*unit,header=cow?0:unit;
    memory.check(GuestAddress{info},header+4*stride,query?Access::Read:Access::Write);
    if(!input && !closure && !destroy && (member || categories || string_input)){
        throw_msvc_exception(state,memory,service,MsvcExceptionKind::RuntimeError);return {};
    }
    if(query && !cow){
        // 以既有 basic_string 複製建構子填入呼叫端的隱藏回傳緩衝區，保留配置及例外契約。
        const auto ctor=x86_?"??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@ABV01@@Z":
                            "??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QEAA@AEBV01@@Z";
        GuestCallback cb{resolve("msvcp90.dll",ctor).value,{input,info+header+3*stride}};
        cb.x86_register_arguments=x86_?1:0;
        start_callbacks(state,memory,{std::move(cb)},Continuation::ReturnCallback);return {};
    }
    // 舊版的 string 可能要配置客體記憶體；所有權、鎖與 CRT locale 都沿用宿主服務。
    const auto lock=member && !cow && (construct || destroy)?resolve("msvcp140.dll",destroy?
        (x86_?"??1_Lockit@std@@QAE@XZ":"??1_Lockit@std@@QEAA@XZ"):
        (x86_?"??0_Lockit@std@@QAE@H@Z":"??0_Lockit@std@@QEAA@H@Z")).value:0;
    return nested_continuation(state,memory,"legacy Locinfo",[=,this](GuestState& guest,GuestMemory& mem)->service_callback::Task<std::optional<std::uint32_t>>{
        const auto load=[&](std::uint64_t at){return mem.load(GuestAddress{at},bits);};
        const auto store=[&](std::uint64_t at,std::uint64_t value){mem.store(GuestAddress{at},bits,value);};
        const unsigned length_offset=cow?2*unit:unit+16,capacity_offset=length_offset+unit;
        const auto slot=[&](unsigned i){return info+header+i*stride;};
        const auto external=[&](std::uint64_t at){return cow || load(at+capacity_offset)>=16;};
        const auto data=[&](std::uint64_t at){return external(at)?load(at+unit):at+unit;};
        const auto initialize=[&](std::uint64_t at){mem.fill(GuestAddress{at},0,stride);if(!cow)store(at+capacity_offset,15);};
        const auto release=[&](std::uint64_t at){
            if(!external(at))return;
            const auto buffer=load(at+unit);if(!buffer)return;
            const auto refs=cow?mem.load(GuestAddress{buffer-1},8):0;
            if(refs && refs!=255)mem.store(GuestAddress{buffer-1},8,refs-1);
            else (void)free_heap(mem,buffer-(cow?1:0),guest);
        };
        const auto contents=[&](std::uint64_t at){
            const auto length=load(at+length_offset);
            if(length>load(at+capacity_offset))throw HostCallFault("語系字串長度超過容量");
            const auto address=data(at);
            if(length)mem.check(GuestAddress{address},length,Access::Read);
            std::string text(length,'\0');
            if(length)mem.read(GuestAddress{address},{reinterpret_cast<std::uint8_t*>(text.data()),text.size()});
            return text;
        };
        const auto assign=[&](std::uint64_t at,std::string_view text){
            const auto limit=(x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX)-(cow?2U:1U);
            if(text.size()>limit)throw std::bad_alloc{};
            const auto capacity=load(at+capacity_offset),buffer=data(at);
            const auto refs=cow && buffer?mem.load(GuestAddress{buffer-1},8):0;
            std::uint64_t target=buffer;
            if(text.size()>capacity || (cow && buffer && (text.empty() || capacity>31 || (refs && refs!=255)))){
                const bool allocate=cow?!text.empty():text.size()>=16;
                std::uint64_t base=0,new_capacity=cow?0:15;
                if(allocate){
                    new_capacity=cow?msvcp_string_capacity::rounded(text.size(),31,limit):
                                     msvcp_string_capacity::grow(text.size(),capacity,15,limit);
                    base=allocate_heap(mem,new_capacity+1+(cow?1:0));
                    if(cow && !base && new_capacity!=text.size()){
                        new_capacity=text.size();base=allocate_heap(mem,new_capacity+2);
                    }
                    if(!base)throw std::bad_alloc{};
                    if(cow)mem.store(GuestAddress{base},8,0);
                }
                release(at);
                target=allocate?base+(cow?1:0):(cow?0:at+unit);
                if(cow || allocate)store(at+unit,target);
                store(at+capacity_offset,new_capacity);
            }
            if(target){
                mem.write(GuestAddress{target},{reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});
                mem.store(GuestAddress{target+text.size()},8,0);
            }
            store(at+length_offset,text.size());
        };
        // VC6 的複製建構與賦值共用字串所有權規則；建構者先初始化目的欄位。
        const auto copy_field=[&](std::uint64_t to,std::uint64_t from){
            const auto buffer=data(from),length=load(from+length_offset);
            const auto refs=buffer?mem.load(GuestAddress{buffer-1},8):0;
            if(to==from){
                // 這一版 basic_string 的自我賦值也會拆開仍共享的緩衝區。
                if(refs && refs!=255)assign(to,contents(from));
                return;
            }
            if(length && buffer && refs<254){
                const auto capacity=load(from+capacity_offset);
                mem.store(GuestAddress{buffer-1},8,refs+1);
                release(to);
                store(to+unit,buffer);store(to+length_offset,length);store(to+capacity_offset,capacity);
            }else assign(to,contents(from));
        };
        const auto locale=[&](unsigned index,std::uint64_t text){return nested_service(guest,mem,"crt","setlocale",{index,text});};
        const auto literal=[&](std::string_view value){
            auto& literals=msvcp100_->runtimes[0].data14;
            const auto key="#locinfo-literal-"+std::string(value);
            if(const auto found=literals.find(key);found!=literals.end())return found->second;
            const auto at=runtime_allocate(mem,{reinterpret_cast<const std::uint8_t*>(value.data()),value.size()+1});
            literals.emplace(key,at);return at;
        };
        if(lock && construct){
            GuestCallback cb{lock,{info,0}};cb.x86_register_arguments=x86_?1:0;
            (void)co_await service_callback::call_native(std::move(cb));
        }
        std::uint64_t result=0;
        bool failed=false,saved_locale=false;
        try{
            if(member && construct)for(unsigned i=0;i<4;++i)initialize(slot(i));
            if(query){mem.check(GuestAddress{input},stride,Access::Write);initialize(input);copy_field(input,slot(3));result=input;}
            else if(copy_fields){for(unsigned i=0;i<4;++i)copy_field(slot(i),input+i*stride);result=info;}
            else if(destroy){
                const auto old=data(slot(2));locale(0,old?old:literal(""));
                if(member)for(unsigned i=4;i;--i){release(slot(i-1));initialize(slot(i-1));}
            }else{
                const auto text=closure?literal("C"):string_input?data(input):input;
                if(construct){
                    const auto current=locale(0,0);
                    assign(slot(2),current?read_ansi(mem,current):std::string{});
                    saved_locale=current!=0;
                }
                const bool star=categories && text && mem.load(GuestAddress{text},8)=='*' && !mem.load(GuestAddress{text+1},8);
                std::uint64_t updated=0;
                if(text && !star){
                    if(categories && category && category!=63)for(unsigned i=1;i<=5;++i)
                        if(category&(1U<<(i-1)))locale(i,text);
                    updated=locale(0,categories && !category?0:text);
                }
                if(!updated)assign(slot(3),"*");
                else if(!categories || contents(slot(3))!="*")assign(slot(3),read_ansi(mem,updated));
                result=(!construct || (member && !closure))?info:0;
            }
        }catch(const std::bad_alloc&){
            failed=true;
            if(member && saved_locale)locale(0,data(slot(2)));
            if(member && construct)for(unsigned i=0;i<4;++i){release(slot(i));initialize(slot(i));}
        }
        if(lock && (destroy || failed)){
            const auto unlock=destroy?lock:resolve("msvcp140.dll",x86_?"??1_Lockit@std@@QAE@XZ":"??1_Lockit@std@@QEAA@XZ").value;
            GuestCallback cb{unlock,{info}};cb.x86_register_arguments=x86_?1:0;
            (void)co_await service_callback::call_native(std::move(cb));
        }
        if(failed)throw_msvc_exception(guest,mem,service,MsvcExceptionKind::BadAlloc);
        else WindowsCall(guest,mem,service).return_to(guest,result);
        co_return std::nullopt;
    });
}
