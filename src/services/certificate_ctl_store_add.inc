const auto add_ctl_to_store=[&](std::uint64_t handle,std::uint32_t disposition,
                                const std::vector<std::uint8_t>& bytes,const CertificateProperties& incoming,
                                bool return_context,const StoreEntry* replacing=nullptr){
    constexpr auto invalid=0x80070057U,denied=0x80070005U;
    if(!disposition || disposition>7)throw CertificateError{invalid};
    const auto store=certs.stores.find(handle);
    if(handle && (store==certs.stores.end() || !store->second.references))throw CertificateError{invalid};
    if(handle && store->second.readonly)throw CertificateError{denied};

    const auto message=decode_ctl_message(bytes);
    const auto content=message_content(message.get());
    (void)certificate_ctl_packet(x86_,0,{},content);
    if(!handle){
        if(!return_context)return UINT64_C(0);
        auto values=incoming;
        const auto address=create_ctl(bytes,content);
        certs.properties.at(ctl_message(address)->second.trust_list->property_identity).swap(values);
        return address;
    }

    std::vector<StoreTarget> targets;
    write_targets(certs,handle,targets);
    const auto identity=describe_ctl(content);
    const auto signers=ctl_signer_ids(message.get());
    std::uint32_t error=denied;
    for(const auto& target:targets){
        if(replacing && target.store!=replacing->store)continue;
        try{
            auto& destination=certs.stores.at(target.store);
            auto& items=destination.ctls;
            auto& properties=destination.ctl_property_identities;
            auto old=items.end();
            std::uint64_t old_date=0;
            if(replacing){
                old=items.find(replacing->source_identity);
                if(old==items.end() || properties.at(old->first)!=replacing->properties)throw CertificateError{0x80092004U};
                old_date=describe_ctl(message_content(decode_ctl_message(old->second).get())).this_update;
            }else if(disposition!=4){
                for(auto it=items.begin();it!=items.end();++it){
                    const auto existing_message=decode_ctl_message(it->second);
                    const auto existing_content=message_content(existing_message.get());
                    const auto existing=describe_ctl(existing_content);
                    if(existing_content!=content &&
                       (existing.identifier!=identity.identifier || existing.usages!=identity.usages ||
                        ctl_signer_ids(existing_message.get())!=signers))continue;
                    old=it;
                    old_date=existing.this_update;
                    break;
                }
            }
            const bool exists=old!=items.end();
            const bool reuse=exists && disposition==2;
            if(exists && (disposition==1 || (disposition>=6 && old_date>=identity.this_update)))
                throw CertificateError{0x80092005U};
            if(!reuse && ((!exists && items.size()>=4096) || destination.next_identity==UINT64_MAX))
                throw CertificateError{8};

            auto values=incoming;
            if(exists && (reuse || disposition==5 || disposition==7)){
                auto inherited=certs.properties.at(properties.at(old->first));
                if(reuse){
                    for(auto& [id,value]:values)inherited.insert_or_assign(id,std::move(value));
                    values=std::move(inherited);
                }else{
                    std::erase_if(inherited,[](const auto& value){return !persistent_certificate_property(value.first);});
                    for(auto& [id,value]:inherited)values.insert_or_assign(id,std::move(value));
                }
            }
            const auto id=reuse?old->first:destination.next_identity;
            const auto view=target_identity(certs,target,id);
            const auto property=reuse?properties.at(id):certs.next_property_identity++;
            // 先配置節點及輸出。寫入登錄失敗時可直接移回原節點及屬性。
            decltype(CertificateStore::ctls) pending_items;
            decltype(CertificateStore::ctl_property_identities) pending_ids;
            if(!reuse){
                pending_items.emplace(id,bytes);
                pending_ids.emplace(id,property);
                certs.properties.emplace(property,std::move(values));
            }
            std::uint64_t pointer=0;
            try{
                if(return_context){
                    const auto& selected=reuse?old->second:bytes;
                    const auto selected_content=reuse?message_content(decode_ctl_message(selected).get()):content;
                    pointer=create_ctl(selected,selected_content,handle,StoreEntry{view,target.store,id,property,&selected});
                }
            }catch(...){
                if(!reuse)certs.properties.erase(property);
                throw;
            }

            decltype(CertificateStore::ctls)::node_type old_item;
            decltype(CertificateStore::ctl_property_identities)::node_type old_properties;
            if(reuse)certs.properties.at(property).swap(values);
            else{
                if(exists){
                    old_properties=properties.extract(old->first);
                    old_item=items.extract(old);
                }
                items.insert(pending_items.extract(id));
                properties.insert(pending_ids.extract(id));
                ++destination.next_identity;
            }
            try{
                if(!destination.system_path.empty())
                    if(const auto failure=persist_system_certificate_stores())throw CertificateError{failure};
            }catch(...){
                if(reuse)certs.properties.at(property).swap(values);
                else{
                    items.erase(id);
                    properties.erase(id);
                    if(exists){items.insert(std::move(old_item));properties.insert(std::move(old_properties));}
                    --destination.next_identity;
                }
                if(pointer)free_ctl(ctl_message(pointer));
                else if(!reuse)certs.properties.erase(property);
                throw;
            }
            prune_certificate_properties();
            return pointer;
        }catch(const CertificateError& failure){error=failure.code;}
    }
    throw CertificateError{error};
};
