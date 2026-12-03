            // MIDL 的 ProxyFileInfo 與 stub vtable 都在客體，欄位依客體指標寬度排列。
            constexpr std::uint32_t no_interface=0x80004002U, null_pointer=0x80004003U;
            constexpr std::uint64_t classes_root=0x80000000U;
            const unsigned width=x86_?4U:8U;
            const auto pointer=[&](std::uint64_t at){return memory.load(GuestAddress{at},x86_?32:64);};
            const auto guid_at=[&](std::uint64_t at){
                WindowsGuid id{};
                memory.read(GuestAddress{at},id);
                return windows_guid_text(id);
            };
            const auto table_size=[&](std::uint64_t file){return memory.load(GuestAddress{file+5*width},16);};

            const auto module=arg(0),files=arg(1);
            if(!module && !remove)return done(0x80070006U); // E_HANDLE
            if(!files)return done(null_pointer);
            const auto first=pointer(files);
            if(!first && !(remove && arg(2)))return done(no_interface);
            auto class_id=arg(2);
            if(!class_id){
                if(!table_size(first))return done(no_interface);
                const auto stubs=pointer(first+width);
                const auto stub=stubs?pointer(stubs):0;
                if(!stub || !(class_id=pointer(stub)))return done(null_pointer);
            }
            const auto clsid=guid_at(class_id);
            std::u16string image;
            if(module){
                // 與 GetModuleFileNameW 共用載入器的客體路徑，保留長路徑及內建模組的名稱。
                for(unsigned capacity=260;;capacity=std::min(capacity*2,32768U)){
                    GuestScratch scratch(*this,memory,state);
                    const auto path=scratch.allocate(capacity*sizeof(char16_t));
                    if(!path)return done(8);
                    const auto length=nested_service(state,memory,"kernel32.dll","GetModuleFileNameW",{module,path,capacity});
                    if(!length)return done(last_error_?last_error_:6);
                    if(length<capacity){image=read_utf16(memory,GuestAddress{path},capacity);break;}
                    if(capacity==32768)return done(206);
                }
            }

            const auto class_key=u"CLSID\\"+clsid;
            const auto server=apply_key(classes_root,class_key+u"\\InprocServer32",
                {text_value(u"",image),text_value(u"ThreadingModel",u"Both")},Ownership::TextOwner,image);
            if(server.error)return done(server.error);
            if(server.different_owner)return done(0); // 此 CLSID 已由另一個 DLL 接管。
            const auto factory=apply_key(classes_root,class_key,{text_value(u"",u"PSFactoryBuffer")},Ownership::IndividualValues);
            if(factory.error)return done(factory.error);

            for(auto slot=files,file=first;file;file=pointer(slot+=width)){
                const auto count=table_size(file);
                if(!count)continue;
                const auto stubs=pointer(file+width),names=pointer(file+2*width);
                if(!stubs)return done(null_pointer);
                for(unsigned i=0;i<count;++i){
                    const auto stub=pointer(stubs+i*width);
                    const auto iid=stub?pointer(stub):0;
                    if(!iid)return done(null_pointer);
                    const auto key=u"Interface\\"+guid_at(iid);
                    const auto proxy=apply_key(classes_root,key+u"\\ProxyStubClsid32",
                        {text_value(u"",clsid)},Ownership::TextOwner,clsid);
                    if(proxy.error)return done(proxy.error);
                    if(proxy.different_owner)continue;
                    const auto methods=memory.load(GuestAddress{stub+2*width},32);
                    const auto num=apply_key(classes_root,key+u"\\NumMethods",
                        {text_value(u"",utf8_to_utf16(std::to_string(methods)))},Ownership::IndividualValues);
                    if(num.error)return done(num.error);
                    const auto name=names?pointer(names+i*width):0;
                    if(name){
                        const auto label=ansi_to_utf16(read_ansi(memory,name,32768));
                        if(const auto result=apply_key(classes_root,key,{text_value(u"",label)},Ownership::IndividualValues);result.error)
                            return done(result.error);
                    }else if(remove){
                        if(const auto result=apply_key(classes_root,key,{},Ownership::IndividualValues);result.error)
                            return done(result.error);
                    }
                }
            }
