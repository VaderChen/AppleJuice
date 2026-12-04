if(symbol=="CertDllVerifyCTLUsage"){
    constexpr auto invalid=0x80070057U,not_in_ctl=0x8009202aU,untrusted=0x8009202bU,offline=0x80092029U;
    const auto status=arg(6);
    const unsigned status_size=x86_?28U:48U,ctl_slot=x86_?12U:16U,signer_slot=x86_?20U:32U;
    if(!status || memory.load(GuestAddress{status},32)!=status_size)throw CertificateError{invalid};
    memory.check(GuestAddress{status},status_size,Access::Write);

    std::uint32_t error=0;
    std::uint64_t ctl=0,certificate=0;
    std::vector<std::uint64_t> opened;
    const auto release_ctl=[&]{if(ctl)free_ctl(ctl_message(std::exchange(ctl,0)));};
    const auto close_opened=[&]{
        for(const auto handle:opened)(void)nested_service(state,memory,"crypt32.dll","CertCloseStore",{handle,0});
    };
    try{
        const auto out_ctl=memory.load(GuestAddress{status+ctl_slot},bits);
        const auto out_signer=memory.load(GuestAddress{status+signer_slot},bits);
        if(out_ctl)memory.store(GuestAddress{out_ctl},bits,0);
        if(out_signer)memory.store(GuestAddress{out_signer},bits,0);
        memory.store(GuestAddress{status+8},32,0);
        memory.store(GuestAddress{status+ctl_slot+unit},32,0);
        memory.store(GuestAddress{status+signer_slot+unit},32,0);

        const auto subject_type=u32(1),flags=u32(4);
        if(flags&~15U || (subject_type!=1 && subject_type!=2) || !arg(2) || !arg(3))throw CertificateError{invalid};
        if(subject_type==2 && !certs.contexts.contains(arg(2)))throw CertificateError{invalid};
        const auto usage_count=memory.load(GuestAddress{arg(3)},32);
        const auto usage_array=memory.load(GuestAddress{arg(3)+unit},bits);
        if(usage_count>4096 || (usage_count && !usage_array))throw CertificateError{invalid};
        KeyUsages usages;
        for(std::uint64_t i=0;i<usage_count;++i){
            const auto pointer=memory.load(GuestAddress{usage_array+i*unit},bits);
            if(!pointer)throw CertificateError{invalid};
            usages.push_back(read_ansi(memory,pointer,1024));
            if(usages.back().empty())throw CertificateError{invalid};
        }
        std::ranges::sort(usages);
        std::vector<std::uint64_t> ctl_stores,signer_stores;
        std::vector<std::uint8_t> list_identifier;
        bool no_list=false;
        if(const auto parameters=arg(5)){
            if(memory.load(GuestAddress{parameters},32)!=7*unit)throw CertificateError{invalid};
            no_list=memory.load(GuestAddress{parameters+unit},32)==UINT32_MAX;
            if(!no_list)list_identifier=blob(parameters+unit);
            const auto read_stores=[&](std::uint64_t address,std::vector<std::uint64_t>& stores){
                const auto count=memory.load(GuestAddress{address},32);
                const auto array=memory.load(GuestAddress{address+unit},bits);
                if(count>128 || (count && !array))throw CertificateError{invalid};
                for(std::uint64_t i=0;i<count;++i){
                    const auto handle=memory.load(GuestAddress{array+i*unit},bits);
                    const auto found=certs.stores.find(handle);
                    if(found==certs.stores.end() || !found->second.references)throw CertificateError{6};
                    stores.push_back(handle);
                }
            };
            read_stores(parameters+3*unit,ctl_stores);
            read_stores(parameters+5*unit,signer_stores);
        }
        const bool explicit_ctl_store=!ctl_stores.empty();
        const bool embedded_signers=(flags&2U)==0;
        GuestScratch scratch(*this,memory,state);
        opened.reserve(8);
        const auto system_store=[&](std::u16string_view name,std::uint32_t location){
            const auto pointer=scratch.text(name);
            if(!pointer)throw CertificateError{8};
            const auto handle=nested_service(state,memory,"crypt32.dll","CertOpenStore",{10,0,0,location|0x8000U,pointer});
            if(handle)opened.push_back(handle);
            else if(last_error_==8)throw CertificateError{8};
            return handle;
        };
        if(!explicit_ctl_store){
            for(const auto location:{0x10000U,0x20000U})
                if(const auto store=system_store(u"Trust",location))ctl_stores.push_back(store);
        }

        std::vector<Certificate> signer_certificates;
        std::set<std::pair<std::uint64_t,std::uint64_t>> seen_certificates;
        const auto collect_signers=[&](std::uint64_t handle){
            auto_resync_store(certs,handle,filesystem_);
            for(const auto& candidate:store_entries(certs,handle)){
                if(!seen_certificates.emplace(candidate.store,candidate.source_identity).second)continue;
                if(signer_certificates.size()>=8192)throw CertificateError{8};
                signer_certificates.push_back(decode_certificate(*candidate.der));
            }
        };
        for(const auto handle:signer_stores)collect_signers(handle);
        bool default_signers_loaded=false;

        const auto now=runtime_.system_filetime();
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(6);
        const CtlLayout abi(unit);
        const auto ctl_info=[&]{return memory.load(GuestAddress{ctl+3*unit},bits);};
        const auto date_valid=[&]{
            if(flags&4U)return true;
            const auto info=ctl_info();
            const auto first=memory.load(GuestAddress{info+abi.this_update},64);
            const auto last=memory.load(GuestAddress{info+abi.next_update},64);
            return first<=now && (!last || now<=last);
        };
        const auto find_subject=[&]{
            try{return find_ctl_subject(subject_type,arg(2),ctl);}
            catch(const CertificateError& failure){
                if(failure.code!=0x80090008U)throw;
                return UINT64_C(0);
            }
        };
        const auto fetch_update=[&](const std::string& url){
            if(std::chrono::steady_clock::now()>=deadline)return std::vector<std::uint8_t>{};
            HttpInput request;
            request.url=lower_url_scheme(url);
            request.method="GET";
            request.max_redirects=2;
            const auto end=std::min(deadline,std::chrono::steady_clock::now()+std::chrono::seconds(2));
            const auto timeout=static_cast<std::int32_t>(
                std::max<std::int64_t>(1,std::chrono::duration_cast<std::chrono::milliseconds>(end-std::chrono::steady_clock::now()).count()));
            request.timeouts.fill(timeout);
            auto response=cryptnet_url_transfer(filesystem_,std::move(request),output_limit,runtime_.network.external_io,end);
            if(response.error || response.status!=200)response.body.clear();
            return response.body;
        };

        std::uint32_t failure=not_in_ctl;
        std::size_t requests=0;
        for(const auto handle:ctl_stores){
            auto_resync_store(certs,handle,filesystem_);
            const auto entries=store_entries(certs,handle,StoreItem::TrustList);
            for(const auto& candidate:entries){
                const auto& properties=certs.properties.at(candidate.properties);
                if(!certs.stores.at(handle).enum_archived && properties.contains(19))continue;
                const auto parsed=decode_ctl_message(*candidate.der);
                const auto content=message_content(parsed.get());
                const auto identity=describe_ctl(content);
                if((flags&8U)?!std::ranges::includes(identity.usages,usages):identity.usages!=usages)continue;
                if(no_list?!identity.identifier.empty():!list_identifier.empty() && identity.identifier!=list_identifier)continue;
                ctl=create_ctl(*candidate.der,content,handle,candidate);
                auto entry=find_subject();
                if(!entry){release_ctl();continue;}
                auto signer=verified_ctl_signer(parsed.get(),content,signer_certificates,embedded_signers);
                if(!signer.certificate && embedded_signers && !default_signers_loaded){
                    default_signers_loaded=true;
                    for(const auto opened_handle:opened)collect_signers(opened_handle);
                    for(const auto* name:{u"Trust",u"CA",u"SPC"})
                        for(const auto location:{0x10000U,0x20000U})
                            if(const auto store=system_store(name,location))collect_signers(store);
                    for(auto& root:certificate_roots(filesystem_))signer_certificates.push_back(std::move(root));
                    signer=verified_ctl_signer(parsed.get(),content,signer_certificates,true);
                }
                if(!signer.certificate){
                    failure=untrusted;
                    release_ctl();
                    continue;
                }

                bool updated=false;
                if(!date_valid()){
                    std::vector<std::string> urls;
                    if(explicit_ctl_store && !(flags&1U) && requests<8 && !certs.stores.at(candidate.store).readonly){
                        CertificateUrls locations;
                        try{
                            read_url_encoding(locations,certificate_property_bytes(properties,10),UrlEncoding::AlternativeName);
                            const auto info=ctl_info();
                            const auto item=extension(next_update_oid,memory.load(GuestAddress{info+abi.extensions},32),
                                                      memory.load(GuestAddress{info+abi.extensions+unit},bits));
                            if(item)read_url_encoding(locations,blob(item+2*unit),UrlEncoding::AlternativeName);
                            ctl_signer_urls(locations,parsed.get(),signer.index,12,true);
                        }catch(const CertificateError& invalid_location){
                            if(invalid_location.code==8)throw;
                        }
                        urls=std::move(locations.urls);
                    }
                    release_ctl();
                    for(const auto& url:urls){
                        if(requests>=8 || std::chrono::steady_clock::now()>=deadline)break;
                        ++requests;
                        auto bytes=fetch_update(url);
                        if(bytes.empty()){if(failure!=untrusted)failure=offline;continue;}
                        try{
                            const auto refreshed=decode_ctl_message(bytes);
                            const auto payload=message_content(refreshed.get());
                            const auto compared=describe_ctl(payload);
                            if(compared.identifier!=identity.identifier || compared.usages!=identity.usages ||
                               compared.this_update<=identity.this_update)continue;
                            auto refreshed_signer=verified_ctl_signer(refreshed.get(),payload,{},false,signer.certificate.get());
                            if(!refreshed_signer.certificate){failure=untrusted;continue;}
                            ctl=create_ctl(bytes,payload);
                            const auto replacement_subject=find_subject();
                            const bool valid=date_valid();
                            release_ctl();
                            if(!replacement_subject || !valid)continue;
                            ctl=add_ctl_to_store(handle,7,bytes,{},true,&candidate);
                            signer=std::move(refreshed_signer);
                            entry=find_subject();
                            updated=true;
                            break;
                        }catch(const CertificateError& rejected){
                            release_ctl();
                            if(rejected.code==8)throw;
                            ERR_clear_error();
                        }
                    }
                    if(!updated)continue;
                }

                if(out_signer)certificate=create_certificate(memory,encoded(signer.certificate.get(),i2d_X509));
                const auto entries_at=memory.load(GuestAddress{ctl_info()+abi.entries+unit},bits);
                memory.store(GuestAddress{status+ctl_slot+unit},32,(entry-entries_at)/(4*unit));
                memory.store(GuestAddress{status+signer_slot+unit},32,signer.index);
                if(updated)memory.store(GuestAddress{status+8},32,1);
                if(out_ctl){memory.store(GuestAddress{out_ctl},bits,ctl);ctl=0;}
                if(out_signer){memory.store(GuestAddress{out_signer},bits,certificate);certificate=0;}
                result=1;
                break;
            }
            if(result)break;
        }
        if(!result)error=failure;
    }catch(const CertificateError& rejected){error=rejected.code;}
    catch(const MemoryFault&){error=87;}
    catch(const std::bad_alloc&){error=8;}
    catch(...){
        release_ctl();
        if(certificate)(void)free_certificate(state,memory,certificate);
        close_opened();
        throw;
    }
    release_ctl();
    if(certificate)(void)free_certificate(state,memory,certificate);
    close_opened();
    memory.store(GuestAddress{status+4},32,error);
    if(error)last_error_=error;
    arg.return_to(state,error?0:result);
    return std::nullopt;
}
