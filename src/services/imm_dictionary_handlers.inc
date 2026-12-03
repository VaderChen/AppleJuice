    // 用輸入來源識別碼保存詞庫，宿主重新排序 HKL 後仍能找到同一份資料。
    const auto dictionary_path=[](const NativeInputMethod& method){
        return u"Software\\AppleJuice\\Input Method\\Dictionary\\"+method.identifier;
    };
    const auto word_snapshot=[this,dictionary_path](GuestState& s,GuestMemory& m,const NativeInputMethod& method){
        std::vector<ImmWord> words;
        GuestScratch scratch(*this,m,s);
        const auto path=scratch.text(dictionary_path(method)), slot=scratch.allocate(x86_?4:8);
        if(!path || !slot)throw ImmDictionaryError{8};
        // 讀取 HKCU 機碼沿用既有權限、WOW64 與登錄交易。回呼前關閉 handle，允許回呼重入增刪。
        const auto error=nested_service(s,m,"advapi32.dll","RegOpenKeyExW",{0x80000001U,path,0,1,slot});
        if(error==2 || error==3)return words;
        if(error)throw ImmDictionaryError{static_cast<std::uint32_t>(error)};
        const auto handle=m.load(GuestAddress{slot},x86_?32:64);
        const auto close=[&]{(void)nested_service(s,m,"advapi32.dll","RegCloseKey",{handle});};
        try{
            const auto key=runtime_.registry.handles.find(handle);
            if(key==runtime_.registry.handles.end())throw ImmDictionaryError{6};
            const auto values=runtime_.registry.keys.find(key->second.path);
            if(values==runtime_.registry.keys.end())throw ImmDictionaryError{1018};
            words=imm_registered_words(values->second);
        }catch(...){close();throw;}
        close();
        return words;
    };
    const auto imm_name=service.symbol;
    if(imm_name.starts_with("ImmRegisterWord") || imm_name.starts_with("ImmUnregisterWord") ||
       imm_name.starts_with("ImmEnumRegisterWord") || imm_name.starts_with("ImmGetRegisterWordStyle") ||
       imm_name.starts_with("ImmGetConversionList")){
        return nested_continuation(state,memory,imm_name,
            [this,service,dictionary_path,word_snapshot](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto name=service.symbol;
            const bool wide=name.ends_with('W');
            const auto finish=[&](std::uint32_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            try{
                const auto layout=static_cast<std::uint32_t>(call(0));
                const auto methods=native_input_methods();
                const auto method=std::ranges::find(methods,layout,&NativeInputMethod::layout);
                if(method==methods.end())throw ImmDictionaryError{6};
                const auto page=ansi_codepage_for_language(static_cast<std::uint16_t>(layout));
                if(!page)throw ImmDictionaryError{1113};

                if(name.starts_with("ImmGetRegisterWordStyle")){
                    const auto capacity=static_cast<std::uint32_t>(call(1));
                    constexpr auto available=static_cast<std::uint32_t>(std::size(imm_word_styles));
                    if(!capacity)co_return finish(available);
                    if(!call(2))throw ImmDictionaryError{87};
                    const auto count=std::min(capacity,available);
                    m.write(GuestAddress{call(2)},imm_style_bytes(wide,page,count));
                    co_return finish(count);
                }

                constexpr std::uint64_t current_user=0x80000001U;
                if(name.starts_with("ImmRegisterWord") || name.starts_with("ImmUnregisterWord")){
                    const auto id=static_cast<std::uint32_t>(call(2));
                    const auto style=std::ranges::find(imm_word_styles,id,&ImmWordStyle::id);
                    if(!call(1) || !call(3) || style==std::end(imm_word_styles))throw ImmDictionaryError{87};
                    const auto reading=imm_read_word_text(m,call(1),wide,page);
                    const auto word=imm_read_word_text(m,call(3),wide,page);
                    if(reading.empty() || word.empty())throw ImmDictionaryError{87};
                    const auto bytes=registry_direct::multi_string_bytes({std::u16string(style->key),reading,word});
                    GuestScratch scratch(*this,m,s);
                    const auto path=scratch.text(dictionary_path(*method)), key=scratch.text(imm_word_value_name(bytes));
                    if(!path || !key)throw ImmDictionaryError{8};
                    std::uint64_t error;
                    if(name.starts_with("ImmUnregisterWord")){
                        error=nested_service(s,m,"advapi32.dll","RegDeleteKeyValueW",{current_user,path,key});
                    }else{
                        const auto data=scratch.allocate(bytes.size());
                        if(!data)throw ImmDictionaryError{8};
                        m.write(GuestAddress{data},bytes);
                        error=nested_service(s,m,"advapi32.dll","RegSetKeyValueW",{current_user,path,key,7,data,bytes.size()});
                    }
                    if(error)throw ImmDictionaryError{static_cast<std::uint32_t>(error)};
                    co_return finish(1);
                }

                if(name.starts_with("ImmGetConversionList")){
                    const auto context=gui_.input_contexts.find(call(1));
                    if(context==gui_.input_contexts.end())throw ImmDictionaryError{6};
                    const auto flag=static_cast<std::uint32_t>(call(5));
                    if(!call(2) || flag<1 || flag>3)throw ImmDictionaryError{87};
                    const auto source=imm_read_word_text(m,call(2),wide,page);
                    if(source.empty())co_return finish(0);
                    const auto selected=selected_keyboard_layout(context->second.thread);
                    const bool current=selected?static_cast<std::uint32_t>(selected)==layout:method->current;
                    const GuiImeData empty;
                    const auto list=imm_word_candidates(word_snapshot(s,m,*method),current?context->second.data:empty,source,flag!=1);
                    if(list.text.empty())co_return finish(0);
                    if(flag==3)co_return finish(static_cast<std::uint32_t>(imm_bytes_for_output(list.text.front(),wide,page).size()));
                    const auto bytes=imm_candidate_bytes(list,wide,page);
                    const auto capacity=static_cast<std::uint32_t>(call(4));
                    if(capacity){
                        if(!call(3))throw ImmDictionaryError{87};
                        if(capacity<bytes.size())throw ImmDictionaryError{122};
                        m.write(GuestAddress{call(3)},bytes);
                    }
                    co_return finish(static_cast<std::uint32_t>(bytes.size()));
                }

                const auto callback=call(1), data=call(5);
                if(!callback)throw ImmDictionaryError{87};
                const auto filter=[&](unsigned i)->std::optional<std::u16string>{
                    if(!call(i))return std::nullopt;
                    return imm_read_word_text(m,call(i),wide,page);
                };
                const auto reading=filter(2), word=filter(4);
                const auto style=static_cast<std::uint32_t>(call(3));
                const auto words=word_snapshot(s,m,*method);
                std::uint32_t result=0;
                for(const auto& entry:words){
                    if((reading && *reading!=entry.reading) || (style && style!=entry.style->id) || (word && *word!=entry.word))continue;
                    GuestScratch strings(*this,m,s);
                    const auto copy=[&](std::u16string_view value){
                        const auto bytes=imm_bytes_for_output(value,wide,page);
                        const auto pointer=strings.allocate(bytes.size());
                        if(!pointer)throw ImmDictionaryError{8};
                        m.write(GuestAddress{pointer},bytes);
                        return pointer;
                    };
                    const auto r=copy(entry.reading), w=copy(entry.word);
                    result=static_cast<std::uint32_t>(co_await service_callback::call_value(callback,{r,entry.style->id,w,data}));
                    if(!result)break;
                }
                co_return finish(result);
            }catch(const ImmDictionaryError& error){last_error_=error.code;}
             catch(const std::bad_alloc&){last_error_=8;}
             catch(const std::length_error&){last_error_=8;}
            co_return finish(0);
        });
    }
