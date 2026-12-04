namespace {
constexpr std::u16string_view trust_actions=u"Software\\Microsoft\\Cryptography\\Providers\\Trust\\";
struct TrustPhase {std::u16string_view key;unsigned slot;};
constexpr TrustPhase trust_phases[]{
    {u"Initialization",7},{u"Message",8},{u"Signature",9},{u"Certificate",10},
    {u"CertCheck",12},{u"FinalPolicy",11},{u"DiagnosticPolicy",13},{u"Cleanup",15}
};
constexpr std::string_view trust_functions[]{"Allocate","Free","AddStore","AddSigner","AddCertificate","AddPrivateData"};
}

std::optional<std::uint32_t> WindowsServices::invoke_trust_provider(GuestState& state,GuestMemory& memory,
                                                                 const WindowsServiceDescriptor& service){
    const auto symbol=service.symbol;
    const unsigned unit=x86_?4:8;
    const std::uint8_t bits=x86_?32:64;
    const std::uint64_t machine=x86_?0x80000002ULL:0xffffffff80000002ULL;
    if(symbol=="WintrustLoadFunctionPointers"){
        return nested_continuation(state,memory,symbol,[this,service,unit,bits,machine](GuestState& s,GuestMemory& m)
                ->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto finish=[&](std::uint32_t value,std::uint32_t error=0){
                last_error_=error;call.return_to(s,value);return std::optional<std::uint32_t>{};
            };
            try{
                const auto output=call(1);
                require(call(0) && output && m.load(GuestAddress{output},32)==16*unit);
                m.check(GuestAddress{output},16*unit,Access::Write);
                WindowsGuid action{};m.read(GuestAddress{call(0)},action);
                const auto guid=windows_guid_text(action);
                GuestScratch scratch(*this,m,s);
                constexpr unsigned text_capacity=4096;
                const auto dll=scratch.text(u"$DLL"),function=scratch.text(u"$Function");
                const auto text=scratch.allocate(text_capacity),length=scratch.allocate(4),handle_out=scratch.allocate(unit);
                require(dll && function && text && length && handle_out,8);
                const auto read_value=[&](std::uint64_t key,std::uint64_t value){
                    m.store(GuestAddress{length},32,text_capacity);
                    // RRF_RT_REG_SZ 會回傳字串，也接受經環境展開後的 REG_EXPAND_SZ。
                    const auto status=nested_service(s,m,"advapi32.dll","RegGetValueW",{machine,key,value,2,0,text,length});
                    return status?std::u16string{}:read_utf16(m,GuestAddress{text},text_capacity/2);
                };
                std::array<std::pair<std::u16string,std::u16string>,std::size(trust_phases)> entries;
                for(std::size_t i=0;i<entries.size();++i){
                    const auto key=scratch.text(std::u16string(trust_actions)+std::u16string(trust_phases[i].key)+u"\\"+guid);
                    require(key,8);entries[i]={read_value(key,dll),read_value(key,function)};
                }
                std::array<std::uint64_t,16> pointers{};
                pointers[0]=16*unit;
                for(std::size_t i=0;i<std::size(trust_functions);++i)
                    pointers[i+1]=host_service_stub("internal-wintrust",trust_functions[i]).value;
                std::map<std::u16string,std::uint64_t> modules;
                const auto loader=[&](std::string_view symbol_name){return resolve("kernel32.dll",symbol_name).value;};
                for(std::size_t i=0;i<entries.size();++i){
                    const auto& [library,entry]=entries[i];
                    if(library.empty() || entry.empty())continue;
                    const auto [known,first]=modules.try_emplace(library);
                    if(first){
                        const auto name=scratch.text(library);require(name,8);
                        const auto module=co_await service_callback::call_value(loader("LoadLibraryW"),{name});
                        if(module){
                            // 回傳的函式表沒有釋放 API。以客體載入器固定模組，歸還本次借用的參照。
                            if(co_await service_callback::call_value(loader("GetModuleHandleExW"),{5,module,handle_out}))known->second=module;
                            (void)co_await service_callback::call_value(loader("FreeLibrary"),{module});
                        }
                    }
                    if(!known->second)continue;
                    const auto narrow=utf16_to_ansi(entry);
                    const auto name=scratch.allocate(narrow.size()+1);require(name,8);
                    m.write(GuestAddress{name},std::span(reinterpret_cast<const std::uint8_t*>(narrow.data()),narrow.size()));
                    pointers[trust_phases[i].slot]=co_await service_callback::call_value(loader("GetProcAddress"),{known->second,name});
                }
                for(std::size_t i=1;i<pointers.size();++i)m.store(GuestAddress{output+i*unit},bits,pointers[i]);
                co_return finish(1);
            }catch(const Error& e){co_return finish(0,e.code);}
            catch(const MemoryFault&){co_return finish(0,87);}
            catch(const std::bad_alloc&){co_return finish(0,8);}
        });
    }

    const WindowsCall call(state,memory,service);
    const auto finish=[&](std::uint64_t value){call.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto load=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto dword=[&](std::uint64_t at){return static_cast<unsigned>(memory.load(GuestAddress{at},32));};
    try{
        if(symbol=="WintrustAddActionID" || symbol=="WintrustRemoveActionID"){
            const bool add=symbol=="WintrustAddActionID";
            if(!call(0)){last_error_=87;return finish(!add);}
            const auto entry_size=3*unit;
            if(add)require(call(2) && dword(call(2))==unit+std::size(trust_phases)*entry_size);
            WindowsGuid action{};memory.read(GuestAddress{call(0)},action);
            const auto guid=windows_guid_text(action);
            std::uint32_t error=0;
            for(std::size_t i=0;i<std::size(trust_phases);++i){
                GuestScratch scratch(*this,memory,state);
                const auto key=scratch.text(std::u16string(trust_actions)+std::u16string(trust_phases[i].key)+u"\\"+guid);
                require(key,8);
                const auto registry=[&](std::string_view api,std::initializer_list<std::uint64_t> args){
                    return static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll",api,args));
                };
                if(!add){(void)registry("RegDeleteTreeW",{machine,key});continue;}
                const auto entry=call(2)+unit+i*entry_size;
                const auto module=load(entry+unit),function=load(entry+2*unit);
                if(!module || !function){error=87;continue;}
                const auto set=[&](std::u16string_view name,std::uint64_t value){
                    const auto field=scratch.text(name);require(field,8);
                    const auto text=read_utf16(memory,GuestAddress{value},32768);
                    return registry("RegSetKeyValueW",{machine,key,field,1,value,(text.size()+1)*sizeof(char16_t)});
                };
                if(const auto dll_status=set(u"$DLL",module))error=dll_status;
                else if(const auto function_status=set(u"$Function",function))error=function_status;
            }
            if(error && (call(1)&1U)){last_error_=error;return finish(0);}
            return finish(1);
        }
        if(symbol=="Allocate"){
            const auto size=static_cast<std::uint32_t>(call(0));
            const auto at=allocate_heap(memory,std::max(1U,size));require(at,8);
            if(size)memory.fill(GuestAddress{at},0,size);
            return finish(at);
        }
        if(symbol=="Free"){if(call(0))(void)free_heap(memory,call(0),state);return finish(0);}

        const auto& abi=x86_?trust_x86:trust_x64;
        const auto data=call(0);
        require(data);
        struct List {std::uint64_t field,items,slot;unsigned count,stride;};
        const auto list=[&](std::uint64_t header,unsigned offset,unsigned stride){
            const auto slot=header+((offset+4+unit-1)&~(unit-1));
            const auto count=dword(header+offset);const auto items=load(slot);
            require(count<4096 && (!count || items));
            memory.check(GuestAddress{header+offset},slot-header-offset+unit,Access::Write);
            return List{header+offset,items,slot,count,stride};
        };
        const auto item=[](const List& array,unsigned index){require(index<array.count);return array.items+index*array.stride;};
        const auto insert=[&](const List& array,unsigned index,std::span<const std::uint8_t> bytes){
            require(index<=array.count && bytes.size()==array.stride);
            const auto old_size=array.count*array.stride;
            if(array.items){
                const auto owned=allocations_.find(array.items);
                require(owned!=allocations_.end() && owned->second>=old_size);
            }
            std::vector<std::uint8_t> elements(old_size+array.stride);
            if(old_size)memory.read(GuestAddress{array.items},std::span(elements).first(old_size));
            const auto old=elements.begin()+index*array.stride;
            std::move_backward(old,elements.begin()+old_size,elements.end());
            std::copy(bytes.begin(),bytes.end(),old);
            const auto destination=allocate_heap(memory,elements.size());require(destination,8);
            try{memory.write(GuestAddress{destination},elements);}
            catch(...){(void)free_heap(memory,destination,state);throw;}
            memory.store(GuestAddress{array.slot},bits,destination);
            memory.store(GuestAddress{array.field},32,array.count+1);
            if(array.items)(void)free_heap(memory,array.items,state);
        };
        const auto duplicate=[&](std::string_view api,std::uint64_t handle){
            const auto copied=nested_service(state,memory,"crypt32.dll",api,{handle});require(copied,last_error_);return copied;
        };
        const auto capture=[&](std::uint64_t pointer,unsigned size){
            require(pointer);
            const auto supplied=dword(pointer);require(supplied>=4 && supplied<=size);
            std::vector<std::uint8_t> bytes(size);memory.read(GuestAddress{pointer},std::span(bytes).first(supplied));return bytes;
        };
        if(symbol=="AddStore"){
            require(dword(data)>=abi.stores+2*unit);
            const auto stores=list(data,abi.stores,unit);
            certificate_detail::CertificatePacket entry(x86_);entry.reserve(unit);
            const auto store=duplicate("CertDuplicateStore",call(1));entry.put(0,store,unit);
            try{insert(stores,stores.count,entry.bytes);}
            catch(...){(void)nested_service(state,memory,"crypt32.dll","CertCloseStore",{store,0});throw;}
        }else if(symbol=="AddPrivateData"){
            require(dword(data)>=abi.private_data+2*unit && call(1) && dword(call(1))==abi.private_size);
            const auto entries=list(data,abi.private_data,abi.private_size);
            const auto record=capture(call(1),abi.private_size);
            for(unsigned i=0;i<entries.count;++i){
                const auto at=item(entries,i);WindowsGuid identity{};memory.read(GuestAddress{at+4},identity);
                if(std::equal(identity.begin(),identity.end(),record.begin()+4)){
                    memory.write(GuestAddress{at},record);return finish(1);
                }
            }
            insert(entries,entries.count,record);
        }else{
            require(dword(data)>=abi.signers+2*unit);
            const auto signers=list(data,abi.signers,abi.signer_size);
            if(symbol=="AddSigner"){
                const auto record=capture(call(3),abi.signer_size);
                if(call(1)){
                    const auto parents=list(item(signers,static_cast<unsigned>(call(2))),abi.counters,abi.signer_size);
                    insert(parents,parents.count,record);
                }else insert(signers,static_cast<unsigned>(call(2)),record);
            }else{
                auto signer=item(signers,static_cast<unsigned>(call(1)));
                if(call(2))signer=item(list(signer,abi.counters,abi.signer_size),static_cast<unsigned>(call(3)));
                const auto chain=list(signer,12,abi.certificate_size);
                certificate_detail::CertificatePacket entry(x86_);entry.reserve(abi.certificate_size);entry.put(0,abi.certificate_size);
                const auto certificate=duplicate("CertDuplicateCertificateContext",call(4));entry.put(unit,certificate,unit);
                try{insert(chain,chain.count,entry.bytes);}
                catch(...){(void)free_certificate(state,memory,certificate);throw;}
            }
        }
        return finish(1);
    }catch(const Error& e){last_error_=e.code;return finish(0);}
    catch(const MemoryFault&){last_error_=87;return finish(0);}
    catch(const std::bad_alloc&){last_error_=8;return finish(0);}
}
