using MessageSignerInfo=std::unique_ptr<PKCS7_SIGNER_INFO,decltype(&PKCS7_SIGNER_INFO_free)>;

MessageSignerInfo decode_signer_info(std::span<const std::uint8_t> bytes){
    const auto* cursor=bytes.data();
    MessageSignerInfo signer(d2i_PKCS7_SIGNER_INFO(nullptr,&cursor,static_cast<long>(bytes.size())),PKCS7_SIGNER_INFO_free);
    if(!signer || cursor!=bytes.data()+bytes.size() || !signer->issuer_and_serial){
        ERR_clear_error();
        throw CertificateError{0x8009310bU};
    }
    return signer;
}

PKCS7_SIGNER_INFO* message_signer_at(PKCS7* message,std::uint32_t index){
    auto* signers=PKCS7_get_signer_info(message);
    if(!signers || index>=static_cast<unsigned>(sk_PKCS7_SIGNER_INFO_num(signers)))
        throw CertificateError{0x80091008U};
    return sk_PKCS7_SIGNER_INFO_value(signers,static_cast<int>(index));
}

bool matches_signer_certificate(const PKCS7_SIGNER_INFO* signer,const X509* cert){
    return X509_NAME_cmp(X509_get_issuer_name(cert),signer->issuer_and_serial->issuer)==0 &&
           ASN1_INTEGER_cmp(X509_get0_serialNumber(cert),signer->issuer_and_serial->serial)==0;
}

std::uint32_t verify_countersigner(PKCS7_SIGNER_INFO* original,PKCS7_SIGNER_INFO* counter,EVP_PKEY* key){
    if(!key || !counter->digest_alg || !counter->digest_enc_alg)return 0x80091002U;
    const auto digest=OBJ_obj2nid(counter->digest_alg->algorithm);
    const auto signature=OBJ_obj2nid(counter->digest_enc_alg->algorithm);
    const auto key_type=EVP_PKEY_get_base_id(key);
    int signature_digest{},signature_key{};
    if(!((signature==NID_rsaEncryption && key_type==EVP_PKEY_RSA) ||
         (signature==NID_dsa && key_type==EVP_PKEY_DSA) ||
         (OBJ_find_sigid_algs(signature,&signature_digest,&signature_key) && signature_digest==digest &&
          EVP_PKEY_type(signature_key)==key_type && key_type!=EVP_PKEY_RSA_PSS)))
        return 0x80091002U;
    // PKCS#9 副簽章的輸入由父簽章 OCTET STRING 的內容組成。
    return verify_message_info(counter,key,signature_bytes(original),true);
}

MessageAttribute create_countersignature(PKCS7_SIGNER_INFO* original,const std::vector<MessageSignerInput>& signers,
                                          bool size_only){
    MessageAttribute attribute{"1.2.840.113549.1.9.6",{}};
    const auto content=signature_bytes(original);
    for(const auto& signer:signers){
        auto cert=signer_identity(signer.issuer,signer.serial);
        MessageSignerInfo info(PKCS7_SIGNER_INFO_new(),PKCS7_SIGNER_INFO_free);
        if(!info)throw CertificateError{8};
        if(!PKCS7_SIGNER_INFO_set(info.get(),cert.get(),signer.key.get(),signer.md)){
            ERR_clear_error();
            throw CertificateError{0x80090008U};
        }
        sign_message_info(info.get(),signer,content,nullptr,size_only);
        attribute.values.push_back(encoded(info.get(),i2d_PKCS7_SIGNER_INFO));
    }
    return attribute;
}

std::vector<MessageSignerInfo> message_countersignatures(PKCS7_SIGNER_INFO* original){
    std::vector<MessageSignerInfo> counters;
    for(int i=0;i<sk_X509_ATTRIBUTE_num(original->unauth_attr);++i){
        auto* attribute=sk_X509_ATTRIBUTE_value(original->unauth_attr,i);
        if(OBJ_obj2nid(X509_ATTRIBUTE_get0_object(attribute))!=NID_pkcs9_countersignature)continue;
        const auto count=X509_ATTRIBUTE_count(attribute);
        if(count<=0 || counters.size()+static_cast<unsigned>(count)>4096)throw CertificateError{0x80091005U};
        for(int n=0;n<count;++n){
            const auto* value=X509_ATTRIBUTE_get0_type(attribute,n);
            if(!value || value->type!=V_ASN1_SEQUENCE || ASN1_STRING_length(value->value.sequence)<=0)
                throw CertificateError{0x80091005U};
            const auto* bytes=ASN1_STRING_get0_data(value->value.sequence);
            const auto size=static_cast<std::size_t>(ASN1_STRING_length(value->value.sequence));
            counters.push_back(decode_signer_info({bytes,size}));
        }
    }
    return counters;
}
