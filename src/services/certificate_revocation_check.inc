constexpr std::uint32_t rev_invalid=0x80070057U,rev_revoked=0x80092010U,
    rev_no_provider=0x80092011U,rev_unavailable=0x80092012U;

bool revocation_issuer(X509* subject,X509* issuer){
    if(X509_check_issued(issuer,subject)!=X509_V_OK)return false;
    const auto valid=X509_verify(subject,X509_get0_pubkey(issuer))==1;
    ERR_clear_error();
    return valid;
}

bool revocation_crl_covers(X509_CRL* crl,X509* subject){
    int present=-1;
    std::unique_ptr<ISSUING_DIST_POINT,decltype(&ISSUING_DIST_POINT_free)> scope(
        static_cast<ISSUING_DIST_POINT*>(X509_CRL_get_ext_d2i(crl,NID_issuing_distribution_point,&present,nullptr)),
        ISSUING_DIST_POINT_free);
    if(!scope){ERR_clear_error();return present==-1;}
    // 部分原因或間接 CRL 無法用單份清單判定完整狀態。
    if(scope->indirectCRL || scope->onlysomereasons || scope->onlyattr)return false;
    const bool ca=X509_check_ca(subject)>0;
    if((scope->onlyCA && !ca) || (scope->onlyuser && ca))return false;
    if(!scope->distpoint)return true;
    std::unique_ptr<CRL_DIST_POINTS,decltype(&CRL_DIST_POINTS_free)> points(
        static_cast<CRL_DIST_POINTS*>(X509_get_ext_d2i(subject,NID_crl_distribution_points,nullptr,nullptr)),
        CRL_DIST_POINTS_free);
    if(!points){ERR_clear_error();return false;}
    for(int i=0;i<sk_DIST_POINT_num(points.get());++i){
        const auto* point=sk_DIST_POINT_value(points.get(),i);
        if(!point->CRLissuer && !point->reasons && distribution_point_names_match(point->distpoint,scope->distpoint))return true;
    }
    return false;
}

std::optional<std::uint32_t> revocation_crl_reason(X509_CRL* crl,X509* subject,std::uint64_t when){
    X509_REVOKED* entry=nullptr;
    if(!crl || !X509_CRL_get0_by_serial(crl,&entry,X509_get0_serialNumber(subject)) || !entry ||
       certificate_time(X509_REVOKED_get0_revocationDate(entry))>when)return std::nullopt;
    std::unique_ptr<ASN1_ENUMERATED,decltype(&ASN1_ENUMERATED_free)> reason(
        static_cast<ASN1_ENUMERATED*>(X509_REVOKED_get_ext_d2i(entry,NID_crl_reason,nullptr,nullptr)),ASN1_ENUMERATED_free);
    ERR_clear_error();
    return reason?static_cast<std::uint32_t>(std::max(0L,ASN1_ENUMERATED_get(reason.get()))):0U;
}

std::uint64_t revocation_crl_issued(X509_CRL* crl){return certificate_time(X509_CRL_get0_lastUpdate(crl));}
