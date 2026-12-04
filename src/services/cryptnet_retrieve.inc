if(symbol=="CryptRetrieveObjectByUrlA" || symbol=="CryptRetrieveObjectByUrlW"){
    constexpr std::uint32_t multiple=1,cache_only=2,wire_only=4,no_cache=8,verify=0x20,
        accumulative_timeout=0x800,no_auth=0x20000,aia=0x80000,post=0x100000,
        cache_proxy=0x200000,conditional=0x400000,enable_file=0x08000000;
    constexpr auto directory_flags=ldap_base_only|ldap_with_attributes|ldap_sign|ldap_ipv4;
    constexpr auto accepted=multiple|cache_only|wire_only|no_cache|verify|accumulative_timeout|no_auth|aia|post|cache_proxy|conditional|enable_file|directory_flags;
    if(!arg(0) || !arg(4) || arg(5))throw CertificateError{87};
    memory.store(GuestAddress{arg(4)},bits,0);
    const auto flags=u32(2);
    if((flags&cache_only) && (flags&wire_only))throw CertificateError{87};
    if(flags&~accepted)throw CertificateError{50};
    const auto kind=arg(1);
    if(kind>6)throw CertificateError{2};
    const auto url=lower_url_scheme(utf16_to_utf8(symbol.ends_with('W')?read_utf16(memory,GuestAddress{arg(0)},32768):
                                                                          ansi_to_utf16(read_ansi(memory,arg(0),32768))));
    const bool file=url.starts_with("file:");
    const bool secure=url.starts_with("https://");
    const bool directory=url.starts_with("ldap://");
    if(url.empty())throw CertificateError{87};
    if(!file && !secure && !directory && !url.starts_with("http://"))throw CertificateError{12006};
    if((file && flags&post) || (secure && (flags&aia)))throw CertificateError{87};
    if((!directory && (flags&directory_flags)) || (directory && (flags&(post|conditional|cache_proxy))) ||
       ((flags&ldap_with_attributes) && kind))throw CertificateError{87};
    if(!file && !runtime_.network.external_io)throw CertificateError{50};

    std::uint64_t sync_out=0,resync=0,http_status=0,proxy_out=0;
    std::size_t limit=output_limit;
    if(const auto aux=arg(8)){
        const auto size=memory.load(GuestAddress{aux},32);
        if(size && size<4)throw CertificateError{87};
        if(size>=2*unit)sync_out=memory.load(GuestAddress{aux+unit},bits);
        if(size>=2*unit+4){
            const auto maximum=memory.load(GuestAddress{aux+2*unit},32);
            if(maximum)limit=static_cast<std::size_t>(std::min<std::uint64_t>(limit,maximum));
        }
        if(size>=8*unit){
            const auto sync_at=memory.load(GuestAddress{aux+7*unit},bits);
            if(sync_at)resync=memory.load(GuestAddress{sync_at},64);
        }
        if(size>=8*unit+4)proxy_out=aux+8*unit;
        if(size>=8*unit+8)http_status=aux+8*unit+4;
        if(sync_out)memory.check(GuestAddress{sync_out},8,Access::Write);
        if(size>=6*unit){
            const auto response=memory.load(GuestAddress{aux+5*unit},bits);
            if(response)memory.store(GuestAddress{response},bits,0);
        }
    }

    HttpHandle request;
    request.inet=!file && !directory;
    request.input.url=url;
    request.input.method="GET";
    request.input.max_redirects=5;
    if(flags&post)cryptnet_post_request(request.input);
    if(!file && (flags&cache_proxy)){
        RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
        if(transaction.error)throw CertificateError{transaction.error};
        try{
            const auto proxy=http_proxy::read(runtime_.registry,x86_);
            request.input.proxy=proxy.proxy;
            request.input.bypass=proxy.bypass;
        }catch(const http_proxy::Error& error){throw CertificateError{error.code};}
    }
    std::uint64_t synced=runtime_.system_filetime();
    bool from_wire=false;
    constexpr auto inet_offline=0x01000000U;
    const auto request_key=utf8_to_utf16(request.input.url);
    if(request.inet && !(flags&wire_only) && request.input.method=="GET"){
        request.cache_flags=flags&cache_only?inet_offline:0;
        if(auto cached=read_http_cache(request)){
            const auto entry=url_cache::get(runtime_.registry,request_key,true);
            if(entry && entry->synced>=resync && !(flags&conditional)){
                request.response=cached->take();
                request.cache_hit=true;synced=entry->synced;
            }else if(flags&cache_only)throw CertificateError{1901};
        }
        if(!request.cache_hit && flags&cache_only)throw CertificateError{2};
        if(!request.cache_hit && flags&conditional){
            request.cache_flags=inet_offline;
            if(auto cached=read_http_cache(request)){
                const auto previous=cached->take();
                for(const auto& [name,value]:previous.headers){
                    std::string lower=name;
                    for(auto& c:lower)if(c>='A' && c<='Z')c=static_cast<char>(c-'A'+'a');
                    if(lower=="etag")request.input.headers.emplace_back("If-None-Match",value);
                    if(lower=="last-modified")request.input.headers.emplace_back("If-Modified-Since",value);
                }
            }
        }
    }else if(request.inet && flags&cache_only)throw CertificateError{2};

    HttpHandle directory_cache;
    std::vector<LdapCertificateValue> directory_values;
    bool directory_wire=false;
    if(directory){
        LdapCertificateRequest query;
        query.url=url;query.timeout=u32(3);query.byte_limit=limit;
        query.base_only=(flags&ldap_base_only)!=0;query.ipv4_only=(flags&ldap_ipv4)!=0;query.sign=(flags&ldap_sign)!=0;
        ldap_credentials(query,arg(6));
        // 已驗證的匿名 LDAP 資料保存在獨立的快取命名空間，不重用 HTTP 回應或已驗證身分的 LDAP 結果。
        if(!query.credentials){
            directory_cache.inet=true;
            directory_cache.input.method="GET";
            const auto identity=tvo_fingerprint({reinterpret_cast<const std::uint8_t*>(url.data()),url.size()});
            directory_cache.input.url="cryptnet:ldap:"+identity;
            directory_cache.cache_flags=flags&cache_only?inet_offline:0;
            if(!(flags&wire_only)){
                query.parse_only=true;
                (void)query_ldap(query);
                query.parse_only=false;
                if(auto cached=read_http_cache(directory_cache)){
                    const auto entry=url_cache::get(runtime_.registry,utf8_to_utf16(directory_cache.input.url),true);
                    if(entry && entry->synced>=resync){
                        directory_values=unpack_ldap_certificate_values(cached->take().body);
                        if(!directory_values.empty()){synced=entry->synced;directory_cache.cache_hit=true;}
                    }
                }
            }
        }
        if(!directory_cache.cache_hit){
            if(flags&cache_only)throw CertificateError{2};
            directory_values=query_ldap(query);
            directory_wire=true;
            synced=runtime_.system_filetime();
        }
        if(directory_values.empty())throw CertificateError{tvo_not_found};
        std::size_t total=0;
        for(const auto& value:directory_values){
            if(value.bytes.size()>limit-total)throw CertificateError{223};
            total+=value.bytes.size();
        }
        request.response.status=200;
    }else if(!request.cache_hit){
        const auto timeout=u32(3);
        const auto deadline=timeout?std::chrono::steady_clock::now()+std::chrono::milliseconds(timeout):
                                    std::chrono::steady_clock::time_point::max();
        request.input.timeouts.fill(timeout?static_cast<std::int32_t>(std::min(timeout,static_cast<std::uint32_t>(INT32_MAX))):0);
        std::function<bool()> should_cancel;
        if(!file && cryptnet_cancel::available(this,threads_.current)){
            const auto thread=threads_.current;
            should_cancel=[&,thread]{
                cryptnet_cancel::Invocation invoked(this,thread);
                const auto& callback=invoked.callback;
                return callback.function && static_cast<std::uint32_t>(call_guest_nested(state,memory,callback.function,{0,callback.argument}));
            };
        }
        request.response=cryptnet_url_transfer(filesystem_,request.input,limit,runtime_.network.external_io,deadline,should_cancel);
        from_wire=!file;
    }
    if(from_wire && http_status && request.response.status && request.response.status!=200)
        memory.store(GuestAddress{http_status},32,request.response.status);
    if(request.response.error)throw CertificateError{request.response.error};
    if(from_wire && request.response.status==304 && (flags&conditional)){
        arg.return_to(state,1);
        return std::nullopt;
    }
    if(request.response.status!=200){
        if(request.response.status==404 || request.response.status==410)throw CertificateError{2};
        if(request.response.status==401 || request.response.status==403)throw CertificateError{5};
        throw CertificateError{12152};
    }
    if(request.response.body.size()>limit)throw CertificateError{223};

    constexpr std::uint32_t wrong_type=0x80092009U,invalid_signature=0x80096004U;
    Certificate verification_certificate(nullptr,X509_free);
    if(flags&verify){
        if(!kind || kind==6)throw CertificateError{87};
        if(arg(7)){
            const auto verifier=certs.contexts.find(arg(7));
            if(verifier==certs.contexts.end())throw CertificateError{87};
            verification_certificate=decode_certificate(verifier->second.der);
        }
    }
    std::vector<SerializedStoreElement> elements;
    std::vector<std::vector<std::uint8_t>> blobs;
    std::vector<std::vector<std::uint8_t>> directory_objects;
    if(directory && (kind || (flags&aia))){
        for(const auto& value:directory_values){
            auto objects=ldap_certificate_objects(value);
            if(objects.size()>16384-directory_objects.size())throw CertificateError{8};
            directory_objects.insert(directory_objects.end(),std::make_move_iterator(objects.begin()),std::make_move_iterator(objects.end()));
        }
    }
    if(!kind || kind==6){
        const auto check_ocsp=[&](std::span<const std::uint8_t> bytes){
            if(bytes.empty())throw CertificateError{wrong_type};
            const auto* begin=bytes.data();
            const auto* current=begin;
            std::unique_ptr<OCSP_RESPONSE,decltype(&OCSP_RESPONSE_free)> response(
                d2i_OCSP_RESPONSE(nullptr,&current,static_cast<long>(bytes.size())),OCSP_RESPONSE_free);
            if(!response || current!=begin+bytes.size()){ERR_clear_error();throw CertificateError{wrong_type};}
        };
        if(kind==6 && !directory)check_ocsp(request.response.body);
        // AIA 的原始輸出仍須確認下載的是憑證或其簽署封裝，才可寫入共用快取。
        if(flags&aia){
            for(const auto& bytes:directory?directory_objects:cryptnet_encoded_objects(request.response.body)){
                bool valid=false;
                try{(void)decode_certificate(bytes);valid=true;}catch(const CertificateError&){}
                if(!valid){
                    try{valid=PKCS7_type_is_signed(decode_message(bytes).get());}catch(const CertificateError&){}
                }
                if(!valid)throw CertificateError{wrong_type};
            }
        }
        if(directory){
            if(directory_values.size()>1 && !(flags&multiple))throw CertificateError{wrong_type};
            for(const auto& value:directory_values){
                if(kind==6)check_ocsp(value.bytes);
                std::vector<std::uint8_t> bytes;
                if(flags&ldap_with_attributes){
                    const auto index=std::to_string(value.entry);
                    bytes.insert(bytes.end(),index.begin(),index.end());bytes.push_back(0);
                    bytes.insert(bytes.end(),value.attribute.begin(),value.attribute.end());bytes.push_back(0);
                }
                bytes.insert(bytes.end(),value.bytes.begin(),value.bytes.end());
                blobs.push_back(std::move(bytes));
            }
        }else blobs.push_back(request.response.body);
    }else if(kind==5 && request.response.body.size()>=serialized_store_header.size() &&
             std::ranges::equal(std::span(request.response.body).first(serialized_store_header.size()),serialized_store_header)){
        if(flags&(verify|aia))throw CertificateError{wrong_type};
        elements=parse_serialized_store(request.response.body);
        for(const auto& element:elements)validate_store_element(element);
    }else{
        const auto objects=directory?std::move(directory_objects):cryptnet_encoded_objects(request.response.body);
        if(objects.empty() || (objects.size()>1 && !(flags&multiple) && kind!=5))throw CertificateError{wrong_type};
        for(const auto& bytes:objects){
            Certificate parsed_certificate(nullptr,X509_free);
            RevocationList parsed_crl(nullptr,X509_CRL_free);
            if(kind==1 || kind==5){
                try{parsed_certificate=decode_certificate(bytes);}catch(const CertificateError&){
                    if(kind==1)throw CertificateError{wrong_type};
                }
            }
            if(parsed_certificate){
                if(flags&verify){
                    cng::Key key(verification_certificate?X509_get_pubkey(verification_certificate.get()):nullptr,EVP_PKEY_free);
                    if(!key || X509_verify(parsed_certificate.get(),key.get())!=1){ERR_clear_error();throw CertificateError{invalid_signature};}
                }
                elements.push_back({32,bytes,{}});
                continue;
            }
            if(kind==2 || kind==5){
                try{parsed_crl=decode_crl(bytes);}catch(const CertificateError&){
                    if(kind==2)throw CertificateError{wrong_type};
                }
            }
            if(parsed_crl){
                if(flags&aia)throw CertificateError{wrong_type};
                if(flags&verify){
                    cng::Key key(verification_certificate?X509_get_pubkey(verification_certificate.get()):nullptr,EVP_PKEY_free);
                    if(!key || X509_CRL_verify(parsed_crl.get(),key.get())!=1){ERR_clear_error();throw CertificateError{invalid_signature};}
                }
                elements.push_back({33,bytes,{}});
                continue;
            }
            SignedMessage message(nullptr,PKCS7_free);
            try{message=decode_message(bytes);}catch(const CertificateError&){throw CertificateError{wrong_type};}
            if(!PKCS7_type_is_signed(message.get()))throw CertificateError{wrong_type};
            const bool ctl=is_ctl_message(message.get());
            if((kind==3 && !ctl) || (ctl && flags&aia))throw CertificateError{wrong_type};
            if(ctl){
                (void)certificate_ctl_packet(x86_,0,{},message_content(message.get()));
                elements.push_back({34,bytes,{}});
            }
            if((flags&verify) && !verified_ctl_signer(message.get(),message_content(message.get()),{},
                                        !verification_certificate,verification_certificate.get()).certificate)
                throw CertificateError{invalid_signature};
            if(kind==3)continue;
            auto* certificates=message->d.sign->cert;
            const auto count=certificates?sk_X509_num(certificates):0;
            if(count>4096)throw CertificateError{8};
            for(int i=0;i<count;++i)elements.push_back({32,encoded(sk_X509_value(certificates,i),i2d_X509),{}});
            for(auto& crl:message_crls(message.get()))elements.push_back({33,std::move(crl),{}});
            if(elements.size()>3*4096)throw CertificateError{8};
        }
    }

    if(!blobs.empty()){
        result=cryptnet_blob_output(blobs);
    }else if((flags&multiple) || kind==4 || kind==5){
        if(certs.stores.size()>=128)throw CertificateError{8};
        CertificateStore store;
        try{
            for(auto& element:elements)(void)append_store_element(certs,store,std::move(element));
            const auto handle=runtime_.allocate_wait_handle();
            certs.stores.emplace(handle,std::move(store));result=handle;
        }catch(...){prune_certificate_properties();throw;}
    }else{
        if(elements.size()!=1)throw CertificateError{wrong_type};
        const auto& element=elements.front();
        if(element.type==34){
            const auto message=decode_ctl_message(element.der);
            result=create_ctl(element.der,message_content(message.get()));
        }else result=create_certificate(memory,element.der,0,0,0,0,element.type==33);
    }
    if(from_wire && !(flags&no_cache)){
        request.cache_flags=0;
        cache_http_response(request);
    }
    if(directory_wire && directory_cache.inet && !(flags&no_cache)){
        auto payload=pack_ldap_certificate_values(directory_values);
        if(!payload.empty()){
            const auto key=utf8_to_utf16(directory_cache.input.url);
            const auto previous=url_cache::get(runtime_.registry,key,true);
            directory_cache.cache_flags=0;
            directory_cache.response.status=200;
            directory_cache.response.status_line="HTTP/1.1 200 OK";
            directory_cache.response.headers.emplace_back("Cache-Control","max-age=600");
            directory_cache.response.body=std::move(payload);
            cache_http_response(directory_cache);
            if(const auto saved=url_cache::get(runtime_.registry,key,true);
               saved && (!previous || saved->synced!=previous->synced))synced=saved->synced;
        }
    }
    if(proxy_out && from_wire && (flags&cache_proxy) && !request.input.proxy.empty())
        memory.store(GuestAddress{proxy_out},32,1);
    if(sync_out)memory.store(GuestAddress{sync_out},64,synced);
    memory.store(GuestAddress{arg(4)},bits,result);
    arg.return_to(state,1);
    return std::nullopt;
}
