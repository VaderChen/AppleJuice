// CRT 提供目前執行緒的 lconv。facet 各自擁有四份快照，格式排列由客體常式完成。
if(service.family=="x64arm.msvc" && service.symbol=="PrepareMoneyPunctuation"){
    const unsigned ver=static_cast<unsigned>(call(0)),kind=static_cast<unsigned>(call(1));
    std::uint64_t self=call(2);
    const auto output=call(3),label=call(5),slot=call(7);
    const auto source=static_cast<MoneyLocaleSource>(call(4));
    const unsigned p=x86_?4:8, width=kind?2:1;
    const auto bits=static_cast<std::uint8_t>(p*8);
    const bool modern=msvcp_money::modern(ver),conversion=ver>=71;
    if(kind>=3 || (modern && !slot))throw HostCallFault("貨幣標點 facet 的配置方式無效");
    const auto size=modern?msvcp_money::modern_punct_size(p):7*p+(conversion?24U:16U);
    memory.check(GuestAddress{output},8,Access::Write);
    if(slot)memory.check(GuestAddress{slot},p,Access::Write);
    else memory.check(GuestAddress{self},7*p+(conversion?24:13),Access::Write);
    const bool international=(call(6)&255)!=0;
    if(source==MoneyLocaleSource::Named && !label){
        throw_msvc_exception(state,memory,service,MsvcExceptionKind::RuntimeError);return {};
    }
    std::array<std::uint64_t,4> allocated{};
    std::uint64_t temporary{};
    const auto discard_locale=[&]{
        if(const auto locale=std::exchange(temporary,0)){
            runtime_.crt_locales.erase(locale);
            (void)free_heap(memory,locale,state);
        }
    };
    const auto unwind=[&]{
        for(auto block:allocated)if(block)(void)free_heap(memory,block,state);
        if(slot && self)(void)free_heap(memory,self,state);
        discard_locale();
    };
    try{
        select_crt_locale_context(memory,crt_time::runtime(ver));
        const auto& current=current_crt_locale(state,memory);
        const auto* selected=&current;
        if(source!=MoneyLocaleSource::Active){
            std::uint64_t name_address=source==MoneyLocaleSource::Named?label:0;
            if(source==MoneyLocaleSource::Locale && label){
                const auto imp=memory.load(GuestAddress{label},bits);
                if(imp && imp!=msvcp100_->global){
                    const auto storage=imp+5*p+8;
                    name_address=memory.load(GuestAddress{storage+16+p},bits)<16?storage:memory.load(GuestAddress{storage},bits);
                }
            }
            auto replacement=current;
            const auto name=name_address?ansi_to_utf16(read_ansi(memory,name_address,4095)):u"C";
            if(name==u"*" && modern){
                selected=&current;
            }else if(windows_crt_select_categories(replacement,0,name)){
                temporary=create_crt_locale(state,memory,std::move(replacement));
                selected=&runtime_.crt_locales.at(temporary);
            }else if(modern){
                throw MsvcExceptionKind::RuntimeError;
            }
        }
        const auto& category=selected->categories[2];
        const auto conv=crt_locale_pointers(memory,*selected,p).lconv;
        if(slot){
            self=allocate_heap(memory,size);
            if(!self)throw std::bad_alloc{};
        }
        const auto field=[&](unsigned i){return memory.load(GuestAddress{conv+i*p},bits);};
        const auto wide_field=[&](unsigned i){return memory.load(GuestAddress{conv+10*p+8+i*p},bits);};
        std::array<std::uint8_t,8> flags{};
        memory.read(GuestAddress{conv+10*p},flags);
        const auto separator=[&](unsigned i)->unsigned{
            if(modern && kind==2)return static_cast<unsigned>(memory.load(GuestAddress{wide_field(i-1)},16));
            const auto byte=static_cast<std::uint8_t>(memory.load(GuestAddress{field(i)},8));
            if(!kind || (kind==1 && ver!=60))return byte;
            if(ver<=70 && byte>=128)return 0xffff;
            const auto ch=windows_crt_decode(std::span{&byte,1},category.codepage);
            return ch.status==CrtDecodedCharacter::Status::Complete?ch.character:ver<=70?0xffff:0;
        };
        const auto decimal=separator(5),thousands=separator(6);
        static constexpr unsigned slots[]{2,4,5,6};
        for(const auto index:slots)memory.store(GuestAddress{self+index*p},bits,0);
        const std::array<std::string,4> strings{read_ansi(memory,field(7)),read_ansi(memory,field(international?3:4)),
            flags[6]>4?"":read_ansi(memory,field(8)),flags[7]>4?"-":read_ansi(memory,field(9))};
        for(unsigned i=0;i<strings.size();++i){
            const auto& text=strings[i];
            const bool wide=i && kind;
            std::span bytes{reinterpret_cast<const std::uint8_t*>(text.data()),text.size()};
            std::vector<std::uint8_t> buffer;
            if(modern && kind==2 && i){
                std::u16string value;
                if(i==1)value=read_utf16(memory,GuestAddress{wide_field(international?2U:3U)});
                else if(i==2 && flags[6]<=4)value=read_utf16(memory,GuestAddress{wide_field(6)});
                else if(i==3)value=flags[7]>4?std::u16string{u"-"}:read_utf16(memory,GuestAddress{wide_field(7)});
                buffer=utf16_bytes(value);
            }else{
                buffer.reserve((bytes.size()+1)*(wide?2:1));
                while(!bytes.empty()){
                    unsigned c=bytes.front();
                    std::size_t length=1;
                    if(wide && kind==2){
                        const auto ch=windows_crt_decode(bytes,category.codepage);
                        if(ch.status!=CrtDecodedCharacter::Status::Complete || ch.character>0xffff){
                            memory.store(GuestAddress{runtime_.errno_cell},32,42);
                            break;
                        }
                        c=ch.character;length=ch.bytes;
                    }else if(wide && ver==60 && c>=128)c=0xffff;
                    buffer.push_back(static_cast<std::uint8_t>(c));
                    if(wide)buffer.push_back(static_cast<std::uint8_t>(c>>8));
                    bytes=bytes.subspan(length);
                }
                buffer.resize(buffer.size()+(wide?2:1));
            }
            allocated[i]=allocate_heap(memory,buffer.size());
            if(!allocated[i])throw std::bad_alloc{};
            memory.write(GuestAddress{allocated[i]},buffer);
        }
        for(unsigned i=0;i<allocated.size();++i)memory.store(GuestAddress{self+slots[i]*p},bits,allocated[i]);
        memory.store(GuestAddress{self+3*p},static_cast<std::uint8_t>(8*width),decimal);
        memory.store(GuestAddress{self+3*p+width},static_cast<std::uint8_t>(8*width),thousands);
        if(modern){
            memory.write(GuestAddress{self+7*p+16},msvcp_locale_vectors::conversion(category));
        }else if(conversion)memory.store(GuestAddress{self+7*p+16},64,msvcp_locale_vectors::packed(category));
        memory.write(GuestAddress{output},flags);
        discard_locale();
        if(modern){
            Msvcp100State::FacetLocale metadata;
            metadata.resources.assign(allocated.begin(),allocated.end());
            if(!msvcp100_->facet_locales.emplace(self,std::move(metadata)).second)
                throw HostCallFault("重複配置貨幣標點 facet");
        }
    }catch(const std::bad_alloc&){
        unwind();throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};
    }catch(MsvcExceptionKind error){
        unwind();throw_msvc_exception(state,memory,service,error);return {};
    }catch(...){unwind();throw;}
    call.return_to(state,self);return {};
}
