if(service.family=="advpack.dll"){
    constexpr std::uint32_t invalid=0x80070057U,no_file=0x80070002U,no_line=0x800f0102U,small=0x8007007aU;
    const bool opening=name.starts_with("OpenINFEngine"),extended=name.starts_with("TranslateInfStringEx");
    try{
        if(name=="CloseINFEngine"){
            if(!arg(0))return finish(invalid);
            close_handle(arg(0));return finish(0);
        }
        if(!arg(0) || (opening && !arg(3)) ||
           (!opening && (!arg(2) || !arg(3) || (!extended && !arg(6)) || (extended && !arg(1)))))return finish(invalid);
        State::Handle temporary;
        State::Handle* handle=&temporary;
        if(extended){
            const auto found=handles.find(arg(0));
            if(found==handles.end())return finish(invalid);
            handle=&found->second;
        }else{
            if(opening)memory.check(GuestAddress{arg(3)},unit,Access::Write);
            try{
                auto file=load(locate(read_text(arg(0))),nullptr);
                if(!(file.style&2U))throw Failure{wrong_style};
                handle->files.push_back(std::move(file));
            }catch(const Failure&){
                if(opening)memory.store(GuestAddress{arg(3)},width,invalid_handle);
                return finish(no_file);
            }
            // 安裝區段選取自己的 CustomDestination；省略該區段則保留未定義的 %LDID%。
            const auto& file=handle->files.front();
            const auto install=file.sections.find(fold(read_text(arg(1))));
            if(install!=file.sections.end()){
                const auto text=[&](const State::Field& field){
                    auto value=field_text(*handle,file,field,true);
                    if(value.size()>=2 && value.front()==u'\'' && value.back()==u'\'')value=value.substr(1,value.size()-2);
                    return value;
                };
                const auto destination=[&](const State::Section& definition,std::uint32_t flags)->std::u16string{
                    if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不讀取持久 INF 目的目錄");
                    RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
                    if(transaction.error)throw Failure{transaction.error};
                    RegistryTextView registry{runtime_.registry,{},registry_view(0,x86_)};
                    constexpr std::uint32_t registry_value=1,keep_semicolon=8,skip_directory_check=16;
                    const auto trim_semicolon=[&](std::u16string& value){
                        if(!(flags&keep_semicolon) && value.ends_with(u';'))value.pop_back();
                    };
                    std::u16string fallback;
                    for(const auto& row:definition.lines){
                        if(row.fields.size()>4)fallback=text(row.fields[4]);
                        if(row.fields.size()<3)continue;
                        const auto hive=fold(text(row.fields[0]));
                        const auto root=hive==u"hklm"?0x80000002U:hive==u"hkcu"?0x80000001U:
                                        hive==u"hkcr"?0x80000000U:hive==u"hku"?0x80000003U:0U;
                        if(!root)continue;
                        try{
                            auto path=registry_security_handle(root,1).first;
                            const auto subkey=text(row.fields[1]);if(!subkey.empty())path+=u"\\"+subkey;
                            const auto physical=registry.path_key(path);
                            if(!runtime_.registry.keys.contains(physical))continue;
                            (void)registry_security_access(physical,1);
                            auto value=registry.value_at(path,text(row.fields[2]));
                            if(!value)continue;
                            trim_semicolon(*value);
                            if(value->empty())continue;
                            if((flags&registry_value) && !(flags&skip_directory_check)){
                                const auto info=filesystem_.information(utf16_to_utf8(full_path(*value)));
                                if(info.error || !(info.metadata.attributes&0x10U))continue;
                            }
                            return std::move(*value);
                        }catch(const SecurityDescriptorError&){continue;}
                    }
                    trim_semicolon(fallback);
                    return fallback;
                };
                for(const auto& directive:install->second.lines){
                    if(!directive.keyed || fold(key_text(directive))!=u"customdestination")continue;
                    for(const auto& list_name:directive.fields){
                        const auto list=file.sections.find(fold(text(list_name)));
                        if(list==file.sections.end())continue;
                        for(const auto& mapping:list->second.lines){
                            if(!mapping.keyed || mapping.fields.empty())continue;
                            const auto definition=file.sections.find(fold(text(mapping.fields[0])));
                            if(definition==file.sections.end())continue;
                            const auto flags=mapping.fields.size()>1?driver_store::number(text(mapping.fields[1])).value_or(0):0U;
                            auto path=destination(definition->second,flags);
                            const auto assign=[&](const State::Field& key){
                                const auto id=driver_store::number(text(key));
                                if(id && *id>=0x8000 && *id<=0xffff)handle->dirids[*id]=path;
                            };
                            assign(mapping.key);for(const auto& key:mapping.additional_keys)assign(key);
                        }
                    }
                }
            }
        }
        if(opening){
            const auto id=publish_handle(std::move(temporary));
            try{memory.store(GuestAddress{arg(3)},width,id);}catch(...){close_handle(id);throw;}
            return finish(0);
        }
        const auto section=fold(read_text(arg(2))),key=fold(read_text(arg(3)));
        for(const auto& file:handle->files){
            const auto found=file.sections.find(section);
            if(found==file.sections.end())continue;
            for(const auto& line:found->second.lines){
                if(!line.keyed || fold(key_text(line))!=key)continue;
                std::u16string value;
                for(std::size_t i=0;i<line.fields.size();++i){
                    if(i)value+=u',';
                    value+=field_text(*handle,file,line.fields[i],true);
                }
                const auto bytes=encoded(value);
                const auto length=bytes.size()/(wide?2:1);
                if(arg(6))memory.store(GuestAddress{arg(6)},32,length);
                if(!arg(4))return finish(wide && !arg(5)?0:arg(5)?invalid:small);
                if(arg(5)<length)return finish(small);
                memory.write(GuestAddress{arg(4)},bytes);return finish(0);
            }
        }
        return finish(no_line);
    }catch(const MemoryFault&){return finish(0x80004003U);}
    catch(const Failure& failure){return finish(0x80070000U|(failure.code&0xffff));}
    catch(const std::bad_alloc&){return finish(0x8007000eU);}
}
