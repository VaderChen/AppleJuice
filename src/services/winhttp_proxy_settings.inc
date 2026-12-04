    if(service.family=="winhttp.dll" && (service.symbol.starts_with("WinHttpGetDefaultProxy") ||
       service.symbol.starts_with("WinHttpSetDefaultProxy") || service.symbol.find("ProxySettings")!=std::string_view::npos)){
        using namespace http_proxy;
        using ProxyError=http_proxy::Error;
        const auto name=service.symbol;
        const bool legacy=name.ends_with("ProxyConfiguration"),setting=name.starts_with("WinHttpSet") || name.starts_with("WinHttpWrite");
        const unsigned unit=x86_?4U:8U;
        const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto abi=settings_abi(x86_);
        const auto check=[&](std::uint64_t at,std::size_t size,Access access=Access::Write){
            if(!at)throw ProxyError{87};memory.check(GuestAddress{at},size,access);
        };
        const auto text=[&](std::uint64_t at,unsigned limit=65536){return at?read_utf16(memory,GuestAddress{at},limit):std::u16string{};};
        const auto pointer=[&](std::uint64_t at,unsigned offset){return memory.load(GuestAddress{at+offset},bits);};
        const auto word=[&](std::uint64_t at,unsigned offset){return static_cast<std::uint32_t>(memory.load(GuestAddress{at+offset},32));};
        const auto status=[&](std::uint32_t code){
            if(legacy){if(code)last_error_=code;result=code?0:1;}
            else result=name=="WinHttpFreeProxySettings"?0:code;
            arg.return_to(state,result);return std::optional<std::uint32_t>{};
        };
        try{
            if(name=="WinHttpFreeProxySettings"){
                if(!arg(0))return status(0);
                const auto at=arg(0);check(at,abi.size);
                std::uint64_t base=0;
                for(auto offset:abi.text)if((base=pointer(at,offset)))break;
                if(!base)base=pointer(at,abi.addresses);
                if(!base)base=pointer(at,abi.keys);
                if(base){
                    const auto owned=proxy_result_allocations_.find(base);
                    if(owned==proxy_result_allocations_.end() || owned->second)return status(87);
                    (void)free_heap(memory,base,state);proxy_result_allocations_.erase(owned);
                }
                memory.fill(GuestAddress{at},0,abi.size);return status(0);
            }
            if(!legacy){
                const auto handle=runtime_.http.handles.find(arg(0));
                if(handle==runtime_.http.handles.end())throw ProxyError{6};
                if(handle->second.inet || handle->second.kind!=HttpHandle::Kind::Session)throw ProxyError{12018};
            }
            Settings config;
            if(legacy){
                check(arg(0),unit*3,setting?Access::Read:Access::Write);
                if(setting){
                    const auto access=word(arg(0),0);if(access!=1 && access!=3)throw ProxyError{87};
                    if(access==3){
                        if(!pointer(arg(0),unit))throw ProxyError{87};
                        config.flags=2;config.text[Proxy]=text(pointer(arg(0),unit));config.text[Bypass]=text(pointer(arg(0),unit*2));
                    }
                }
            }else if(setting){
                const auto at=arg(2);check(at,abi.size,Access::Read);if(word(at,0)!=abi.size)throw ProxyError{87};
                config.flags=word(at,4);config.version=word(at,8);
                for(unsigned i=0;i<abi.text.size();++i)config.text[i]=text(pointer(at,abi.text[i]),i==Connection?256:65536);
                config.discovery=word(at,abi.discovery);config.reload=word(at,abi.reload);
                config.detected_at=word(at,abi.detected_at)|(std::uint64_t{word(at,abi.detected_at+4)}<<32);
                if(!config.flags || (config.flags&~15U) || (config.discovery&~3U) ||
                   ((config.flags&2) && config.text[Proxy].empty()) || ((config.flags&4) && config.text[Script].empty()))throw ProxyError{87};
                const auto addresses=word(at,abi.address_count),keys=word(at,abi.key_count);
                if(addresses>4096 || keys>4096)throw ProxyError{87};
                if(addresses){
                    const auto source=pointer(at,abi.addresses);check(source,4ULL*addresses,Access::Read);
                    config.addresses.reserve(addresses);
                    for(unsigned i=0;i<addresses;++i)config.addresses.push_back(word(source,i*4));
                }
                if(keys){
                    const auto source=pointer(at,abi.keys);check(source,NetworkKey{}.size()*keys,Access::Read);
                    config.keys.resize(keys);
                    for(unsigned i=0;i<keys;++i)memory.read(GuestAddress{source+i*config.keys[i].size()},config.keys[i]);
                }
            }else if(name=="WinHttpGetProxySettingsVersion")check(arg(1),4);
            else {
                check(arg(4),4);check(arg(5),4);check(arg(6),abi.size);
                config.text[Connection]=text(arg(1),256);
            }

            if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
            auto& registry=runtime_.registry;
            RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,!setting);
            if(transaction.error)throw ProxyError{transaction.error};
            const auto path=key(x86_);
            const auto entry=registry.keys.find(path);
            static const Values empty;
            const auto& values=entry==registry.keys.end()?empty:entry->second;
            if(entry!=registry.keys.end())(void)registry_security_access(path,setting?2:1);
            const auto version=settings_version(values);
            if(setting){
                if(!legacy && !arg(1) && config.version!=version)throw ProxyError{1306};
                if(version==UINT32_MAX)throw ProxyError{534};
                config.version=version+1;
                auto data=encode_settings(config,!legacy);
                const auto field=settings_value(config.text[Connection]);
                auto before=registry;bool accepted=false;
                struct Rollback {RegistryState& target;RegistryState& before;bool& accepted;~Rollback(){if(!accepted)target=std::move(before);}} rollback{registry,before,accepted};
                std::vector<std::u16string> created;
                for(std::size_t cursor=0;;){
                    const auto slash=path.find(u'\\',cursor+1),end=slash==path.npos?path.size():slash;const auto part=path.substr(0,end);
                    if(!registry.keys.contains(part)){
                        if(registry.keys.size()>=4096)throw ProxyError{8};const auto parent=part.substr(0,part.find_last_of(u'\\'));
                        if(part.size()>1){(void)registry_security_access(parent,4);registry.security_descriptors[part]=registry_creation_descriptor(registry_security_descriptor(parent),{});}
                        registry.keys.try_emplace(part);registry.display_names.try_emplace(part,part.substr(part.find_last_of(u'\\')+1));
                        registry.modified_times[part]=runtime_.system_filetime();registry.modified_times[parent]=runtime_.system_filetime();created.push_back(parent);
                    }
                    if(end==path.size())break;cursor=end;
                }
                (void)registry_security_access(path,2);
                auto& stored=registry.keys.at(path);
                const auto old=stored.find(field);const auto previous=old==stored.end()?0:old->second.bytes.size();
                if(registry.bytes-previous+data.size()>output_limit || (old==stored.end() && registry.values>=4096))throw ProxyError{8};
                registry.bytes=registry.bytes-previous+data.size();if(old==stored.end())++registry.values;
                stored[field]={3,std::move(data),field==value_name?u"WinHttpSettings":field};
                registry.modified_times[path]=runtime_.system_filetime();
                if(const auto error=transaction.commit())throw ProxyError{error};accepted=true;
                for(const auto& parent:created)poll_registry_notifications(false,parent,1);poll_registry_notifications(false,path,4);
            }else if(legacy){
                const auto defaults=read(registry,x86_);
                std::array<std::uint64_t,2> pointers{};
                try{
                    for(unsigned i=0;i<2;++i){
                        const auto& value=i?defaults.bypass:defaults.proxy;if(value.empty())continue;
                        const auto bytes=utf16_bytes(std::u16string(value.begin(),value.end()));
                        const auto p=allocate_heap(memory,bytes.size());if(!p)throw ProxyError{8};
                        pointers[i]=p;memory.write(GuestAddress{p},bytes);gui_.global_memory.emplace(p,GuiGlobalMemory{p,bytes.size(),0,0,false});
                    }
                    memory.fill(GuestAddress{arg(0)},0,unit*3);memory.store(GuestAddress{arg(0)},32,defaults.proxy.empty()?1:3);
                    for(unsigned i=0;i<2;++i)memory.store(GuestAddress{arg(0)+unit*(i+1)},bits,pointers[i]);
                }catch(...){for(auto p:pointers)if(p){gui_.global_memory.erase(p);(void)free_heap(memory,p,state);}throw;}
            }else if(name=="WinHttpGetProxySettingsVersion")memory.store(GuestAddress{arg(1)},32,version);
            else {
                const auto& requested=config.text[Connection];
                auto stored=decode_settings(values,settings_value(requested));
                const bool defaults=requested.empty() || !stored;
                if(!stored){
                    if(!requested.empty() && !arg(2))throw ProxyError{2};
                    if(!requested.empty())stored=decode_settings(values,value_name);
                }
                config=stored.value_or(Settings{});
                if(defaults && arg(3)){config.flags|=8;if(!config.discovery)config.discovery=3;}

                std::vector<std::uint8_t> payload;
                std::array<std::optional<std::size_t>,8> offsets{};
                for(unsigned i=0;i<abi.text.size();++i)if(!config.text[i].empty()){
                    offsets[i]=payload.size();const auto bytes=utf16_bytes(config.text[i]);payload.insert(payload.end(),bytes.begin(),bytes.end());
                }
                if(!config.addresses.empty()){
                    payload.resize((payload.size()+3)&~std::size_t{3});offsets[6]=payload.size();
                    for(auto address:config.addresses)for(unsigned i=0;i<4;++i)payload.push_back(static_cast<std::uint8_t>(address>>(8*i)));
                }
                if(!config.keys.empty()){
                    offsets[7]=payload.size();
                    for(const auto& network_key:config.keys)payload.insert(payload.end(),network_key.begin(),network_key.end());
                }
                const auto base=payload.empty()?0:allocate_heap(memory,payload.size());if(!payload.empty() && !base)throw ProxyError{8};
                try{
                    if(base){memory.write(GuestAddress{base},payload);proxy_result_allocations_.emplace(base,0);}
                    const auto at=arg(6);const auto put=[&](unsigned offset,std::uint64_t value){memory.store(GuestAddress{at+offset},32,value);};
                    const auto put_pointer=[&](unsigned offset,unsigned index){memory.store(GuestAddress{at+offset},bits,offsets[index]?base+*offsets[index]:0);};
                    memory.fill(GuestAddress{at},0,abi.size);
                    put(0,abi.size);put(4,config.flags);put(8,version);put(abi.discovery,config.discovery);put(abi.reload,config.reload);
                    put(abi.detected_at,config.detected_at);put(abi.detected_at+4,config.detected_at>>32);
                    put(abi.address_count,config.addresses.size());put(abi.key_count,config.keys.size());
                    for(unsigned i=0;i<abi.text.size();++i)put_pointer(abi.text[i],i);
                    put_pointer(abi.addresses,6);put_pointer(abi.keys,7);
                    memory.store(GuestAddress{arg(4)},32,version);memory.store(GuestAddress{arg(5)},32,defaults);
                }catch(...){if(base){proxy_result_allocations_.erase(base);(void)free_heap(memory,base,state);}throw;}
            }
            return status(0);
        }catch(const ProxyError& error){return status(error.code);}
        catch(const SecurityDescriptorError& error){return status(error.code);}
        catch(const MemoryFault&){return status(legacy?998:87);}
        catch(const std::invalid_argument&){return status(87);}
        catch(const std::bad_alloc&){return status(8);}
    }
