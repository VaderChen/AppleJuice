        const auto& provider_abi=x86_?trust_x86:trust_x64;
        const auto provider_count=[&](std::uint64_t header,unsigned offset){
            require(header && load(header,0)>=((offset+4+unit-1)&~(unit-1))+unit);
            return static_cast<std::uint32_t>(load(header,offset));
        };
        const auto provider_item=[&](std::uint64_t header,unsigned offset,unsigned stride,std::uint32_t index){
            require(index<provider_count(header,offset));
            const auto items=load(header,(offset+4+unit-1)&~(unit-1),bits);
            require(items && index<=(UINT64_MAX-items)/stride);
            const auto item=items+std::uint64_t{index}*stride;
            memory.check(GuestAddress{item},stride,Access::Read);
            return item;
        };
        if(symbol=="WTHelperGetProvSignerFromChain"){
            const auto signer=provider_item(arg(0),provider_abi.signers,provider_abi.signer_size,static_cast<std::uint32_t>(arg(1)));
            return arg(2)?provider_item(signer,provider_abi.counters,provider_abi.signer_size,static_cast<std::uint32_t>(arg(3))):signer;
        }
        if(symbol=="WTHelperGetProvCertFromChain"){
            return provider_item(arg(0),12,provider_abi.certificate_size,static_cast<std::uint32_t>(arg(1)));
        }
        if(symbol=="WTHelperGetProvPrivateDataFromChain"){
            require(arg(1));
            WindowsGuid id{};memory.read(GuestAddress{arg(1)},id);
            const auto count=provider_count(arg(0),provider_abi.private_data);
            for(std::uint32_t i=0;i<count;++i){
                const auto record=provider_item(arg(0),provider_abi.private_data,provider_abi.private_size,i);
                WindowsGuid candidate{};memory.read(GuestAddress{record+4},candidate);
                if(candidate==id)return record;
            }
            return 0;
        }
        if(initialize_provider){
            // 啟始階段沿用 WinVerifyTrust 參數驗證寫入的步驟狀態。
            const unsigned count_offset=x86_?40:72,steps_offset=x86_?44:80;
            const auto data=arg(0);
            if(!data || load(data,0)<steps_offset+unit || load(data,count_offset)<=30)return 1;
            const auto steps=load(data,steps_offset,bits);
            return !steps || load(steps,30*4)?1:0;
        }
        if(symbol=="WTHelperCertCheckValidSignature"){
            const auto data=arg(0);
            const auto count=provider_count(data,provider_abi.signers);
            // 已由引擎驗證過的 Authenticode 使用同一次檔案雜湊與 PKCS#7 驗證結果。
            // 憑證鏈或發行者政策拒絕不會覆寫密碼學驗證的結果。
            for(auto entry=runtime_.trust_states.lower_bound(verification(0));entry!=runtime_.trust_states.end();++entry){
                if(entry->first.kind!=WinTrustContextKey::Kind::Verification)break;
                const auto& held=std::get<WinTrustVerification>(entry->second);
                if(held.provider==data)return held.signature_status;
            }
            if(!count)return 0x800b0100U;
            const auto message=load(data,x86_?60:112,bits);
            if(!message)return 0x80091004U;
            GuestScratch scratch(*this,memory,state);
            const auto parameters=scratch.allocate(3*unit+8);require(parameters,8);
            put(parameters,0,3*unit+8);put(parameters,2*unit+4,2);
            for(std::uint32_t i=0;i<count;++i){
                const auto signer=provider_item(data,provider_abi.signers,provider_abi.signer_size,i);
                if(!provider_count(signer,12))return 0x800b010aU;
                const auto certificate=provider_item(signer,12,provider_abi.certificate_size,0);
                put(parameters,2*unit,i);put(parameters,2*unit+8,load(certificate,unit,bits),bits);
                if(!nested_service(state,memory,"crypt32.dll","CryptMsgControl",{message,0,19,parameters}))
                    return last_error_?as_hresult(last_error_):0x80096010U;
                const auto counters=provider_count(signer,provider_abi.counters);
                if(counters>4096)return 0x80096003U;
                if(counters){
                    std::vector<std::uint64_t> certificates;
                    certificates.reserve(counters);
                    for(std::uint32_t n=0;n<counters;++n){
                        const auto counter=provider_item(signer,provider_abi.counters,provider_abi.signer_size,n);
                        if(!provider_count(counter,12))return 0x80096003U;
                        const auto first=provider_item(counter,12,provider_abi.certificate_size,0);
                        certificates.push_back(load(first,unit,bits));
                    }
                    if(!verify_message_countersigners(message,i,certificates))return 0x80096003U;
                }
            }
            return 0;
        }
        if(symbol=="WTHelperCertIsSelfSigned"){
            const auto info=arg(1);
            require(info && (arg(0)&0xffffU)==1);
            const auto issuer=info+6*unit,subject=info+8*unit+16;
            require(load(issuer,0) && load(subject,0));
            if(!nested_service(state,memory,"crypt32.dll","CertCompareCertificateName",{arg(0),issuer,subject}))return 0;
            const auto header=x86_?20U:40U;
            const auto& contexts=runtime_.certificates.contexts;
            const auto from_context=info>=header?contexts.find(info-header):contexts.end();
            if(from_context!=contexts.end())return certificate_self_signed(from_context->second.der);
            // 單獨的 CERT_INFO 只有已解碼欄位。使用第 2 版 Authority Key Identifier 排除同名簽發者。
            GuestScratch scratch(*this,memory,state);
            const auto extensions=load(info,x86_?108:200,bits);
            const auto count=load(info,x86_?104:192);
            const auto extension=[&](std::string_view oid){
                const auto at=scratch.allocate(oid.size()+1);require(at,8);
                memory.write(GuestAddress{at},std::span(reinterpret_cast<const std::uint8_t*>(oid.data()),oid.size()));
                return nested_service(state,memory,"crypt32.dll","CertFindExtension",{at,count,extensions});
            };
            const auto blob=[&](std::uint64_t record){
                const auto size=load(record,0),data=load(record,unit,bits);require(size<=1048576 && (!size || data));
                std::vector<std::uint8_t> bytes(size);
                if(size)memory.read(GuestAddress{data},bytes);
                return bytes;
            };
            if(const auto authority=extension("2.5.29.35")){
                const auto der=blob(authority+2*unit);
                const auto* cursor=der.data();
                std::unique_ptr<AUTHORITY_KEYID,decltype(&AUTHORITY_KEYID_free)> id(
                    d2i_AUTHORITY_KEYID(nullptr,&cursor,static_cast<long>(der.size())),AUTHORITY_KEYID_free);
                require(id && cursor==der.data()+der.size(),13);
                if(id->serial){
                    auto serial=blob(info+unit);while(serial.size()>1 && serial.back()==0)serial.pop_back();
                    const auto* expected=ASN1_STRING_get0_data(id->serial);
                    const auto size=static_cast<std::size_t>(ASN1_STRING_length(id->serial));
                    if(serial.size()!=size || !std::equal(serial.rbegin(),serial.rend(),expected))return 0;
                }
                if(id->issuer){
                    const auto name=blob(issuer);const auto* name_cursor=name.data();
                    std::unique_ptr<X509_NAME,decltype(&X509_NAME_free)> issuer_name(
                        d2i_X509_NAME(nullptr,&name_cursor,static_cast<long>(name.size())),X509_NAME_free);
                    require(issuer_name && name_cursor==name.data()+name.size(),13);
                    bool same_issuer=false;
                    for(int i=0;i<sk_GENERAL_NAME_num(id->issuer);++i){
                        const auto* entry=sk_GENERAL_NAME_value(id->issuer,i);
                        if(entry->type==GEN_DIRNAME && X509_NAME_cmp(issuer_name.get(),entry->d.directoryName)==0)same_issuer=true;
                    }
                    if(!same_issuer)return 0;
                }
                if(id->keyid)if(const auto subject_key=extension("2.5.29.14")){
                    const auto key=blob(subject_key+2*unit);std::span<const std::uint8_t> fields(key);
                    const auto parsed=catalog_codec::read(fields);
                    require(parsed && parsed->tag==4 && fields.empty(),13);
                    const auto* expected=ASN1_STRING_get0_data(id->keyid);
                    const auto size=static_cast<std::size_t>(ASN1_STRING_length(id->keyid));
                    if(parsed->value.size()!=size || !std::equal(parsed->value.begin(),parsed->value.end(),expected))return 0;
                }
            }
            return 1;
        }
        if(symbol=="WTHelperCertFindIssuerCertificate"){
            const auto child=arg(0),stores=arg(2),time=arg(3),confidence=arg(5),error=arg(6);
            const auto count=static_cast<std::uint32_t>(arg(1)),encoding=static_cast<std::uint32_t>(arg(4));
            require(error);
            memory.check(GuestAddress{error},4,Access::Write);
            if(confidence){memory.check(GuestAddress{confidence},4,Access::Write);put(confidence,0,0);}
            const auto fail=[&](std::uint32_t code){put(error,0,code);last_error_=code;return std::uint64_t{0};};
            if(!child || (count && !stores) || !time || (encoding&0xffffU)!=1)return fail(87);
            memory.check(GuestAddress{stores},std::uint64_t{count}*unit,Access::Read);
            const auto& contexts=runtime_.certificates.contexts;
            if(!contexts.contains(child))return fail(87);
            const auto child_info=load(child,3*unit,bits);
            require(child_info);
            const auto child_start=load(child_info,8*unit,64),child_end=load(child_info,8*unit+8,64);
            const auto verify_time=load(time,0,64);
            if(verify_time<child_start || verify_time>child_end)return fail(0x800b0101U);
            const auto crypto=[&](std::string_view api,std::initializer_list<std::uint64_t> args){
                return nested_service(state,memory,"crypt32.dll",api,args);
            };
            GuestScratch scratch(*this,memory,state);
            constexpr std::string_view authority="2.5.29.35";
            const auto authority_oid=scratch.allocate(authority.size()+1);require(authority_oid,8);
            memory.write(GuestAddress{authority_oid},std::span(reinterpret_cast<const std::uint8_t*>(authority.data()),authority.size()));
            const bool authority_checked=crypto("CertFindExtension",{authority_oid,load(child_info,x86_?104:192),load(child_info,x86_?108:200,bits)})!=0;
            std::uint32_t result_error=0x80092004U;
            for(std::uint32_t i=0;i<count;++i){
                const auto store=memory.load(GuestAddress{stores+std::uint64_t{i}*unit},static_cast<std::uint8_t>(bits));
                std::uint64_t issuer=0;
                while((issuer=crypto("CertFindCertificateInStore",{store,encoding,0,12U<<16,child,issuer}))){
                    // CertFindCertificateInStore 會釋放上一個候選；接受者持有成功結果的參照。
                    try{
                        const auto info=load(issuer,3*unit,bits);
                        const auto begin=load(info,8*unit,64),end=load(info,8*unit+8,64);
                        if(begin>child_start || end<child_end){result_error=0x800b0102U;continue;}
                        if(!crypto("CryptVerifyCertificateSignatureEx",{0,encoding,2,child,2,issuer,0,0})){
                            result_error=0x80096004U;continue;
                        }
                        if(confidence)put(confidence,0,authority_checked?0x11111000U:0x11100000U);
                        put(error,0,0);last_error_=0;
                        return issuer;
                    }catch(...){(void)free_certificate(state,memory,issuer);throw;}
                }
            }
            return fail(result_error);
        }
