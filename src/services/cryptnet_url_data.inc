enum class UrlEncoding { AlternativeName, AuthorityAccess, DistributionPoints, CrossCertificate };
struct CertificateUrls {
    std::vector<std::string> urls;
    std::vector<std::uint32_t> groups;
    std::uint32_t sync_delta{};
    bool present{};
};
constexpr std::string_view next_update_oid="1.3.6.1.4.1.311.10.2";
constexpr std::string_view authority_access_oid="1.3.6.1.5.5.7.1.1";
std::span<const std::uint8_t> asn1_string_bytes(const ASN1_STRING* value){
    const int length=value?ASN1_STRING_length(value):0;
    if(length<=0)return {};
    return {ASN1_STRING_get0_data(value),static_cast<std::size_t>(length)};
}
std::optional<std::string> url_from_general_name(const GENERAL_NAME* name,std::string_view prefix={}){
    if(!name || name->type!=GEN_URI)return std::nullopt;
    const auto bytes=asn1_string_bytes(name->d.uniformResourceIdentifier);
    if(bytes.empty() || bytes.size()>4096 || std::ranges::any_of(bytes,[](std::uint8_t c){return c<32 || c>=127;}))
        return std::nullopt;
    auto text=std::string(prefix);
    text.append(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    return text;
}
void add_url_group(CertificateUrls& output,const GENERAL_NAMES* names,bool grouped){
    const auto count=names?sk_GENERAL_NAME_num(names):0;
    const auto before=output.urls.size();
    for(int i=0;i<count;++i){
        if(output.urls.size()>=4096)throw CertificateError{8};
        if(auto url=url_from_general_name(sk_GENERAL_NAME_value(names,i)))output.urls.push_back(std::move(*url));
    }
    if(grouped && output.urls.size()!=before)output.groups.push_back(static_cast<std::uint32_t>(output.urls.size()-before));
}
void read_url_encoding(CertificateUrls& output,std::span<const std::uint8_t> data,
                       UrlEncoding kind,std::string_view method={},std::string_view prefix={}){
    if(data.empty())return;
    const auto* cursor=data.data();
    const auto* end=cursor+data.size();
    const auto length=static_cast<long>(data.size());
    const auto check=[&](bool valid){
        if(!valid || cursor!=end){ERR_clear_error();throw CertificateError{0x8009310bU};}
        output.present=true;
    };
    if(kind==UrlEncoding::AlternativeName){
        std::unique_ptr<GENERAL_NAMES,decltype(&GENERAL_NAMES_free)> names(d2i_GENERAL_NAMES(nullptr,&cursor,length),GENERAL_NAMES_free);
        check(!!names);
        add_url_group(output,names.get(),false);
    }else if(kind==UrlEncoding::AuthorityAccess){
        std::unique_ptr<AUTHORITY_INFO_ACCESS,decltype(&AUTHORITY_INFO_ACCESS_free)> information(
            d2i_AUTHORITY_INFO_ACCESS(nullptr,&cursor,length),AUTHORITY_INFO_ACCESS_free);
        check(!!information);
        for(int i=0;i<sk_ACCESS_DESCRIPTION_num(information.get());++i){
            const auto* access=sk_ACCESS_DESCRIPTION_value(information.get(),i);
            if(oid_name(access->method)!=method)continue;
            if(auto url=url_from_general_name(access->location,prefix)){
                if(output.urls.size()>=4096)throw CertificateError{8};
                output.urls.push_back(std::move(*url));
            }
        }
    }else if(kind==UrlEncoding::DistributionPoints){
        std::unique_ptr<CRL_DIST_POINTS,decltype(&CRL_DIST_POINTS_free)> points(d2i_CRL_DIST_POINTS(nullptr,&cursor,length),CRL_DIST_POINTS_free);
        check(!!points);
        for(int i=0;i<sk_DIST_POINT_num(points.get());++i){
            const auto* point=sk_DIST_POINT_value(points.get(),i);
            if(point->distpoint && point->distpoint->type==0)add_url_group(output,point->distpoint->name.fullname,false);
        }
    }else{
        const auto free_fields=[](STACK_OF(ASN1_TYPE)* values){sk_ASN1_TYPE_pop_free(values,ASN1_TYPE_free);};
        std::unique_ptr<STACK_OF(ASN1_TYPE),decltype(free_fields)> fields(d2i_ASN1_SEQUENCE_ANY(nullptr,&cursor,length),free_fields);
        check(!!fields);
        const auto count=sk_ASN1_TYPE_num(fields.get());
        if(count<1 || count>2)throw CertificateError{0x8009310bU};
        if(count==2){
            const auto* time=sk_ASN1_TYPE_value(fields.get(),0);
            std::uint64_t seconds=0;
            if(time->type!=V_ASN1_INTEGER || !ASN1_INTEGER_get_uint64(&seconds,time->value.integer) || seconds>UINT32_MAX)
                throw CertificateError{0x8009310bU};
            output.sync_delta=static_cast<std::uint32_t>(seconds);
        }
        const auto* list=sk_ASN1_TYPE_value(fields.get(),count-1);
        if(list->type!=V_ASN1_SEQUENCE)throw CertificateError{0x8009310bU};
        const auto lists=asn1_string_bytes(list->value.sequence);
        cursor=lists.data();end=cursor+lists.size();
        std::unique_ptr<STACK_OF(ASN1_TYPE),decltype(free_fields)> groups(
            d2i_ASN1_SEQUENCE_ANY(nullptr,&cursor,static_cast<long>(lists.size())),free_fields);
        check(!!groups);
        for(int i=0;i<sk_ASN1_TYPE_num(groups.get());++i){
            const auto* group=sk_ASN1_TYPE_value(groups.get(),i);
            if(group->type!=V_ASN1_SEQUENCE)throw CertificateError{0x8009310bU};
            const auto bytes=asn1_string_bytes(group->value.sequence);
            cursor=bytes.data();end=cursor+bytes.size();
            std::unique_ptr<GENERAL_NAMES,decltype(&GENERAL_NAMES_free)> names(
                d2i_GENERAL_NAMES(nullptr,&cursor,static_cast<long>(bytes.size())),GENERAL_NAMES_free);
            check(!!names);
            add_url_group(output,names.get(),true);
        }
    }
}
std::span<const std::uint8_t> certificate_property_bytes(const CertificateProperties& properties,std::uint32_t id){
    const auto value=properties.find(id);
    return value==properties.end()?std::span<const std::uint8_t>{}:std::span<const std::uint8_t>(value->second);
}
void ctl_signer_urls(CertificateUrls& urls,PKCS7* message,std::uint32_t index,std::uint32_t flags,bool update){
    const auto* signers=PKCS7_get_signer_info(message);
    const auto count=signers?sk_PKCS7_SIGNER_INFO_num(signers):0;
    if(index>=static_cast<unsigned>(count))return;
    const auto* info=sk_PKCS7_SIGNER_INFO_value(signers,static_cast<int>(index));
    for(const auto& [mask,attributes]:{std::pair{8U,info->auth_attr},std::pair{4U,info->unauth_attr}}){
        if(!(flags&mask))continue;
        for(int i=0;attributes && i<sk_X509_ATTRIBUTE_num(attributes);++i){
            auto* attr=sk_X509_ATTRIBUTE_value(attributes,i);
            const auto oid=oid_name(X509_ATTRIBUTE_get0_object(attr));
            if(oid!=authority_access_oid && (!update || oid!=next_update_oid))continue;
            const auto kind=oid==next_update_oid?UrlEncoding::AlternativeName:UrlEncoding::AuthorityAccess;
            for(int j=0;j<X509_ATTRIBUTE_count(attr);++j){
                auto* data=X509_ATTRIBUTE_get0_type(attr,j);
                if(data->type==V_ASN1_SEQUENCE)
                    read_url_encoding(urls,asn1_string_bytes(data->value.sequence),kind,update?next_update_oid:"1.3.6.1.5.5.7.48.2");
                else if(data->type==V_ASN1_OCTET_STRING)
                    read_url_encoding(urls,asn1_string_bytes(data->value.octet_string),kind,update?next_update_oid:"1.3.6.1.5.5.7.48.2");
            }
        }
    }
}
