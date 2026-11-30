// 這些服務與預設轉碼器共用程序狀態。原生物件永遠由宿主持有，所有跨 ABI 指標都是客體地址。
std::optional<std::uint32_t> WindowsServices::invoke_icu_converter_object(
        GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    using namespace icu_converter_object;
    using icu_default_converter::Converter;
    const auto name=service.symbol;
    const WindowsCall call(state,memory,service);
    const auto finish=[&](std::uint64_t value=0){
        call.return_to(state,value);
        return std::optional<std::uint32_t>{};
    };
    if(name=="ucnv_flushCache")return finish(static_cast<std::uint32_t>(ucnv_flushCache()));
    if(!icu_converter_selectors_)icu_converter_selectors_=std::make_shared<IcuConverterSelectorState>();
    auto& objects=icu_converter_selectors_->converters;
    const auto handle=call(name=="ucnv_toAlgorithmic"?1:0);
    const auto found=objects.find(handle);
    auto* c=found==objects.end()?nullptr:found->second.native.get();
    if(name=="ucnv_close"){
        if(c){
            if(found->second.allocated)(void)free_heap(memory,handle,state);
            objects.erase(found);
        }
        return finish();
    }
    if(name=="ucnv_getMaxCharSize")return finish(c?static_cast<std::uint8_t>(ucnv_getMaxCharSize(c)):0);
    if(name=="ucnv_getMinCharSize")return finish(c?static_cast<std::uint8_t>(ucnv_getMinCharSize(c)):0);
    if(name=="ucnv_getType")return finish(static_cast<std::uint32_t>(c?ucnv_getType(c):UCNV_UNSUPPORTED_CONVERTER));
    if(name=="ucnv_isAmbiguous")return finish(ucnv_isAmbiguous(c)!=0);
    if(name=="ucnv_usesFallback")return finish(c?static_cast<std::uint8_t>(ucnv_usesFallback(c)):0);
    if(name=="ucnv_setFallback"){
        if(c){
            ucnv_setFallback(c,static_cast<UBool>(call(1)));
            memory.store(GuestAddress{handle+offsetof(View,fallback)},8,static_cast<std::uint8_t>(ucnv_usesFallback(c)));
        }
        return finish();
    }
    if(name.starts_with("ucnv_reset")){
        if(c){
            if(name=="ucnv_reset")ucnv_reset(c);
            else if(name=="ucnv_resetFromUnicode")ucnv_resetFromUnicode(c);
            else ucnv_resetToUnicode(c);
        }
        return finish();
    }
    if(name=="ucnv_fixFileSeparator"){
        const auto length=signed_argument(call(2));
        if(c && call(1) && length>0 && ucnv_isAmbiguous(c)){
            std::array<UChar,256> buffer{};
            for(std::int32_t at=0;at<length;){
                const auto count=std::min<std::int32_t>(length-at,256);
                const auto bytes=static_cast<std::size_t>(count)*sizeof(UChar);
                const GuestAddress where{call(1)+static_cast<std::uint64_t>(at)*sizeof(UChar)};
                memory.read(where,{reinterpret_cast<std::uint8_t*>(buffer.data()),bytes});
                const auto original=buffer;
                ucnv_fixFileSeparator(c,buffer.data(),count);
                for(std::int32_t i=0;i<count;++i){
                    const auto n=static_cast<std::size_t>(i);
                    if(original[n]!=buffer[n])memory.store(GuestAddress{where.value+2*n},16,buffer[n]);
                }
                at+=count;
            }
        }
        return finish();
    }
    IcuStatus status(memory,call(service.arguments-1));
    const auto initial=status.value;
    const auto done=[&](std::uint64_t value=0){
        if(status.value!=initial)status.commit();
        return finish(value);
    };
    const auto failure_value=name=="ucnv_getCCSID" || name=="ucnv_getPlatform" || name.ends_with("CountPending")
        ?UINT32_MAX:(name=="ucnv_getNextUChar"?0xffffU:0U);
    const auto invalid=[&](){status.value=U_ILLEGAL_ARGUMENT_ERROR;return done(failure_value);};
    if(U_FAILURE(initial))return finish(failure_value);
    const auto index=[&](unsigned n){return signed_argument(call(n));};
    const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    try{
        if(name.starts_with("ucnv_open") || name=="ucnv_clone" || name=="ucnv_safeClone"){
            Converter native(nullptr,ucnv_close);
            const bool legacy=name=="ucnv_safeClone";
            std::uint64_t place=0;
            const auto place_size=legacy?call(2):0;
            const auto room=place_size?signed_argument(memory.load(GuestAddress{place_size},32)):1;
            if(name=="ucnv_openCCSID"){
                native.reset(ucnv_openCCSID(index(0),static_cast<UConverterPlatform>(index(1)),&status.value));
            }else if(name.starts_with("ucnv_open")){
                const auto& selected=icu_converter_selectors_->default_name;
                const auto default_name=selected.empty()?icu_default_converter::initial_name():selected;
                std::string encoding;
                if(!call(0))encoding=default_name;
                else if(name=="ucnv_open")encoding=read_ansi(memory,call(0));
                else{
                    const auto length=crt_bounded_length(memory,call(0),UCNV_MAX_CONVERTER_NAME_LENGTH,2);
                    if(length>=UCNV_MAX_CONVERTER_NAME_LENGTH)return invalid();
                    const IcuTextInput<UChar> input(memory,call(0),static_cast<std::int32_t>(length),status.value);
                    auto provider=icu_default_converter::open(default_name.c_str());
                    if(!provider){status.value=U_FILE_ACCESS_ERROR;return done();}
                    const auto capacity=UCNV_GET_MAX_BYTES_FOR_STRING(input.length,ucnv_getMaxCharSize(provider.get()))+1;
                    encoding.resize(static_cast<std::size_t>(capacity));
                    const auto bytes=ucnv_fromUChars(provider.get(),encoding.data(),capacity,input.get(),input.length,&status.value);
                    if(U_FAILURE(status.value))return done();
                    encoding.resize(static_cast<std::size_t>(bytes));
                }
                native.reset(ucnv_open(encoding.c_str(),&status.value));
            }else{
                if(!c)return invalid();
                if(legacy && place_size && room<=0){
                    const auto* original=ucnv_getName(c,&status.value);
                    if(original && U_SUCCESS(status.value))memory.store(GuestAddress{place_size},32,
                        sizeof(View)+std::char_traits<char>::length(original)+1);
                    return done();
                }
                native.reset(ucnv_clone(c,&status.value));
            }
            if(!native || U_FAILURE(status.value))return done();
            UErrorCode metadata=U_ZERO_ERROR;
            const char* canonical=ucnv_getName(native.get(),&metadata);
            if(U_FAILURE(metadata) || !canonical){status.value=U_INTERNAL_PROGRAM_ERROR;return done();}
            const auto text_bytes=std::char_traits<char>::length(canonical)+1;
            const auto size=sizeof(View)+text_bytes;
            if(legacy && call(1) && room>0){
                const auto raw=call(1);
                const auto padding=(-raw)&(alignof(View)-1);
                if(size+padding<=static_cast<std::size_t>(room) && raw<=UINT64_MAX-padding){
                    place=raw+padding;
                    if(objects.contains(place))return invalid();
                }
            }
            const bool allocated=!place;
            if(allocated)place=allocate_heap(memory,size);
            if(!place){status.value=U_MEMORY_ALLOCATION_ERROR;return done();}
            try{
                View v{};
                v.ccsid=ucnv_getCCSID(native.get(),&v.ccsid_status);
                v.platform=ucnv_getPlatform(native.get(),&metadata);
                v.type=ucnv_getType(native.get());
                v.minimum=ucnv_getMinCharSize(native.get());
                v.maximum=ucnv_getMaxCharSize(native.get());
                v.fixed=ucnv_isFixedWidth(native.get(),&v.width_status);
                v.ambiguous=ucnv_isAmbiguous(native.get());
                v.fallback=ucnv_usesFallback(native.get());
                memory.check(GuestAddress{place},size,Access::Write);
                write_icu_record(memory,place,v);
                memory.write(GuestAddress{place+sizeof(v)},icu_bytes(canonical,text_bytes));
                if(legacy && allocated && place_size){
                    memory.store(GuestAddress{place_size},32,size);
                    status.value=U_SAFECLONE_ALLOCATED_WARNING;
                }
                objects.emplace(place,Object{std::move(native),allocated});
            }catch(...){if(allocated)(void)free_heap(memory,place,state);throw;}
            return done(place);
        }

        if(!c)return invalid();
        if(name=="ucnv_getName")return done(handle+sizeof(View));
        if(name=="ucnv_getCCSID")return done(static_cast<std::uint32_t>(ucnv_getCCSID(c,&status.value)));
        if(name=="ucnv_getPlatform")return done(static_cast<std::uint32_t>(ucnv_getPlatform(c,&status.value)));
        if(name=="ucnv_isFixedWidth")return done(ucnv_isFixedWidth(c,&status.value)!=0);
        if(name=="ucnv_getStarters"){
            if(!call(1))return invalid();
            std::array<UBool,256> starts{};
            ucnv_getStarters(c,starts.data(),&status.value);
            if(U_SUCCESS(status.value))memory.write(GuestAddress{call(1)},icu_bytes(starts.data(),starts.size()));
            return done();
        }
        if(name=="ucnv_getDisplayName"){
            const auto locale=call(1)?read_ansi(memory,call(1)):std::string{};
            return done(icu_output<UChar>(memory,call(2),index(3),status,IcuOutput::TruncatedString,
                [&](UChar* out,std::int32_t cap,UErrorCode* error){
                    return ucnv_getDisplayName(c,call(1)?locale.c_str():icu_default_locale(),out,cap,error);
                }));
        }
        if(name=="ucnv_getUnicodeSet"){
            if(!icu_sets_ || index(2)<0 || index(2)>UCNV_ROUNDTRIP_AND_FALLBACK_SET)return invalid();
            const auto it=icu_sets_->objects.find(call(1));
            if(it==icu_sets_->objects.end())return invalid();
            auto& obj=it->second;
            OwnedIcuSet replacement(uset_clone(obj.get()));
            if(!replacement){status.value=U_MEMORY_ALLOCATION_ERROR;return done();}
            ucnv_getUnicodeSet(c,replacement.get(),static_cast<UConverterUnicodeSet>(index(2)),&status.value);
            if(U_SUCCESS(status.value) && obj.owned && !uset_isFrozen(obj.get())){
                if(publish_icu_set(state,memory,call(1),obj,replacement.get()))obj.owned=std::move(replacement);
                else status.value=U_MEMORY_ALLOCATION_ERROR;
            }
            return done();
        }
        if(name=="ucnv_getSubstChars" || name=="ucnv_getInvalidChars"){
            short_buffer<char>(memory,call,c,status.value,name=="ucnv_getSubstChars"?ucnv_getSubstChars:ucnv_getInvalidChars);
            return done();
        }
        if(name=="ucnv_getInvalidUChars"){
            short_buffer<UChar>(memory,call,c,status.value,ucnv_getInvalidUChars);
            return done();
        }
        if(name=="ucnv_setSubstChars"){
            const auto length=std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(call(2)));
            if(length<=0 || !call(1))return invalid();
            std::array<char,128> bytes{};
            memory.read(GuestAddress{call(1)},{reinterpret_cast<std::uint8_t*>(bytes.data()),static_cast<std::size_t>(length)});
            ucnv_setSubstChars(c,bytes.data(),length,&status.value);
            return done();
        }
        if(name=="ucnv_setSubstString"){
            const IcuTextInput<UChar> in(memory,call(1),index(2),status.value);
            if(U_SUCCESS(status.value))ucnv_setSubstString(c,in.get(),in.length,&status.value);
            return done();
        }
        if(name.ends_with("CountPending")){
            const auto count=name=="ucnv_toUCountPending"?ucnv_toUCountPending(c,&status.value):ucnv_fromUCountPending(c,&status.value);
            return done(static_cast<std::uint32_t>(count));
        }
        if(name=="ucnv_toUnicode" || name=="ucnv_fromUnicode"){
            if(name=="ucnv_toUnicode")stream<char,UChar>(memory,call,bits,c,status.value,ucnv_toUnicode);
            else stream<UChar,char>(memory,call,bits,c,status.value,ucnv_fromUnicode);
            return done();
        }
        if(name=="ucnv_convertEx"){
            const auto from=objects.find(call(1));
            convert_ex(memory,call,bits,c,from==objects.end()?nullptr:from->second.native.get(),status.value);
            return done();
        }
        if(name=="ucnv_getNextUChar")return done(static_cast<std::uint32_t>(next(memory,call,bits,c,status.value)));
        if(name=="ucnv_toUChars" || name=="ucnv_fromUChars"){
            if(index(2)<0 || (!call(1) && index(2)))return invalid();
            if(name=="ucnv_toUChars"){
                const IcuTextInput<char> in(memory,call(3),index(4),status.value);
                if(U_FAILURE(status.value))return done();
                return done(output<UChar>(memory,call(1),index(2),status.value,[&](UChar* out,int32_t cap,UErrorCode* e){
                    return ucnv_toUChars(c,out,cap,in.get(),in.length,e);
                }));
            }
            const IcuTextInput<UChar> in(memory,call(3),index(4),status.value);
            if(U_FAILURE(status.value))return done();
            return done(output<char>(memory,call(1),index(2),status.value,[&](char* out,int32_t cap,UErrorCode* e){
                return ucnv_fromUChars(c,out,cap,in.get(),in.length,e);
            }));
        }
        if(name=="ucnv_fromAlgorithmic" || name=="ucnv_toAlgorithmic"){
            if(index(3)<0 || (!call(2) && index(3)) || !call(4))return invalid();
            const bool to=name=="ucnv_toAlgorithmic";
            const auto kind=static_cast<UConverterType>(index(to?0:1));
            const IcuTextInput<char> in(memory,call(4),index(5),status.value);
            if(U_FAILURE(status.value))return done();
            return done(output<char>(memory,call(2),index(3),status.value,[&](char* out,int32_t cap,UErrorCode* e){
                return to?ucnv_toAlgorithmic(kind,c,out,cap,in.get(),in.length,e):
                          ucnv_fromAlgorithmic(c,kind,out,cap,in.get(),in.length,e);
            }));
        }
        throw HostCallFault("未知 ICU 轉碼器物件服務");
    }catch(const std::bad_alloc&){
        status.value=U_MEMORY_ALLOCATION_ERROR;
        return done(failure_value);
    }
}
