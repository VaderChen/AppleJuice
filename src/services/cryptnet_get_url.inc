if(symbol=="CryptGetObjectUrl"){
    if(u32(2)&~15U || arg(7) || (arg(3) && !arg(4)) || (arg(5) && !arg(6)))throw CertificateError{87};
    const auto kind=arg(0);
    if(!kind)throw CertificateError{2};
    if(kind>13)throw CertificateError{2};
    if(!arg(1) || (!arg(4) && !arg(6)))throw CertificateError{87};
    constexpr unsigned property_flag=1,extension_flag=2;
    const auto flags=u32(2)?u32(2):15U;
    constexpr auto missing=0x80092004U;
    CertificateUrls output;
    constexpr auto issuer_method="1.3.6.1.5.5.7.48.2";
    constexpr auto ocsp_method="1.3.6.1.5.5.7.48.1";
    constexpr auto repository_method="1.3.6.1.5.5.7.48.5";
    const auto extension_bytes=[](const auto& object,auto find,auto get,int nid){
        const auto index=find(object.get(),nid,-1);
        if(index<0)return std::span<const std::uint8_t>{};
        return asn1_string_bytes(X509_EXTENSION_get_data(get(object.get(),index)));
    };
    if(kind==3 || kind==4){
        const auto address=arg(1);
        auto lookup=certs.messages.end();
        std::uint32_t signer_index=0;
        try{lookup=ctl_message(address);}catch(const CertificateError&){}catch(const MemoryFault&){}
        if(lookup==certs.messages.end()){
            const auto context=memory.load(GuestAddress{address},bits);
            lookup=ctl_message(context);
            signer_index=static_cast<std::uint32_t>(memory.load(GuestAddress{address+unit},32));
        }
        const auto& context=*lookup->second.trust_list;
        const bool update=kind==4;
        if(update && flags&property_flag)
            read_url_encoding(output,certificate_property_bytes(certs.properties.at(context.property_identity),10),UrlEncoding::AlternativeName);
        if(update && flags&extension_flag && output.urls.empty()){
            const CtlLayout layout(unit);
            const auto info=memory.load(GuestAddress{context.pointer+3*unit},bits);
            const auto count=memory.load(GuestAddress{info+layout.extensions},32);
            const auto extensions=memory.load(GuestAddress{info+layout.extensions+unit},bits);
            if(const auto item=extension(next_update_oid,count,extensions))
                read_url_encoding(output,blob(item+2*unit),UrlEncoding::AlternativeName);
            if(output.urls.empty())
                if(const auto item=extension(authority_access_oid,count,extensions))
                    read_url_encoding(output,blob(item+2*unit),UrlEncoding::AuthorityAccess,next_update_oid);
        }
        if((flags&12U) && output.urls.empty()){
            const auto message=decode_ctl_message(context.encoded);
            ctl_signer_urls(output,message.get(),signer_index,flags,update);
        }
    }else if(kind==5 || kind==7){
        const auto address=kind==5?arg(1):memory.load(GuestAddress{arg(1)+unit},bits);
        const auto context=certs.crl_contexts.find(address);
        if(context==certs.crl_contexts.end())throw CertificateError{87};
        const auto& properties=certs.properties.at(context->second.property_identity);
        const auto crl=decode_crl(context->second.der);
        if(kind==5){
            if(flags&property_flag)read_url_encoding(output,certificate_property_bytes(properties,68),UrlEncoding::AuthorityAccess,issuer_method);
            if((flags&extension_flag) && output.urls.empty())
                read_url_encoding(output,extension_bytes(crl,X509_CRL_get_ext_by_NID,X509_CRL_get_ext,NID_info_access),
                                  UrlEncoding::AuthorityAccess,issuer_method);
        }else if(flags&extension_flag)
            read_url_encoding(output,extension_bytes(crl,X509_CRL_get_ext_by_NID,X509_CRL_get_ext,NID_freshest_crl),UrlEncoding::DistributionPoints);
    }else{
        const auto context=certs.contexts.find(arg(1));
        if(context==certs.contexts.end())throw CertificateError{87};
        const auto& properties=certs.properties.at(context->second.property_identity);
        const auto cert=decode_certificate(context->second.der);
        const auto access=[&](std::string_view method,std::string_view prefix={},bool subject=false){
            CertificateUrls urls;
            if(flags&property_flag){
                if(method==ocsp_method){
                    for(const auto id:{85U,81U})if(urls.urls.empty())
                        read_url_encoding(urls,certificate_property_bytes(properties,id),UrlEncoding::AuthorityAccess,method,prefix);
                }
                if(urls.urls.empty())
                    read_url_encoding(urls,certificate_property_bytes(properties,subject?80U:68U),UrlEncoding::AuthorityAccess,method,prefix);
            }
            if((flags&extension_flag) && urls.urls.empty())
                read_url_encoding(urls,extension_bytes(cert,X509_get_ext_by_NID,X509_get_ext,subject?NID_sinfo_access:NID_info_access),
                                  UrlEncoding::AuthorityAccess,method,prefix);
            return urls;
        };
        const auto distribution=[&](int nid){
            CertificateUrls urls;
            if(flags&extension_flag)
                read_url_encoding(urls,extension_bytes(cert,X509_get_ext_by_NID,X509_get_ext,nid),UrlEncoding::DistributionPoints);
            return urls;
        };
        const auto append=[&](CertificateUrls urls){
            output.present|=urls.present;
            output.urls.insert(output.urls.end(),std::make_move_iterator(urls.urls.begin()),std::make_move_iterator(urls.urls.end()));
        };
        switch(kind){
        case 1: output=access(issuer_method);break;
        case 2: output=distribution(NID_crl_distribution_points);break;
        case 6: output=distribution(NID_freshest_crl);break;
        case 8:
            if(flags&property_flag)
                read_url_encoding(output,certificate_property_bytes(properties,23),UrlEncoding::CrossCertificate);
            if((flags&extension_flag) && output.urls.empty()){
                std::unique_ptr<ASN1_OBJECT,decltype(&ASN1_OBJECT_free)> oid(OBJ_txt2obj("1.3.6.1.4.1.311.10.9.1",1),ASN1_OBJECT_free);
                if(!oid)throw CertificateError{8};
                const auto index=X509_get_ext_by_OBJ(cert.get(),oid.get(),-1);
                if(index>=0)read_url_encoding(output,asn1_string_bytes(X509_EXTENSION_get_data(X509_get_ext(cert.get(),index))),
                                               UrlEncoding::CrossCertificate);
            }
            break;
        case 9: output=access(ocsp_method);break;
        case 10: output=access(ocsp_method,"ocsp:");append(distribution(NID_crl_distribution_points));break;
        case 11: output=distribution(NID_crl_distribution_points);append(access(ocsp_method,"ocsp:"));break;
        case 12:
            output=access(repository_method,{},true);
            if(output.urls.empty())append(access(repository_method));
            break;
        case 13: output=access(ocsp_method,"ocsp:");break;
        }
    }
    if(!output.present)throw CertificateError{missing};
    CertificatePacket array(x86_),info(x86_);
    array.reserve(2*unit);
    array.put(0,output.urls.size());
    if(!output.urls.empty()){
        const auto table=array.reserve(output.urls.size()*unit,unit);
        array.point(unit,table);
        for(std::size_t i=0;i<output.urls.size();++i)
            array.point(table+i*unit,array.data(utf16_bytes(utf8_to_utf16(output.urls[i]))));
    }
    const unsigned info_size=x86_?16U:24U;
    info.reserve(info_size);
    info.put(0,info_size);
    info.put(4,output.sync_delta);
    info.put(8,output.groups.size());
    if(!output.groups.empty()){
        const auto table=info.reserve(output.groups.size()*4,4);
        info.point(x86_?12U:16U,table);
        for(std::size_t i=0;i<output.groups.size();++i)info.put(table+i*4,output.groups[i]);
    }
    const auto put_size=[&](std::uint64_t pointer,std::uint64_t buffer,const CertificatePacket& packet){
        if(!pointer)return true;
        const auto capacity=buffer?memory.load(GuestAddress{pointer},32):0;
        memory.store(GuestAddress{pointer},32,packet.bytes.size());
        return !buffer || capacity>=packet.bytes.size();
    };
    const bool array_fits=put_size(arg(4),arg(3),array),info_fits=put_size(arg(6),arg(5),info);
    if(!array_fits || !info_fits)throw CertificateError{234};
    for(const auto& [address,packet]:{std::pair{arg(3),&array},std::pair{arg(5),&info}}){
        if(address){packet->relocate(address);memory.write(GuestAddress{address},packet->bytes);}
    }
    arg.return_to(state,1);
    return std::nullopt;
}
