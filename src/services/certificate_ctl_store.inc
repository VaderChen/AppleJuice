if(symbol=="CertAddCTLContextToStore" || symbol=="CertAddEncodedCTLToStore" ||
   symbol=="CertDeleteCTLFromStore" || symbol=="CertEnumCTLsInStore" || symbol=="CertFindCTLInStore"){
    constexpr auto kind=StoreItem::TrustList;
    constexpr auto not_found=0x80092004U;
    constexpr auto invalid=0x80070057U;
    constexpr auto denied=0x80070005U;
    if(symbol=="CertDeleteCTLFromStore"){
        result=1;
        if(arg(0)){
            const auto found=ctl_message(arg(0));
            const auto& context=*found->second.trust_list;
            const auto source=certs.stores.find(context.source_store);
            const bool readonly=source!=certs.stores.end() && source->second.readonly;
            if(source!=certs.stores.end() && !readonly){
                auto& store=source->second;
                auto item=store.ctls.extract(context.source_identity);
                auto property=store.ctl_property_identities.extract(context.source_identity);
                try{
                    if(!item.empty() && !store.system_path.empty())
                        if(const auto error=persist_system_certificate_stores())throw CertificateError{error};
                }catch(...){
                    store.ctls.insert(std::move(item));
                    store.ctl_property_identities.insert(std::move(property));
                    free_ctl(found);
                    throw;
                }
            }
            free_ctl(found);
            if(readonly)throw CertificateError{denied};
        }
    }else if(symbol.starts_with("CertAdd")){
        const bool encoded_input=symbol=="CertAddEncodedCTLToStore";
        const auto disposition=u32(encoded_input?4:2);
        const auto output=arg(encoded_input?5:3);
        if(output)memory.store(GuestAddress{output},bits,0);
        std::vector<std::uint8_t> bytes;
        CertificateProperties incoming;
        if(encoded_input){
            if(u32(1)&~0x10001U)throw CertificateError{invalid};
            bytes=read_der(u32(1),arg(2),u32(3));
        }else{
            const auto& source=*ctl_message(arg(1))->second.trust_list;
            bytes=source.encoded;
            incoming=certs.properties.at(source.property_identity);
            std::erase_if(incoming,[](const auto& value){return !persistent_certificate_property(value.first);});
        }
        const auto pointer=add_ctl_to_store(arg(0),disposition,bytes,incoming,output!=0);
        if(output)memory.store(GuestAddress{output},bits,pointer);
        result=1;
    }else{
        const bool find=symbol=="CertFindCTLInStore";
        const auto previous=arg(find?5:1);
        const auto search=find?u32(3):0;
        const auto parameter=find?arg(4):0;
        std::shared_ptr<const std::vector<std::uint64_t>> order;
        std::vector<std::uint8_t> previous_bytes;
        std::uint64_t previous_id=0;
        std::size_t cursor=0;
        if(previous){
            const auto found=ctl_message(previous);
            const auto& context=*found->second.trust_list;
            const bool same_store=context.store==arg(0);
            previous_id=context.identity;
            order=context.enumeration;
            cursor=context.cursor;
            if(same_store && search==5 && parameter==previous){
                try{previous_bytes=context.encoded;}catch(...){free_ctl(found);throw;}
            }
            free_ctl(found);
            if(!same_store)throw CertificateError{invalid};
        }
        const auto store=certs.stores.find(arg(0));
        if(store==certs.stores.end() || !store->second.references)throw CertificateError{invalid};
        const auto flags=find?u32(2):0;
        if(search>5 || (search && !parameter))throw CertificateError{invalid};
        std::vector<std::uint8_t> hash,previous_content,list_id,issuer,serial;
        std::vector<std::string> usages;
        bool no_list=false,no_signer=false,match_usage=false;
        std::uint32_t subject_type=0;
        std::uint64_t subject=0;
        if(search==1 || search==2)hash=blob(parameter);
        if(search==5){
            const auto& bytes=previous_bytes.empty()?ctl_message(parameter)->second.trust_list->encoded:previous_bytes;
            previous_content=message_content(decode_ctl_message(bytes).get());
        }
        auto usage_parameter=search==3?parameter:0;
        if(search==4){
            if(memory.load(GuestAddress{parameter},32)!=4*unit)throw CertificateError{invalid};
            usage_parameter=memory.load(GuestAddress{parameter+unit},bits);
            subject_type=static_cast<std::uint32_t>(memory.load(GuestAddress{parameter+2*unit},32));
            subject=memory.load(GuestAddress{parameter+3*unit},bits);
            if(!subject || subject_type>2 || (subject_type!=1 && !certs.contexts.contains(subject)))
                throw CertificateError{invalid};
        }
        if(usage_parameter){
            if(memory.load(GuestAddress{usage_parameter},32)!=6*unit || (flags&~1U))throw CertificateError{invalid};
            match_usage=true;
            const auto count=memory.load(GuestAddress{usage_parameter+unit},32);
            const auto array=memory.load(GuestAddress{usage_parameter+2*unit},bits);
            if(count>4096 || (count && !array))throw CertificateError{invalid};
            for(std::uint64_t i=0;i<count;++i)
                usages.push_back(read_ansi(memory,memory.load(GuestAddress{array+i*unit},bits),1024));
            std::sort(usages.begin(),usages.end());
            no_list=memory.load(GuestAddress{usage_parameter+3*unit},32)==UINT32_MAX;
            if(!no_list)list_id=blob(usage_parameter+3*unit);
            const auto signer=memory.load(GuestAddress{usage_parameter+5*unit},bits);
            no_signer=signer==(x86_?UINT32_MAX:UINT64_MAX);
            if(signer && !no_signer){
                if((u32(1)&0xffffU)!=1)throw CertificateError{invalid};
                serial=blob(signer+unit);
                issuer=blob(signer+6*unit);
                while(serial.size()>1 && !serial.back())serial.pop_back();
                if(serial.empty() || issuer.empty())throw CertificateError{invalid};
            }
        }
        if(!previous)auto_resync_store(certs,arg(0),filesystem_);
        const auto entries=store_entries(certs,arg(0),kind);
        if(!order){
            auto snapshot=std::make_shared<std::vector<std::uint64_t>>();
            snapshot->reserve(entries.size());
            bool after=!previous_id;
            for(const auto& item:entries){
                if(!after){
                    if(item.identity==previous_id){after=true;continue;}
                    if(!store->second.collection && item.identity>previous_id)after=true;
                    else continue;
                }
                snapshot->push_back(item.identity);
            }
            order=std::move(snapshot);
        }
        for(;cursor<order->size();++cursor){
            const auto item=std::find_if(entries.begin(),entries.end(),[&](const auto& value){
                return value.identity==(*order)[cursor];
            });
            if(item==entries.end())continue;
            auto& properties=certs.properties.at(item->properties);
            if(!store->second.enum_archived && properties.contains(19))continue;
            if(search==1 || search==2){
                const auto property=search==1?3U:4U;
                const auto cached=properties.find(property);
                const auto value=cached==properties.end()?
                    certificate_digest(*item->der,search==1?EVP_sha1():EVP_md5()):cached->second;
                if(value!=hash)continue;
            }
            const auto parsed=decode_ctl_message(*item->der);
            const auto content=message_content(parsed.get());
            if(search==5 && content!=previous_content)continue;
            if(match_usage){
                const auto description=describe_ctl(content);
                if((flags&1U)?description.usages!=usages:
                   !std::includes(description.usages.begin(),description.usages.end(),usages.begin(),usages.end()))continue;
                if(no_list?!description.identifier.empty():!list_id.empty() && description.identifier!=list_id)continue;
                if(no_signer || !issuer.empty()){
                    const auto signers=ctl_signer_ids(parsed.get());
                    if(no_signer?!signers.empty():std::find(signers.begin(),signers.end(),std::pair{issuer,serial})==signers.end())continue;
                }
            }
            const auto pointer=create_ctl(*item->der,content,arg(0),*item);
            const auto found=ctl_message(pointer);
            if(search==4){
                bool matched=false;
                try{matched=find_ctl_subject(subject_type,subject,pointer)!=0;}
                catch(const CertificateError& error){
                    if(error.code!=0x80090008U){free_ctl(found);throw;}
                }catch(...){free_ctl(found);throw;}
                if(!matched){free_ctl(found);continue;}
            }
            found->second.trust_list->enumeration=order;
            found->second.trust_list->cursor=cursor+1;
            result=pointer;
            break;
        }
        if(!result)throw CertificateError{not_found};
    }
    arg.return_to(state,result);
    return std::nullopt;
}
