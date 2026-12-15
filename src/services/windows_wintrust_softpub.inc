// 由 windows_wintrust_provider.inc 的 invoke_trust_provider 引入：預設信任提供者（softpub.h）的各步驟入口。
// 依呼叫端的 CRYPT_PROVIDER_DATA 運作：記錄的增刪經 psPfns 的 pfnAlloc／pfnFree／pfnAdd*2Chain（引擎內建或客體自訂皆可），訊息、存放區、
// 憑證鏈與鏈政策交給 crypt32 既有服務；主體雜湊沿用 WinVerifyTrust 的 SIP／Authenticode 共用函式。物件、簽章與憑證步驟失敗時寫入
// padwTrustStepErrors（FINAL_OBJPROV 32、FINAL_SIGPROV 33、FINAL_CERTPROV 34）並回 S_FALSE；最終政策回傳信任結果並寫入 dwFinalError。
// 引擎自己的 WinVerifyTrust 不經這些步驟；其狀態資料（WTHelperProvDataFromStateData）交給 Cleanup 時不重複釋放。
// 限制：連署者（時間戳）不另建 CRYPT_PROVIDER_SGNR，只把已驗證的時間戳時間當成簽署者的 sftVerifyAsOf；主體只支援內建的 PE、簽署目錄／CTL 與
// 呼叫端直接提供的 PKCS #7（WTD_CHOICE_BLOB），不載入第三方 SIP；OpenPersonalTrustDBDialog 沿用 CryptUIDlgCertMgr 的憑證管理視窗。
if(symbol=="SoftpubLoadMessage" || symbol=="SoftpubLoadSignature" || symbol=="WintrustCertificateTrust" || symbol=="GenericChainCertificateTrust" ||
   symbol=="HTTPSCertificateTrust" || symbol=="SoftpubCheckCert" || symbol=="SoftpubAuthenticode" || symbol=="GenericChainFinalProv" ||
   symbol=="HTTPSFinalProv" || symbol=="DriverInitializePolicy" || symbol=="DriverFinalPolicy" || symbol=="DriverCleanupPolicy" ||
   symbol=="OfficeInitializePolicy" || symbol=="OfficeCleanupPolicy" || symbol=="SoftpubCleanup" || symbol=="SoftpubDumpStructure"){
    return nested_continuation(state,memory,symbol,[this,service,unit,bits](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto name=service.symbol;const auto data=call(0);
        const auto finish=[&](std::uint32_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        // CRYPT_PROVIDER_DATA（x86／x64）。
        const unsigned f_wintrust=unit,f_policy_settings=x86_?32:56,f_functions=x86_?36:64,f_step_count=x86_?40:72,f_steps=x86_?44:80,
            f_store_count=x86_?48:88,f_stores=x86_?52:96,f_encoding=x86_?56:104,f_message=x86_?60:112,f_signer_count=x86_?64:120,f_signers=x86_?68:128,
            f_private_count=x86_?72:136,f_private=x86_?76:144,f_choice=x86_?80:152,f_sip=x86_?84:160,f_time=x86_?96:180,f_prov_flags=x86_?108:200,
            f_final_error=x86_?112:204,f_usage=x86_?116:208,f_minimum=x86_?120:216;
        // CRYPT_PROVIDER_SGNR 與 CRYPT_PROVIDER_CERT。
        const auto& abi=x86_?trust_x86:trust_x64;
        const unsigned s_time=4,s_cert_count=12,s_certs=16,s_signer=x86_?24:32,s_error=x86_?28:40,s_counter_count=x86_?32:44,s_counters=x86_?36:48,s_chain=x86_?40:56;
        const unsigned c_trusted_root=x86_?12:20,c_self_signed=x86_?16:24,c_confidence=x86_?28:36,c_error=x86_?32:40,c_cyclic=x86_?52:76,c_element=x86_?56:80;
        const auto load=[&](std::uint64_t at){return m.load(GuestAddress{at},bits);};
        const auto dword=[&](std::uint64_t at){return static_cast<std::uint32_t>(m.load(GuestAddress{at},32));};
        const auto put=[&](std::uint64_t at,std::uint64_t value,std::uint8_t width=32){m.store(GuestAddress{at},width,value);};
        const auto handle=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
        const auto host=[&](std::string_view dll,std::string_view api,std::initializer_list<std::uint64_t> args){return nested_service(s,m,dll,api,args);};
        const auto as_hresult=[](std::uint32_t error){return error && error<=0xffff?0x80070000U|error:error;};
        const auto last_or=[&](std::uint32_t fallback){return last_error_?last_error_:fallback;};
        const auto pfn=[&](unsigned slot)->std::uint64_t{const auto table=load(data+f_functions);if(!table || dword(table)<(slot+1)*unit)return 0;return load(table+slot*unit);};
        const auto guest=[&](std::uint64_t target,std::vector<std::uint64_t> args)->service_callback::Task<std::uint64_t>{
            require(target,87);co_return co_await service_callback::call_value(target,std::move(args));};
        const auto alloc=[&](std::uint64_t size)->service_callback::Task<std::uint64_t>{
            require(size<=UINT32_MAX,8);const auto at=handle(co_await guest(pfn(1),{size}));require(at,8);co_return at;};
        const auto release=[&](std::uint64_t at)->service_callback::Task<std::uint64_t>{if(at)(void)co_await guest(pfn(2),{at});co_return 0;};
        const auto step=[&](unsigned index,std::uint32_t error){const auto steps=load(data+f_steps);if(steps && index<dword(data+f_step_count))put(steps+index*4,as_hresult(error));};
        const auto first_step_error=[&]()->std::uint32_t{
            const std::uint64_t steps=load(data+f_steps),count=dword(data+f_step_count);
            for(unsigned index=30;index<=35;++index)if(steps && index<count)if(const auto code=dword(steps+index*4))return code;return 0;};
        const auto policy_data=[&]()->std::uint64_t{const auto wintrust=load(data+f_wintrust);return wintrust && dword(wintrust)>=8?load(wintrust+unit):0;};
        const auto engine_owned=[&]{
            for(auto entry=runtime_.trust_states.lower_bound(WinTrustContextKey{WinTrustContextKey::Kind::Verification,0});entry!=runtime_.trust_states.end();++entry){
                if(entry->first.kind!=WinTrustContextKey::Kind::Verification)break;if(std::get<WinTrustVerification>(entry->second).provider==data)return true;}
            return false;};
        // 葉憑證鏈的 CertVerifyCertificateChainPolicy：先看前面步驟、簽署者與憑證鏈是否失敗。
        const auto final_policy=[&](std::uint64_t policy,std::uint64_t extra,std::uint32_t policy_flags=0)->std::uint32_t{
            if(const auto code=first_step_error())return code;
            if(!dword(data+f_signer_count))return 0x800b0100U;
            const auto signer=load(data+f_signers);if(const auto code=dword(signer+s_error))return code;
            const auto chain=load(signer+s_chain);if(!chain)return dword(signer+s_cert_count)?0x800b010aU:0x80096002U;
            GuestScratch scratch(*this,m,s);const auto para=scratch.allocate(8+unit),status=scratch.allocate(16+unit);require(para && status,8);
            m.fill(GuestAddress{para},0,8+unit);put(para,8+unit);put(para+4,policy_flags);put(para+8,extra,bits);m.fill(GuestAddress{status},0,16+unit);put(status,16+unit);
            if(!(host("crypt32.dll","CertVerifyCertificateChainPolicy",{policy,chain,para,status})&UINT32_MAX))return as_hresult(last_or(87));
            return dword(status+4);};
        constexpr std::array<std::uint8_t,16> office_action{0xcd,0xc2,0x55,0x55,0xfb,0x17,0xd1,0x11,0x85,0xc4,0,0xc0,0x4f,0xc2,0x95,0xee}; // OFFICESIGN_ACTION_VERIFY
        const bool driver=name.starts_with("Driver"),office=name.starts_with("Office");
        std::uint32_t error=0;const bool hresult=name!="SoftpubCheckCert";
        try{
            require(data && dword(data)>=f_minimum,87);
            if(name=="SoftpubLoadMessage"){
                const auto wintrust=load(data+f_wintrust);require(wintrust && dword(wintrust)>=(x86_?28U:48U),87);
                const std::uint64_t choice=dword(wintrust+(x86_?20:32)),info=load(wintrust+(x86_?24:40));require(info,87);put(data+f_choice,choice);
                std::uint32_t encoding=dword(data+f_encoding);if(!encoding){encoding=0x10001;put(data+f_encoding,encoding);}
                if(choice==4 || choice==5){
                    // WTD_CHOICE_SIGNER／CERT：沒有訊息，只把呼叫端提供的存放區加入搜尋範圍。
                    require(dword(info)>=(x86_?20U:40U),87);const std::uint64_t count=dword(info+(x86_?12:24)),array=load(info+(x86_?16:32));require(count<4096 && (!count || array),87);
                    for(std::uint32_t i=0;i<count;++i)if(const auto store=load(array+i*unit))if(!(co_await guest(pfn(3),{data,store})&UINT32_MAX))throw Error{last_or(8)};
                }else{
                    std::vector<std::uint8_t> subject_bytes,message;SipGuid subject{};std::optional<catalog_codec::IndirectData> indirect;std::uint32_t signature_index=0;
                    // 摘要不符（TRUST_E_BAD_DIGEST）在訊息、存放區與 PROVDATA_SIP 建好後才回報，後續步驟仍可載入簽署者（與 Windows 相同）。
                    std::uint32_t digest_error=0;
                    if(dword(wintrust)>=(x86_?52U:88U))if(const auto settings=load(wintrust+(x86_?48:80));settings && dword(settings)>=12 && (dword(settings+8)&1U))signature_index=dword(settings+4);
                    if(choice==1){require(dword(info)>=(x86_?12U:24U),87);subject_bytes=trust_file_contents(m,load(info+(x86_?8:16)),load(info+(x86_?4:8)));}
                    else if(choice==2){
                        // WINTRUST_CATALOG_INFO：成員雜湊用呼叫端算好的值，或依 hCatAdmin 的演算法（沒有時依目錄版本，2 為 SHA-256）計算，須列在目錄中。
                        const std::uint32_t info_size=dword(info);require(info_size>=(x86_?36U:64U),87); // hCatAdmin 只在 Win8 起的結構（40／72）中
                        message=trust_file_contents(m,0,load(info+8));require(is_catalog_file(message),0x800b0003U);subject=sip_catalog;
                        const auto supplied=dword(info+(x86_?28:48));std::vector<std::uint8_t> hash;
                        if(supplied){require(supplied==20 || supplied==32,87);hash.resize(supplied);m.read(GuestAddress{load(info+(x86_?24:40))},hash);}
                        else{
                            std::string algorithm=dword(info+4)==2?"SHA256":"SHA1";
                            if(const auto admin=info_size>=(x86_?40U:72U)?load(info+(x86_?36:64)):0){const auto held=runtime_.catalog_admins.find(admin);require(held!=runtime_.catalog_admins.end(),6);algorithm=held->second.algorithm;}
                            hash=catalog_file_hash(trust_file_contents(m,load(info+(x86_?20:32)),load(info+(x86_?16:24))),algorithm);
                        }
                        if(!catalog_contains(message,hash))digest_error=0x80096010U;
                    }else if(choice==3){
                        // WINTRUST_BLOB_INFO：pbMemObject 為主體（Windows 的 SIP 以 MSSIP_ADDINFO_BLOB 讀它）；pbMemSignedMsg 只在沒有物件時當獨立訊息
                        //（主體 GUID 取自 gSubject；沒有映像就無法核對 PE 摘要）。
                        require(dword(info)>=(x86_?40U:64U),87);
                        const std::uint64_t object_size=dword(info+(x86_?24:32)),object_at=load(info+(x86_?28:40));
                        const std::uint64_t signed_size=dword(info+(x86_?32:48)),signed_at=load(info+(x86_?36:56));
                        if(object_size && object_at){require(object_size<=64U*1024*1024,8);subject_bytes.resize(object_size);m.read(GuestAddress{object_at},subject_bytes);}
                        else if(signed_size && signed_at){require(signed_size<=64U*1024*1024,8);message.resize(signed_size);m.read(GuestAddress{signed_at},message);m.read(GuestAddress{info+4},subject);
                            require(subject!=sip_pe,0x800b0003U);}
                        else throw Error{87};
                    }else throw Error{0x800b0003U};
                    if(message.empty()){
                        if(is_pe(subject_bytes)){
                            subject=sip_pe;const auto certificates=sip_certificates(subject_bytes);
                            const auto entry=std::find_if(certificates.begin(),certificates.end(),[](const SipCertificate& item){return item.type==2;});
                            if(entry==certificates.end())throw Error{0x800b0100U};
                            message.assign(subject_bytes.begin()+static_cast<std::ptrdiff_t>(entry->offset+8),subject_bytes.begin()+static_cast<std::ptrdiff_t>(entry->offset+entry->length));
                        }else if(const auto kind=builtin_subject(subject_bytes);kind && (*kind==sip_catalog || *kind==sip_ctl)){message=subject_bytes;subject=*kind;}
                        else throw Error{0x800b0003U};
                    }
                    const auto parse=[](const std::vector<std::uint8_t>& bytes,std::size_t& used){
                        const auto* cursor=bytes.data();std::unique_ptr<PKCS7,decltype(&PKCS7_free)> parsed(d2i_PKCS7(nullptr,&cursor,static_cast<long>(std::min<std::size_t>(bytes.size(),LONG_MAX))),PKCS7_free);
                        if(!parsed || !PKCS7_type_is_signed(parsed.get()) || !parsed->d.sign || !parsed->d.sign->contents){ERR_clear_error();throw Error{0x800b0100U};}
                        used=static_cast<std::size_t>(cursor-bytes.data());return parsed;};
                    std::size_t used=0;auto parsed=parse(message,used);
                    if(signature_index && subject==sip_pe){
                        // WSS_VERIFY_SPECIFIC：第 dwIndex 個巢狀簽章（主簽署者未驗證屬性 szOID_NESTED_SIGNATURE 的值，依出現順序）。
                        std::vector<std::vector<std::uint8_t>> nested;auto* signers=parsed->d.sign->signer_info;
                        auto* primary=signers && sk_PKCS7_SIGNER_INFO_num(signers)>0?sk_PKCS7_SIGNER_INFO_value(signers,0):nullptr;
                        for(int i=0;primary && primary->unauth_attr && i<sk_X509_ATTRIBUTE_num(primary->unauth_attr);++i){auto* attribute=sk_X509_ATTRIBUTE_value(primary->unauth_attr,i);
                            char text[64]{};OBJ_obj2txt(text,sizeof(text),X509_ATTRIBUTE_get0_object(attribute),1);if(std::string_view(text)!="1.3.6.1.4.1.311.2.4.1")continue;
                            for(int n=0;n<X509_ATTRIBUTE_count(attribute);++n){auto* value=X509_ATTRIBUTE_get0_type(attribute,n);if(!value || value->type!=V_ASN1_SEQUENCE)continue;
                                const auto* bytes=ASN1_STRING_get0_data(value->value.sequence);nested.emplace_back(bytes,bytes+ASN1_STRING_length(value->value.sequence));}}
                        if(signature_index>nested.size())throw Error{0x800b0100U};message=nested[signature_index-1];parsed=parse(message,used);
                    }
                    char content_type[64]{};OBJ_obj2txt(content_type,sizeof(content_type),parsed->d.sign->contents->type,1);
                    if(subject==sip_pe){
                        // PE：內容須為 SpcIndirectDataContent，且雜湊與檔案的 Authenticode 映像雜湊相同（TRUST_E_BAD_DIGEST）。
                        require(std::string_view(content_type)=="1.3.6.1.4.1.311.2.1.4",0x800b0003U);
                        const auto* other=parsed->d.sign->contents->d.other;require(other && other->type==V_ASN1_SEQUENCE,0x800b0003U);
                        indirect=catalog_codec::decode_indirect(std::span(ASN1_STRING_get0_data(other->value.sequence),static_cast<std::size_t>(ASN1_STRING_length(other->value.sequence))));
                        require(indirect.has_value(),0x800b0003U);const auto algorithm=sip_digest_name(indirect->algorithm);require(algorithm.has_value() && *algorithm!="MD5",0x80090008U);
                        if(catalog_file_hash(subject_bytes,*algorithm)!=indirect->digest)digest_error=0x80096010U;
                    }else if(subject==sip_catalog || subject==sip_ctl)require(std::string_view(content_type)=="1.3.6.1.4.1.311.10.1",0x800b0003U);
                    message.resize(used);
                    GuestScratch scratch(*this,m,s);const auto buffer=scratch.allocate(message.size());require(buffer,8);m.write(GuestAddress{buffer},message);
                    auto msg=handle(load(data+f_message));
                    if(!msg){
                        msg=handle(host("crypt32.dll","CryptMsgOpenToDecode",{encoding,0,0,0,0,0}));require(msg,last_or(8));put(data+f_message,msg,bits);
                        if(!(host("crypt32.dll","CryptMsgUpdate",{msg,buffer,message.size(),1})&UINT32_MAX))throw Error{last_or(0x8009310bU)};
                    }
                    // 訊息附帶的憑證與 CRL 經訊息存放區加入搜尋範圍（AddStore 會複製 handle）。
                    const auto store=handle(host("crypt32.dll","CertOpenStore",{1,encoding,0,0,msg}));require(store,last_or(8));
                    std::uint64_t added=0;std::uint32_t add_error=0;
                    try{added=co_await guest(pfn(3),{data,store});}catch(const Error& e){add_error=e.code;}
                    (void)host("crypt32.dll","CertCloseStore",{store,0});if(add_error)throw Error{add_error};if(!(added&UINT32_MAX))throw Error{last_or(8)};
                    // PROVDATA_SIP：gSubject 與 psIndirectData（pfnAlloc 配置，Cleanup 以 pfnFree 釋放）。
                    if(const auto sip=load(data+f_sip);sip && dword(sip)>=(x86_?40U:64U)){
                        m.write(GuestAddress{sip+4},subject);
                        if(indirect && !load(sip+(x86_?36:56))){
                            certificate_detail::CertificatePacket packet(x86_);packet.reserve(8*unit);
                            const auto text=[&](const std::string& value){std::vector<std::uint8_t> bytes(value.begin(),value.end());bytes.push_back(0);return packet.data(bytes);};
                            packet.point(0,text(indirect->type));packet.blob(unit,indirect->value);packet.point(3*unit,text(indirect->algorithm));
                            packet.blob(4*unit,indirect->parameters);packet.blob(6*unit,indirect->digest);
                            const auto block=co_await alloc(packet.bytes.size());packet.relocate(block);m.write(GuestAddress{block},packet.bytes);put(sip+(x86_?36:56),block,bits);
                        }
                    }
                    if(digest_error)throw Error{digest_error};
                }
            }else if(name=="SoftpubLoadSignature"){
                const auto wintrust=load(data+f_wintrust);require(wintrust,87);
                auto choice=dword(data+f_choice);if(!choice && dword(wintrust)>=(x86_?28U:48U))choice=dword(wintrust+(x86_?20:32));
                const auto encoding=dword(data+f_encoding)?dword(data+f_encoding):0x10001U;const auto system_time=m.load(GuestAddress{data+f_time},64);
                GuestScratch scratch(*this,m,s);const auto record=scratch.allocate(abi.signer_size);require(record,8);
                const auto add_signer=[&](std::uint64_t verify_time,std::uint64_t signer_info)->service_callback::Task<std::uint32_t>{
                    m.fill(GuestAddress{record},0,abi.signer_size);put(record,abi.signer_size);put(record+s_time,verify_time,64);put(record+s_signer,signer_info,bits);
                    const auto index=dword(data+f_signer_count);
                    if(!(co_await guest(pfn(4),{data,0,index,record})&UINT32_MAX))throw Error{last_or(8)};
                    co_return index;};
                const auto signer_error=[&](std::uint32_t index,std::uint32_t code){
                    require(index<dword(data+f_signer_count),87);put(load(data+f_signers)+std::uint64_t{index}*abi.signer_size+s_error,as_hresult(code));if(!error)error=code;};
                const auto find_certificate=[&](std::uint64_t certificate_info)->std::uint64_t{
                    const std::uint64_t count=dword(data+f_store_count),stores=load(data+f_stores);
                    for(std::uint32_t i=0;i<count && stores;++i)if(const auto store=load(stores+i*unit))
                        if(const auto found=handle(host("crypt32.dll","CertGetSubjectCertificateFromStore",{store,encoding,certificate_info})))return found;
                    return 0;};
                if(choice==5){
                    // WINTRUST_CERT_INFO：以呼叫端的憑證為簽署者憑證，驗證時間為 psftVerifyAsOf（有提供時）。
                    const auto info=load(wintrust+(x86_?24:40));require(info && dword(info)>=(x86_?12U:24U),87);const auto certificate=load(info+(x86_?8:16));require(certificate,87);
                    auto when=system_time;if(dword(info)>=(x86_?28U:56U))if(const auto at=load(info+(x86_?24:48)))when=m.load(GuestAddress{at},64);
                    const auto index=co_await add_signer(when,0);
                    if(!(co_await guest(pfn(5),{data,index,0,0,certificate})&UINT32_MAX))throw Error{last_or(8)};
                }else if(choice==4){
                    // WINTRUST_SGNR_INFO：複製 CMSG_SIGNER_INFO（pfnAlloc），依簽發者與序號在存放區找簽署者憑證；沒有訊息內容可驗章。
                    const auto info=load(wintrust+(x86_?24:40));require(info && dword(info)>=(x86_?12U:24U),87);const auto source=load(info+(x86_?8:16));require(source,87);
                    const auto blob_at=[&](std::uint64_t at){const auto size=dword(at);const auto pointer=load(at+unit);require(size<=16U*1024*1024 && (!size || pointer),87);
                        std::vector<std::uint8_t> bytes(size);if(size)m.read(GuestAddress{pointer},bytes);return bytes;};
                    const auto text_at=[&](std::uint64_t at){const auto pointer=load(at);if(!pointer)return std::vector<std::uint8_t>{0};auto value=read_ansi(m,pointer,1024);
                        std::vector<std::uint8_t> bytes(value.begin(),value.end());bytes.push_back(0);return bytes;};
                    certificate_detail::CertificatePacket packet(x86_);packet.reserve(17*unit);packet.put(0,dword(source));
                    packet.blob(unit,blob_at(source+unit));packet.blob(3*unit,blob_at(source+3*unit));
                    for(const unsigned algorithm:{5U,8U}){packet.point(algorithm*unit,packet.data(text_at(source+algorithm*unit)));packet.blob((algorithm+1)*unit,blob_at(source+(algorithm+1)*unit));}
                    packet.blob(11*unit,blob_at(source+11*unit));
                    for(const unsigned list:{13U,15U}){
                        const std::uint64_t count=dword(source+list*unit),array=load(source+(list+1)*unit);require(count<=1024 && (!count || array),87);packet.put(list*unit,count);if(!count)continue;
                        const auto records=packet.data(std::vector<std::uint8_t>(count*3*unit));packet.point((list+1)*unit,records);
                        for(std::uint32_t i=0;i<count;++i){const std::uint64_t attribute=array+i*3*unit;const std::size_t target=records+i*3*unit;
                            packet.point(target,packet.data(text_at(attribute)));const std::uint64_t values=dword(attribute+unit),value_array=load(attribute+2*unit);require(values<=1024 && (!values || value_array),87);
                            packet.put(target+unit,values);if(!values)continue;const auto cells=packet.data(std::vector<std::uint8_t>(values*2*unit));packet.point(target+2*unit,cells);
                            for(std::uint32_t v=0;v<values;++v)packet.blob(cells+v*2*unit,blob_at(value_array+v*2*unit));}
                    }
                    const auto block=co_await alloc(packet.bytes.size());packet.relocate(block);m.write(GuestAddress{block},packet.bytes);
                    std::uint32_t index=0,add_error=0;bool added=false;
                    try{index=co_await add_signer(system_time,block);added=true;}catch(const Error& e){add_error=e.code;}
                    if(!added){(void)co_await release(block);throw Error{add_error};}
                    const unsigned info_size=x86_?112:208;const auto certificate_info=scratch.allocate(info_size);require(certificate_info,8);m.fill(GuestAddress{certificate_info},0,info_size);
                    put(certificate_info+unit,dword(block+3*unit));put(certificate_info+2*unit,load(block+4*unit),bits);put(certificate_info+6*unit,dword(block+unit));put(certificate_info+7*unit,load(block+2*unit),bits);
                    if(const auto certificate=find_certificate(certificate_info)){
                        const auto ok=co_await guest(pfn(5),{data,index,0,0,certificate});(void)host("crypt32.dll","CertFreeCertificateContext",{certificate});
                        if(!(ok&UINT32_MAX))throw Error{last_or(8)};
                    }else signer_error(index,0x80096002U);
                }else{
                    const auto msg=handle(load(data+f_message));if(!msg)throw Error{0x800b0100U};
                    const auto size_slot=scratch.allocate(8);require(size_slot,8);
                    const auto parameter=[&](std::uint32_t kind,std::uint32_t index,std::uint64_t buffer,std::uint32_t capacity)->std::uint32_t{
                        put(size_slot,capacity);if(!(host("crypt32.dll","CryptMsgGetParam",{msg,kind,index,buffer,size_slot})&UINT32_MAX))throw Error{last_or(0x80091004U)};return dword(size_slot);};
                    (void)parameter(5,0,size_slot+4,4);const auto count=dword(size_slot+4);if(!count)throw Error{0x800b0100U};require(count<=64,0x80091004U);
                    std::vector<std::uint8_t> encoded(parameter(29,0,0,0));
                    if(!encoded.empty()){const auto buffer=scratch.allocate(encoded.size());require(buffer,8);(void)parameter(29,0,buffer,static_cast<std::uint32_t>(encoded.size()));m.read(GuestAddress{buffer},encoded);}
                    const auto roots=sandbox_certificate_roots(filesystem_);
                    const unsigned para_size=x86_?20:32;const auto para=scratch.allocate(para_size);require(para,8);
                    for(std::uint32_t i=0;i<count;++i){
                        // CMSG_SIGNER_INFO 以 pfnAlloc 配置（成為 psSigner，Cleanup 釋放）；驗證時間採已驗證的時間戳，否則為 sftSystemTime。
                        const auto info_size=parameter(6,i,0,0);const auto info=co_await alloc(info_size);
                        std::uint32_t index=0,load_error=0;bool loaded=false;
                        try{(void)parameter(6,i,info,info_size);std::uint64_t when=system_time;
                            if(!roots.error){
                                // CMSG_ENCODED_SIGNER（28）：以簽署者 DER 在訊息中找同一個簽署者（SET OF 重新編碼可能改變順序）。
                                std::vector<std::uint8_t> signer_der(parameter(28,i,0,0));
                                if(!signer_der.empty()){const auto signer_buffer=scratch.allocate(signer_der.size());require(signer_buffer,8);
                                    (void)parameter(28,i,signer_buffer,static_cast<std::uint32_t>(signer_der.size()));m.read(GuestAddress{signer_buffer},signer_der);}
                                if(const auto stamp=verified_signer_timestamp(encoded,signer_der,roots.pem);stamp && *stamp>=-11644473600LL)
                                    when=static_cast<std::uint64_t>(*stamp+11644473600LL)*10000000ULL;
                            }
                            index=co_await add_signer(when,info);loaded=true;}
                        catch(const Error& e){load_error=e.code;}
                        if(!loaded){(void)co_await release(info);throw Error{load_error};}
                        const auto certificate_info_size=parameter(7,i,0,0);const auto certificate_info=scratch.allocate(certificate_info_size);require(certificate_info,8);
                        (void)parameter(7,i,certificate_info,certificate_info_size);
                        const auto certificate=find_certificate(certificate_info);if(!certificate){signer_error(index,0x80096002U);continue;}
                        std::uint64_t added=0;std::uint32_t add_error=0;
                        try{added=co_await guest(pfn(5),{data,index,0,0,certificate});}catch(const Error& e){add_error=e.code;}
                        // CMSG_CTRL_VERIFY_SIGNATURE_EX_PARA｛cbSize, hCryptProv, dwSignerIndex, dwSignerType = CMSG_VERIFY_SIGNER_CERT, pvSigner｝。
                        m.fill(GuestAddress{para},0,para_size);put(para,para_size);put(para+(x86_?8:16),i);put(para+(x86_?12:20),2);put(para+(x86_?16:24),certificate,bits);
                        const bool verified=(host("crypt32.dll","CryptMsgControl",{msg,0,19,para})&UINT32_MAX)!=0;const auto verify_error=last_or(0x80096010U);
                        (void)host("crypt32.dll","CertFreeCertificateContext",{certificate});
                        if(add_error)throw Error{add_error};if(!(added&UINT32_MAX))throw Error{8};
                        if(!verified)signer_error(index,verify_error);
                    }
                }
            }else if(name=="WintrustCertificateTrust" || name=="GenericChainCertificateTrust" || name=="HTTPSCertificateTrust"){
                const auto wintrust=load(data+f_wintrust);require(wintrust,87);const auto callback_data=policy_data();
                GuestScratch scratch(*this,m,s);const unsigned para_size=x86_?16:32;const auto default_para=scratch.allocate(para_size);require(default_para,8);
                m.fill(GuestAddress{default_para},0,para_size);put(default_para,para_size);
                if(name=="HTTPSCertificateTrust"){
                    // HTTPSPolicyCallbackData.dwAuthType：AUTHTYPE_CLIENT 要用戶端驗證；其餘要伺服器驗證或 SGC（任一即可）。
                    const bool client=callback_data && dword(callback_data)>=8 && dword(callback_data+4)==1;
                    const std::vector<std::string_view> oids=client?std::vector<std::string_view>{"1.3.6.1.5.5.7.3.2"}:std::vector<std::string_view>{"1.3.6.1.5.5.7.3.1","1.3.6.1.4.1.311.10.3.3","2.16.840.1.113730.4.1"};
                    const auto array=scratch.allocate(oids.size()*unit);require(array,8);
                    for(std::size_t i=0;i<oids.size();++i){const auto text=scratch.allocate(oids[i].size()+1);require(text,8);m.fill(GuestAddress{text},0,oids[i].size()+1);
                        m.write(GuestAddress{text},std::span(reinterpret_cast<const std::uint8_t*>(oids[i].data()),oids[i].size()));put(array+i*unit,text,bits);}
                    put(default_para+unit,client?0U:1U);put(default_para+2*unit,oids.size());put(default_para+3*unit,array,bits);
                }else if(const auto usage=load(data+f_usage)){put(default_para+unit,dword(usage));put(default_para+2*unit,dword(usage+unit));put(default_para+3*unit,load(usage+2*unit),bits);}
                struct ChainOptions{std::uint64_t engine{},para{};std::uint32_t flags{};};
                ChainOptions signer_options{0,default_para,0},counter_options{0,default_para,0};
                if(name=="GenericChainCertificateTrust" && callback_data && dword(callback_data)>=3*unit){
                    // WTD_GENERIC_CHAIN_POLICY_CREATE_INFO｛cbStruct, hChainEngine, pChainPara, dwFlags, pvReserved｝。
                    const auto read_create=[&](std::uint64_t info,ChainOptions& out){if(!info || dword(info)<4*unit)return;out.engine=load(info+unit);if(const auto para=load(info+2*unit))out.para=para;out.flags=dword(info+3*unit);};
                    read_create(load(callback_data+unit),signer_options);read_create(load(callback_data+2*unit),counter_options);
                }
                // 撤銷檢查：WTD_REVOCATION_CHECK_*／WTD_CACHE_ONLY_URL_RETRIEVAL 與 CPD_REVOCATION_CHECK_* 對應 CERT_CHAIN_REVOCATION_CHECK_*；WTD_REVOKE_WHOLECHAIN 檢查整條鏈。
                const auto provider_flags=dword(data+f_prov_flags);std::uint32_t revocation=0;
                if(provider_flags&0x20020U)revocation|=0x10000000U;if(provider_flags&0x40040U)revocation|=0x20000000U;if(provider_flags&0x80080U)revocation|=0x40000000U;
                if(dword(wintrust)>=(x86_?20U:32U) && dword(wintrust+(x86_?16:28))==1 && !(provider_flags&0x10010U) && !(revocation&0x70000000U))revocation|=0x20000000U;
                if(provider_flags&0x10010U)revocation&=~0x70000000U;if((provider_flags&0x1000U) && revocation)revocation|=0x80000000U;
                const auto collection=handle(host("crypt32.dll","CertOpenStore",{11,0,0,0,0}));require(collection,last_or(8));
                std::exception_ptr build_failure;
                try{
                    {const std::uint64_t count=dword(data+f_store_count),stores=load(data+f_stores);
                        for(std::uint32_t i=0;i<count && stores;++i)if(const auto store=load(stores+i*unit))(void)host("crypt32.dll","CertAddStoreToCollection",{collection,store,0,0});}
                    const auto chain_slot=scratch.allocate(unit);require(chain_slot,8);
                    const auto build=[&](std::uint32_t index,bool counter,std::uint32_t counter_index,const ChainOptions& options)->service_callback::Task<std::uint32_t>{
                        auto record=load(data+f_signers)+std::uint64_t{index}*abi.signer_size;if(counter)record=load(record+s_counters)+std::uint64_t{counter_index}*abi.signer_size;
                        if(load(record+s_chain))co_return 0;
                        if(!dword(record+s_cert_count) || !load(record+s_certs)){put(record+s_error,0x80096002U);co_return 0x80096002U;}
                        const auto certificate=load(load(record+s_certs)+unit);put(chain_slot,0,bits);
                        if(!(host("crypt32.dll","CertGetCertificateChain",{options.engine,certificate,record+s_time,collection,options.para,options.flags|revocation,0,chain_slot})&UINT32_MAX)){
                            const auto code=as_hresult(last_or(0x800b010aU));put(record+s_error,code);co_return code;}
                        const auto chain=load(chain_slot);put(record+s_chain,chain,bits);
                        // 鏈上簽發者依序加入 pasCertChain，再交給 pfnCertCheckPolicy（SoftpubCheckCert 等）設定各憑證的信賴旗標。
                        if(dword(chain+12)){const auto simple=load(load(chain+16));const std::uint64_t elements=dword(simple+12),array=load(simple+16);
                            for(std::uint32_t j=1;j<elements && array;++j){const auto element=load(array+j*unit);
                                if(!(co_await guest(pfn(5),{data,index,counter?1U:0U,counter_index,load(element+unit)})&UINT32_MAX))co_return as_hresult(last_or(8));}}
                        if(const auto check=pfn(12))(void)co_await guest(check,{data,index,counter?1U:0U,counter_index});
                        co_return 0;};
                    const auto signer_count=dword(data+f_signer_count);if(!signer_count)error=0x800b0100U;
                    for(std::uint32_t i=0;i<signer_count;++i){
                        if(const auto code=co_await build(i,false,0,signer_options);code && !error)error=code;
                        const auto counters=dword(load(data+f_signers)+std::uint64_t{i}*abi.signer_size+s_counter_count);
                        for(std::uint32_t c=0;c<counters && c<4096;++c)if(const auto code=co_await build(i,true,c,counter_options);code && !error)error=code;
                    }
                }catch(...){build_failure=std::current_exception();}
                // 任何例外（客體指標錯誤等）都先關閉集合存放區再原樣丟出。
                (void)host("crypt32.dll","CertCloseStore",{collection,0});if(build_failure)std::rethrow_exception(build_failure);
            }else if(name=="SoftpubCheckCert"){
                // (pProvData, idxSigner, fCounterSignerChain, idxCounterSigner)：依憑證鏈元素的信任狀態設定 CRYPT_PROVIDER_CERT 的信賴度、根／自簽／循環旗標與錯誤。
                const auto index=static_cast<std::uint32_t>(call(1));require(index<dword(data+f_signer_count),87);
                auto record=load(data+f_signers)+std::uint64_t{index}*abi.signer_size;
                if(call(2)){const auto counter=static_cast<std::uint32_t>(call(3));require(counter<dword(record+s_counter_count),87);record=load(record+s_counters)+std::uint64_t{counter}*abi.signer_size;}
                if(const auto chain=load(record+s_chain);chain && dword(chain+12)){
                    const auto simple=load(load(chain+16));const std::uint64_t elements=dword(simple+12),array=load(simple+16);const auto chain_errors=dword(simple+4);
                    const auto count=std::min<std::uint64_t>(elements,dword(record+s_cert_count));const auto certs=load(record+s_certs);
                    for(std::uint32_t j=0;j<count && array && certs;++j){
                        const auto element=load(array+j*unit),target=certs+std::uint64_t{j}*abi.certificate_size;const auto errors=dword(element+2*unit),info=dword(element+2*unit+4);
                        std::uint32_t confidence=0;if(!(errors&8U))confidence|=0x10000000U;if(!(errors&1U))confidence|=0x01000000U;if(!(errors&2U))confidence|=0x00100000U;
                        if(info&3U)confidence|=0x00010000U;if(!(errors&0x400U))confidence|=0x00001000U;
                        put(target+c_element,element,bits);put(target+c_confidence,confidence);put(target+c_self_signed,(info&8U)?1U:0U);put(target+c_cyclic,(errors&0x80U)?1U:0U);
                        put(target+c_trusted_root,j+1==elements && !(chain_errors&0x10020U) && !(errors&0x20U)?1U:0U);
                        static constexpr std::pair<std::uint32_t,std::uint32_t> mapping[]{{4,0x800b010c},{8,0x80096004},{1,0x800b0101},{2,0x800b0102},{0x20,0x800b0109},{0x10000,0x800b010a},{0x10,0x800b0110}};
                        for(const auto& [mask,code]:mapping)if(errors&mask){put(target+c_error,code);break;}
                    }
                }
                co_return finish(1);
            }else if(name=="SoftpubAuthenticode"){
                // AUTHENTICODE_EXTRA_CERT_CHAIN_POLICY_PARA｛cbSize, dwRegPolicySettings, pSignerInfo｝。
                GuestScratch scratch(*this,m,s);const auto extra=scratch.allocate(8+unit);require(extra,8);
                put(extra,8+unit);put(extra+4,dword(data+f_policy_settings));put(extra+8,dword(data+f_signer_count)?load(load(data+f_signers)+s_signer):0,bits);
                const auto result=final_policy(2,extra);put(data+f_final_error,result);co_return finish(result);
            }else if(name=="HTTPSFinalProv"){
                // HTTPSPolicyCallbackData 與 SSL_EXTRA_CERT_CHAIN_POLICY_PARA 版面相同（cbSize, dwAuthType, fdwChecks, pwszServerName）。
                const auto callback_data=policy_data();const auto extra=callback_data && dword(callback_data)>=(x86_?16U:24U)?callback_data:0;
                const auto result=final_policy(4,extra);put(data+f_final_error,result);co_return finish(result);
            }else if(name=="GenericChainFinalProv"){
                const auto callback_data=policy_data();std::uint32_t result=0;
                if(callback_data && dword(callback_data)>=5*unit && load(callback_data+3*unit)){
                    // 呼叫 pfnPolicyCallback(pProvData, dwStepError, dwRegPolicySettings, cSigner, rgpSigner, pvPolicyArg)；
                    // WTD_GENERIC_CHAIN_POLICY_SIGNER_INFO｛cbSize, pChainContext, dwSignerType, pMsgSignerInfo, dwError, cCounterSigner, rgpCounterSigner｝。
                    const unsigned info_size=x86_?28:48,i_chain=unit,i_type=2*unit,i_signer=x86_?12:24,i_error=x86_?16:32,i_counter_count=x86_?20:36,i_counters=x86_?24:40;
                    const auto count=std::min(dword(data+f_signer_count),4096U);std::uint64_t total=0;
                    for(std::uint32_t i=0;i<count;++i)total+=std::min(dword(load(data+f_signers)+std::uint64_t{i}*abi.signer_size+s_counter_count),4096U);
                    GuestScratch scratch(*this,m,s);const auto pointers=scratch.allocate((count+total)*unit+1),records=scratch.allocate((count+total)*info_size+1);require(pointers && records,8);
                    std::uint64_t next=count;
                    const auto fill=[&](std::uint64_t slot,std::uint64_t source){
                        const auto target=records+slot*info_size;m.fill(GuestAddress{target},0,info_size);put(target,info_size);put(target+i_chain,load(source+s_chain),bits);
                        put(target+i_type,dword(source+(x86_?20:24)));put(target+i_signer,load(source+s_signer),bits);put(target+i_error,dword(source+s_error));put(pointers+slot*unit,target,bits);return target;};
                    for(std::uint32_t i=0;i<count;++i){const auto source=load(data+f_signers)+std::uint64_t{i}*abi.signer_size;const auto target=fill(i,source);
                        const auto counters=std::min(dword(source+s_counter_count),4096U);put(target+i_counter_count,counters);if(!counters)continue;put(target+i_counters,pointers+next*unit,bits);
                        for(std::uint32_t c=0;c<counters;++c)(void)fill(next++,load(source+s_counters)+std::uint64_t{c}*abi.signer_size);}
                    result=static_cast<std::uint32_t>(co_await guest(load(callback_data+3*unit),{data,first_step_error(),dword(data+f_policy_settings),count,pointers,load(callback_data+4*unit)}));
                }else{
                    // 預設 generic chain 政策：WTPF_IGNOREEXPIRATION（0x100）→ IGNORE_NOT_TIME_VALID｜CTL_NOT_TIME_VALID｜NOT_TIME_NESTED（7）；
                    // WTPF_IGNOREREVOKATION（0x200）→ END／CTL_SIGNER／CA／ROOT_REV_UNKNOWN（0xf00）。
                    const auto settings=dword(data+f_policy_settings);
                    result=final_policy(1,0,((settings&0x100U)?0x7U:0U)|((settings&0x200U)?0xf00U:0U));
                }
                put(data+f_final_error,result);co_return finish(result);
            }else if(name=="DriverFinalPolicy"){
                // 驅動程式政策：鏈已依 DriverInitializePolicy 要求 WHQL 用途；成功時填入 DRIVER_VER_INFO 的 wszSignedBy 與 pcSignerCertContext（呼叫端釋放）。
                const auto result=final_policy(1,0);const auto info=policy_data();
                if(!result && info && dword(info)>=(x86_?1064U:1080U) && dword(data+f_signer_count)){
                    const auto signer=load(data+f_signers);
                    if(dword(signer+s_cert_count))if(const auto certificate=load(load(signer+s_certs)+unit)){
                        (void)host("crypt32.dll","CertGetNameStringW",{certificate,4,0,0,info+(x86_?540:552),260});
                        if(!load(info+(x86_?1060:1072)))put(info+(x86_?1060:1072),handle(host("crypt32.dll","CertDuplicateCertificateContext",{certificate})),bits);
                    }
                }
                put(data+f_final_error,result);co_return finish(result);
            }else if(name=="DriverInitializePolicy" || name=="OfficeInitializePolicy"){
                // 與 SoftpubInitialize 相同的啟始檢查，再把用途（驅動程式 WHQL／Office 程式碼簽章）設為 pRequestUsage；配置的區塊記在私有資料，Cleanup 釋放。
                if(const auto steps=load(data+f_steps);!steps || dword(data+f_step_count)<=30 || dword(steps+30*4))co_return finish(1);
                if(driver)if(const auto info=policy_data();info && dword(info)<(x86_?1064U:1080U)){step(31,87);co_return finish(1);}
                if(!load(data+f_usage)){
                    const std::string oid=driver?"1.3.6.1.4.1.311.10.3.5":"1.3.6.1.5.5.7.3.3";
                    certificate_detail::CertificatePacket packet(x86_);packet.reserve(3*unit);packet.put(0,0);packet.put(unit,1);
                    const auto array=packet.data(std::vector<std::uint8_t>(unit));packet.point(2*unit,array);
                    std::vector<std::uint8_t> text(oid.begin(),oid.end());text.push_back(0);packet.point(array,packet.data(text));
                    const auto block=co_await alloc(packet.bytes.size());packet.relocate(block);m.write(GuestAddress{block},packet.bytes);
                    GuestScratch scratch(*this,m,s);const auto record=scratch.allocate(abi.private_size);require(record,8);m.fill(GuestAddress{record},0,abi.private_size);
                    put(record,abi.private_size);m.write(GuestAddress{record+4},driver?driver_action:office_action);put(record+20,packet.bytes.size());put(record+24,block,bits);
                    std::uint64_t added=0;std::uint32_t add_error=0;
                    try{added=co_await guest(pfn(6),{data,record});}catch(const Error& e){add_error=e.code;}
                    if(add_error || !(added&UINT32_MAX)){(void)co_await release(block);step(31,add_error?add_error:last_or(8));co_return finish(1);}
                    put(data+f_usage,block,bits);
                }
            }else if(name=="SoftpubCleanup" || name=="DriverCleanupPolicy" || name=="OfficeCleanupPolicy"){
                if(engine_owned())co_return finish(0);
                if(driver || office){
                    const std::uint64_t count=std::min(dword(data+f_private_count),4096U),array=load(data+f_private);
                    for(std::uint32_t i=0;i<count && array;++i){const auto record=array+std::uint64_t{i}*abi.private_size;std::array<std::uint8_t,16> id{};m.read(GuestAddress{record+4},id);
                        if(id!=(driver?driver_action:office_action))continue;const auto block=load(record+24);if(!block)continue;
                        if(load(data+f_usage)==block)put(data+f_usage,0,bits);put(record+24,0,bits);put(record+20,0);(void)co_await release(block);}
                }
                const auto free_signer=[&](std::uint64_t record)->service_callback::Task<std::uint32_t>{
                    if(const auto chain=load(record+s_chain)){put(record+s_chain,0,bits);(void)host("crypt32.dll","CertFreeCertificateChain",{chain});}
                    const std::uint64_t count=dword(record+s_cert_count),certs=load(record+s_certs);put(record+s_cert_count,0);put(record+s_certs,0,bits);
                    for(std::uint32_t j=0;j<count && j<4096 && certs;++j)if(const auto certificate=load(certs+std::uint64_t{j}*abi.certificate_size+unit))
                        (void)host("crypt32.dll","CertFreeCertificateContext",{certificate});
                    (void)co_await release(certs);
                    const auto signer=load(record+s_signer);put(record+s_signer,0,bits);(void)co_await release(signer);co_return 0;};
                const std::uint64_t signer_count=std::min(dword(data+f_signer_count),4096U),signers=load(data+f_signers);
                for(std::uint32_t i=0;i<signer_count && signers;++i){const auto record=signers+std::uint64_t{i}*abi.signer_size;
                    const std::uint64_t counters=std::min(dword(record+s_counter_count),4096U),counter_array=load(record+s_counters);
                    for(std::uint32_t c=0;c<counters && counter_array;++c)(void)co_await free_signer(counter_array+std::uint64_t{c}*abi.signer_size);
                    put(record+s_counter_count,0);put(record+s_counters,0,bits);(void)co_await release(counter_array);(void)co_await free_signer(record);}
                put(data+f_signer_count,0);put(data+f_signers,0,bits);(void)co_await release(signers);
                const std::uint64_t store_count=std::min(dword(data+f_store_count),4096U),stores=load(data+f_stores);
                for(std::uint32_t i=0;i<store_count && stores;++i)if(const auto store=load(stores+i*unit))(void)host("crypt32.dll","CertCloseStore",{store,0});
                put(data+f_store_count,0);put(data+f_stores,0,bits);(void)co_await release(stores);
                if(const auto msg=handle(load(data+f_message))){put(data+f_message,0,bits);(void)host("crypt32.dll","CryptMsgClose",{msg});}
                if(const auto sip=load(data+f_sip);sip && dword(sip)>=(x86_?40U:64U))
                    if(const auto indirect=load(sip+(x86_?36:56))){put(sip+(x86_?36:56),0,bits);(void)co_await release(indirect);}
            }else if(name=="SoftpubDumpStructure"){
                // 測試用傾印：以 OutputDebugStringA 輸出提供者資料、各步驟錯誤與簽署者摘要。
                std::vector<std::string> lines;char text[256];
                std::snprintf(text,sizeof(text),"CRYPT_PROVIDER_DATA %#llx: cbStruct %u, dwError %#x, chStores %u, csSigners %u, dwFinalError %#x\n",static_cast<unsigned long long>(data),
                    dword(data),dword(data+(x86_?24:48)),dword(data+f_store_count),dword(data+f_signer_count),dword(data+f_final_error));lines.emplace_back(text);
                if(const auto steps=load(data+f_steps))for(std::uint32_t i=0;i<std::min(dword(data+f_step_count),64U);++i)if(const auto code=dword(steps+i*4)){
                    std::snprintf(text,sizeof(text),"  padwTrustStepErrors[%u] = %#x\n",i,code);lines.emplace_back(text);}
                for(std::uint32_t i=0;i<std::min(dword(data+f_signer_count),64U);++i){const auto record=load(data+f_signers)+std::uint64_t{i}*abi.signer_size;
                    std::snprintf(text,sizeof(text),"  signer %u: sftVerifyAsOf %#llx, csCertChain %u, dwError %#x, csCounterSigners %u, pChainContext %#llx\n",i,
                        static_cast<unsigned long long>(m.load(GuestAddress{record+s_time},64)),dword(record+s_cert_count),dword(record+s_error),dword(record+s_counter_count),
                        static_cast<unsigned long long>(load(record+s_chain)));lines.emplace_back(text);}
                GuestScratch scratch(*this,m,s);const auto output=resolve("kernel32.dll","OutputDebugStringA").value;
                for(const auto& line:lines){const auto buffer=scratch.allocate(line.size()+1);require(buffer,8);
                    m.write(GuestAddress{buffer},std::span(reinterpret_cast<const std::uint8_t*>(line.c_str()),line.size()+1));(void)co_await guest(output,{buffer});}
            }
        }catch(const Error& e){error=e.code;}
        catch(const certificate_detail::CertificateError& e){error=e.code;}
        catch(const MemoryFault&){error=87;}
        catch(const std::bad_alloc&){error=8;}
        catch(const std::invalid_argument&){error=0x80090008U;}
        catch(const std::runtime_error&){ERR_clear_error();error=0x800b0003U;}
        if(!hresult){last_error_=error;co_return finish(0);}
        if(name=="SoftpubAuthenticode" || name=="HTTPSFinalProv" || name=="GenericChainFinalProv" || name=="DriverFinalPolicy"){
            // 只有前置檢查失敗會到這裡：最終政策直接回傳錯誤。
            const auto code=as_hresult(error?error:0x80070057U);if(data)try{put(data+f_final_error,code);}catch(const MemoryFault&){}co_return finish(code);
        }
        if(!error)co_return finish(0);
        if(!data || name=="SoftpubCleanup" || name=="DriverCleanupPolicy" || name=="OfficeCleanupPolicy" || name=="SoftpubDumpStructure")co_return finish(as_hresult(error));
        try{
            step(name=="SoftpubLoadMessage"?32U:name=="SoftpubLoadSignature"?33U:name.ends_with("Initialize") || name.ends_with("InitializePolicy")?31U:34U,error);
        }catch(const MemoryFault&){}
        co_return finish(1);
    });
}
if(symbol=="FindCertsByIssuer" || symbol=="OpenPersonalTrustDBDialog"){
    const WindowsCall call(state,memory,service);
    const auto finish=[&](std::uint64_t value){call.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto load=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto dword=[&](std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));};
    const auto handle=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
    const auto host=[&](std::string_view dll,std::string_view api,std::initializer_list<std::uint64_t> args){return nested_service(state,memory,dll,api,args);};
    if(symbol=="OpenPersonalTrustDBDialog"){
        // (hwndParent)：開啟憑證管理視窗（CRYPTUI_CERT_MGR_STRUCT，CRYPTUI_CERT_MGR_PUBLISHER_TAB）。模態對話框的建立與訊息需要客體回呼，
        // 因此經 call_value 以真正的呼叫框架呼叫 CryptUIDlgCertMgr（同步 nested_service 無法完成）。
        return nested_continuation(state,memory,service.symbol,[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall nested_call(s,m,service);const unsigned unit_size=x86_?4:8;
            const auto done=[&](std::uint64_t value){nested_call.return_to(s,value);return std::optional<std::uint32_t>{};};
            GuestScratch scratch(*this,m,s);const unsigned size=x86_?20:40;const auto info=scratch.allocate(size);
            if(!info){last_error_=8;co_return done(0);}
            m.fill(GuestAddress{info},0,size);m.store(GuestAddress{info},32,size);m.store(GuestAddress{info+unit_size},static_cast<std::uint8_t>(unit_size*8),nested_call(0));
            m.store(GuestAddress{info+2*unit_size},32,4);
            const auto target=resolve("cryptui.dll","CryptUIDlgCertMgr").value;if(!target){last_error_=127;co_return done(0);}
            co_return done(co_await service_callback::call_value(target,{info})&UINT32_MAX);
        });
    }
    // FindCertsByIssuer(pCertChains, pcbCertChains, pcCertChains, pbEncodedIssuerName, cbEncodedIssuerName, pwszPurpose, dwKeySpec)：
    // 在目前使用者的 MY 存放區找有私密金鑰的憑證，依金鑰規格與用途（L"ClientAuth"／L"CodeSigning"）篩選並建立憑證鏈；有指定簽發者名稱時，
    // 鏈上任一憑證的簽發者相同才列入。輸出 CERT_CHAIN 陣列｛cCerts, certs, CRYPT_KEY_PROV_INFO keyLocatorInfo｝與其後的資料區；
    // 緩衝不足（或為 NULL）時回 HRESULT_FROM_WIN32(ERROR_MORE_DATA) 並填入需要的大小與鏈數，找不到時回 CRYPT_E_NOT_FOUND。
    const auto as_hresult=[](std::uint32_t error){return error && error<=0xffff?0x80070000U|error:error;};
    std::uint64_t store=0,chain=0,previous=0;
    const auto cleanup=[&]{
        if(chain)(void)host("crypt32.dll","CertFreeCertificateChain",{chain});if(previous)(void)host("crypt32.dll","CertFreeCertificateContext",{previous});
        if(store)(void)host("crypt32.dll","CertCloseStore",{store,0});};
    try{
        require(call(1) && call(2),0x80070057U);require(!call(4) || call(3),0x80070057U);require(call(4)<=65536,0x80070057U);
        const auto spec=static_cast<std::uint32_t>(call(6));
        std::vector<std::uint8_t> issuer(static_cast<std::size_t>(call(4)));if(!issuer.empty())memory.read(GuestAddress{call(3)},issuer);
        std::string purpose;
        if(call(5)){const auto text=read_utf16(memory,GuestAddress{call(5)},256);
            if(text==u"ClientAuth")purpose="1.3.6.1.5.5.7.3.2";else if(text==u"CodeSigning")purpose="1.3.6.1.5.5.7.3.3";else throw Error{0x80070057U};}
        GuestScratch scratch(*this,memory,state);
        const auto my=scratch.text(u"MY");const auto size_slot=scratch.allocate(8),chain_slot=scratch.allocate(unit);require(my && size_slot && chain_slot,8);
        const unsigned para_size=x86_?16:32;const auto para=scratch.allocate(para_size);require(para,8);memory.fill(GuestAddress{para},0,para_size);memory.store(GuestAddress{para},32,para_size);
        if(!purpose.empty()){const auto text=scratch.allocate(purpose.size()+1),array=scratch.allocate(unit);require(text && array,8);memory.fill(GuestAddress{text},0,purpose.size()+1);
            memory.write(GuestAddress{text},std::span(reinterpret_cast<const std::uint8_t*>(purpose.data()),purpose.size()));memory.store(GuestAddress{array},bits,text);
            memory.store(GuestAddress{para+2*unit},32,1);memory.store(GuestAddress{para+3*unit},bits,array);}
        // CERT_STORE_PROV_SYSTEM_W、CERT_SYSTEM_STORE_CURRENT_USER | CERT_STORE_READONLY_FLAG | CERT_STORE_OPEN_EXISTING_FLAG。
        store=handle(host("crypt32.dll","CertOpenStore",{10,0,0,0x10000U|0x8000U|0x4000U,my}));
        struct Found {std::vector<std::vector<std::uint8_t>> certificates;std::u16string container,provider;std::uint32_t type{},flags{},spec{};
            std::vector<std::tuple<std::uint32_t,std::vector<std::uint8_t>,std::uint32_t>> parameters;};
        std::vector<Found> found;
        while(store){
            previous=handle(host("crypt32.dll","CertEnumCertificatesInStore",{store,previous}));if(!previous)break;
            memory.store(GuestAddress{size_slot},32,0);
            if(!(host("crypt32.dll","CertGetCertificateContextProperty",{previous,2,0,size_slot})&UINT32_MAX))continue;
            const auto info_size=dword(size_slot);if(info_size<(x86_?28U:48U) || info_size>65536)continue;
            GuestScratch info_scratch(*this,memory,state);const auto info=info_scratch.allocate(info_size);require(info,8);
            if(!(host("crypt32.dll","CertGetCertificateContextProperty",{previous,2,info,size_slot})&UINT32_MAX))continue;
            Found entry;entry.type=dword(info+2*unit);entry.flags=dword(info+2*unit+4);entry.spec=dword(info+(x86_?24:40));
            if(spec && entry.spec!=spec)continue;
            if(const auto at=load(info))entry.container=read_utf16(memory,GuestAddress{at},1024);if(const auto at=load(info+unit))entry.provider=read_utf16(memory,GuestAddress{at},1024);
            const std::uint64_t parameter_count=std::min(dword(info+(x86_?16:24)),64U),parameters=load(info+(x86_?20:32));const unsigned stride=x86_?16:24;
            for(std::uint32_t i=0;i<parameter_count && parameters;++i){const auto at=parameters+i*stride;const auto bytes_at=load(at+unit);const auto count=dword(at+2*unit);
                std::vector<std::uint8_t> bytes(std::min(count,65536U));if(!bytes.empty() && bytes_at)memory.read(GuestAddress{bytes_at},bytes);entry.parameters.emplace_back(dword(at),std::move(bytes),dword(at+2*unit+4));}
            memory.store(GuestAddress{chain_slot},bits,0);
            if(!(host("crypt32.dll","CertGetCertificateChain",{0,previous,0,0,para,0,0,chain_slot})&UINT32_MAX))continue;
            chain=load(chain_slot);bool matched=issuer.empty(),usable=true;
            if(dword(chain+12)){const auto simple=load(load(chain+16));const std::uint64_t elements=std::min(dword(simple+12),64U),array=load(simple+16);
                if(!purpose.empty() && (dword(chain+4)&0x10U))usable=false;
                for(std::uint32_t j=0;usable && j<elements && array;++j){const auto context=load(load(array+j*unit)+unit);
                    const auto encoded_at=load(context+unit);const auto encoded_size=dword(context+2*unit);std::vector<std::uint8_t> der(std::min(encoded_size,1024U*1024U));
                    if(!der.empty())memory.read(GuestAddress{encoded_at},der);
                    if(!matched){const auto certificate_info=load(context+3*unit);const auto issuer_size=dword(certificate_info+6*unit);
                        if(issuer_size==issuer.size()){std::vector<std::uint8_t> name(issuer_size);memory.read(GuestAddress{load(certificate_info+7*unit)},name);matched=name==issuer;}}
                    entry.certificates.push_back(std::move(der));}
            }else usable=false;
            (void)host("crypt32.dll","CertFreeCertificateChain",{chain});chain=0;
            if(usable && matched && !entry.certificates.empty())found.push_back(std::move(entry));
            if(found.size()>=1024)break;
        }
        if(previous){(void)host("crypt32.dll","CertFreeCertificateContext",{previous});previous=0;}
        if(store){(void)host("crypt32.dll","CertCloseStore",{store,0});store=0;}
        if(found.empty())throw Error{0x80092004U};
        // 輸出：CERT_CHAIN 陣列在前，CERT_BLOB 陣列、憑證內容、金鑰位置字串與參數依序接在後面（指標為絕對位址）。
        const unsigned chain_size=x86_?36:64,key=x86_?8:16;
        certificate_detail::CertificatePacket packet(x86_);packet.reserve(found.size()*chain_size);
        for(std::size_t i=0;i<found.size();++i){const auto& entry=found[i];const auto base=i*chain_size;
            packet.put(base,entry.certificates.size());const auto blobs=packet.data(std::vector<std::uint8_t>(entry.certificates.size()*2*unit));packet.point(base+unit,blobs);
            for(std::size_t j=0;j<entry.certificates.size();++j)packet.blob(blobs+j*2*unit,entry.certificates[j]);
            const auto wide_text=[&](const std::u16string& value){auto bytes=utf16_bytes(value);bytes.push_back(0);bytes.push_back(0);return packet.data(bytes);};
            const auto info=base+key;
            if(!entry.container.empty())packet.point(info,wide_text(entry.container));if(!entry.provider.empty())packet.point(info+unit,wide_text(entry.provider));
            packet.put(info+2*unit,entry.type);packet.put(info+2*unit+4,entry.flags);packet.put(info+(x86_?16:24),entry.parameters.size());packet.put(info+(x86_?24:40),entry.spec);
            if(!entry.parameters.empty()){const unsigned stride=x86_?16:24;const auto array=packet.data(std::vector<std::uint8_t>(entry.parameters.size()*stride));packet.point(info+(x86_?20:32),array);
                for(std::size_t p=0;p<entry.parameters.size();++p){const auto& [id,bytes,flags]=entry.parameters[p];const auto at=array+p*stride;
                    packet.put(at,id);if(!bytes.empty())packet.point(at+unit,packet.data(bytes));packet.put(at+2*unit,bytes.size());packet.put(at+2*unit+4,flags);}}
        }
        require(packet.bytes.size()<=UINT32_MAX,8);
        const auto capacity=dword(call(1));memory.check(GuestAddress{call(1)},4,Access::Write);memory.check(GuestAddress{call(2)},4,Access::Write);
        memory.store(GuestAddress{call(1)},32,packet.bytes.size());memory.store(GuestAddress{call(2)},32,found.size());
        if(!call(0) || capacity<packet.bytes.size())return finish(0x800700eaU);
        packet.relocate(call(0));memory.write(GuestAddress{call(0)},packet.bytes);return finish(0);
    }catch(const Error& e){cleanup();return finish(as_hresult(e.code));}
    catch(const certificate_detail::CertificateError& e){cleanup();return finish(as_hresult(e.code));}
    catch(const MemoryFault&){cleanup();return finish(0x80070057U);}
    catch(const std::bad_alloc&){cleanup();return finish(0x8007000eU);}
}
