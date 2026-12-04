namespace {
using RegistryLevels=std::vector<std::pair<std::u16string,std::u16string>>;
std::u16string trust_usage_path(std::string_view usage,bool x86,RegistryLevels* levels=nullptr){
    require(!usage.empty() && usage.front()!='.' && usage.back()!='.' && usage.find('.')!=usage.npos &&
            usage.find("..")==usage.npos && std::ranges::all_of(usage,[](char c){return c=='.' || (c>='0' && c<='9');}));
    const std::array<std::u16string,7> parts{u"SOFTWARE",u"Microsoft",u"Cryptography",u"Providers",u"Trust",u"Usages",utf8_to_utf16(usage)};
    std::u16string logical(1,2); // HKEY_LOCAL_MACHINE
    const auto view=registry_view(0,x86);
    for(const auto& part:parts){
        logical+=u'\\';
        for(const auto c:part)logical+=unicode_case_unit(c,false);
        if(levels)levels->emplace_back(registry_view_path(logical,view),part);
    }
    return registry_view_path(logical,view);
}
struct UsageEntry {std::u16string value;bool expand{};};
}

std::optional<std::uint32_t> WindowsServices::invoke_trust_usage(GuestState& state,GuestMemory& memory,
                                                              const WindowsServiceDescriptor& service){
    const unsigned unit=x86_?4:8;
    const std::uint8_t bits=x86_?32:64;
    if(service.symbol=="WintrustAddDefaultForUsage"){
        const WindowsCall call(state,memory,service);
        const auto finish=[&](std::uint32_t error){last_error_=error;call.return_to(state,error?0:1);return std::optional<std::uint32_t>{};};
        try{
            const auto info=call(1);
            require(call(0) && info && memory.load(GuestAddress{info},32)==5*unit);
            RegistryLevels levels;
            const auto path=trust_usage_path(read_ansi(memory,call(0),1024),x86_,&levels);
            const auto field=[&](unsigned slot){return memory.load(GuestAddress{info+slot*unit},bits);};
            WindowsGuid guid{};require(field(1));memory.read(GuestAddress{field(1)},guid);
            std::vector<std::pair<std::u16string,std::optional<RegistryValue>>> values;
            const auto set=[&](std::u16string name,std::u16string_view value){
                values.emplace_back(std::move(name),RegistryValue{1,utf16_bytes(value),{}});
            };
            if(const auto library=field(2))set(u"$DLL",read_utf16(memory,GuestAddress{library},32768));
            if(const auto entry=field(3))set(u"CallbackAllocFunction",ansi_to_utf16(read_ansi(memory,entry,1024)));
            if(const auto entry=field(4))set(u"CallbackFreeFunction",ansi_to_utf16(read_ansi(memory,entry,1024)));
            set(u"DefaultId",windows_guid_text(guid));
            return finish(update_registry_values(path,levels,values));
        }catch(const Error& e){return finish(e.code);}
        catch(const MemoryFault&){return finish(87);}
        catch(const std::bad_alloc&){return finish(8);}
    }

    return nested_continuation(state,memory,service.symbol,[this,service,unit,bits](GuestState& s,GuestMemory& m)
            ->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const auto finish=[&](std::uint32_t error){last_error_=error;call.return_to(s,error?0:1);return std::optional<std::uint32_t>{};};
        const auto output=call(2);
        const unsigned policy_offset=x86_?20:24,size=policy_offset+2*unit;
        const WinTrustContextKey key{WinTrustContextKey::Kind::Usage,output};
        const auto op=static_cast<std::uint32_t>(call(0));
        auto& states=runtime_.trust_states;
        // 只對目前呼叫加上的狀態負責。客體回呼巢狀進入同一結構時會看到 busy。
        struct Active {
            decltype(states)& contexts;
            WinTrustContextKey key;
            bool undo{},unbusy{};
            ~Active(){
                if(undo)contexts.erase(key);
                else if(unbusy)std::get<WinTrustUsage>(contexts.at(key)).busy=false;
            }
        } active{states,key};
        std::array<std::uint8_t,40> previous{};
        bool output_changed=false,callback_started=false;
        std::uint32_t error=0;
        const auto kernel=[&](std::string_view api){return resolve("kernel32.dll",api).value;};
        try{
            require((op==1 || op==2) && call(1) && output && m.load(GuestAddress{output},32)==size);
            m.check(GuestAddress{output},size,Access::Write);
            const auto oid=read_ansi(m,call(1),1024);
            const auto found=states.find(key);
            if(op==2){
                require(found!=states.end(),87);
                auto& held=std::get<WinTrustUsage>(found->second);
                require(held.oid==oid,87);require(!held.busy,170);
                held.busy=true;active.unbusy=true;
                if(held.release){
                    last_error_=0;
                    const auto ok=co_await service_callback::call_value(held.release,{call(1),output});
                    if(!static_cast<std::uint32_t>(ok))co_return finish(last_error_?last_error_:31);
                }
                m.store(GuestAddress{output+policy_offset},bits,0);
                m.store(GuestAddress{output+policy_offset+unit},bits,0);
                if(held.module)(void)co_await service_callback::call_value(kernel("FreeLibrary"),{held.module});
                active.unbusy=false;states.erase(found);
                co_return finish(0);
            }
            require(found==states.end(),170);
            require(registry_file_.empty() || runtime_.network.external_io,50);
            const auto path=trust_usage_path(oid,x86_);
            UsageEntry library,allocate,release;
            WindowsGuid action{};
            {
                // 同一筆唯讀交易取得識別碼與回呼配對；執行客體程式前先釋放登錄鎖。
                auto& registry=runtime_.registry;
                RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,true);
                require(!transaction.error,transaction.error);initialize_registry_views(registry);
                const auto usage=registry.keys.find(path);require(usage!=registry.keys.end(),2);
                (void)registry_security_access(path,1);
                const auto read=[&](std::u16string_view name){
                    const auto value=usage->second.find(std::u16string(name));
                    if(value==usage->second.end())return UsageEntry{};
                    const auto& data=value->second;
                    require((data.type==1 || data.type==2) && !(data.bytes.size()%2),13);
                    std::u16string text;
                    for(std::size_t i=0;i<data.bytes.size();i+=2){
                        const auto c=static_cast<char16_t>(data.bytes[i]|(static_cast<unsigned>(data.bytes[i+1])<<8));
                        if(!c)break;
                        text+=c;
                    }
                    return UsageEntry{std::move(text),data.type==2};
                };
                const auto default_id=read(u"defaultid");
                const auto guid=parse_windows_guid(default_id.value,true);require(guid.has_value(),13);action=*guid;
                library=read(u"$dll");allocate=read(u"callbackallocfunction");release=read(u"callbackfreefunction");
            }
            require(states.size()<1024,8);
            auto& held=std::get<WinTrustUsage>(states.emplace(key,WinTrustUsage{oid,0,0,true}).first->second);
            active.undo=true;
            GuestScratch scratch(*this,m,s);
            const auto expanded=[&](const UsageEntry& entry){
                const auto at=scratch.text(entry.value);require(at,8);
                if(!entry.expand || entry.value.empty())return entry.value;
                const auto length=nested_service(s,m,"kernel32.dll","ExpandEnvironmentStringsW",{at,0,0});
                require(length && length<=32768,13);
                const auto text=scratch.allocate(length*sizeof(char16_t));require(text,8);
                const auto copied=nested_service(s,m,"kernel32.dll","ExpandEnvironmentStringsW",{at,text,length});
                require(copied && copied<=length,13);
                return read_utf16(m,GuestAddress{text},static_cast<std::size_t>(length));
            };
            std::uint64_t allocate_callback=0;
            if(!allocate.value.empty() || !release.value.empty()){
                require(!library.value.empty(),13);
                const auto path_at=scratch.text(expanded(library));require(path_at,8);
                held.module=co_await service_callback::call_value(kernel("LoadLibraryW"),{path_at});
                require(held.module,last_error_?last_error_:126);
                const auto symbol=[&](const UsageEntry& entry)->service_callback::Task<std::uint64_t>{
                    if(entry.value.empty())co_return 0;
                    const auto ansi=utf16_to_ansi(expanded(entry));
                    const auto at=scratch.allocate(ansi.size()+1);require(at,8);
                    m.write(GuestAddress{at},std::span(reinterpret_cast<const std::uint8_t*>(ansi.data()),ansi.size()));
                    const auto address=co_await service_callback::call_value(kernel("GetProcAddress"),{held.module,at});
                    require(address,last_error_?last_error_:127);
                    co_return address;
                };
                allocate_callback=co_await symbol(allocate);
                held.release=co_await symbol(release);
            }
            m.read(GuestAddress{output},std::span(previous).first(size));output_changed=true;
            m.write(GuestAddress{output+4},action);
            m.store(GuestAddress{output+policy_offset},bits,0);
            m.store(GuestAddress{output+policy_offset+unit},bits,0);
            if(allocate_callback){
                last_error_=0;callback_started=true;
                const auto ok=co_await service_callback::call_value(allocate_callback,{call(1),output});
                require(static_cast<std::uint32_t>(ok)!=0,last_error_?last_error_:31);
            }
            held.busy=false;active.undo=false;
            co_return finish(0);
        }catch(const Error& e){error=e.code;}
        catch(const SecurityDescriptorError& e){error=e.code;}
        catch(const MemoryFault&){error=87;}
        catch(const std::bad_alloc&){error=8;}

        if(active.undo){
            auto& held=std::get<WinTrustUsage>(states.at(key));
            if(callback_started && held.release)(void)co_await service_callback::call_value(held.release,{call(1),output});
            if(output_changed){try{m.write(GuestAddress{output},std::span(previous).first(size));}catch(const MemoryFault&) {}}
            if(held.module)(void)co_await service_callback::call_value(kernel("FreeLibrary"),{held.module});
        }
        co_return finish(error);
    });
}
