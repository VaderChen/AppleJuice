if(symbol=="CertCreateCTLContext" || symbol=="CertDuplicateCTLContext" || symbol=="CertFreeCTLContext" ||
   symbol=="CertEnumCTLContextProperties" || symbol=="CertGetCTLContextProperty" ||
   symbol=="CertSetCTLContextProperty" || symbol=="CertSerializeCTLStoreElement" || symbol=="CertFindSubjectInCTL"){
    if(symbol=="CertCreateCTLContext"){
        if((u32(0)&0xffffU)!=1 || (u32(0)&~0x10001U))throw CertificateError{0x80070057U};
        if(!arg(1) || !u32(2))throw CertificateError{13};
        const auto bytes=read_der(u32(0),arg(1),u32(2));
        const auto parsed=decode_ctl_message(bytes);
        result=create_ctl(bytes,message_content(parsed.get()));
    }else if(!arg(0) && (symbol=="CertFreeCTLContext" || symbol=="CertDuplicateCTLContext")){
        result=symbol=="CertFreeCTLContext";
    }else{
        const auto address=symbol=="CertFindSubjectInCTL"?arg(3):arg(0);
        const auto found=ctl_message(address);
        auto& message=found->second;
        auto& context=*message.trust_list;
        auto& properties=certs.properties.at(context.property_identity);
        const auto id=u32(1);
        const auto output_bytes=[&](std::span<const std::uint8_t> bytes){
            if(!arg(3))throw CertificateError{87};
            const auto capacity=memory.load(GuestAddress{arg(3)},32);
            memory.store(GuestAddress{arg(3)},32,bytes.size());
            if(arg(2)){
                if(capacity<bytes.size())throw CertificateError{234};
                if(!bytes.empty())memory.write(GuestAddress{arg(2)},bytes);
            }
        };
        if(symbol=="CertDuplicateCTLContext"){
            if(context.references==UINT32_MAX)throw CertificateError{8};
            ++context.references;
            result=address;
        }else if(symbol=="CertFreeCTLContext"){
            free_ctl(found);
            result=1;
        }else if(symbol=="CertSerializeCTLStoreElement"){
            if(id)throw CertificateError{0x80070057U};
            output_bytes(serialize_store_element(properties,context.encoded,34));
            result=1;
        }else if(symbol=="CertFindSubjectInCTL"){
            if(u32(4))throw CertificateError{0x80070057U};
            result=find_ctl_subject(id,arg(2),address);
            if(!result)throw CertificateError{0x80092004U};
        }else if(symbol=="CertEnumCTLContextProperties"){
            const auto it=properties.upper_bound(id);
            result=it==properties.end()?0:it->first;
        }else{
            const bool set=symbol=="CertSetCTLContextProperty";
            if(!id || id>65535 || (id>=32 && id<=34) || (set && id==14))throw CertificateError{0x80070057U};
            const auto store=certs.stores.find(context.source_store);
            const bool persist=set && persistent_certificate_property(id) && !(u32(2)&0x40000000U) &&
                store!=certs.stores.end() && store->second.references && !store->second.readonly &&
                !store->second.system_path.empty() && store->second.ctl_property_identities.contains(context.source_identity);
            CertificateProperties previous;
            if(persist && !(u32(2)&0x80000000U))previous=properties;
            if(id==1 || id==2 || id==5 || id==6)result=certificate_key_property(memory,arg,symbol,properties);
            else if(set){
                if(u32(2)&~0xc0000000U)throw CertificateError{50};
                if(!arg(3))properties.erase(id);
                else{
                    if(!certificate_blob_property(id) && id!=10 && id!=22 && id!=27)throw CertificateError{50};
                    auto data=id==27?std::vector<std::uint8_t>(8):blob(arg(3));
                    if(id==27)memory.read(GuestAddress{arg(3)},data);
                    if(!properties.contains(id) && properties.size()>=1024)throw CertificateError{8};
                    properties.insert_or_assign(id,std::move(data));
                }
                result=1;
            }else{
                const auto value=properties.find(id);
                if(value!=properties.end())output_bytes(value->second);
                else if(id==14){
                    std::array<std::uint8_t,4> access{};
                    if(store!=certs.stores.end() && !store->second.system_path.empty()){
                        access[0]=2;
                        if(!store->second.readonly && store->second.references)access[0]|=1;
                        if(store->second.system_location==0x20000U)access[0]|=4;
                    }
                    output_bytes(access);
                }
                else{
                    std::vector<std::uint8_t> hash;
                    if(id==3 || id==4 || id==107)
                        hash=certificate_digest(context.encoded,id==3?EVP_sha1():id==4?EVP_md5():EVP_sha256());
                    else if(id==15){
                        const auto original=decode_message(context.encoded);
                        const auto* signers=PKCS7_get_signer_info(original.get());
                        if(!signers || sk_PKCS7_SIGNER_INFO_num(signers)==0)throw CertificateError{0x80092004U};
                        const auto* signer=sk_PKCS7_SIGNER_INFO_value(signers,0);
                        const auto content=message_content(original.get());
                        const auto* inner=original->d.sign->contents->d.other;
                        const auto octets=inner->type==V_ASN1_OCTET_STRING?std::span<const std::uint8_t>(content):
                                                                                 pkcs7_content_octets(content);
                        hash=certificate_digest(octets,EVP_get_digestbyobj(signer->digest_alg->algorithm));
                    }else throw CertificateError{0x80092004U};
                    output_bytes(hash);
                    if(arg(2) && properties.size()<1024)properties.emplace(id,std::move(hash));
                }
                result=1;
            }
            if(result && persist){
                try{
                    if(const auto error=persist_system_certificate_stores();error && !(u32(2)&0x80000000U))
                        throw CertificateError{error};
                }catch(...){
                    if(!(u32(2)&0x80000000U)){properties.swap(previous);throw;}
                }
            }
        }
    }
    arg.return_to(state,result);
    return std::nullopt;
}
