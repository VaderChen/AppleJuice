constexpr std::uint32_t tvo_cache_only=2,tvo_wire_only=4,tvo_no_cache=8,tvo_no_signature=0x100,
    tvo_no_time=0x200,tvo_freshness=0x400,tvo_cumulative=0x800,tvo_ocsp_only=0x01000000;
constexpr std::uint32_t tvo_not_found=0x80092004U,tvo_offline=0x80092013U,tvo_wrong_issuer=0x80092014U,
    tvo_bad_signature=0x80096004U,tvo_stale=0x800b0101U;
constexpr std::string_view tvo_prefix="cryptnet:tvo:";
constexpr std::string_view tvo_object_header="X-Cryptnet-Crl";
constexpr std::string_view tvo_base_header="X-Cryptnet-Base";

std::string tvo_digest_text(std::span<const std::uint8_t> digest){
    constexpr char digits[]="0123456789abcdef";
    std::string result;
    result.reserve(digest.size()*2);
    for(const auto byte:digest){result.push_back(digits[byte>>4]);result.push_back(digits[byte&15]);}
    return result;
}
std::string tvo_fingerprint(std::span<const std::uint8_t> data){
    return tvo_digest_text(certificate_digest(data,EVP_sha256()));
}
// 各欄位在雜湊前包含長度，且簽署者和清單用途的順序已正規化。
void tvo_hash_field(CryptoHash& hash,std::span<const std::uint8_t> data){
    std::array<std::uint8_t,8> length{};
    for(unsigned i=0;i<length.size();++i)length[i]=static_cast<std::uint8_t>(std::uint64_t{data.size()}>>(8*i));
    hash.update(length);
    hash.update(data);
}
std::string tvo_ctl_origin(const CtlDescription& description,PKCS7* message,bool explicit_issuer){
    CryptoHash hash("SHA256",false,{});
    tvo_hash_field(hash,description.identifier);
    for(const auto& usage:description.usages)
        tvo_hash_field(hash,{reinterpret_cast<const std::uint8_t*>(usage.data()),usage.size()});
    if(!explicit_issuer){
        for(const auto& [name,serial]:ctl_signer_ids(message)){
            tvo_hash_field(hash,name);
            tvo_hash_field(hash,serial);
        }
    }
    return tvo_digest_text(hash.digest());
}
using CrlNumber=std::unique_ptr<BIGNUM,decltype(&BN_free)>;
CrlNumber tvo_crl_number(X509_CRL* crl,int nid){
    int status=-1;
    std::unique_ptr<ASN1_INTEGER,decltype(&ASN1_INTEGER_free)> number(
        static_cast<ASN1_INTEGER*>(X509_CRL_get_ext_d2i(crl,nid,&status,nullptr)),ASN1_INTEGER_free);
    if(!number && status!=-1){ERR_clear_error();throw CertificateError{0x8009310bU};}
    CrlNumber result(number?ASN1_INTEGER_to_BN(number.get(),nullptr):nullptr,BN_free);
    if(number && !result)throw CertificateError{8};
    if(result && BN_is_negative(result.get()))throw CertificateError{0x8009310bU};
    return result;
}
std::span<const std::uint8_t> tvo_crl_distribution(X509_CRL* crl){
    const auto index=X509_CRL_get_ext_by_NID(crl,NID_issuing_distribution_point,-1);
    return index<0?std::span<const std::uint8_t>{}:asn1_string_bytes(X509_EXTENSION_get_data(X509_CRL_get_ext(crl,index)));
}
std::uint32_t tvo_check_time(std::uint64_t first,std::uint64_t last,std::uint64_t target,std::uint32_t flags){
    if(flags&tvo_no_time)return 0;
    if(last && last<first)return tvo_stale;
    if(flags&tvo_freshness)return first<target?tvo_stale:0;
    return first>target || (last && target>last)?tvo_stale:0;
}
std::uint32_t tvo_check_crl(X509_CRL* crl,X509_CRL* base,X509* subject,X509* issuer,
                            const BIGNUM* minimum,std::uint64_t target,std::uint32_t flags,bool delta){
    if(crl_is_delta(crl)!=delta)return tvo_not_found;
    if(!same_certificate_name(X509_CRL_get_issuer(crl),X509_get_issuer_name(subject)))return tvo_wrong_issuer;
    if(issuer){
        if(!same_certificate_name(X509_CRL_get_issuer(crl),X509_get_subject_name(issuer)))return tvo_wrong_issuer;
        if(!(flags&tvo_no_signature) && X509_CRL_verify(crl,X509_get0_pubkey(issuer))!=1){
            ERR_clear_error();return tvo_bad_signature;
        }
    }
    const auto* next=X509_CRL_get0_nextUpdate(crl);
    const auto time_error=tvo_check_time(certificate_time(X509_CRL_get0_lastUpdate(crl)),next?certificate_time(next):0,target,flags);
    if(time_error)return time_error;
    if(delta || minimum || base){
        const auto number=tvo_crl_number(crl,NID_crl_number);
        const auto indicator=tvo_crl_number(crl,NID_delta_crl);
        const auto base_number=base?tvo_crl_number(base,NID_crl_number):CrlNumber(nullptr,BN_free);
        if(minimum && (!number || BN_cmp(delta && indicator?indicator.get():number.get(),minimum)<0))return tvo_stale;
        if(delta && (!number || !indicator || BN_cmp(number.get(),indicator.get())<=0))return tvo_not_found;
        if(base && (!base_number || BN_cmp(indicator.get(),base_number.get())>0 || BN_cmp(number.get(),base_number.get())<=0 ||
            !same_certificate_name(X509_CRL_get_issuer(crl),X509_CRL_get_issuer(base)) ||
            !std::ranges::equal(tvo_crl_distribution(crl),tvo_crl_distribution(base))))return tvo_not_found;
    }
    return 0;
}
std::vector<std::uint8_t> tvo_ocsp_request(OCSP_CERTID* identifier){
    std::unique_ptr<OCSP_REQUEST,decltype(&OCSP_REQUEST_free)> request(OCSP_REQUEST_new(),OCSP_REQUEST_free);
    std::unique_ptr<OCSP_CERTID,decltype(&OCSP_CERTID_free)> copy(OCSP_CERTID_dup(identifier),OCSP_CERTID_free);
    if(!request || !copy || !OCSP_request_add0_id(request.get(),copy.get()))throw CertificateError{8};
    (void)copy.release();
    return encoded(request.get(),i2d_OCSP_REQUEST);
}
std::string tvo_ocsp_get_url(std::string_view locator,std::span<const std::uint8_t> request){
    const auto query=locator.find('?');
    auto address=std::string(locator.substr(0,query));
    if(!address.ends_with('/'))address+='/';
    for(const auto c:crypto_base64_encode(request)){
        if(c=='/')address+="%2F";
        else if(c=='+')address+="%2B";
        else if(c=='=')address+="%3D";
        else address+=c;
    }
    if(query!=locator.npos)address+=locator.substr(query);
    return address;
}
struct OcspVerdict {
    int status=V_OCSP_CERTSTATUS_UNKNOWN;
    std::uint32_t reason=0;
    std::uint64_t issued=0,revoked=0;
};
std::uint32_t tvo_check_ocsp(std::span<const std::uint8_t> bytes,OCSP_CERTID* identity,X509* issuer,
                             std::uint64_t target,std::uint32_t flags,OcspVerdict* verdict=nullptr){
    if(bytes.empty())return tvo_not_found;
    const auto* cursor=bytes.data();
    std::unique_ptr<OCSP_RESPONSE,decltype(&OCSP_RESPONSE_free)> response(
        d2i_OCSP_RESPONSE(nullptr,&cursor,static_cast<long>(bytes.size())),OCSP_RESPONSE_free);
    if(!response || cursor!=bytes.data()+bytes.size()){
        ERR_clear_error();return tvo_not_found;
    }
    if(OCSP_response_status(response.get())!=OCSP_RESPONSE_STATUS_SUCCESSFUL)return tvo_offline;
    std::unique_ptr<OCSP_BASICRESP,decltype(&OCSP_BASICRESP_free)> message(
        OCSP_response_get1_basic(response.get()),OCSP_BASICRESP_free);
    if(!message){ERR_clear_error();return tvo_not_found;}
    int status=0,reason=0;
    ASN1_GENERALIZEDTIME* first=nullptr;
    ASN1_GENERALIZEDTIME* last=nullptr;
    ASN1_GENERALIZEDTIME* revoked=nullptr;
    if(!OCSP_resp_find_status(message.get(),identity,&status,&reason,&revoked,&first,&last) || !first)
        return tvo_wrong_issuer;
    const auto issued=certificate_time(first);
    const auto time_error=tvo_check_time(issued,last?certificate_time(last):0,target,flags);
    if(time_error)return time_error;
    if(verdict)*verdict={status,static_cast<std::uint32_t>(std::max(0,reason)),issued,revoked?certificate_time(revoked):0};
    if(flags&tvo_no_signature)return 0;

    std::unique_ptr<X509_STORE,decltype(&X509_STORE_free)> trust(X509_STORE_new(),X509_STORE_free);
    const auto free_stack=[](STACK_OF(X509)* stack){sk_X509_free(stack);};
    std::unique_ptr<STACK_OF(X509),decltype(free_stack)> supplied(sk_X509_new_null(),free_stack);
    if(!trust || !supplied || !sk_X509_push(supplied.get(),issuer) || X509_STORE_add_cert(trust.get(),issuer)!=1)
        throw CertificateError{8};
    auto* policy=X509_STORE_get0_param(trust.get());
    if(!X509_VERIFY_PARAM_set_flags(policy,X509_V_FLAG_PARTIAL_CHAIN))throw CertificateError{8};
    if(flags&tvo_no_time){
        if(!X509_VERIFY_PARAM_set_flags(policy,X509_V_FLAG_NO_CHECK_TIME))throw CertificateError{8};
    }else X509_VERIFY_PARAM_set_time(policy,static_cast<std::time_t>(static_cast<std::int64_t>(target/10000000)-11644473600LL));
    const auto verified=OCSP_basic_verify(message.get(),supplied.get(),trust.get(),0);
    ERR_clear_error();
    return verified==1?0U:tvo_bad_signature;
}
