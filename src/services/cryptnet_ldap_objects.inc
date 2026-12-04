constexpr std::uint32_t ldap_base_only=0x2000,ldap_with_attributes=0x8000,ldap_sign=0x10000,ldap_ipv4=0x40000;

std::string ldap_attribute_type(std::string_view attribute){
    std::string type(attribute.substr(0,attribute.find(';')));
    for(auto& c:type)if(c>='A' && c<='Z')c=static_cast<char>(c-'A'+'a');
    return type;
}

std::vector<std::vector<std::uint8_t>> ldap_certificate_objects(const LdapCertificateValue& value){
    const auto type=ldap_attribute_type(value.attribute);
    if(type!="crosscertificatepair" && type!="2.5.4.40")return cryptnet_encoded_objects(value.bytes);
    // RFC 4523 的 CertificatePair 包含明確標記的 issuedToThisCA 或 issuedByThisCA。
    const auto& pair=value.bytes;
    if(pair.empty() || pair.front()!=48)throw CertificateError{0x80092009U};
    const auto body=asn1_content(pair);
    std::vector<std::vector<std::uint8_t>> result;
    std::size_t offset=0;
    unsigned seen=0;
    while(offset<body.size()){
        const auto tag=body[offset++];
        if((tag!=0xa0 && tag!=0xa1) || (seen&(1U<<(tag&1U))) || offset==body.size())throw CertificateError{0x80092009U};
        seen|=1U<<(tag&1U);
        std::size_t size=body[offset++];
        if(size&128U){
            unsigned digits=static_cast<unsigned>(size&127U);
            if(!digits || digits>4 || digits>body.size()-offset || !body[offset])throw CertificateError{0x80092009U};
            size=0;
            for(;digits;--digits)size=(size<<8)|body[offset++];
            if(size<128U)throw CertificateError{0x80092009U};
        }
        if(!size || size>body.size()-offset)throw CertificateError{0x80092009U};
        const auto certificate=std::span(body).subspan(offset,size);
        result.emplace_back(certificate.begin(),certificate.end());
        (void)decode_certificate(result.back());
        offset+=size;
    }
    if(result.empty())throw CertificateError{0x80092009U};
    return result;
}

std::vector<std::uint8_t> pack_ldap_certificate_values(const std::vector<LdapCertificateValue>& values){
    std::vector<std::uint8_t> bytes;
    for(const auto& value:values){
        if(bytes.size()+12+value.attribute.size()+value.bytes.size()>WindowsServices::output_limit)return {};
        for(const auto field:{value.entry,static_cast<std::uint32_t>(value.attribute.size()),static_cast<std::uint32_t>(value.bytes.size())})
            for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(field>>(8*i)));
        bytes.insert(bytes.end(),value.attribute.begin(),value.attribute.end());
        bytes.insert(bytes.end(),value.bytes.begin(),value.bytes.end());
    }
    return bytes;
}

std::vector<LdapCertificateValue> unpack_ldap_certificate_values(std::span<const std::uint8_t> bytes){
    std::vector<LdapCertificateValue> result;
    while(!bytes.empty()){
        if(bytes.size()<12 || result.size()>=16384)return {};
        const auto field=[&](unsigned offset){
            std::uint32_t value=0;
            for(unsigned i=0;i<4;++i)value|=static_cast<std::uint32_t>(bytes[offset+i])<<(8*i);
            return value;
        };
        const auto entry=field(0),name_size=field(4),value_size=field(8);
        bytes=bytes.subspan(12);
        if(!name_size || name_size>1024 || name_size>bytes.size() || value_size>bytes.size()-name_size)return {};
        const auto name=bytes.first(name_size);
        if(std::find(name.begin(),name.end(),0)!=name.end())return {};
        const auto value=bytes.subspan(name_size,value_size);
        result.push_back({entry,std::string(name.begin(),name.end()),std::vector<std::uint8_t>(value.begin(),value.end())});
        bytes=bytes.subspan(std::size_t(name_size)+value_size);
    }
    return result;
}
