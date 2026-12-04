if(symbol=="CertDllVerifyRevocation"){
    constexpr auto chain_flag=1U,cache_flag=2U,cumulative_flag=4U,ocsp_flag=8U,no_failover_flag=16U;
    const auto output=arg(6);
    if(!output || !arg(3) || !u32(2) || u32(2)>65536)throw CertificateError{rev_invalid};
    const auto status_size=memory.load(GuestAddress{output},32);
    if(status_size!=16 && status_size<24)throw CertificateError{rev_invalid};
    memory.check(GuestAddress{output},status_size==16?16:24,Access::Write);
    for(unsigned offset=4;offset<(status_size==16?16U:24U);offset+=4)memory.store(GuestAddress{output+offset},32,0);
    std::uint32_t index=0,error=0,reason=0;
    std::optional<std::uint32_t> age;
    try{
        const auto flags=u32(4);
        if(u32(1)!=1)throw CertificateError{rev_unavailable};
        if((u32(0)&0xffffU)!=1 || (flags&~31U))throw CertificateError{rev_invalid};
        GuestScratch scratch(*this,memory,state);
        const auto extra=scratch.allocate(8+5*unit),slots=scratch.allocate(3*unit);
        if(!extra || !slots)throw CertificateError{8};
        for(unsigned offset=0;offset<8+5*unit;offset+=4)memory.store(GuestAddress{extra+offset},32,0);
        memory.store(GuestAddress{extra},32,8+5*unit);
        const auto input=arg(5),size=input?memory.load(GuestAddress{input},32):0;
        if(input && size<4)throw CertificateError{rev_invalid};
        const auto field=[&](unsigned offset,std::uint8_t width){
            return size>=offset+width/8U?memory.load(GuestAddress{input+offset},width):0;
        };
        const auto given_issuer=field(unit,bits),store_count=field(2*unit,32),store_list=field(3*unit,bits);
        const auto crl_store=field(4*unit,bits),when_at=field(5*unit,bits),timeout=field(6*unit,32);
        const bool freshness=field(6*unit+4,32)!=0;
        const auto limit=field(6*unit+8,32);
        const auto optional_fields=x86_?36U:64U;
        const auto now_at=field(optional_fields,bits),crl_info=field(optional_fields+unit,bits);
        const auto resync=field(optional_fields+2*unit,bits),chain_parameters=field(optional_fields+3*unit,bits);
        memory.store(GuestAddress{extra+8},bits,resync);
        memory.store(GuestAddress{extra+8+3*unit},bits,chain_parameters);
        const auto now=now_at?memory.load(GuestAddress{now_at},64):runtime_.system_filetime();
        const auto when=when_at?memory.load(GuestAddress{when_at},64):now;
        const auto target=scratch.allocate(8);
        if(!target)throw CertificateError{8};
        memory.store(GuestAddress{target},64,when);
        if(crl_info){
            const auto bytes=x86_?20U:40U;
            if(memory.load(GuestAddress{crl_info},32)<bytes)throw CertificateError{rev_invalid};
            memory.check(GuestAddress{crl_info},bytes,Access::Write);
            for(unsigned member=1;member<=3;++member)memory.store(GuestAddress{crl_info+member*unit},bits,0);
            memory.store(GuestAddress{crl_info+4*unit},32,0);
        }
        if(store_count>65536 || (store_count && !store_list) || (given_issuer && !certs.contexts.contains(given_issuer)))
            throw CertificateError{rev_invalid};
        const auto check_store=[&](std::uint64_t handle){
            const auto store=certs.stores.find(handle);
            if(store==certs.stores.end() || !store->second.references)throw CertificateError{rev_invalid};
        };
        if(crl_store)check_store(crl_store);
        std::vector<std::uint64_t> issuer_stores;
        for(std::uint64_t i=0;i<store_count;++i){
            const auto handle=memory.load(GuestAddress{store_list+i*unit},bits);
            check_store(handle);
            issuer_stores.push_back(handle);
        }
        const auto published_age=[&](std::uint64_t published){return (now-std::min(now,published))/10000000U;};
        const auto fresh=[&](std::uint64_t published){return !freshness || published_age(published)<limit;};
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(timeout?timeout:15000);
        const auto budget=[&]()->std::uint64_t{
            if(!(flags&cumulative_flag))return timeout;
            const auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
            return remaining>0?static_cast<std::uint64_t>(remaining):0;
        };
        const auto context_at=[&](std::uint32_t n){return memory.load(GuestAddress{arg(3)+std::uint64_t(n)*unit},bits);};
        auto check_one=[&](std::uint64_t subject_at,std::uint64_t explicit_issuer,bool output_details)->std::uint32_t{
            const auto found=certs.contexts.find(subject_at);
            if(found==certs.contexts.end())return rev_invalid;
            const auto subject=decode_certificate(found->second.der);
            const auto subject_store=found->second.store;
            std::vector<std::uint8_t> issuer_der;
            const auto choose_issuer=[&](const std::vector<std::uint8_t>& der){
                const auto candidate=decode_certificate(der);
                if(!revocation_issuer(subject.get(),candidate.get()))return false;
                issuer_der=der;
                return true;
            };
            const auto search_store=[&](std::uint64_t handle){
                for(const auto& item:store_entries(certs,handle))if(choose_issuer(*item.der))return true;
                return false;
            };
            if(explicit_issuer){
                const auto issuer=certs.contexts.find(explicit_issuer);
                if(issuer==certs.contexts.end())return rev_invalid;
                if(!choose_issuer(issuer->second.der))return rev_unavailable;
            }else{
                if(subject_store)search_store(subject_store);
                for(const auto handle:issuer_stores)if(issuer_der.empty())search_store(handle);
                if(!store_count && issuer_der.empty()){
                    for(const auto name:{u"CA",u"ROOT",u"MY"}){
                        const auto text=scratch.text(name);
                        if(!text)throw CertificateError{8};
                        for(const auto location:{0x10000U,0x20000U}){
                            if(!issuer_der.empty())break;
                            const auto store=nested_service(state,memory,"crypt32.dll","CertOpenStore",{10,0,0,location|0x8000U,text});
                            if(!store)continue;
                            try{search_store(store);}
                            catch(...){(void)nested_service(state,memory,"crypt32.dll","CertCloseStore",{store,0});throw;}
                            (void)nested_service(state,memory,"crypt32.dll","CertCloseStore",{store,0});
                        }
                        if(!issuer_der.empty())break;
                    }
                }
            }
            const auto has_locator=[&](std::uint64_t oid){
                return nested_service(state,memory,"cryptnet.dll","CryptGetObjectUrl",{oid,subject_at,0,0,slots,0,0,0}) &&
                       memory.load(GuestAddress{slots},32)>2*unit;
            };
            const bool has_ocsp=has_locator(9);
            if((flags&ocsp_flag) && !has_ocsp)return tvo_wrong_issuer;
            if(issuer_der.empty())return rev_unavailable;
            const auto issuer=decode_certificate(issuer_der);
            auto issuer_at=explicit_issuer;
            // 存放區只在第一次需要網路或快取查詢時建立暫時的客體發行者參照。
            const auto locate=[&](std::uint64_t oid,std::uint64_t locator,std::uint32_t options){
                const auto milliseconds=budget();
                if((flags&cumulative_flag) && !milliseconds && !(options&tvo_cache_only)){last_error_=tvo_offline;return std::uint64_t{0};}
                if(!issuer_at)issuer_at=create_certificate(memory,issuer_der);
                if(flags&cumulative_flag)options|=tvo_cumulative;
                const auto ok=nested_service(state,memory,"cryptnet.dll","CryptGetTimeValidObject",
                    {oid,locator,issuer_at,target,options,milliseconds,slots,0,extra});
                return ok?memory.load(GuestAddress{slots},bits):0;
            };
            const auto release_issuer=[&]{if(issuer_at && !explicit_issuer)(void)free_certificate(state,memory,issuer_at);};
            const auto retrieval_flags=(flags&cache_flag)?tvo_cache_only:0U;
            const auto lookup_failure=[&]{return last_error_==8?8U:tvo_offline;};
            std::uint32_t ocsp_error=0;
            try{
                if(has_ocsp){
                    std::unique_ptr<OCSP_CERTID,decltype(&OCSP_CERTID_free)> id(OCSP_cert_to_id(EVP_sha1(),subject.get(),issuer.get()),OCSP_CERTID_free);
                    if(!id)throw CertificateError{8};
                    for(auto options=retrieval_flags|tvo_ocsp_only;;options|=tvo_wire_only){
                        const auto response=locate(3,subject_at,options);
                        if(!response){ocsp_error=lookup_failure();break;}
                        OcspVerdict verdict;
                        try{
                            const auto bytes=blob(memory.load(GuestAddress{response+unit},bits));
                            // 上一層已驗證回應簽章。這裡讀取同一份回應的狀態與時間。
                            ocsp_error=tvo_check_ocsp(bytes,id.get(),issuer.get(),when,tvo_no_signature,&verdict);
                        }catch(...){(void)nested_service(state,memory,"crypt32.dll","CryptMemFree",{response});throw;}
                        (void)nested_service(state,memory,"crypt32.dll","CryptMemFree",{response});
                        if(ocsp_error)break;
                        if(!fresh(verdict.issued)){
                            ocsp_error=tvo_offline;
                            if(options&(tvo_cache_only|tvo_wire_only))break;
                            continue;
                        }
                        if(verdict.status==V_OCSP_CERTSTATUS_UNKNOWN){ocsp_error=tvo_wrong_issuer;break;}
                        age=static_cast<std::uint32_t>(std::min<std::uint64_t>(UINT32_MAX,published_age(verdict.issued)));
                        release_issuer();
                        if(verdict.status==V_OCSP_CERTSTATUS_REVOKED && verdict.revoked<=when){reason=verdict.reason;return rev_revoked;}
                        return 0;
                    }
                }
                if((flags&ocsp_flag) || (has_ocsp && (flags&no_failover_flag)) || ocsp_error==8){release_issuer();return ocsp_error;}

                struct List {
                    RevocationList object{nullptr,X509_CRL_free};
                    std::vector<std::uint8_t> der;
                } base,delta;
                const auto add_list=[&](List& result,const std::vector<std::uint8_t>& bytes,X509_CRL* previous,bool difference){
                    auto candidate=decode_crl(bytes);
                    if(!revocation_crl_covers(candidate.get(),subject.get()) ||
                       tvo_check_crl(candidate.get(),previous,subject.get(),issuer.get(),nullptr,when,0,difference))return;
                    const auto issued=revocation_crl_issued(candidate.get());
                    if(!fresh(issued))return;
                    if(result.object){
                        const auto prior=revocation_crl_issued(result.object.get());
                        if(issued<prior)return;
                        if(issued==prior){
                            const auto candidate_number=tvo_crl_number(candidate.get(),NID_crl_number);
                            const auto prior_number=tvo_crl_number(result.object.get(),NID_crl_number);
                            if(!candidate_number || (prior_number && BN_cmp(candidate_number.get(),prior_number.get())<=0))return;
                        }
                    }
                    result={std::move(candidate),bytes};
                };
                const auto list_store=crl_store?crl_store:subject_store;
                const auto local=list_store?store_entries(certs,list_store,0,true):std::vector<StoreEntry>{};
                for(const auto& item:local)add_list(base,*item.der,nullptr,false);
                const bool has_crl=has_locator(2);
                auto get_list=[&](List& result,std::uint64_t oid,std::uint64_t locator,X509_CRL* previous){
                    for(auto options=retrieval_flags;;options|=tvo_wire_only){
                        const auto fetched=locate(oid,locator,options);
                        if(!fetched){if(last_error_==8)throw CertificateError{8};break;}
                        try{add_list(result,certs.crl_contexts.at(fetched).der,previous,oid!=3);}
                        catch(...){(void)free_certificate(state,memory,fetched,true);throw;}
                        (void)free_certificate(state,memory,fetched,true);
                        if(result.object || (options&(tvo_cache_only|tvo_wire_only)))break;
                    }
                };
                if(!base.object && has_crl)get_list(base,3,subject_at,nullptr);
                if(!base.object){release_issuer();return has_crl?tvo_offline:ocsp_error?ocsp_error:rev_unavailable;}
                for(const auto& item:local)add_list(delta,*item.der,base.object.get(),true);
                if(!delta.object && has_locator(6))get_list(delta,4,subject_at,base.object.get());
                if(!delta.object && X509_CRL_get_ext_by_NID(base.object.get(),NID_freshest_crl,-1)>=0){
                    const auto pair=scratch.allocate(2*unit);
                    if(!pair)throw CertificateError{8};
                    const auto base_at=create_certificate(memory,base.der,0,0,0,0,true);
                    try{
                        memory.store(GuestAddress{pair},bits,subject_at);
                        memory.store(GuestAddress{pair+unit},bits,base_at);
                        get_list(delta,5,pair,base.object.get());
                    }catch(...){(void)free_certificate(state,memory,base_at,true);throw;}
                    (void)free_certificate(state,memory,base_at,true);
                }
                const auto delta_reason=revocation_crl_reason(delta.object.get(),subject.get(),when);
                const auto base_reason=revocation_crl_reason(base.object.get(),subject.get(),when);
                const auto revoked=delta_reason?(*delta_reason==CRL_REASON_REMOVE_FROM_CRL?std::optional<std::uint32_t>{}:delta_reason):base_reason;
                if(crl_info && (output_details || revoked)){
                    std::uint64_t base_at=0,delta_at=0;
                    try{
                        base_at=create_certificate(memory,base.der,0,0,0,0,true);
                        if(delta.object)delta_at=create_certificate(memory,delta.der,0,0,0,0,true);
                        const auto match=delta_reason?delta_at:base_reason?base_at:0;
                        if(match && !nested_service(state,memory,"crypt32.dll","CertFindCertificateInCRL",{subject_at,match,0,0,slots}))
                            throw CertificateError{last_error_};
                        memory.store(GuestAddress{crl_info+unit},bits,base_at);
                        memory.store(GuestAddress{crl_info+2*unit},bits,delta_at);
                        memory.store(GuestAddress{crl_info+3*unit},bits,match?memory.load(GuestAddress{slots},bits):0);
                        memory.store(GuestAddress{crl_info+4*unit},32,delta_reason.has_value());
                    }catch(...){(void)free_certificate(state,memory,base_at,true);(void)free_certificate(state,memory,delta_at,true);throw;}
                }
                age=static_cast<std::uint32_t>(std::min<std::uint64_t>(UINT32_MAX,published_age(revocation_crl_issued(delta.object?delta.object.get():base.object.get()))));
                reason=revoked.value_or(0);
                release_issuer();
                return revoked?rev_revoked:0;
            }catch(...){release_issuer();throw;}
        };
        for(;index<u32(2);++index){
            age.reset();reason=0;
            const bool last=index+1==u32(2);
            const auto explicit_issuer=(flags&chain_flag) && !last?context_at(index+1):given_issuer;
            error=check_one(context_at(index),explicit_issuer,last);
            if(error)break;
        }
    }catch(const CertificateError& failure){error=failure.code;}
    catch(const MemoryFault&){error=rev_invalid;}
    catch(const std::bad_alloc&){error=8;}
    if(error){
        memory.store(GuestAddress{output+4},32,index);
        memory.store(GuestAddress{output+8},32,error);
        memory.store(GuestAddress{output+12},32,reason);
        last_error_=error;
    }
    if(status_size>=24 && age){
        memory.store(GuestAddress{output+16},32,1);
        memory.store(GuestAddress{output+20},32,*age);
    }
    arg.return_to(state,!error);
    return std::nullopt;
}
