        const auto element_exists=[&](const oleacc::Element& element){
            if(element.menu){
                const auto menu=gui_.menus.find(element.handle);
                return menu!=gui_.menus.end() && !element.object && element.child<=menu->second.size();
            }
            const auto window=gui_.windows.find(element.handle);
            return window!=gui_.windows.end() && !window->second.destroying && element.child<=INT32_MAX;
        };
        const auto read_identity=[&](std::uint64_t source,std::uint32_t length)->std::optional<oleacc::Element>{
            if(!source || length!=sizeof(oleacc::Identity))return {};
            oleacc::Identity data{};
            memory.read(GuestAddress{source},{reinterpret_cast<std::uint8_t*>(data.data()),sizeof(data)});
            if(data[0]!=oleacc::identity_tag || data[1]!=process_id() || data[2]>1)return {};
            const oleacc::Element element{data[3]|(std::uint64_t{data[4]}<<32),data[5],data[6],data[2]!=0};
            return element_exists(element)?std::optional{element}:std::nullopt;
        };
        const auto clear_identity_output=[&](std::uint64_t output,std::uint64_t length){
            if(!output || !length)return false;
            memory.check(GuestAddress{output},unit,Access::Write);
            memory.check(GuestAddress{length},4,Access::Write);
            put(output,0);memory.store(GuestAddress{length},32,0);
            return true;
        };
        const auto write_identity=[&](const oleacc::Element& element,std::uint64_t output,std::uint64_t length){
            const auto data=oleacc::encode_identity(element,process_id());
            const auto pointer=nested_service(state,memory,"ole32.dll","CoTaskMemAlloc",{sizeof(data)});
            if(!pointer)return 0x8007000eU;
            memory.write(GuestAddress{pointer},{reinterpret_cast<const std::uint8_t*>(data.data()),sizeof(data)});
            put(output,pointer);memory.store(GuestAddress{length},32,sizeof(data));
            return 0U;
        };
        const auto acc_make_interface=[&](std::uint64_t& vtable,std::span<const WindowsServiceDescriptor> entries){
            if(!vtable){
                const auto table=runtime_allocate(memory,{},entries.size()*unit);
                for(std::size_t i=0;i<entries.size();++i)
                    put(table+i*unit,resolve(entries[i].family,entries[i].symbol).value);
                vtable=table;
            }
            const auto address=allocate_heap(memory,unit);
            if(!address)throw std::bad_alloc{};
            put(address,vtable);
            return address;
        };
        if(name=="DllGetClassObject" && service.family=="oleacc.dll"){
            if(!arg(2))return finish(pointer_error);
            put(arg(2),0);
            if(!arg(0) || !arg(1))return finish(pointer_error);
            if(guid(arg(0))!=oleacc::classes[0].id)return finish(0x80040111U);
            const auto iid=guid(arg(1));
            if(iid!=oleacc::factory_iid && iid!=unknown_iid)return finish(no_interface);
            if(bridge.property_factories.size()>=65536)throw std::bad_alloc{};
            const auto instance=acc_make_interface(bridge.property_factory_table,acc_factory_methods);
            try{bridge.property_factories.emplace(instance,1);}
            catch(...){(void)free_heap(memory,instance,state);throw;}
            put(arg(2),instance);
            return finish(0);
        }
        if(name.starts_with("AccFactory.")){
            const auto found=bridge.property_factories.find(arg(0));
            if(found==bridge.property_factories.end())return finish(invalid);
            if(name=="AccFactory.AddRef")return finish(++found->second);
            if(name=="AccFactory.Release"){
                const auto count=--found->second;
                if(!count){bridge.property_factories.erase(found);(void)free_heap(memory,arg(0),state);}
                return finish(count);
            }
            if(name=="AccFactory.QueryInterface"){
                if(!arg(2))return finish(pointer_error);
                put(arg(2),0);
                if(!arg(1))return finish(pointer_error);
                const auto iid=guid(arg(1));
                if(iid!=oleacc::factory_iid && iid!=unknown_iid)return finish(no_interface);
                ++found->second;put(arg(2),arg(0));return finish(0);
            }
            if(name=="AccFactory.LockServer"){
                if(arg(1))++bridge.property_locks;
                else if(bridge.property_locks)--bridge.property_locks;
                return finish(0);
            }
            if(!arg(3))return finish(pointer_error);
            put(arg(3),0);
            if(arg(1))return finish(0x80040110U);
            if(!arg(2))return finish(pointer_error);
            const auto iid=guid(arg(2));
            if(iid!=oleacc::property_iid && iid!=unknown_iid)return finish(no_interface);
            if(!bridge.property_object)bridge.property_object=acc_make_interface(bridge.property_table,acc_property_methods);
            ++bridge.property_refs;put(arg(3),bridge.property_object);return finish(0);
        }
        if(name.starts_with("AccProps.")){
            if(name=="AccProps.Reap"){
                std::vector<oleacc::Key> expired;
                std::vector<GuestCallback> released;
                for(const auto& [key,value]:bridge.annotations){
                    const auto& element=key.first;
                    if(element.menu?gui_.menus.contains(element.handle):gui_.windows.contains(element.handle))continue;
                    expired.push_back(key);
                    if(const auto* server=std::get_if<oleacc::Server>(&value))
                        released.push_back({method(server->pointer,2),{server->pointer}});
                }
                for(const auto& key:expired)bridge.annotations.erase(key);
                if(released.empty())return finish(0);
                start_callbacks(state,memory,std::move(released),Continuation::Return,0);return {};
            }
            if(!bridge.property_object || arg(0)!=bridge.property_object)return finish(invalid);
            const auto operation=name.substr(9);
            if(operation=="AddRef")return finish(++bridge.property_refs);
            if(operation=="Release"){
                const auto count=--bridge.property_refs;
                if(!count){(void)free_heap(memory,bridge.property_object,state);bridge.property_object=0;}
                return finish(count);
            }
            if(operation=="QueryInterface"){
                if(!arg(2))return finish(pointer_error);
                put(arg(2),0);
                if(!arg(1))return finish(pointer_error);
                const auto iid=guid(arg(1));
                if(iid!=oleacc::property_iid && iid!=unknown_iid)return finish(no_interface);
                ++bridge.property_refs;put(arg(2),bridge.property_object);return finish(0);
            }
            const bool menu=operation.find("Hmenu")!=operation.npos;
            const bool identity=!menu && operation.find("Hwnd")==operation.npos;
            const unsigned args_after_id=menu || identity?3U:4U;
            if(operation.starts_with("Decompose")){
                const auto element=read_identity(arg(1),static_cast<std::uint32_t>(arg(2)));
                if(!element || element->menu!=menu || !arg(3) || !arg(4) || (!menu && !arg(5)))return finish(invalid);
                memory.check(GuestAddress{arg(3)},unit,Access::Write);
                memory.check(GuestAddress{arg(4)},4,Access::Write);
                if(!menu)memory.check(GuestAddress{arg(5)},4,Access::Write);
                put(arg(3),element->handle);
                memory.store(GuestAddress{arg(4)},32,menu?element->child:element->object);
                if(!menu)memory.store(GuestAddress{arg(5)},32,element->child);
                return finish(0);
            }
            std::optional<oleacc::Element> element;
            if(identity)element=read_identity(arg(1),static_cast<std::uint32_t>(arg(2)));
            else element=oleacc::Element{arg(1),menu?0U:static_cast<std::uint32_t>(arg(2)),static_cast<std::uint32_t>(arg(menu?2:3)),menu};
            if(operation.starts_with("Compose")){
                const auto out=arg(args_after_id),length=arg(args_after_id+1);
                if(!clear_identity_output(out,length) || !element || !element_exists(*element))return finish(invalid);
                return finish(write_identity(*element,out,length));
            }
            if(!element || !element_exists(*element))return finish(invalid);
            const bool clear=operation.starts_with("Clear"),server=operation.ends_with("Server");
            std::vector<oleacc::Key> keys;
            std::optional<oleacc::Annotation> replacement;
            if(clear || server){
                const auto list=arg(args_after_id);
                const auto count=static_cast<std::int32_t>(arg(args_after_id+1));
                if(count<0 || count>4096 || (count && !list))return finish(invalid);
                for(int i=0;i<count;++i){
                    const auto property=guid(list+16U*static_cast<unsigned>(i));
                    if(server && std::ranges::none_of(oleacc::properties,[&](const auto& entry){return entry.id==property && !entry.getter.empty();}))return finish(invalid);
                    keys.emplace_back(*element,property);
                }
                std::ranges::sort(keys);keys.erase(std::unique(keys.begin(),keys.end()),keys.end());
                if(server){
                    const auto pointer=arg(args_after_id+2),scope=arg(args_after_id+3);
                    if(!pointer || scope>1 || keys.empty())return finish(invalid);
                    replacement=oleacc::Server{pointer,scope!=0};
                }
            }else{
                const auto property=guid(arg(args_after_id));
                const auto entry=std::ranges::find(oleacc::properties,property,&oleacc::Property::id);
                if(entry==std::end(oleacc::properties) || !entry->direct)return finish(invalid);
                const auto input=arg(args_after_id+1);
                oleacc::Value value;
                if(operation.ends_with("Str")){
                    if(entry->type!=8 || !input)return finish(invalid);
                    value=read_utf16(memory,GuestAddress{input});
                }else{
                    if(memory.load(GuestAddress{input},16)!=entry->type)return finish(invalid);
                    if(entry->type==3)value=static_cast<std::uint32_t>(memory.load(GuestAddress{input+8},32));
                    else{
                        const auto pointer=memory.load(GuestAddress{input+8},bits);
                        if(!pointer)value=std::u16string{};
                        else{
                            const auto bytes=memory.load(GuestAddress{pointer-4},32);
                            if((bytes&1) || bytes>65534)return finish(invalid);
                            value=read_utf16_counted(memory,GuestAddress{pointer},bytes/2);
                        }
                    }
                }
                if(property==oleacc::value_map && !oleacc::parse_value_map(std::get<std::u16string>(value)))return finish(invalid);
                keys.emplace_back(*element,property);replacement=std::move(value);
            }
            if(!server){
                // 先配置替換節點和回呼，再一次發布整筆修改。
                std::vector<GuestCallback> callbacks;
                std::map<oleacc::Key,oleacc::Annotation> staged;
                auto size=bridge.annotations.size();
                for(const auto& key:keys){
                    if(const auto it=bridge.annotations.find(key);it!=bridge.annotations.end()){
                        --size;
                        if(const auto* previous=std::get_if<oleacc::Server>(&it->second))
                            callbacks.push_back({method(previous->pointer,2),{previous->pointer}});
                    }
                    if(replacement)staged.emplace(key,*replacement);
                }
                if(size+staged.size()>65536)return finish(0x8007000eU);
                for(const auto& key:keys)bridge.annotations.erase(key);
                bridge.annotations.merge(staged);
                if(callbacks.empty())return finish(0);
                start_callbacks(state,memory,std::move(callbacks),Continuation::Return,0);return {};
            }
            const auto pointer=std::get<oleacc::Server>(*replacement).pointer;
            const auto hold=method(pointer,1),drop=method(pointer,2);
            return nested_continuation(state,memory,name,[this,service,keys=std::move(keys),replacement=std::move(*replacement),pointer,hold,drop]
                (GuestState& guest,GuestMemory& data)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(guest,data,service);
                    std::vector<std::uint64_t> released;
                    for(std::size_t i=0;i<keys.size();++i)(void)co_await service_callback::call(hold,{pointer});
                    std::uint32_t result=0;
                    try{
                        auto& current=accessible_->annotations;
                        std::map<oleacc::Key,oleacc::Annotation> staged;
                        auto size=current.size();
                        const auto& target=keys.front().first;
                        if(target.menu?!gui_.menus.contains(target.handle):!gui_.windows.contains(target.handle))result=invalid;
                        else for(const auto& key:keys){
                            if(const auto old=current.find(key);old!=current.end()){
                                --size;
                                if(const auto* server=std::get_if<oleacc::Server>(&old->second))released.push_back(server->pointer);
                            }
                            staged.emplace(key,replacement);
                        }
                        if(size+staged.size()>65536)result=0x8007000eU;
                        if(!result){
                            for(const auto& key:keys)current.erase(key);
                            current.merge(staged);
                        }
                    }catch(const std::bad_alloc&){result=0x8007000eU;}
                    if(result){
                        for(std::size_t i=0;i<keys.size();++i)(void)co_await service_callback::call(drop,{pointer});
                    }else{
                        const auto width=static_cast<std::uint8_t>(x86_?32:64);
                        for(const auto old:released){
                            const auto table=data.load(GuestAddress{old},width);
                            const auto release=data.load(GuestAddress{table+2U*(width/8U)},width);
                            (void)co_await service_callback::call(release,{old});
                        }
                    }
                    call.return_to(guest,result);co_return std::optional<std::uint32_t>{};
                });
        }
