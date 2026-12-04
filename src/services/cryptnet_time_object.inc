if(symbol=="CryptGetTimeValidObject" || symbol=="CryptFlushTimeValidObject"){
    const bool flush=symbol=="CryptFlushTimeValidObject";
    const auto kind=arg(0);
    if(!kind || kind>5 || (!flush && kind==2))throw CertificateError{tvo_not_found};
    if(!arg(1) || (flush && arg(4)))throw CertificateError{87};
    const auto flags=u32(flush?3:4);
    constexpr auto supported=tvo_cache_only|tvo_wire_only|tvo_no_cache|tvo_no_signature|tvo_no_time|tvo_freshness|
        tvo_cumulative|tvo_ocsp_only;
    if((flush && flags) || (!flush && (flags&~supported)))throw CertificateError{50};
    if((flags&tvo_cache_only) && (flags&tvo_wire_only))throw CertificateError{87};
    const bool ctl=kind==1,ocsp=(flags&tvo_ocsp_only)!=0;
    if(ocsp && kind!=3)throw CertificateError{tvo_wrong_issuer};
    if(!flush && arg(6))memory.store(GuestAddress{arg(6)},bits,0);

    Certificate issuer(nullptr,X509_free);
    std::string issuer_key;
    if(arg(2)){
        const auto found=certs.contexts.find(arg(2));
        if(found==certs.contexts.end())throw CertificateError{87};
        issuer=decode_certificate(found->second.der);
        issuer_key=tvo_fingerprint(found->second.der);
    }else if(!flush && (!(flags&tvo_no_signature) || ocsp))throw CertificateError{87};

    std::string origin,alternate_origin,base_fingerprint;
    std::optional<CtlDescription> list;
    Certificate subject(nullptr,X509_free);
    RevocationList base(nullptr,X509_CRL_free);
    std::uint64_t locator=arg(1);
    if(ctl){
        auto current=certs.messages.end();
        try{current=ctl_message(locator);}catch(const CertificateError&){}catch(const MemoryFault&){}
        if(current==certs.messages.end()){
            locator=memory.load(GuestAddress{arg(1)},bits);
            current=ctl_message(locator);
        }
        const auto message=decode_ctl_message(current->second.trust_list->encoded);
        list=describe_ctl(message_content(message.get()));
        origin=tvo_ctl_origin(*list,message.get(),!!issuer);
        if(flush && !issuer)alternate_origin=tvo_ctl_origin(*list,message.get(),true);
    }else if(kind==2){
        const auto found=certs.crl_contexts.find(locator);
        if(found==certs.crl_contexts.end())throw CertificateError{87};
        base_fingerprint=tvo_fingerprint(found->second.der);
    }else{
        const auto context_at=kind==5?memory.load(GuestAddress{locator},bits):locator;
        auto current=certs.contexts.find(context_at);
        if(current==certs.contexts.end() && kind!=5){
            locator=memory.load(GuestAddress{context_at},bits);
            current=certs.contexts.find(locator);
        }
        if(current==certs.contexts.end())throw CertificateError{87};
        subject=decode_certificate(current->second.der);
        origin=tvo_fingerprint(current->second.der);
        if(kind==5){
            const auto crl=certs.crl_contexts.find(memory.load(GuestAddress{locator+unit},bits));
            if(crl==certs.crl_contexts.end())throw CertificateError{87};
            base=decode_crl(crl->second.der);
            if(crl_is_delta(base.get()) || !same_certificate_name(X509_CRL_get_issuer(base.get()),X509_get_issuer_name(subject.get())))
                throw CertificateError{tvo_wrong_issuer};
            base_fingerprint=tvo_fingerprint(crl->second.der);
            origin+=":"+base_fingerprint;
        }
    }
    const auto suffix=":"+origin+":"+issuer_key;
    const auto cache_key=std::string(tvo_prefix)+std::to_string(kind)+(ocsp?":ocsp":":ctx")+suffix;

    GuestScratch scratch(*this,memory,state);
    if(flush){
        if(!runtime_.network.external_io)throw CertificateError{50};
        std::vector<std::u16string> keys;
        // 某份 CRL 可能供多張憑證使用。由實際保存的內容身分定位，保留其他發行者的項目。
        if(kind==2 || !issuer){
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error)throw CertificateError{transaction.error};
            if(const auto index=runtime_.registry.keys.find(url_cache::index);index!=runtime_.registry.keys.end()){
                const auto prefix=utf8_to_utf16(tvo_prefix);
                const auto type_prefix=utf8_to_utf16(std::string(tvo_prefix)+std::to_string(kind)+":");
                const auto origin_suffix=utf8_to_utf16(":"+origin+":");
                const auto alternative=alternate_origin.empty()?std::u16string{}:utf8_to_utf16(":"+alternate_origin+":");
                const auto issuer_suffix=utf8_to_utf16(":"+issuer_key);
                const auto encoded_prefix=url_cache::key(prefix);
                const auto crl_header=std::string(tvo_object_header)+": "+base_fingerprint+"\r\n";
                const auto base_header=std::string(tvo_base_header)+": "+base_fingerprint+"\r\n";
                for(auto it=index->second.lower_bound(encoded_prefix);it!=index->second.end() && it->first.starts_with(encoded_prefix);++it){
                    if(it->second.type!=3)continue;
                    url_cache::Entry entry;
                    try{entry=url_cache::decode(it->second.bytes);}
                    catch(const std::invalid_argument&){continue;}
                    if(!entry.url.starts_with(prefix) || url_cache::key(entry.url)!=it->first)continue;
                    if(kind==2){
                        if(issuer && !entry.url.ends_with(issuer_suffix))continue;
                        const std::string_view header(reinterpret_cast<const char*>(entry.headers.data()),entry.headers.size());
                        if(header.find(crl_header)==header.npos && header.find(base_header)==header.npos)continue;
                    }else{
                        if(!entry.url.starts_with(type_prefix))continue;
                        if(entry.url.find(origin_suffix,type_prefix.size())==entry.url.npos &&
                           (alternative.empty() || entry.url.find(alternative,type_prefix.size())==entry.url.npos))continue;
                    }
                    keys.push_back(std::move(entry.url));
                }
            }
        }else{
            keys.push_back(utf8_to_utf16(cache_key));
            if(kind==3)keys.push_back(utf8_to_utf16(std::string(tvo_prefix)+"3:ocsp"+suffix));
        }
        for(const auto& key:keys){
            GuestScratch key_scratch(*this,memory,state);
            const auto text=key_scratch.text(key);
            if(!text)throw CertificateError{8};
            if(!nested_service(state,memory,"wininet.dll","DeleteUrlCacheEntryW",{text}) && last_error_!=2 && last_error_!=3)
                throw CertificateError{last_error_};
        }
        arg.return_to(state,1);
        return std::nullopt;
    }

    std::uint64_t resync=0,output_sync=0,output_age=0;
    CrlNumber minimum(nullptr,BN_free);
    if(const auto extra=arg(8)){
        const auto size=memory.load(GuestAddress{extra},32);
        if(size<8)throw CertificateError{87};
        const auto member=[&](unsigned index){
            const auto offset=8+index*unit;
            return size>=offset+unit?memory.load(GuestAddress{extra+offset},bits):0;
        };
        const auto indicator=static_cast<std::int32_t>(memory.load(GuestAddress{extra+4},32));
        const auto encoded_indicator=member(4);
        if(indicator<0 || (encoded_indicator && indicator!=INT32_MAX))throw CertificateError{87};
        if(!ctl && !ocsp && indicator){
            if(encoded_indicator){
                const auto bytes=blob(encoded_indicator);
                if(bytes.empty())throw CertificateError{87};
                minimum.reset(BN_lebin2bn(bytes.data(),static_cast<int>(bytes.size()),nullptr));
            }else {
                minimum.reset(BN_new());
                if(minimum && !BN_set_word(minimum.get(),static_cast<BN_ULONG>(indicator)))throw CertificateError{8};
            }
            if(!minimum)throw CertificateError{8};
        }
        if(ocsp && member(3))throw CertificateError{50};
        if(const auto resync_at=member(0))resync=memory.load(GuestAddress{resync_at},64);
        output_sync=member(1);output_age=member(2);
        if(output_sync)memory.check(GuestAddress{output_sync},8,Access::Write);
        if(output_age)memory.check(GuestAddress{output_age},8,Access::Write);
    }
    const auto now=runtime_.system_filetime();
    const auto valid_at=arg(3)?memory.load(GuestAddress{arg(3)},64):now;
    std::unique_ptr<OCSP_CERTID,decltype(&OCSP_CERTID_free)> ocsp_id(
        ocsp?OCSP_cert_to_id(EVP_sha1(),subject.get(),issuer.get()):nullptr,OCSP_CERTID_free);
    if(ocsp && !ocsp_id)throw CertificateError{8};
    const auto check=[&](const std::vector<std::uint8_t>& bytes){
        if(ocsp)return tvo_check_ocsp(bytes,ocsp_id.get(),issuer.get(),valid_at,flags);
        if(!ctl){
            const auto crl=decode_crl(bytes);
            return tvo_check_crl(crl.get(),base.get(),subject.get(),issuer.get(),minimum.get(),valid_at,flags,kind>=4);
        }
        const auto message=decode_ctl_message(bytes);
        const auto content=message_content(message.get());
        const auto description=describe_ctl(content);
        if(description.identifier!=list->identifier || description.usages!=list->usages)return tvo_wrong_issuer;
        if(!(flags&tvo_no_signature) &&
           !verified_ctl_signer(message.get(),content,{},false,issuer.get()).certificate)return tvo_bad_signature;
        if(const auto error=tvo_check_time(description.this_update,description.next_update,valid_at,flags))return error;
        (void)certificate_ctl_packet(x86_,0,{},content);
        return 0U;
    };
    const auto check_response=[&](const std::vector<std::uint8_t>& bytes){
        try{return check(bytes);}
        catch(const CertificateError& error){
            if(error.code==8)throw;
            return error.code;
        }
    };

    HttpHandle cache;
    cache.inet=true;cache.input.url=cache_key;cache.input.method="GET";
    cache.cache_flags=0x01000000U;
    std::uint64_t synced=0,max_age=0;
    std::uint32_t failure=tvo_offline;
    std::vector<std::uint8_t> selected;
    const bool cache_allowed=runtime_.network.external_io && !arg(7);
    if(!(flags&tvo_wire_only) && cache_allowed){
        if(auto response=read_http_cache(cache)){
            const auto cached=url_cache::get(runtime_.registry,utf8_to_utf16(cache_key));
            if(cached && cached->synced>=resync && (!cached->expires || now<=cached->expires || (flags&tvo_cache_only))){
                auto content=response->take();
                failure=check_response(content.body);
                if(!failure){
                    selected=std::move(content.body);
                    synced=cached->synced;max_age=cached->expires;
                }
            }
        }
    }
    if(selected.empty() && flags&tvo_cache_only)throw CertificateError{failure?failure:tvo_offline};

    if(selected.empty()){
        constexpr std::array<std::uint64_t,6> url_oid{0,4,0,2,6,7};
        const auto locator_type=ocsp?9U:url_oid[kind];
        const auto size_at=scratch.allocate(4);
        if(!size_at)throw CertificateError{8};
        if(!nested_service(state,memory,"cryptnet.dll","CryptGetObjectUrl",{locator_type,locator,0,0,size_at,0,0,0}))
            throw CertificateError{ocsp?tvo_wrong_issuer:0x80070057U};
        const auto bytes=memory.load(GuestAddress{size_at},32);
        const auto locations=scratch.allocate(static_cast<std::size_t>(bytes));
        if(!locations)throw CertificateError{8};
        if(!nested_service(state,memory,"cryptnet.dll","CryptGetObjectUrl",{locator_type,locator,0,locations,size_at,0,0,0}))
            throw CertificateError{last_error_};
        const auto count=memory.load(GuestAddress{locations},32);
        const auto pointers=memory.load(GuestAddress{locations+unit},bits);
        if(!count)throw CertificateError{ocsp?tvo_wrong_issuer:0x80070057U};
        const auto started=std::chrono::steady_clock::now();
        const auto timeout=u32(5)?u32(5):15000U;
        const auto elapsed_limit=std::chrono::milliseconds(timeout);
        const auto ocsp_request=ocsp?tvo_ocsp_request(ocsp_id.get()):std::vector<std::uint8_t>{};
        for(std::uint64_t i=0;i<count;++i){
            if((flags&tvo_cumulative) && std::chrono::steady_clock::now()>=started+elapsed_limit)break;
            const auto pointer=memory.load(GuestAddress{pointers+i*unit},bits);
            const auto url=lower_url_scheme(utf16_to_utf8(read_utf16(memory,GuestAddress{pointer},4096)));
            HttpInput input;
            input.url=url;input.method="GET";input.max_redirects=2;
            const bool is_file=url.starts_with("file:");
            const auto use_post=[&]{
                input.url=url;input.method="POST";input.body=ocsp_request;
                input.headers.emplace_back("Content-Type","application/ocsp-request");
            };
            if(ocsp && !is_file){
                if(!url.starts_with("http://") && !url.starts_with("https://")){failure=tvo_wrong_issuer;continue;}
                const auto get_url=tvo_ocsp_get_url(url,ocsp_request);
                if(get_url.size()<=255)input.url=get_url;
                else use_post();
            }
            const auto deadline=((flags&tvo_cumulative)?started:std::chrono::steady_clock::now())+elapsed_limit;
            const bool directory=url.starts_with("ldap://");
            const auto transfer=[&]{
                const auto remaining=std::max<std::int64_t>(1,std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count());
                if(directory){
                    HttpResult response;
                    LdapCertificateRequest query;
                    query.url=url;query.byte_limit=output_limit;
                    query.timeout=static_cast<std::uint32_t>(std::min<std::int64_t>(remaining,UINT32_MAX));
                    ldap_credentials(query,arg(7));
                    try{
                        for(const auto& value:query_ldap(query)){
                            try{
                                for(auto& object:ldap_certificate_objects(value)){
                                    failure=check_response(object);
                                    if(!failure){response.body=std::move(object);response.status=200;return response;}
                                }
                            }catch(const CertificateError& error){if(error.code==8)throw;failure=error.code;}
                        }
                    }catch(const CertificateError& error){if(error.code==8)throw;response.error=error.code==1460?12002:error.code;}
                    return response;
                }
                input.timeouts.fill(static_cast<std::int32_t>(std::min<std::int64_t>(remaining,INT32_MAX)));
                return cryptnet_url_transfer(filesystem_,input,output_limit,runtime_.network.external_io,deadline);
            };
            auto response=transfer();
            if(ocsp && !is_file && input.method=="GET" && (response.status==405 || response.status==414 || response.status==501) &&
               std::chrono::steady_clock::now()<deadline){
                use_post();
                response=transfer();
            }
            if(response.error || response.status!=200){
                if(failure==0 || failure==tvo_offline)failure=response.error==12002?12002:tvo_offline;
                continue;
            }
            failure=directory?0:check_response(response.body);
            if(failure && !ocsp){
                try{
                    auto decoded=cryptnet_encoded_objects(response.body);
                    if(decoded.size()==1 && decoded.front()!=response.body){
                        failure=check_response(decoded.front());
                        if(!failure)response.body=std::move(decoded.front());
                    }
                }catch(const CertificateError& error){if(error.code==8)throw;}
            }
            if(failure)continue;
            synced=runtime_.system_filetime();
            selected=std::move(response.body);
            if(cache_allowed && !(flags&tvo_no_cache)){
                response.status_line="HTTP/1.1 200 OK";
                response.effective_url.clear();
                response.body=selected;
                std::erase_if(response.headers,[](const auto& header){
                    const auto name=lower_url_scheme(header.first+":");
                    return name=="x-cryptnet-crl:" || name=="x-cryptnet-base:";
                });
                if(!ctl && !ocsp)response.headers.emplace_back(tvo_object_header,tvo_fingerprint(selected));
                if(!base_fingerprint.empty())response.headers.emplace_back(tvo_base_header,base_fingerprint);
                cache.cache_flags=0;cache.response=std::move(response);
                cache_http_response(cache);
                if(const auto entry=url_cache::get(runtime_.registry,utf8_to_utf16(cache_key))){
                    synced=entry->synced;max_age=entry->expires;
                }
            }
            break;
        }
    }
    if(selected.empty())throw CertificateError{failure?failure:tvo_not_found};
    if(arg(6)){
        if(ocsp){
            const std::array blobs{std::move(selected)};
            result=cryptnet_blob_output(blobs);
        }else if(ctl){
            const auto message=decode_ctl_message(selected);
            result=create_ctl(selected,message_content(message.get()));
        }else result=create_certificate(memory,selected,0,0,0,0,true);
        memory.store(GuestAddress{arg(6)},bits,result);
    }
    if(output_sync)memory.store(GuestAddress{output_sync},64,synced);
    if(output_age)memory.store(GuestAddress{output_age},64,max_age);
    arg.return_to(state,1);
    return std::nullopt;
}
