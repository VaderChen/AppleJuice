if(const auto* entry=msvcp_stringbuf::find(service.family,symbol,x86_);
   entry || (service.family=="x64arm.msvc" && symbol=="GrowStringBuffer")){
    using msvcp_stringbuf::Method;
    if(entry && (msvcp_stringbuf::constructing(entry->method) || entry->method==Method::Destroy || entry->method==Method::DestroyVirtual))
        return invoke_msvcp100(state,memory,service);
    const unsigned p=x86_?4:8,w=entry?entry->width:static_cast<unsigned>(arg(2)),ver=entry?entry->version:static_cast<unsigned>(arg(1));
    if(!entry && ((w!=1 && w!=2) || (ver!=60 && ver!=70 && ver!=90)))throw HostCallFault("字串緩衝區成長 ABI 無效");
    const auto self=!entry?arg(0):x86_?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0);
    const auto object=entry?self+msvcp_stringbuf::offset(entry->owner,p):self;
    const auto method=entry?entry->method:Method::Overflow;
    const auto value=[&](unsigned index){return arg(index+unsigned(!x86_));};
    const auto finish=[&](std::uint64_t result)->std::optional<std::uint32_t>{arg.return_to(state,result);return {};};
    if(method==Method::Buffer)return finish(object);
    if(method==Method::Mode)return finish(msvcp_stringbuf::mode(ver,static_cast<unsigned>(value(0))));
    const msvcp_streambuf::HostMemory access{memory,static_cast<std::uint8_t>(8*p)};
    const msvcp_stringbuf::Buffer<msvcp_streambuf::HostMemory> buffer{{access,object,{p,ver!=60},w},ver};
    MsvcpStringMemory mem{*this,memory,state,p,w,x86_?UINT32_MAX:UINT64_MAX};
    const auto release=[&](std::uint64_t ptr){if(ptr)mem.release(ptr);};
    try{
        if(method==Method::Underflow)return finish(buffer.underflow());
        if(method==Method::Putback)return finish(buffer.putback(static_cast<unsigned>(value(0))&buffer.eof()));
        if(method==Method::Seekoff || method==Method::Seekpos){
            const auto out=value(0);
            std::uint64_t raw=value(1);
            unsigned origin=0,which=0;
            if(method==Method::Seekoff){
                origin=static_cast<unsigned>(value(2));which=static_cast<unsigned>(value(3));
            }else{
                const auto pos=x86_?state.reg(Gpr::Rsp)+8:value(1);
                raw=memory.load(GuestAddress{pos},static_cast<std::uint8_t>(8*p))+memory.load(GuestAddress{pos+8},64);
                which=static_cast<unsigned>(value(x86_?7U:2U));
            }
            const auto delta=x86_?static_cast<std::int64_t>(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(raw))):std::bit_cast<std::int64_t>(raw);
            const auto offset=buffer.seek(delta,origin,which);
            memory.fill(GuestAddress{out},0,24);
            memory.store(GuestAddress{out},64,static_cast<std::uint64_t>(offset));return finish(out);
        }
        if(method==Method::Overflow){
            const auto ch=static_cast<unsigned>(entry?value(0):arg(3))&buffer.eof();
            const auto grow=[&](unsigned unit){
                const auto& cursor=buffer.cursor;
                const auto state_bits=static_cast<unsigned>(access.count(buffer.flags()));
                const auto old=cursor.first(false);
                const auto put=cursor.area(true),get=cursor.area(false);
                const auto count=(ver==60?get.current:put.current)?(cursor.end(true)-old)/w:0;
                constexpr std::uint64_t maximum=INT32_MAX;
                if(count>=maximum)return buffer.eof();
                const auto growth_slot=buffer.high()+p;
                auto extra=ver==60?static_cast<std::uint64_t>(static_cast<unsigned>(access.count(growth_slot))):std::max<std::uint64_t>(32,count/2);
                while(extra>maximum-count)extra/=2;
                if(!extra)return buffer.eof();
                const auto fresh=allocate_heap(memory,(count+extra)*w);
                if(!fresh)throw MsvcExceptionKind::BadAlloc;
                try{
                    if(count)mem.move(fresh,old,count*w);
                    const auto end=fresh+(count+extra)*w;
                    const auto next=count?fresh+(put.current-old):fresh;
                    const auto saved_high=count?fresh+(access.pointer(buffer.high())-old):fresh;
                    access.write_unit(next,w,unit);
                    cursor.set(true,count?fresh+(put.begin-old):fresh,next+w,end);
                    if(state_bits&4)cursor.set(false,fresh,ver==60?fresh:0,fresh);
                    else cursor.set(false,fresh,count?fresh+(get.current-old):fresh,ver==60 && !count?fresh:next+w);
                    if(ver==60 && !count && extra>512)access.put_count(growth_slot,512);
                    access.put_pointer(buffer.high(),saved_high);access.put_count(buffer.flags(),state_bits|1U);
                }catch(...){release(fresh);throw;}
                if(state_bits&1U)release(old);
                return unit;
            };
            return finish(buffer.overflow(ch,grow));
        }
        if(method==Method::Tidy){buffer.tidy(release);return finish(0);}
        const auto argument=value(0);
        const auto string_op=[&](const auto& string){
            if(method==Method::Get){buffer.read(string);return;}
            const bool init=method==Method::Init;
            const unsigned mode=init?static_cast<unsigned>(value(2)):static_cast<unsigned>(access.count(buffer.flags()))&~1U;
            const auto length=init?value(1):string.size();
            const auto source=init?argument:string.data();
            if(!init)buffer.tidy(release);
            // 配置失敗時，先前的擁有權已釋放，保留相同模式的空緩衝區。
            if(!buffer.initialize(source,length,mode,mem))throw MsvcExceptionKind::BadAlloc;
        };
        if(ver==60)string_op(msvcp_string_storage::String<true,MsvcpStringMemory>{mem,argument});
        else string_op(msvcp_string_storage::String<false,MsvcpStringMemory>{mem,argument});
        return finish(method==Method::Get?argument:0);
    }catch(MsvcExceptionKind type){throw_msvc_exception(state,memory,service,type);return {};}
    catch(const std::bad_alloc&){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
}
