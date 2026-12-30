// Authenticode 與簽署目錄的結構：CryptEncodeObject(Ex)／CryptDecodeObject(Ex) 依結構編號或 OID 進入，WVTAsn1* 具名入口直接指定型別，兩者共用這一份。
// Windows 由 wintrust.dll 登錄這些 OID 函式；DER 由 catalog_codec.hpp 處理，這裡只負責客體結構的版面。
constexpr unsigned spc_financial=2002,spc_indirect=2003,spc_pe_image=2004,spc_link=2005,spc_opus=2007,spc_cab=2008,spc_java=2009,
    cat_name_value=2221,cat_member_info=2222;
template<class T> T authenticode_value(std::optional<T> value){if(!value)throw CertificateError{badtag};return std::move(*value);}

bool decode_authenticode(Decode& decode,unsigned kind,std::span<const std::uint8_t> input){
    namespace codec=catalog_codec;
    auto& packet=decode.packet;const auto unit=packet.unit;
    const auto append=[&](std::size_t field,std::span<const std::uint8_t> bytes){
        const auto at=packet.reserve(bytes.size(),unit);std::copy(bytes.begin(),bytes.end(),packet.bytes.begin()+static_cast<std::ptrdiff_t>(at));packet.point(field,at);};
    const auto wide=[&](std::size_t field,const std::u16string& text){append(field,utf16_bytes(text));};
    const auto blob=[&](std::size_t field,std::span<const std::uint8_t> bytes){packet.put(field,bytes.size());if(!bytes.empty())append(field+unit,bytes);};
    const auto oid=[&](std::size_t field,const std::string& name){if(decode.flags&4)packet.put(field,decode.share(name),unit);else packet.text(field,name);};
    const std::size_t link_size=4+(unit-4)+16+2*unit;
    const auto link=[&](std::size_t at,const codec::Link& value){
        packet.put(at,value.choice);
        if(value.choice==2){std::copy(value.class_id.begin(),value.class_id.end(),packet.bytes.begin()+static_cast<std::ptrdiff_t>(at+unit));blob(at+unit+16,value.serialized);}
        else wide(at+unit,value.text);};
    const auto linked=[&](std::size_t field,const std::optional<codec::Link>& value){
        if(!value)return;const auto at=packet.reserve(link_size,unit);packet.point(field,at);link(at,*value);};
    switch(kind){
    case spc_link:case spc_cab:case spc_java:{
        const auto value=authenticode_value(codec::decode_link(input));link(packet.reserve(link_size),value);return true;}
    case spc_pe_image:{
        const auto value=authenticode_value(codec::decode_pe_image(input));
        packet.reserve(4*unit);blob(0,value.flags);packet.put(2*unit,value.unused_bits);linked(3*unit,value.file);return true;}
    case spc_indirect:{
        const auto value=authenticode_value(codec::decode_indirect(input));
        packet.reserve(8*unit);oid(0,value.type);blob(unit,value.value);oid(3*unit,value.algorithm);blob(4*unit,value.parameters);blob(6*unit,value.digest);return true;}
    case spc_opus:{
        const auto value=authenticode_value(codec::decode_opus(input));
        packet.reserve(3*unit);if(value.program)wide(0,*value.program);linked(unit,value.more);linked(2*unit,value.publisher);return true;}
    case spc_financial:{
        const auto value=authenticode_value(codec::decode_financial(input));
        packet.reserve(8);packet.put(0,value.first);packet.put(4,value.second);return true;}
    case cat_name_value:{
        const auto value=authenticode_value(codec::decode_name_value(input));
        packet.reserve(4*unit);wide(0,value.tag);packet.put(unit,value.flags);blob(2*unit,value.value);return true;}
    case cat_member_info:{
        const auto value=authenticode_value(codec::decode_member_info(input));
        packet.reserve(2*unit);wide(0,value.first);packet.put(unit,value.second);return true;}
    default:return false;
    }
}
std::optional<std::vector<std::uint8_t>> encode_authenticode(const Encode& encode,unsigned kind,std::uint64_t info){
    namespace codec=catalog_codec;
    const auto unit=encode.unit;
    const auto required=[](std::uint64_t pointer){if(!pointer)throw CertificateError{87};return pointer;};
    const auto wide=[&](std::uint64_t field){return read_utf16(encode.memory,GuestAddress{required(encode.pointer(field))},32768);};
    const auto ansi=[&](std::uint64_t field){return encode.string(required(encode.pointer(field)));};
    const auto link=[&](std::uint64_t at){
        codec::Link value;value.choice=static_cast<std::uint32_t>(encode.get(at));
        if(value.choice==2){encode.memory.read(GuestAddress{at+unit},value.class_id);value.serialized=encode.blob(at+unit+16);}
        else if(value.choice==1 || value.choice==3)value.text=wide(at+unit);
        else throw CertificateError{0x80092002U};
        return value;};
    const auto linked=[&](std::uint64_t field)->std::optional<codec::Link>{
        const auto at=encode.pointer(field);if(!at)return std::nullopt;return link(at);};
    const auto valid=[](std::optional<codec::Bytes> bytes){if(!bytes)throw CertificateError{0x80092002U};return std::move(*bytes);};
    switch(kind){
    case spc_link:case spc_cab:case spc_java:return valid(codec::encode_link(link(info)));
    case spc_pe_image:{
        codec::PeImageData value{encode.blob(info),static_cast<std::uint32_t>(encode.get(info+2*unit)),linked(info+3*unit)};
        if(value.unused_bits>7)throw CertificateError{87};
        return valid(codec::encode_pe_image(value));}
    case spc_indirect:return codec::encode_indirect({ansi(info),encode.blob(info+unit),ansi(info+3*unit),encode.blob(info+4*unit),encode.blob(info+6*unit)});
    case spc_opus:{
        codec::OpusInfo value;if(encode.pointer(info))value.program=wide(info);
        value.more=linked(info+unit);value.publisher=linked(info+2*unit);
        return valid(codec::encode_opus(value));}
    case spc_financial:return codec::encode_financial(encode.get(info)!=0,encode.get(info+4)!=0);
    case cat_name_value:return codec::encode_name_value({wide(info),static_cast<std::uint32_t>(encode.get(info+unit)),encode.blob(info+2*unit)});
    case cat_member_info:return codec::encode_member_info(wide(info),static_cast<std::uint32_t>(encode.get(info+unit)));
    default:return std::nullopt;
    }
}
