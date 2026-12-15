// crypt32 的非同步參數、金鑰識別碼屬性、OID 函式列舉與存放區更新（由 windows_certificates.cpp 的 invoke_certificate 引入）：
// - CryptCreateAsyncHandle／CryptSetAsyncParam／CryptGetAsyncParam／CryptCloseAsyncHandle：HCRYPTASYNC 保存 (OID, 值, 釋放函式)；
//   OID 以字串比對（數值 OID 為「#n」）。取代既有參數時，舊值與新值不同才呼叫舊的釋放函式；關閉 handle 時逐一呼叫釋放函式 (pszParamOid, pvParam)。
// - CryptGetKeyIdentifierProperty／CryptSetKeyIdentifierProperty／CryptEnumKeyIdentifierProperties：與 Windows 相同保存在
//   SystemCertificates\My\Keys\<金鑰識別碼十六進位>\Blob（CurrentUser 依虛擬使用者隔離；CRYPT_KEYID_MACHINE_FLAG 為 LocalMachine），
//   Blob 是序列化屬性紀錄 {id, 1, 長度, 資料}，CERT_KEY_PROV_INFO_PROP_ID 以相對位移格式保存（與序列化存放區相同）。
//   限制：pwszComputerName 只接受 NULL 或空字串（遠端登錄回 ERROR_NOT_SUPPORTED）。
// - CryptEnumOIDFunction：列舉登錄 OID\EncodingType N\<函式>\<OID> 的值（CryptRegisterOIDFunction／CryptSetOIDFunctionValue 寫入者）。
// - I_CertUpdateStore(hStore, hStoreSource, dwFlags, pvReserved)：以來源存放區的憑證、CRL 與 CTL 取代目標存放區的內容（沿用 CertEnum*／CertDelete*／CertAdd*）。
if(symbol=="CryptCreateAsyncHandle" || symbol=="CryptSetAsyncParam" || symbol=="CryptGetAsyncParam" || symbol=="CryptCloseAsyncHandle"){
    const auto oid_key=[&](std::uint64_t pointer)->std::string{if(!pointer)throw CertificateError{87};return pointer<=65535?"#"+std::to_string(pointer):read_ansi(memory,pointer,1024);};
    if(symbol=="CryptCreateAsyncHandle"){
        // (dwFlags, phAsync)：旗標保留。
        if(!arg(1))throw CertificateError{87};memory.check(GuestAddress{arg(1)},unit,Access::Write);
        if(certs.async_handles.size()>=4096)throw CertificateError{8};
        const auto handle=runtime_.allocate_wait_handle();certs.async_handles.emplace(handle,std::vector<CryptAsyncParam>{});
        memory.store(GuestAddress{arg(1)},bits,handle);result=1;arg.return_to(state,result);return std::nullopt;
    }
    // 續行完成後原 API 會重新進入一次：先取回已完成的結果，不重查狀態（可能已被前一次或回呼改變），也不留下已完成的 context。
    if((symbol=="CryptSetAsyncParam" || symbol=="CryptCloseAsyncHandle") && service_callback::completed(this,threads_.current,service.symbol,state))
        return nested_continuation(state,memory,service.symbol,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{throw HostCallFault("服務續行重播不應重新釋放非同步參數");});
    const auto found=certs.async_handles.find(arg(0));if(found==certs.async_handles.end())throw CertificateError{6};
    if(symbol=="CryptGetAsyncParam"){
        // (hAsync, pszParamOid, ppvParam, ppfnFree 可為 NULL)
        const auto key=oid_key(arg(1));if(!arg(2))throw CertificateError{87};
        const auto item=std::find_if(found->second.begin(),found->second.end(),[&](const CryptAsyncParam& p){return p.oid==key;});
        if(item==found->second.end())throw CertificateError{0x80092004}; // CRYPT_E_NOT_FOUND
        memory.check(GuestAddress{arg(2)},unit,Access::Write);if(arg(3))memory.check(GuestAddress{arg(3)},unit,Access::Write);
        memory.store(GuestAddress{arg(2)},bits,item->value);if(arg(3))memory.store(GuestAddress{arg(3)},bits,item->free);
        result=1;arg.return_to(state,result);return std::nullopt;
    }
    std::vector<std::array<std::uint64_t,3>> frees; // {釋放函式, OID 指標, 值}
    if(symbol=="CryptSetAsyncParam"){
        // (hAsync, pszParamOid, pvParam, pfnFree 可為 NULL)
        const auto key=oid_key(arg(1));auto& params=found->second;
        const auto item=std::find_if(params.begin(),params.end(),[&](const CryptAsyncParam& p){return p.oid==key;});
        if(item!=params.end()){
            if(item->free && item->value!=arg(2))frees.push_back({item->free,item->pointer,item->value});
            item->pointer=arg(1);item->value=arg(2);item->free=arg(3);
        }else {if(params.size()>=1024)throw CertificateError{8};params.push_back({key,arg(1),arg(2),arg(3)});}
    }else {
        for(const auto& p:found->second)if(p.free)frees.push_back({p.free,p.pointer,p.value});
        certs.async_handles.erase(found);
    }
    if(frees.empty()){result=1;arg.return_to(state,result);return std::nullopt;}
    return nested_continuation(state,memory,service.symbol,[service,frees](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        for(const auto& [function,oid,value]:frees)(void)co_await service_callback::call_value(function,{oid,value});
        call.return_to(s,1);co_return std::nullopt;
    });
}
if(symbol=="CryptGetKeyIdentifierProperty" || symbol=="CryptSetKeyIdentifierProperty" || symbol=="CryptEnumKeyIdentifierProperties"){
    // (pKeyIdentifier, dwPropId, dwFlags, pwszComputerName, pvReserved, …)
    // 續行完成後原 API 會重新進入一次：先取回已完成的結果，不重查狀態（可能已被前一次或回呼改變），也不留下已完成的 context。
    if(symbol=="CryptEnumKeyIdentifierProperties" && service_callback::completed(this,threads_.current,service.symbol,state))
        return nested_continuation(state,memory,service.symbol,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{throw HostCallFault("服務續行重播不應重新列舉金鑰識別碼");});
    const bool get=symbol=="CryptGetKeyIdentifierProperty",set=symbol=="CryptSetKeyIdentifierProperty";
    const auto id=u32(1),flags=u32(2);
    // CRYPT_KEYID_MACHINE_FLAG 0x20、DELETE 0x10（Set）、SET_NEW 0x2000（Set）、ALLOC 0x8000（Get）。
    if(flags&~(get?0x8020U:set?0x2030U:0x20U))throw CertificateError{0x80070057U};
    if(arg(3) && !read_utf16(memory,GuestAddress{arg(3)},256).empty())throw CertificateError{50};
    if(arg(4))throw CertificateError{0x80070057U};
    if(!registry_file_.empty() && !runtime_.network.external_io)throw CertificateError{50};
    const bool machine=(flags&0x20U)!=0;auto& registry=runtime_.registry;
    const auto keys_path=system_certificate_store_root(machine?0x20000U:0x10000U)+u"\\my\\keys";
    const auto read_identifier=[&](std::uint64_t blob)->std::vector<std::uint8_t>{
        const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{blob},32));const auto data=memory.load(GuestAddress{blob+unit},bits);
        if(!size || size>1024 || !data)throw CertificateError{0x80070057U};std::vector<std::uint8_t> bytes(size);memory.read(GuestAddress{data},bytes);return bytes;
    };
    const auto hex=[](std::span<const std::uint8_t> bytes,bool upper){std::u16string out;const char16_t* digits=upper?u"0123456789ABCDEF":u"0123456789abcdef";for(const auto b:bytes){out+=digits[b>>4];out+=digits[b&15];}return out;};
    const auto parse_records=[&](std::span<const std::uint8_t> bytes){
        CertificateProperties props;std::size_t at=0;
        while(at<bytes.size()){
            if(bytes.size()-at<12)throw CertificateError{0x80092004};const auto record=key_word(bytes,at);(void)key_word(bytes,at);const auto size=key_word(bytes,at);
            if(size>bytes.size()-at)throw CertificateError{0x80092004};std::vector<std::uint8_t> value(bytes.begin()+static_cast<std::ptrdiff_t>(at),bytes.begin()+static_cast<std::ptrdiff_t>(at+size));at+=size;
            if(record && persistent_certificate_property(record))props[record]=record==2?deserialized_key_info(value):std::move(value);
        }
        return props;
    };
    const auto load=[&](const std::u16string& path)->std::optional<CertificateProperties>{
        const auto key=registry.keys.find(path);if(key==registry.keys.end())return std::nullopt;
        const auto value=key->second.find(u"blob");if(value==key->second.end() || value->second.type!=3)return CertificateProperties{};
        try{return parse_records(value->second.bytes);}catch(const CertificateError&){return CertificateProperties{};}
    };
    // 輸出值：CERT_KEY_PROV_INFO_PROP_ID 為 CRYPT_KEY_PROV_INFO 封包，其他屬性為原始位元組。
    const auto output_packet=[&](std::uint32_t property,const std::vector<std::uint8_t>& value){
        CertificatePacket packet(x86_);if(property==2)key_provider_packet(packet,key_info(value),x86_);else packet.data(value);return packet;
    };
    if(set){
        // (…, pvData)：CERT_KEY_PROV_INFO_PROP_ID 為 CRYPT_KEY_PROV_INFO*，其他為 CRYPT_DATA_BLOB*；pvData 為 NULL 時刪除該屬性。
        const auto identifier=read_identifier(arg(0));const auto path=keys_path+u"\\"+hex(identifier,false);
        if(!(flags&0x10U) && (!id || !persistent_certificate_property(id)))throw CertificateError{0x80070057U};
        CertificateProperties incoming;
        if(!(flags&0x10U) && arg(5)){
            if(id==2)incoming[2]=key_info(read_key_info(memory,arg(5),x86_));
            else {
                const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(5)},32));const auto data=memory.load(GuestAddress{arg(5)+unit},bits);
                if(size>16U*1024U*1024U)throw CertificateError{8};if(size && !data)throw CertificateError{0x80070057U};
                std::vector<std::uint8_t> bytes(size);if(size)memory.read(GuestAddress{data},bytes);incoming[id]=std::move(bytes);
            }
        }
        RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,false);if(transaction.error)throw CertificateError{transaction.error};
        auto props=load(path).value_or(CertificateProperties{});
        if(flags&0x10U)props.clear();
        else if(incoming.empty())props.erase(id);
        else {if((flags&0x2000U) && props.contains(id))throw CertificateError{0x80092005U}; /* CRYPT_E_EXISTS */props[id]=std::move(incoming.at(id));}
        const auto before=registry;
        try{
            const auto now=runtime_.system_filetime();
            if(props.empty()){
                if(const auto existing=registry.keys.find(path);existing!=registry.keys.end()){
                    (void)registry_security_access(path,0x10000U);
                    for(const auto& [n,v]:existing->second){(void)n;registry.bytes-=v.bytes.size();--registry.values;}
                    registry.keys.erase(existing);registry.display_names.erase(path);registry.modified_times.erase(path);registry.security_descriptors.erase(path);
                    registry.modified_times[keys_path]=now;
                }
            }else {
                // 依序建立 Software\Microsoft\SystemCertificates\My\Keys\<識別碼>，新機碼繼承父機碼的安全性描述元。
                std::u16string current=machine?std::u16string(1,2):registry_current_user_path();
                for(const auto& [folded,shown]:std::initializer_list<std::pair<std::u16string,std::u16string>>{{u"software",u"Software"},{u"microsoft",u"Microsoft"},
                        {u"systemcertificates",u"SystemCertificates"},{u"my",u"My"},{u"keys",u"Keys"},{hex(identifier,false),hex(identifier,true)}}){
                    const auto parent=current;current+=u"\\";current+=folded;if(registry.keys.contains(current))continue;
                    registry.keys.try_emplace(parent);(void)registry_security_access(parent,4U);auto descriptor=registry_creation_descriptor(registry_security_descriptor(parent),{});
                    registry.keys.try_emplace(current);registry.display_names[current]=shown;registry.modified_times[current]=now;registry.security_descriptors[current]=std::move(descriptor);
                }
                std::vector<std::uint8_t> records;
                for(const auto& [property,value]:props){const auto stored=property==2?serialized_key_info(value):value;key_word(records,property);key_word(records,1);key_word(records,static_cast<std::uint32_t>(stored.size()));records.insert(records.end(),stored.begin(),stored.end());}
                (void)registry_security_access(path,2U);auto& values=registry.keys[path];
                if(const auto old=values.find(u"blob");old!=values.end()){registry.bytes-=old->second.bytes.size();--registry.values;}
                registry.bytes+=records.size();++registry.values;values[u"blob"]=RegistryValue{3,std::move(records),u"Blob"};registry.modified_times[path]=now;
            }
            if(const auto error=commit_registry_transaction(transaction)){registry=before;throw CertificateError{error};}
        }catch(const SecurityDescriptorError& error){registry=before;throw CertificateError{error.code};}
        result=1;arg.return_to(state,result);return std::nullopt;
    }
    if(get){
        // (…, pvData, pcbData)：CRYPT_KEYID_ALLOC_FLAG 時以 LocalAlloc 配置，pvData 接收指標。
        if(!arg(6))throw CertificateError{0x80070057U};memory.check(GuestAddress{arg(6)},4,Access::Write);
        if((flags&0x8000U) && !arg(5))throw CertificateError{0x80070057U};
        const auto identifier=read_identifier(arg(0));
        std::optional<CertificateProperties> props;
        {RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,true);if(transaction.error)throw CertificateError{transaction.error};props=load(keys_path+u"\\"+hex(identifier,false));}
        if(!props || !props->contains(id))throw CertificateError{0x80092004};
        auto packet=output_packet(id,props->at(id));const auto size=packet.bytes.size();if(size>UINT32_MAX)throw CertificateError{8};
        if(flags&0x8000U){
            auto block=nested_service(state,memory,"kernel32.dll","LocalAlloc",{0,std::max<std::uint64_t>(size,1)});if(x86_)block&=UINT32_MAX;if(!block)throw CertificateError{8};
            packet.relocate(block);if(size)memory.write(GuestAddress{block},packet.bytes);memory.store(GuestAddress{arg(5)},bits,block);memory.store(GuestAddress{arg(6)},32,size);
        }else {
            const auto capacity=memory.load(GuestAddress{arg(6)},32);memory.store(GuestAddress{arg(6)},32,size);
            if(arg(5)){if(capacity<size)throw CertificateError{234};packet.relocate(arg(5));if(size)memory.write(GuestAddress{arg(5)},packet.bytes);}
        }
        result=1;arg.return_to(state,result);return std::nullopt;
    }
    // CryptEnumKeyIdentifierProperties(…, pvArg, pfnEnum)：pKeyIdentifier 為 NULL 時列舉全部；dwPropId 為 0 時傳出全部屬性。
    // 回呼 (pKeyIdentifier, dwFlags, pvReserved, pvArg, cProp, rgdwPropId, rgpvData, rgcbData) 傳回 FALSE 時停止並回傳 FALSE。
    if(!arg(6))throw CertificateError{0x80070057U};
    std::optional<std::vector<std::uint8_t>> wanted;if(arg(0))wanted=read_identifier(arg(0));
    struct Entry {std::vector<std::uint8_t> identifier;std::vector<std::pair<std::uint32_t,CertificatePacket>> values;};
    std::vector<Entry> entries;
    {
        RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,true);if(transaction.error)throw CertificateError{transaction.error};
        const auto prefix=keys_path+u"\\";
        for(auto item=registry.keys.lower_bound(prefix);item!=registry.keys.end() && item->first.starts_with(prefix);++item){
            const auto name=std::u16string_view(item->first).substr(prefix.size());if(name.empty() || name.find(u'\\')!=std::u16string_view::npos || name.size()%2 || name.size()>2048)continue;
            std::vector<std::uint8_t> identifier;bool valid=true;
            for(std::size_t i=0;i<name.size() && valid;i+=2){
                const auto digit=[&](char16_t c)->int{return c>=u'0' && c<=u'9'?c-u'0':c>=u'a' && c<=u'f'?c-u'a'+10:c>=u'A' && c<=u'F'?c-u'A'+10:-1;};
                const int hi=digit(name[i]),lo=digit(name[i+1]);if(hi<0 || lo<0)valid=false;else identifier.push_back(static_cast<std::uint8_t>(hi*16+lo));
            }
            if(!valid || (wanted && identifier!=*wanted))continue;
            const auto props=load(item->first);if(!props)continue;
            Entry entry{std::move(identifier),{}};
            for(const auto& [property,value]:*props)if(!id || property==id)entry.values.emplace_back(property,output_packet(property,value));
            if(entry.values.empty())continue;
            if(entries.size()>=65536)break;entries.push_back(std::move(entry));
        }
    }
    if(entries.empty()){if(wanted)throw CertificateError{0x80092004};result=1;arg.return_to(state,result);return std::nullopt;}
    const auto callback=arg(6),context=arg(5);const bool small=x86_;
    return nested_continuation(state,memory,service.symbol,[this,service,entries,callback,context,flags,small](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);std::uint64_t value=1;const unsigned unit_size=small?4:8;const auto width=static_cast<std::uint8_t>(unit_size*8);
        for(const auto& entry:entries){
            // 一次配置：CRYPT_HASH_BLOB、識別碼、rgdwPropId、rgpvData、rgcbData，再接各屬性資料（8 位元組對齊）。
            const auto count=entry.values.size();const std::uint64_t ids=2*unit_size+((entry.identifier.size()+7)&~std::size_t{7}),datas=ids+((count*4+7)&~std::size_t{7});
            const std::uint64_t sizes=datas+count*unit_size;std::uint64_t total=(sizes+count*4+7)&~std::uint64_t{7};
            std::vector<std::uint64_t> offsets;for(const auto& [property,packet]:entry.values){(void)property;offsets.push_back(total);total+=(packet.bytes.size()+7)&~std::size_t{7};}
            const auto block=allocate_heap(m,std::max<std::uint64_t>(total,8));if(!block){last_error_=8;value=0;break;}
            m.fill(GuestAddress{block},0,total);
            m.store(GuestAddress{block},32,entry.identifier.size());m.store(GuestAddress{block+unit_size},width,block+2*unit_size);m.write(GuestAddress{block+2*unit_size},entry.identifier);
            for(std::size_t i=0;i<count;++i){
                auto packet=entry.values[i].second;const auto at=block+offsets[i];packet.relocate(at);if(!packet.bytes.empty())m.write(GuestAddress{at},packet.bytes);
                m.store(GuestAddress{block+ids+i*4},32,entry.values[i].first);m.store(GuestAddress{block+datas+i*unit_size},width,at);m.store(GuestAddress{block+sizes+i*4},32,packet.bytes.size());
            }
            const auto keep=co_await service_callback::call_value(callback,{block,flags,0,context,count,block+ids,block+datas,block+sizes});
            (void)free_heap(m,block,s);if(!(keep&UINT32_MAX)){value=0;break;}
        }
        call.return_to(s,value);co_return std::nullopt;
    });
}
if(symbol=="CryptEnumOIDFunction"){
    // 續行完成後原 API 會重新進入一次：先取回已完成的結果，不重查狀態（可能已被前一次或回呼改變），也不留下已完成的 context。
    if(service_callback::completed(this,threads_.current,service.symbol,state))
        return nested_continuation(state,memory,service.symbol,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{throw HostCallFault("服務續行重播不應重新列舉 OID 函式");});
    // (dwEncodingType, pszFuncName, pszOID, dwFlags, pvArg, pfnEnumOIDFunc)：CRYPT_MATCH_ANY_ENCODING_TYPE（0xffffffff）與 NULL 名稱表示不限。
    // 回呼 (dwEncodingType, pszFuncName, pszOID, cValue, rgdwValueType, rgpwszValueName, rgpbValueData, rgcbValueData, pvArg) 傳回 FALSE 時停止並回傳 FALSE。
    if(u32(3) || !arg(5))throw CertificateError{0x80070057U};
    const auto encoding=u32(0);const auto fold=[](std::string text){for(auto& c:text)if(c>='A' && c<='Z')c=static_cast<char>(c-'A'+'a');return text;};
    const std::optional<std::string> function=arg(1)?std::optional<std::string>{fold(read_ansi(memory,arg(1),1024))}:std::nullopt;
    const std::optional<std::string> oid=arg(2)?std::optional<std::string>{fold(arg(2)<=65535?"#"+std::to_string(arg(2)):read_ansi(memory,arg(2),1024))}:std::nullopt;
    // 每個 OID 一個封包：函式名稱與 OID 指標在位移 0／unit，之後是 rgdwValueType、rgpwszValueName、rgpbValueData、rgcbValueData 與名稱、資料。
    struct Entry {std::uint32_t type{};CertificatePacket packet;std::uint32_t count{};std::size_t types{},names{},datas{},sizes{};};
    std::vector<Entry> entries;
    if(registry_file_.empty() || runtime_.network.external_io){
        auto& registry=runtime_.registry;RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,true);
        if(!transaction.error){
            initialize_registry_views(registry);
            const auto root=registry_view_path(std::u16string(1,2)+u"\\software\\microsoft\\cryptography\\oid",registry_view(0,x86_))+u"\\";
            const auto shown=[&](const std::u16string& path,std::u16string_view fallback){const auto name=registry.display_names.find(path);return name!=registry.display_names.end()?name->second:std::u16string(fallback);};
            for(auto item=registry.keys.lower_bound(root);item!=registry.keys.end() && item->first.starts_with(root);++item){
                const auto rest=std::u16string_view(item->first).substr(root.size());const auto first=rest.find(u'\\');if(first==rest.npos)continue;
                const auto second=rest.find(u'\\',first+1);if(second==rest.npos || rest.find(u'\\',second+1)!=rest.npos)continue;
                const auto type_name=rest.substr(0,first);if(!type_name.starts_with(u"encodingtype "))continue;
                std::uint32_t type=0;bool digits=type_name.size()>13;for(const auto c:type_name.substr(13)){if(c<u'0' || c>u'9' || type>100000000U){digits=false;break;}type=type*10+static_cast<std::uint32_t>(c-u'0');}
                if(!digits || (encoding!=UINT32_MAX && type!=(encoding&0xffffU)))continue;
                const auto function_path=item->first.substr(0,root.size()+second);
                const auto function_name=utf16_to_utf8_lossy(shown(function_path,rest.substr(first+1,second-first-1)));
                const auto oid_name=utf16_to_utf8_lossy(shown(item->first,rest.substr(second+1)));
                if((function && fold(function_name)!=*function) || (oid && fold(oid_name)!=*oid))continue;
                CertificatePacket packet(x86_);const unsigned width=x86_?4:8;const auto count=item->second.size();
                const auto header=packet.reserve(2*width,width);packet.text(header,function_name);packet.text(header+width,oid_name);
                const auto types=packet.reserve(count*4,4),names=packet.reserve(count*width,width),datas=packet.reserve(count*width,width),sizes=packet.reserve(count*4,4);
                std::size_t i=0;
                for(const auto& [folded,value]:item->second){
                    packet.put(types+i*4,value.type);packet.point(names+i*width,packet.data(utf16_bytes(value.display_name.empty()?folded:value.display_name)));
                    packet.put(sizes+i*4,value.bytes.size());if(!value.bytes.empty())packet.point(datas+i*width,packet.data(value.bytes));++i;
                }
                if(entries.size()>=65536)break;entries.push_back({type,std::move(packet),static_cast<std::uint32_t>(count),types,names,datas,sizes});
            }
        }
    }
    if(entries.empty()){result=1;arg.return_to(state,result);return std::nullopt;}
    const auto callback=arg(5),context=arg(4);const bool small=x86_;
    return nested_continuation(state,memory,service.symbol,[this,service,entries,callback,context,small](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);std::uint64_t value=1;const unsigned width=small?4:8;const auto bits_width=static_cast<std::uint8_t>(width*8);
        for(const auto& entry:entries){
            auto packet=entry.packet;const auto block=allocate_heap(m,std::max<std::size_t>(packet.bytes.size(),8));if(!block){last_error_=8;value=0;break;}
            packet.relocate(block);m.write(GuestAddress{block},packet.bytes);
            const auto function=m.load(GuestAddress{block},bits_width),oid=m.load(GuestAddress{block+width},bits_width);
            const auto keep=co_await service_callback::call_value(callback,{entry.type,function,oid,entry.count,block+entry.types,block+entry.names,block+entry.datas,block+entry.sizes,context});
            (void)free_heap(m,block,s);if(!(keep&UINT32_MAX)){value=0;break;}
        }
        call.return_to(s,value);co_return std::nullopt;
    });
}
if(symbol=="I_CertUpdateStore"){
    // (hStore, hStoreSource, dwFlags, pvReserved)：先刪除目標存放區的全部項目，再把來源存放區的項目逐一加入（CERT_STORE_ADD_ALWAYS）。
    const auto target=arg(0),source=arg(1);
    if(!certs.stores.contains(target) || !certs.stores.contains(source))throw CertificateError{0x80070057U};
    static constexpr std::array<std::array<const char*,3>,3> kinds{{
        {"CertEnumCertificatesInStore","CertDeleteCertificateFromStore","CertAddCertificateContextToStore"},
        {"CertEnumCRLsInStore","CertDeleteCRLFromStore","CertAddCRLContextToStore"},
        {"CertEnumCTLsInStore","CertDeleteCTLFromStore","CertAddCTLContextToStore"}}};
    const auto narrow=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
    if(target!=source)for(const auto& [enumerate,remove,add]:kinds){
        for(unsigned guard=0;guard<65536;++guard){
            const auto context=narrow(nested_service(state,memory,"crypt32.dll",enumerate,{target,0}));if(!context)break;
            if(!(nested_service(state,memory,"crypt32.dll",remove,{context})&UINT32_MAX))throw CertificateError{last_error_?last_error_:0x80070005U};
        }
        std::uint64_t context=0;
        while((context=narrow(nested_service(state,memory,"crypt32.dll",enumerate,{source,context})))){
            if(!(nested_service(state,memory,"crypt32.dll",add,{target,context,4,0})&UINT32_MAX)){const auto error=last_error_;(void)nested_service(state,memory,"crypt32.dll",
                std::string_view(enumerate)=="CertEnumCertificatesInStore"?"CertFreeCertificateContext":std::string_view(enumerate)=="CertEnumCRLsInStore"?"CertFreeCRLContext":"CertFreeCTLContext",{context});throw CertificateError{error?error:8};}
        }
    }
    result=1;arg.return_to(state,result);return std::nullopt;
}
