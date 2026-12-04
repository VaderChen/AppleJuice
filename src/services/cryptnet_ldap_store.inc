const auto store_provider=symbol=="CertOpenStore" && arg(0)>65535?read_ansi(memory,arg(0),128):std::string{};
if(symbol=="LdapProvOpenStore" || (symbol=="CertOpenStore" &&
   (arg(0)==16 || (!store_provider.empty() && lower_url_scheme(store_provider+":")=="ldap:")))){
    constexpr auto sign=0x10000U,ipv4=0x20000U,opened=0x40000U,unbind=0x80000U;
    constexpr auto readonly=0x8000U,archived=0x200U,no_persist=4U;
    const bool direct=symbol=="LdapProvOpenStore";
    const auto flags=u32(3);
    if((flags&~(sign|ipv4|opened|unbind|readonly|archived|0x4004U)) ||
       ((flags&unbind) && !(flags&opened)) || !arg(4))throw CertificateError{87};
    const auto selected=direct?arg(5):0;
    const auto info=direct?arg(6):0;
    const auto info_bytes=x86_?24U:40U;
    if(direct){
        if(!info || memory.load(GuestAddress{info},32)<info_bytes)throw CertificateError{87};
        memory.check(GuestAddress{info},info_bytes,Access::Write);
        const auto store=certs.stores.find(selected);
        if(store==certs.stores.end() || !store->second.references)throw CertificateError{6};
        if(store->second.readonly || store->second.collection || store->second.root_provider || !store->second.system_path.empty())
            throw CertificateError{5};
    }else if(certs.stores.size()>=128)throw CertificateError{8};

    LdapCertificateRequest query;
    query.store=true;query.sign=(flags&sign)!=0;query.ipv4_only=(flags&ipv4)!=0;
    query.byte_limit=output_limit;
    const auto locator=(flags&opened)?memory.load(GuestAddress{arg(4)+unit},bits):arg(4);
    if(flags&opened){
        query.session=memory.load(GuestAddress{arg(4)},bits);
        if(!query.session)throw CertificateError{6};
    }
    if(!locator)throw CertificateError{87};
    query.url=lower_url_scheme(utf16_to_utf8(read_utf16(memory,GuestAddress{locator},32768)));
    const auto values=query_ldap(query);
    std::set<std::pair<std::uint32_t,std::vector<std::uint8_t>>> entries;
    for(const auto& value:values){
        const auto type=ldap_attribute_type(value.attribute);
        std::uint32_t kind=0;
        if(type=="usercertificate" || type=="cacertificate" || type=="crosscertificatepair" ||
           type=="2.5.4.36" || type=="2.5.4.37" || type=="2.5.4.40")kind=32;
        else if(type=="certificaterevocationlist" || type=="authorityrevocationlist" || type=="deltarevocationlist" ||
                type=="2.5.4.38" || type=="2.5.4.39" || type=="2.5.4.53")kind=33;
        else if(type=="certificatetrustlist" || type=="msds-certificatetrustlist")kind=34;
        if(!kind)continue;
        auto objects=ldap_certificate_objects(value);
        for(auto& object:objects){
            validate_store_element({kind,object,{}});
            entries.emplace(kind,std::move(object));
        }
    }
    const auto handle=direct?selected:runtime_.allocate_wait_handle();
    CertificateStore store=direct?certs.stores.at(selected):CertificateStore{};
    store.readonly=true;
    store.enum_archived=(flags&archived)!=0;
    bool newly_inserted=false;
    try{
        for(const auto& [kind,object]:entries)(void)append_store_element(certs,store,{kind,object,{}});
        if(!direct){certs.stores.emplace(handle,std::move(store));newly_inserted=true;}
        if(flags&unbind)retain_ldap_store_session(handle,query.session);
        if(direct){
            memory.store(GuestAddress{info+8+2*unit},32,no_persist);
            certs.stores.at(handle)=std::move(store);
        }
    }catch(...){
        if(newly_inserted)certs.stores.erase(handle);
        prune_certificate_properties();
        throw;
    }
    arg.return_to(state,direct?1:handle);
    return std::nullopt;
}
