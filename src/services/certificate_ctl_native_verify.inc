struct CtlSigner {
    Certificate certificate{nullptr,X509_free};
    std::uint32_t index{};
};
CtlSigner verified_ctl_signer(PKCS7* message,std::span<const std::uint8_t> content,
                             std::span<const Certificate> external,bool use_embedded,X509* previous=nullptr){
    const auto* infos=PKCS7_get_signer_info(message);
    const auto count=infos?sk_PKCS7_SIGNER_INFO_num(infos):0;
    if(count>4096)throw CertificateError{8};
    const auto* embedded=use_embedded?message->d.sign->cert:nullptr;
    const auto certificate_count=embedded?sk_X509_num(embedded):0;
    if(certificate_count>4096)throw CertificateError{8};
    for(int index=0;index<count;++index){
        const auto* info=sk_PKCS7_SIGNER_INFO_value(infos,index);
        const auto valid=[&](X509* certificate){
            if(!pkcs7_signer_matches(info,certificate))return false;
            cng::Key key(X509_get_pubkey(certificate),EVP_PKEY_free);
            return key && !verify_pkcs7_signer(message,index,key.get(),content);
        };
        X509* certificate=nullptr;
        if(previous){
            if(valid(previous))certificate=previous;
        }else{
            for(int i=0;i<certificate_count && !certificate;++i)
                if(auto* candidate=sk_X509_value(embedded,i);valid(candidate))certificate=candidate;
            if(!certificate){
                const auto found=std::ranges::find_if(external,[&](const auto& candidate){return valid(candidate.get());});
                if(found!=external.end())certificate=found->get();
            }
        }
        if(certificate){
            if(!X509_up_ref(certificate))throw CertificateError{8};
            return {Certificate(certificate,X509_free),static_cast<std::uint32_t>(index)};
        }
    }
    return {};
}
