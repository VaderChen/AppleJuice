// CryptFormatObject（由 windows_certificates.cpp 的 invoke_certificate 引入；格式化在 crypt_format_object.hpp）：
// (dwCertEncodingType, dwFormatType, dwFormatStrType, pFormatStruct, lpszStructType, pbEncoded, cbEncoded, pbFormat, pcbFormat)。
// 只接受 X509_ASN_ENCODING（其他回 ERROR_FILE_NOT_FOUND）；有內建格式的型別輸出文字，解碼失敗依原因回 CRYPT_E_ASN1_EOD／BADTAG／CORRUPT，
// 內建型別空輸入回 E_INVALIDARG；其他型別在未指定 CRYPT_FORMAT_STR_NO_HEX 時輸出以空白分隔的十六進位位元組，指定時回 ERROR_FILE_NOT_FOUND。pbFormat 為 NULL 時只回所需位元組數（含 NUL），不足時回 ERROR_MORE_DATA。
// 限制：不呼叫以 CryptInstallOIDFunctionAddress／登錄安裝的 CRYPT_OID_FORMAT_OBJECT_FUNC。
if(symbol=="CryptFormatObject"){
    const auto size_pointer=arg(8),output=arg(7),type_pointer=arg(4);
    if(!size_pointer)throw CertificateError{87};
    memory.check(GuestAddress{size_pointer},4,Access::Write);
    if((u32(0)&0xffffU)!=1)throw CertificateError{2};
    const auto length=u32(6);if(length && !arg(5))throw CertificateError{87};
    if(length>16U*1024U*1024U)throw CertificateError{8};
    std::vector<std::uint8_t> der(length);if(length)memory.read(GuestAddress{arg(5)},der);
    std::string type;
    if(type_pointer && type_pointer<=65535)type="#"+std::to_string(type_pointer);
    else if(type_pointer)type=read_ansi(memory,type_pointer,1024);
    GuestScratch scratch(*this,memory,state);
    crypt_format::Context context;context.multi_line=u32(2)&1U;context.no_hex=u32(2)&0x10U;
    context.oid_name=[&](std::string_view oid,unsigned group)->std::u16string{
        const auto text=scratch.allocate(oid.size()+1);if(!text)return {};
        std::vector<std::uint8_t> bytes(oid.begin(),oid.end());bytes.push_back(0);memory.write(GuestAddress{text},bytes);
        auto info=nested_service(state,memory,"crypt32.dll","CryptFindOIDInfo",{1,text,group});if(x86_)info&=UINT32_MAX;if(!info)return {};
        const auto name=memory.load(GuestAddress{info+(x86_?8U:16U)},bits);return name?read_utf16(memory,GuestAddress{name},1024):std::u16string{};
    };
    context.directory_name=[&](std::span<const std::uint8_t> name,bool multi)->std::u16string{
        const auto data=scratch.allocate(name.size()),blob=scratch.allocate(2*unit);if(!data || !blob)throw CertificateError{8};
        memory.write(GuestAddress{data},std::vector<std::uint8_t>(name.begin(),name.end()));
        memory.store(GuestAddress{blob},32,name.size());memory.store(GuestAddress{blob+unit},bits,data);
        const std::uint32_t kind=3U|0x02000000U|(multi?0x08000000U:0U); // CERT_X500_NAME_STR|CERT_NAME_STR_REVERSE_FLAG（多行加 CERT_NAME_STR_CRLF_FLAG）
        const auto count=static_cast<std::uint32_t>(nested_service(state,memory,"crypt32.dll","CertNameToStrW",{1,blob,kind,0,0}));
        if(count<=1 || count>65536)return {};
        const auto text=scratch.allocate(std::size_t{count}*2);if(!text)throw CertificateError{8};
        (void)nested_service(state,memory,"crypt32.dll","CertNameToStrW",{1,blob,kind,text,count});
        return read_utf16(memory,GuestAddress{text},count);
    };
    std::u16string text;
    try{
        if(const auto formatted=crypt_format::format(type,der,context))text=*formatted;
        else if(context.no_hex)throw CertificateError{2}; // 沒有格式函式且停用十六進位傾印
        else text=crypt_format::hex(der);
    }catch(const crypt_format::Corrupt& error){throw CertificateError{error.code};}
    const auto needed=(text.size()+1)*2;if(needed>UINT32_MAX)throw CertificateError{8};
    const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{size_pointer},32));
    memory.store(GuestAddress{size_pointer},32,needed);
    if(output){
        if(capacity<needed)throw CertificateError{234};
        memory.write(GuestAddress{output},utf16_bytes(text));memory.store(GuestAddress{output+text.size()*2},16,0);
    }
    result=1;arg.return_to(state,result);return std::nullopt;
}
