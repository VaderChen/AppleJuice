std::optional<std::uint32_t> WindowsServices::invoke_icu_transliteration(GuestState& state,GuestMemory& memory,
        const WindowsServiceDescriptor& service){
    using namespace icu_transliteration;
    const WindowsCall call(state,memory,service);
    const auto name=service.symbol;
    const auto finish=[&](std::uint64_t value=0){call.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto integer=[&](unsigned n){return signed_argument(call(n));};
    const auto load=[&](std::uint64_t address){return signed_argument(memory.load(GuestAddress{address},32));};
    const auto store=[&](std::uint64_t address,std::int32_t value){
        if(address)memory.store(GuestAddress{address},32,static_cast<std::uint32_t>(value));
    };
    if(!icu_messages_)icu_messages_=std::make_shared<IcuMessageState>();
    if(!icu_messages_->transliteration)icu_messages_->transliteration=std::make_unique<icu_transliteration::State>();
    auto& local=*icu_messages_->transliteration;
    const auto width=x86_?4U:8U;
    if(name=="utrans_trans" || name=="utrans_transIncremental"){
        return nested_continuation(state,memory,"ICU 轉寫文字回呼",
            [this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall args(s,m,service);
                IcuStatus error(m,args(service.arguments-1));
                if(U_SUCCESS(error.value))try{
                    auto& data=*icu_messages_->transliteration;
                    const bool incremental=service.symbol=="utrans_transIncremental";
                    const auto destination=args(incremental?3:4);
                    const auto found=data.transforms.find(args(0));
                    if(found==data.transforms.end() || !args(1) || !args(2) || !destination){
                        error.value=U_ILLEGAL_ARGUMENT_ERROR;
                    }else{
                        std::array<std::uint64_t,6> callbacks{};
                        const auto step=x86_?4U:8U;
                        for(unsigned n=0;n<callbacks.size();++n)
                            callbacks[n]=m.load(GuestAddress{args(2)+step*n},static_cast<std::uint8_t>(step*8));
                        if(std::find(callbacks.begin(),callbacks.end(),0)!=callbacks.end())error.value=U_ILLEGAL_ARGUMENT_ERROR;
                        // 保留操作的設定；回呼可重入引擎並關閉或修改原物件。
                        Transform copy(nullptr,utrans_close);
                        {Scope use(data.registry);copy.reset(utrans_clone(found->second.get(),&error.value));}
                        if(copy){
                            UTransPosition position{};
                            std::int32_t limit{};
                            if(incremental)read_icu_record(m,destination,position);
                            else limit=signed_argument(m.load(GuestAddress{destination},32));
                            const auto start=incremental?0:signed_argument(args(3));
                            auto run=[&](UReplaceable* rep,const UReplaceableCallbacks* api){
                                Scope use(data.registry);
                                if(incremental)utrans_transIncremental(copy.get(),rep,api,&position,&error.value);
                                else utrans_trans(copy.get(),rep,api,start,&limit,&error.value);
                            };
                            Replaceable bridge;
                            co_await bridge.execute(*this,s,m,args(1),callbacks,run);
                            if(incremental)write_icu_record(m,destination,position);
                            else m.store(GuestAddress{destination},32,static_cast<std::uint32_t>(limit));
                        }
                    }
                }catch(const std::bad_alloc&){error.value=U_MEMORY_ALLOCATION_ERROR;}
                 catch(const std::system_error&){error.value=U_INTERNAL_PROGRAM_ERROR;}
                error.commit();args.return_to(s,0);co_return std::nullopt;
            });
    }
    Scope use(local.registry);
    if(name=="utrans_countAvailableIDs")return finish(static_cast<std::uint32_t>(utrans_countAvailableIDs()));
    if(name=="utrans_unregisterID"){
        UErrorCode error=U_ZERO_ERROR;
        const IcuTextInput<UChar> id(memory,call(0),integer(1),error);
        if(id.get() && U_SUCCESS(error))utrans_unregisterID(id.get(),id.length);
        return finish();
    }
    if(name=="utrans_close"){
        if(local.transforms.erase(call(0)))(void)free_heap(memory,call(0),state);
        return finish();
    }
    if(name=="utrans_getUnicodeID"){
        if(!local.transforms.contains(call(0)))return finish();
        store(call(1),load(call(0)+offsetof(Identity,length)));return finish(call(0)+sizeof(Identity));
    }
    if(service.family=="internal-icu-trans" && name=="Close"){
        if(auto item=local.enumerations.extract(call(0));item){
            if(item.mapped().buffer)(void)free_heap(memory,item.mapped().buffer,state);
            (void)free_heap(memory,call(0),state);
        }
        return finish();
    }
    IcuStatus status(memory,call(service.arguments-1));
    const auto failed_result=name=="utrans_getSourceSet"?call(2):0;
    const auto done=[&](std::uint64_t value=0){status.commit();return finish(value);};
    const auto invalid=[&](){status.value=U_ILLEGAL_ARGUMENT_ERROR;return done(failed_result);};
    if(U_FAILURE(status.value))return finish(failed_result);
    try{
        if(name=="utrans_openIDs"){
            Enumeration entry;
            entry.ids.reset(utrans_openIDs(&status.value));
            if(!entry.ids)return done();
            const auto handle=allocate_heap(memory,width*7);
            if(!handle)throw std::bad_alloc();
            try{
                const char* methods[]{nullptr,nullptr,"Close","Count","NextW","NextA","Reset"};
                for(unsigned n=0;n<7;++n)
                    memory.store(GuestAddress{handle+n*width},static_cast<std::uint8_t>(width*8),methods[n]?host_service_stub("internal-icu-trans",methods[n]).value:0);
                local.enumerations.emplace(handle,std::move(entry));
            }catch(...){(void)free_heap(memory,handle,state);throw;}
            return done(handle);
        }
        if(service.family=="internal-icu-trans"){
            const auto found=local.enumerations.find(call(0));
            if(found==local.enumerations.end())return invalid();
            auto& entry=found->second;
            if(name=="Count")return done(static_cast<std::uint32_t>(uenum_count(entry.ids.get(),&status.value)));
            if(name=="Reset"){uenum_reset(entry.ids.get(),&status.value);return done();}
            std::int32_t length{};
            const bool wide=name=="NextW";
            const void* text=wide?static_cast<const void*>(uenum_unext(entry.ids.get(),&length,&status.value)):
                                  static_cast<const void*>(uenum_next(entry.ids.get(),&length,&status.value));
            store(call(1),length);
            if(!text || U_FAILURE(status.value))return done();
            const auto bytes=(static_cast<std::size_t>(length)+1)*(wide?2:1);
            if(bytes>entry.capacity){
                const auto buffer=allocate_heap(memory,bytes);
                if(!buffer)throw std::bad_alloc();
                if(entry.buffer)(void)free_heap(memory,entry.buffer,state);
                entry.buffer=buffer;entry.capacity=bytes;
            }
            memory.write(GuestAddress{entry.buffer},{static_cast<const std::uint8_t*>(text),bytes});
            return done(entry.buffer);
        }
        const auto found=local.transforms.find(call(0));
        auto* transform=found==local.transforms.end()?nullptr:found->second.get();
        if(name!="utrans_openU" && !transform)return invalid();
        if(name=="utrans_openU" || name=="utrans_clone" || name=="utrans_openInverse"){
            Transform item(nullptr,utrans_close);
            if(name=="utrans_openU"){
                if(!call(0) || (integer(2)!=UTRANS_FORWARD && integer(2)!=UTRANS_REVERSE))return invalid();
                const IcuTextInput<UChar> id(memory,call(0),integer(1),status.value);
                const IcuTextInput<UChar> rules(memory,call(3),call(3)?integer(4):0,status.value);
                if(U_FAILURE(status.value))return done();
                UParseError parse{};
                read_icu_record(memory,call(5),parse);
                item.reset(utrans_openU(id.get(),id.length,static_cast<UTransDirection>(integer(2)),rules.get(),
                                        rules.length,call(5)?&parse:nullptr,&status.value));
                write_icu_record(memory,call(5),parse);
            }else item.reset(name=="utrans_clone"?utrans_clone(transform,&status.value):utrans_openInverse(transform,&status.value));
            if(!item)return done();
            std::int32_t length{};
            const auto* text=utrans_getUnicodeID(item.get(),&length);
            const auto count=static_cast<std::size_t>(length)+1;
            const auto handle=allocate_heap(memory,sizeof(Identity)+2*count);
            if(!handle)throw std::bad_alloc();
            try{
                write_icu_record(memory,handle,Identity{Identity::signature,length});
                memory.write(GuestAddress{handle+sizeof(Identity)},icu_bytes(text,count));
                local.transforms.emplace(handle,std::move(item));
            }catch(...){(void)free_heap(memory,handle,state);throw;}
            return done(handle);
        }
        if(name=="utrans_register"){
            utrans_register(found->second.release(),&status.value);
            local.transforms.erase(found);
            (void)free_heap(memory,call(0),state);
            return done();
        }
        if(name=="utrans_setFilter"){
            const IcuTextInput<UChar> pattern(memory,call(1),call(1)?integer(2):0,status.value);
            if(U_SUCCESS(status.value))utrans_setFilter(transform,pattern.get(),pattern.length,&status.value);
            return done();
        }
        if(name=="utrans_toRules")
            return done(icu_preserving_output<UChar>(memory,call(2),integer(3),status,
                [&](UChar* dest,std::int32_t size,UErrorCode* error){
                    return utrans_toRules(transform,static_cast<UBool>(call(1)),dest,size,error);
                }));
        if(name=="utrans_getSourceSet"){
            if(call(2)){
                const auto* fill=icu_sets_?icu_sets_->get(call(2)):nullptr;
                if(!fill)return invalid();
                if(uset_isFrozen(fill))return done(call(2));
            }
            OwnedIcuSet set(utrans_getSourceSet(transform,static_cast<UBool>(call(1)),nullptr,&status.value));
            if(!set)return done(failed_result);
            const auto handle=install_icu_set(state,memory,call(2),set.release());
            if(!handle)throw std::bad_alloc();
            return done(handle);
        }
        const bool incremental=name=="utrans_transIncrementalUChars";
        const auto pos=call(incremental?4:5);
        const auto capacity=integer(3);
        if(!call(1) || !pos || capacity<0)return invalid();
        const auto length=call(2)?load(call(2)):-1;
        if(length>capacity)return invalid();
        const IcuTextInput<UChar> input(memory,call(1),length<0?-1:length,status.value);
        if(U_FAILURE(status.value))return done();
        const auto original=length<0?static_cast<std::int32_t>(std::char_traits<UChar>::length(input.get())):length;
        if(original>capacity)return invalid();
        UTransPosition initial_pos{},position{};
        std::int32_t initial_limit{},limit{},used{};
        if(incremental)read_icu_record(memory,pos,initial_pos);
        else initial_limit=load(pos);
        std::vector<UChar> text;
        const auto initial_error=status.value;
        const auto convert=[&](std::int32_t size,bool preserve){
            text.resize(static_cast<std::size_t>(std::max(size,1)));
            if(preserve && size)
                memory.read(GuestAddress{call(1)},{reinterpret_cast<std::uint8_t*>(text.data()),std::size_t(size)*2});
            else std::copy_n(input.get(),original,text.data());
            used=original;position=initial_pos;limit=initial_limit;status.value=initial_error;
            if(incremental)utrans_transIncrementalUChars(transform,text.data(),&used,size,&position,&status.value);
            else utrans_transUChars(transform,text.data(),&used,size,integer(4),&limit,&status.value);
        };
        // 呼叫端可保留很大的空間，只依實際文字長度配置與回寫。
        const auto first=std::min(capacity,std::max(original,256));
        convert(first,false);
        if(first<capacity && (status.value==U_BUFFER_OVERFLOW_ERROR || status.value==U_STRING_NOT_TERMINATED_WARNING)){
            const auto required=std::int64_t(used)+1;
            convert(static_cast<std::int32_t>(std::clamp<std::int64_t>(required,original,capacity)),false);
        }
        if(status.value==U_BUFFER_OVERFLOW_ERROR){
            // ICU 在最終容量不足前可能已原地修改部分字元；保留其餘客體內容。
            convert(capacity,true);
            if(capacity)memory.write(GuestAddress{call(1)},icu_bytes(text.data(),static_cast<std::size_t>(capacity)));
        }else if(U_SUCCESS(status.value)){
            const auto written=std::min<std::int64_t>(capacity,std::int64_t(used)+1);
            if(written>0)memory.write(GuestAddress{call(1)},icu_bytes(text.data(),static_cast<std::size_t>(written)));
        }
        if(incremental)write_icu_record(memory,pos,position);
        else store(pos,limit);
        store(call(2),used);
        return done();
    }catch(const std::bad_alloc&){status.value=U_MEMORY_ALLOCATION_ERROR;return done(failed_result);}
}
