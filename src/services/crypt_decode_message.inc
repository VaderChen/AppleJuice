// CryptDecodeMessage（由 windows_certificates.cpp 的 invoke_certificate 引入）：
// (dwMsgTypeFlags, pDecryptPara, pVerifyPara, dwSignerIndex, pbEncodedBlob, cbEncodedBlob, dwPrevInnerContentType,
//  pdwMsgType, pdwInnerContentType, pbDecoded, pcbDecoded, ppXchgCert, ppSignerCert)
// 先解出訊息型別（CMSG_DATA 1、SIGNED 2、ENVELOPED 3、SIGNED_AND_ENVELOPED 4、HASHED 5），型別不在 dwMsgTypeFlags（1 << 型別）時為
// CRYPT_E_UNEXPECTED_MSG_TYPE。DATA 直接輸出內容；SIGNED 交給 CryptVerifyMessageSignature（含 pfnGetSignerCertificate 回呼）、ENVELOPED 交給
// CryptDecryptMessage、HASHED 交給 CryptVerifyMessageHash（以 pVerifyPara 的編碼與 CSP 組成 CRYPT_HASH_MESSAGE_PARA），經客體匯出呼叫以保留回呼。
// pdwInnerContentType 為內層內容型別（非 PKCS #7 型別的內層視為 CMSG_DATA）。巢狀訊息（dwPrevInnerContentType 非 0）的輸入若不是完整 ContentInfo，
// 依該型別補上 ContentInfo 外層再解。限制：SIGNED_AND_ENVELOPED（PKCS #7 signedAndEnvelopedData）與 CMSG_ENCRYPTED 回 CRYPT_E_INVALID_MSG_TYPE。
if(symbol=="CryptDecodeMessage"){
    // 續行完成後會重新進入本服務取回結果：重播時不可再清除輸出（內層交回的 ppSignerCert／ppXchgCert）或重新讀取、解析輸入。
    if(service_callback::completed(this,threads_.current,service.symbol,state))
        return nested_continuation(state,memory,service.symbol,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{throw HostCallFault("服務續行重播不應重新解碼訊息");});
    const auto mask=u32(0),index=u32(3),blob_size=u32(5),previous=u32(6);
    if(!arg(4) || !blob_size)throw CertificateError{0x80070057U};if(previous>6)throw CertificateError{0x80070057U};
    if(arg(10))memory.check(GuestAddress{arg(10)},4,Access::Write);else if(arg(9))throw CertificateError{87};
    for(const unsigned slot:{7U,8U})if(arg(slot)){memory.check(GuestAddress{arg(slot)},4,Access::Write);memory.store(GuestAddress{arg(slot)},32,0);}
    for(const unsigned slot:{11U,12U})if(arg(slot)){memory.check(GuestAddress{arg(slot)},unit,Access::Write);memory.store(GuestAddress{arg(slot)},bits,0);}
    if(blob_size>output_limit)throw CertificateError{8};
    std::vector<std::uint8_t> message(blob_size);memory.read(GuestAddress{arg(4)},message);
    const auto content_info_oid=[](std::uint32_t type){std::vector<std::uint8_t> oid{0x06,0x09,0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x07,static_cast<std::uint8_t>(type)};return oid;};
    const auto parse=[](std::span<const std::uint8_t> bytes)->SignedMessage{
        const auto* cursor=bytes.data();SignedMessage parsed(d2i_PKCS7(nullptr,&cursor,static_cast<long>(bytes.size())),PKCS7_free);
        if(!parsed || cursor!=bytes.data()+bytes.size()){ERR_clear_error();return SignedMessage(nullptr,PKCS7_free);}return parsed;
    };
    bool wrapped=false;
    if(previous==1){
        // 內層為 CMSG_DATA：內容本身就是資料。
        if(!(mask&2U))throw CertificateError{0x8009200aU};
        if(arg(7))memory.store(GuestAddress{arg(7)},32,1);if(arg(8))memory.store(GuestAddress{arg(8)},32,1);
        if(arg(10)){const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(10)},32));memory.store(GuestAddress{arg(10)},32,message.size());
            if(arg(9)){if(capacity<message.size())throw CertificateError{234};memory.write(GuestAddress{arg(9)},message);}}
        result=1;arg.return_to(state,result);return std::nullopt;
    }
    auto parsed=parse(message);
    if(!parsed && previous){
        auto inner=content_info_oid(previous);const auto explicit_content=der_object(0,message,true,V_ASN1_CONTEXT_SPECIFIC);inner.insert(inner.end(),explicit_content.begin(),explicit_content.end());
        message=der_container(V_ASN1_SEQUENCE,inner);parsed=parse(message);wrapped=true;
    }
    if(!parsed)throw CertificateError{0x8009310bU}; // CRYPT_E_ASN1_BADTAG
    const auto pkcs7_type=[](const ASN1_OBJECT* object)->std::uint32_t{
        switch(object?OBJ_obj2nid(object):NID_undef){
        case NID_pkcs7_data:return 1;case NID_pkcs7_signed:return 2;case NID_pkcs7_enveloped:return 3;case NID_pkcs7_signedAndEnveloped:return 4;
        case NID_pkcs7_digest:return 5;case NID_pkcs7_encrypted:return 6;default:return 0;}
    };
    const auto type=pkcs7_type(parsed->type);if(!type)throw CertificateError{0x80091004U};
    if(!(mask&(1U<<type)))throw CertificateError{0x8009200aU}; // CRYPT_E_UNEXPECTED_MSG_TYPE
    if(type==4 || type==6)throw CertificateError{0x80091004U};
    std::uint32_t inner=1;
    if(type==2 && parsed->d.sign && parsed->d.sign->contents)inner=pkcs7_type(parsed->d.sign->contents->type);
    else if(type==3 && parsed->d.enveloped && parsed->d.enveloped->enc_data)inner=pkcs7_type(parsed->d.enveloped->enc_data->content_type);
    else if(type==5 && parsed->d.digest && parsed->d.digest->contents)inner=pkcs7_type(parsed->d.digest->contents->type);
    if(!inner)inner=1;
    if(arg(7))memory.store(GuestAddress{arg(7)},32,type);if(arg(8))memory.store(GuestAddress{arg(8)},32,inner);
    if(type==1){
        const auto* data=parsed->d.data;const auto size=data?static_cast<std::size_t>(ASN1_STRING_length(data)):0;
        if(arg(10)){const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(10)},32));memory.store(GuestAddress{arg(10)},32,size);
            if(arg(9)){if(capacity<size)throw CertificateError{234};if(size)memory.write(GuestAddress{arg(9)},std::span(ASN1_STRING_get0_data(data),size));}}
        result=1;arg.return_to(state,result);return std::nullopt;
    }
    if(type==2 && !arg(2))throw CertificateError{0x80070057U};
    if(type==3 && !arg(1))throw CertificateError{0x80070057U};
    if(type==5 && (!arg(2) || static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32))<8+unit))throw CertificateError{0x80070057U};
    const auto target=resolve("crypt32.dll",type==2?"CryptVerifyMessageSignature":type==3?"CryptDecryptMessage":"CryptVerifyMessageHash").value;
    if(!target)throw CertificateError{0x80091004U};
    const auto decrypt_para=arg(1),verify_para=arg(2),source=arg(4),decoded=arg(9),decoded_size=arg(10),exchange=arg(11),signer=arg(12);
    const auto bytes=wrapped?message:std::vector<std::uint8_t>{};const bool small=x86_;
    return nested_continuation(state,memory,service.symbol,[this,service,type,target,index,decrypt_para,verify_para,source,blob_size,decoded,decoded_size,exchange,signer,bytes,small](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const unsigned unit_size=small?4:8;const auto width=static_cast<std::uint8_t>(unit_size*8);
        // 包上外層的輸入另存一份客體複本；HASHED 另配置 CRYPT_HASH_MESSAGE_PARA（cbSize、編碼、hCryptProv，其餘為 0）。
        const std::uint64_t para_size=type==5?8+5*unit_size:0;const auto block=bytes.empty() && !para_size?0:allocate_heap(m,bytes.size()+para_size+8);
        if((!bytes.empty() || para_size) && !block){last_error_=8;call.return_to(s,0);co_return std::nullopt;}
        const auto para=block;std::uint64_t input=source,size=blob_size;
        if(para_size){m.fill(GuestAddress{para},0,para_size);m.store(GuestAddress{para},32,para_size);m.store(GuestAddress{para+4},32,m.load(GuestAddress{verify_para+4},32));
            m.store(GuestAddress{para+8},width,m.load(GuestAddress{verify_para+8},width));}
        if(!bytes.empty()){input=block+para_size;size=bytes.size();m.write(GuestAddress{input},bytes);}
        std::uint64_t value=0;
        if(type==2)value=co_await service_callback::call_value(target,{verify_para,index,input,size,decoded,decoded_size,signer});
        else if(type==3)value=co_await service_callback::call_value(target,{decrypt_para,input,size,decoded,decoded_size,exchange});
        else value=co_await service_callback::call_value(target,{para,input,size,decoded,decoded_size,0,0});
        if(block){const auto saved=last_error_;(void)free_heap(m,block,s);last_error_=saved;}
        call.return_to(s,value&UINT32_MAX);co_return std::nullopt;
    });
}
// CryptExportPKCS8(hCryptProv, dwKeySpec, pszPrivateKeyObjId, dwFlags, pvAuxInfo, pbPrivateKeyBlob, pcbPrivateKeyBlob)：
// 以未加密的 PKCS #8 PrivateKeyInfo（DER）匯出 CSP 金鑰；pszPrivateKeyObjId 須為 szOID_RSA_RSA，金鑰須以 CRYPT_EXPORTABLE 建立（否則 NTE_BAD_KEY_STATE）。
// dwFlags 接受 0 與 8；pvAuxInfo 保留。pbPrivateKeyBlob 為 NULL 時只回傳大小，不足時為 ERROR_MORE_DATA。
if(symbol=="CryptExportPKCS8"){
    if(!arg(6) || arg(4) || (u32(3)&~8U))throw CertificateError{0x80070057U};
    if(!runtime_.crypt_providers.contains(arg(0)))throw CertificateError{6};
    if(!arg(2) || read_ansi(memory,arg(2),128)!="1.2.840.113549.1.1.1")throw CertificateError{0x80090008U}; // NTE_BAD_ALGID
    const auto spec=u32(1);if(spec!=1 && spec!=2)throw CertificateError{0x80090008U};
    const auto found=runtime_.legacy_crypto_user_keys.find({arg(0),spec});if(found==runtime_.legacy_crypto_user_keys.end() || !found->second.private_key)throw CertificateError{0x8009000dU};
    if(!found->second.exportable)throw CertificateError{0x8009000bU};
    cng::Key key(nullptr,EVP_PKEY_free);try{key=cng::decode(found->second.der,true);}catch(const cng::Error& error){throw CertificateError{error.code};}
    if(!EVP_PKEY_is_a(key.get(),"RSA"))throw CertificateError{0x80090008U};
    std::unique_ptr<PKCS8_PRIV_KEY_INFO,decltype(&PKCS8_PRIV_KEY_INFO_free)> info(EVP_PKEY2PKCS8(key.get()),PKCS8_PRIV_KEY_INFO_free);
    if(!info){ERR_clear_error();throw CertificateError{8};}
    auto der=encoded(info.get(),i2d_PKCS8_PRIV_KEY_INFO);
    const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(6)},32));memory.check(GuestAddress{arg(6)},4,Access::Write);
    memory.store(GuestAddress{arg(6)},32,der.size());
    if(arg(5)){if(capacity<der.size()){OPENSSL_cleanse(der.data(),der.size());throw CertificateError{234};}memory.write(GuestAddress{arg(5)},der);}
    OPENSSL_cleanse(der.data(),der.size());result=1;arg.return_to(state,result);return std::nullopt;
}
