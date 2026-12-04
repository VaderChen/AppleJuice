const auto ctl_message=[&](std::uint64_t address){
    if(!address)throw CertificateError{0x80070057U};
    memory.check(GuestAddress{address},8*unit,Access::Read);
    const auto handle=memory.load(GuestAddress{address+5*unit},bits);
    const auto found=certs.messages.find(handle);
    if(found==certs.messages.end() || !found->second.trust_list || found->second.trust_list->pointer!=address)
        throw CertificateError{0x80070057U};
    return found;
};
const auto create_ctl=[&](const std::vector<std::uint8_t>& bytes,std::span<const std::uint8_t> content,
                          std::uint64_t store=0,StoreEntry entry={}){
    if(certs.messages.size()>=128)throw CertificateError{8};
    const auto handle=runtime_.allocate_wait_handle();
    auto packet=certificate_ctl_packet(x86_,handle,bytes,content,store);
    CryptMessage message;
    message.encoded=bytes;
    message.type=2;
    message.finalized=true;
    const auto properties=entry.properties?entry.properties:certs.next_property_identity++;
    if(!entry.properties)certs.properties.try_emplace(properties);
    std::uint64_t address=0;
    try{
        address=allocate_heap(memory,packet.bytes.size());
        if(!address)throw CertificateError{8};
        packet.relocate(address);
        memory.write(GuestAddress{address},packet.bytes);
        auto& context=message.trust_list.emplace();
        context.pointer=address;
        context.property_identity=properties;
        context.encoded=bytes;
        context.store=store;
        context.identity=entry.identity;
        context.source_store=entry.store;
        context.source_identity=entry.source_identity;
        certs.messages.emplace(handle,std::move(message));
    }catch(...){
        if(!entry.properties)certs.properties.erase(properties);
        if(address)(void)free_heap(memory,address,state);
        throw;
    }
    return address;
};
const auto free_ctl=[&](decltype(certs.messages.begin()) found){
    auto& message=found->second;
    if(--message.trust_list->references)return;
    const auto address=message.trust_list->pointer;
    message.trust_list.reset();
    if(!--message.references)certs.messages.erase(found);
    (void)free_heap(memory,address,state);
    prune_stores(certs);
    prune_certificate_properties();
};
const auto find_ctl_subject=[&](std::uint32_t type,std::uint64_t subject,std::uint64_t address){
    if(!subject || type>2)throw CertificateError{0x80070057U};
    const CtlLayout abi(unit);
    const auto info=memory.load(GuestAddress{address+3*unit},bits);
    if(!info)throw CertificateError{0x80070057U};
    memory.check(GuestAddress{info},abi.size,Access::Read);
    const auto algorithm=info+abi.algorithm;
    const auto algorithm_name=[&](std::uint64_t entry){
        const auto oid=memory.load(GuestAddress{entry},bits);
        if(!oid)throw CertificateError{0x80070057U};
        return read_ansi(memory,oid,1024);
    };
    const auto oid=algorithm_name(algorithm);
    std::vector<std::uint8_t> wanted;
    if(type==1){
        const auto supplied=subject;
        const auto equivalent_parameters=[&](std::uint64_t pointer){
            auto value=blob(pointer+unit);
            if(value.size()==2 && value[0]==5 && value[1]==0)value.clear();
            return value;
        };
        if(algorithm_name(supplied)!=oid || equivalent_parameters(supplied)!=equivalent_parameters(algorithm))
            return UINT64_C(0);
        wanted=blob(supplied+3*unit);
    }else{
        const auto certificate=certs.contexts.find(subject);
        if(certificate==certs.contexts.end())throw CertificateError{0x80070057U};
        const auto hash_id=oid=="1.3.14.3.2.26"?3U:oid=="1.2.840.113549.2.5"?4U:0U;
        if(!hash_id)throw CertificateError{0x80090008U};
        auto& cached=certs.properties.at(certificate->second.property_identity);
        const auto hash=cached.find(hash_id);
        if(hash==cached.end()){
            wanted=certificate_digest(certificate->second.der,hash_id==3?EVP_sha1():EVP_md5());
            if(cached.size()<1024)cached.emplace(hash_id,wanted);
        }else wanted=hash->second;
    }
    const auto count=memory.load(GuestAddress{info+abi.entries},32);
    const auto entries=memory.load(GuestAddress{info+abi.entries+unit},bits);
    const auto stride=4*unit;
    if(count>4096 || (count && (!entries || entries>UINT64_MAX-count*stride)))throw CertificateError{0x80070057U};
    for(std::uint64_t i=0;i<count;++i){
        const auto entry=entries+i*stride;
        if(blob(entry)==wanted)return entry;
    }
    return UINT64_C(0);
};
