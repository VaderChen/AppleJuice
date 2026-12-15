#pragma once
// CryptFormatObject 的內建格式化（crypt32）：把 DER 編碼的憑證擴充轉成 Windows 憑證檢視器使用的英文文字。
// 支援金鑰使用方式、基本限制、增強金鑰使用方式、替代名稱、主體／授權金鑰識別碼、授權資訊存取、CRL 發佈點、Netscape 憑證類型、
// SPC 財務準則（OID 與 SPC_FINANCIAL_CRITERIA_STRUCT 2002）；其他型別由呼叫端在未指定 CRYPT_FORMAT_STR_NO_HEX 時改用十六進位字串。單行時項目以 ", " 連接；CRYPT_FORMAT_STR_MULTI_LINE 時每項一行（CRLF 結尾），
// 巢狀內容以 5 個空白縮排。CRYPT_FORMAT_STR_NO_HEX 省略位元字串後的十六進位。OID 友善名稱與目錄名稱由呼叫端提供（CryptFindOIDInfo、CertNameToStr）。
#include "catalog_codec.hpp"
#include <cstdio>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::crypt_format {
using catalog_codec::Tlv;
struct Corrupt {std::uint32_t code=0x80093103U;}; // 預設 CRYPT_E_ASN1_CORRUPT；EOD 0x80093102、BADTAG 0x8009310B
struct Context {
    bool multi_line{},no_hex{};
    std::function<std::u16string(std::string_view oid,unsigned group)> oid_name; // 找不到回空字串
    std::function<std::u16string(std::span<const std::uint8_t> name,bool multi_line)> directory_name; // 傳入 Name 的完整 DER
};
inline std::u16string widen(std::string_view text){return std::u16string(text.begin(),text.end());}
inline std::u16string hex(std::span<const std::uint8_t> bytes){
    std::u16string out;char cell[4];
    for(std::size_t i=0;i<bytes.size();++i){std::snprintf(cell,sizeof(cell),"%02x",bytes[i]);if(i)out+=u' ';out+=widen(cell);}
    return out;
}
// 讀取失敗時區分資料不足（宣告長度超過剩餘位元組）與其他格式錯誤。
inline Tlv next(std::span<const std::uint8_t>& data){
    const auto original=data;const auto item=catalog_codec::read(data);if(item)return *item;
    data=original;if(data.size()<2)throw Corrupt{0x80093102U};
    std::size_t length=data[1],header=2;
    if(length&0x80U){const auto count=length&0x7fU;if(!count || count>sizeof(std::size_t))throw Corrupt{};if(data.size()<2+count)throw Corrupt{0x80093102U};
        length=0;for(std::size_t i=0;i<count;++i)length=(length<<8)|data[2+i];header+=count;}
    if(length>data.size()-header)throw Corrupt{0x80093102U};
    throw Corrupt{};
}
inline Tlv only(std::span<const std::uint8_t> data,std::uint8_t tag){auto rest=data;const auto item=next(rest);if(item.tag!=tag)throw Corrupt{0x8009310BU};if(!rest.empty())throw Corrupt{};return item;}
inline std::u16string indent(unsigned level){return std::u16string(level*5,u' ');}
inline std::u16string latin(std::span<const std::uint8_t> bytes){std::u16string out;for(const auto b:bytes)out+=static_cast<char16_t>(b);return out;}
inline std::u16string utf8(std::span<const std::uint8_t> bytes){
    std::u16string out;
    for(std::size_t i=0;i<bytes.size();){
        std::uint32_t c=bytes[i],extra=c<0x80?0:(c>>5)==6?1:(c>>4)==14?2:(c>>3)==30?3:0;
        if(c>=0x80 && !extra){out+=u'\xfffd';++i;continue;}
        if(extra)c&=(0x3fU>>extra);
        std::size_t k=1;for(;k<=extra && i+k<bytes.size() && (bytes[i+k]&0xc0U)==0x80U;++k)c=(c<<6)|(bytes[i+k]&0x3fU);
        if(k<=extra){out+=u'\xfffd';i+=k;continue;}
        i+=k;
        if(c>=0x10000){c-=0x10000;out+=static_cast<char16_t>(0xd800+(c>>10));out+=static_cast<char16_t>(0xdc00+(c&0x3ff));}else out+=static_cast<char16_t>(c);
    }
    return out;
}
// 位元字串（金鑰使用方式、Netscape 類型）：依位元名稱列出，後接十六進位內容。
inline std::u16string bit_names(std::span<const std::uint8_t> bit_string,std::span<const std::u16string_view> names,const Context& context,std::size_t max_bytes=SIZE_MAX){
    if(bit_string.empty())throw Corrupt{};
    const auto bytes=bit_string.subspan(1);
    if(bytes.empty() || bytes.size()>max_bytes)return u"Info Not Available"; // 沒有內容或超出可解讀長度：不附十六進位
    std::u16string out;
    for(std::size_t bit=0;bit<names.size() && bit/8<bytes.size();++bit)
        if(bytes[bit/8]&(0x80U>>(bit%8))){if(!out.empty())out+=u", ";out+=names[bit];}
    if(out.empty())out=u"Info Not Available";
    if(!context.no_hex)out+=u" ("+hex(bytes)+u")";
    return out;
}
inline std::u16string key_usage(std::span<const std::uint8_t> der,const Context& context){
    static constexpr std::u16string_view names[]{u"Digital Signature",u"Non-Repudiation",u"Key Encipherment",u"Data Encipherment",u"Key Agreement",
        u"Certificate Signing",u"Off-line CRL Signing, CRL Signing",u"Encipher Only",u"Decipher Only"};
    return bit_names(only(der,0x03).value,names,context,2);
}
inline std::u16string netscape_type(std::span<const std::uint8_t> der,const Context& context){
    static constexpr std::u16string_view names[]{u"SSL Client Authentication",u"SSL Server Authentication",u"SMIME",u"Signature",u"Unknown cert type",
        u"SSL CA",u"SMIME CA",u"Signature CA"};
    return bit_names(only(der,0x03).value,names,context,1);
}
// 多個項目：單行以 ", " 連接，多行每項加 CRLF。
inline std::u16string join(const std::vector<std::u16string>& items,const Context& context){
    std::u16string out;
    for(const auto& item:items){if(context.multi_line){out+=item;out+=u"\r\n";}else {if(!out.empty())out+=u", ";out+=item;}}
    return out;
}
inline std::u16string basic_constraints(std::span<const std::uint8_t> der,const Context& context){
    auto body=only(der,0x30).value;bool ca=false;std::optional<std::uint32_t> path;
    if(!body.empty() && body[0]==0x01){const auto item=next(body);if(item.value.size()!=1)throw Corrupt{};ca=item.value[0]!=0;}
    if(!body.empty()){const auto item=next(body);path=catalog_codec::integer_value(item);if(!path)throw Corrupt{};}
    if(!body.empty())throw Corrupt{};
    return join({std::u16string(u"Subject Type=")+(ca?u"CA":u"End Entity"),u"Path Length Constraint="+(path?widen(std::to_string(*path)):std::u16string(u"None"))},context);
}
inline std::u16string enhanced_key_usage(std::span<const std::uint8_t> der,const Context& context){
    auto body=only(der,0x30).value;std::vector<std::u16string> items;
    while(!body.empty()){
        const auto item=next(body);if(item.tag!=0x06)throw Corrupt{};const auto oid=catalog_codec::oid_text(item.value);
        auto name=context.oid_name?context.oid_name(oid,7):std::u16string{};if(name.empty())name=u"Unknown Key Usage";
        items.push_back(name+u" ("+widen(oid)+u")");
    }
    return join(items,context);
}
inline std::u16string ip_address(std::span<const std::uint8_t> bytes){
    char cell[8];std::string text;
    if(bytes.size()==4 || bytes.size()==8){ // IPv4（8 位元組為位址＋遮罩，名稱限制使用）
        for(std::size_t i=0;i<bytes.size();++i){if(i==4)text+='/';else if(i)text+='.';text+=std::to_string(bytes[i]);}
        return widen(text);
    }
    if(bytes.size()==16 || bytes.size()==32){
        for(std::size_t i=0;i<bytes.size();i+=2){if(i==16)text+='/';else if(i)text+=':';std::snprintf(cell,sizeof(cell),"%x",(bytes[i]<<8)|bytes[i+1]);text+=cell;}
        return widen(text);
    }
    return hex(bytes);
}
// GeneralName 一項。level 為多行時的縮排層級（目錄名稱的 RDN 再縮一層）。
inline std::u16string general_name(const Tlv& item,const Context& context,unsigned level){
    switch(item.tag){
    case 0xa0:{ // otherName：type-id OID，[0] EXPLICIT 值；UPN 顯示為 Principal Name
        auto body=item.value;const auto type=next(body);if(type.tag!=0x06)throw Corrupt{};const auto oid=catalog_codec::oid_text(type.value);
        std::u16string value;
        if(!body.empty()){const auto wrapped=next(body);if(wrapped.tag!=0xa0)throw Corrupt{};auto inner=wrapped.value;const auto v=next(inner);
            value=oid=="1.3.6.1.4.1.311.20.2.3" && v.tag==0x0c?u"Principal Name="+utf8(v.value):hex(v.whole);}
        return u"Other Name:"+(context.multi_line?u"\r\n"+indent(level+1):std::u16string{})+value;
    }
    case 0x81:return u"RFC822 Name="+latin(item.value);
    case 0x82:return u"DNS Name="+latin(item.value);
    case 0x86:return u"URL="+latin(item.value);
    case 0x87:return u"IP Address="+ip_address(item.value);
    case 0x88:{std::vector<std::uint8_t> body(item.value.begin(),item.value.end());return u"Registered ID="+widen(catalog_codec::oid_text(body));}
    case 0xa4:{
        auto body=item.value;const auto name=next(body);if(name.tag!=0x30 || !body.empty())throw Corrupt{};
        auto text=context.directory_name?context.directory_name(name.whole,context.multi_line):hex(name.whole);
        if(!context.multi_line)return u"Directory Address:"+text;
        std::u16string out=u"Directory Address:";std::size_t start=0;
        while(start<=text.size()){
            const auto end=text.find(u"\r\n",start);const auto line=text.substr(start,end==std::u16string::npos?std::u16string::npos:end-start);
            if(!line.empty())out+=u"\r\n"+indent(level+1)+line;
            if(end==std::u16string::npos)break;start=end+2;
        }
        return out;
    }
    default:return u"Unknown Name Type="+hex(item.whole);
    }
}
// GeneralNames（SEQUENCE OF GeneralName 的內容）。多行時每項一行並縮排到 level。
inline std::u16string general_names(std::span<const std::uint8_t> body,const Context& context,unsigned level){
    std::u16string out;
    while(!body.empty()){
        const auto item=next(body);const auto text=general_name(item,context,level);
        if(context.multi_line)out+=indent(level)+text+u"\r\n";else {if(!out.empty())out+=u", ";out+=text;}
    }
    return out;
}
inline std::u16string alternate_name(std::span<const std::uint8_t> der,const Context& context){return general_names(only(der,0x30).value,context,0);}
inline std::u16string subject_key_identifier(std::span<const std::uint8_t> der,const Context&){return hex(only(der,0x04).value);}
inline std::u16string authority_key_identifier(std::span<const std::uint8_t> der,const Context& context){
    auto body=only(der,0x30).value;std::u16string out;
    const auto add=[&](const std::u16string& text){if(context.multi_line){out+=text;if(!text.ends_with(u"\r\n"))out+=u"\r\n";}else {if(!out.empty())out+=u", ";out+=text;}};
    while(!body.empty()){
        const auto item=next(body);
        if(item.tag==0x80)add(u"KeyID="+hex(item.value));
        else if(item.tag==0xa1)add(context.multi_line?u"Certificate Issuer:\r\n"+general_names(item.value,context,1):u"Certificate Issuer: "+general_names(item.value,context,1));
        else if(item.tag==0x82)add(u"Certificate SerialNumber="+hex(item.value));
        else throw Corrupt{};
    }
    return out;
}
inline std::u16string access_method(std::string_view oid){
    if(oid=="1.3.6.1.5.5.7.48.1")return u"On-line Certificate Status Protocol";
    if(oid=="1.3.6.1.5.5.7.48.2")return u"Certification Authority Issuer";
    return u"Unknown Access Method";
}
inline std::u16string authority_info_access(std::span<const std::uint8_t> der,const Context& context){
    auto body=only(der,0x30).value;std::u16string out;unsigned index=0;
    while(!body.empty()){
        const auto description=next(body);if(description.tag!=0x30)throw Corrupt{};auto parts=description.value;
        const auto method=next(parts);if(method.tag!=0x06)throw Corrupt{};const auto location=next(parts);if(!parts.empty())throw Corrupt{};
        const auto oid=catalog_codec::oid_text(method.value);const auto number=u"["+widen(std::to_string(++index))+u"]Authority Info Access";
        const auto method_text=u"Access Method="+access_method(oid)+u" ("+widen(oid)+u")";
        if(context.multi_line)out+=number+u"\r\n"+indent(1)+method_text+u"\r\n"+indent(1)+u"Alternative Name:\r\n"+indent(2)+general_name(location,context,2)+u"\r\n";
        else {if(!out.empty())out+=u", ";out+=number+u": "+method_text+u", Alternative Name: "+general_name(location,context,2);}
    }
    return out;
}
inline std::u16string crl_reasons(std::span<const std::uint8_t> bit_string,const Context& context){
    static constexpr std::u16string_view names[]{u"Unused",u"Key Compromise",u"CA Compromise",u"Affiliation Changed",u"Superseded",
        u"Cessation Of Operation",u"Certificate Hold",u"Privilege Withdrawn",u"AA Compromise"};
    Context plain=context;plain.no_hex=true;return bit_names(bit_string,names,plain);
}
inline std::u16string crl_distribution_points(std::span<const std::uint8_t> der,const Context& context){
    auto body=only(der,0x30).value;std::u16string out;unsigned index=0;
    while(!body.empty()){
        const auto point=next(body);if(point.tag!=0x30)throw Corrupt{};auto fields=point.value;
        const auto number=u"["+widen(std::to_string(++index))+u"]CRL Distribution Point";
        std::vector<std::u16string> parts;
        while(!fields.empty()){
            const auto field=next(fields);
            if(field.tag==0xa0){ // distributionPoint：[0] fullName 或 [1] nameRelativeToCRLIssuer
                auto inner=field.value;const auto name=next(inner);if(!inner.empty())throw Corrupt{};
                std::u16string text=context.multi_line?indent(1)+u"Distribution Point Name:\r\n":u"Distribution Point Name: ";
                if(name.tag==0xa0)text+=context.multi_line?indent(2)+u"Full Name:\r\n"+general_names(name.value,context,3):u"Full Name: "+general_names(name.value,context,3);
                else text+=(context.multi_line?indent(2):std::u16string{})+u"RDN Name="+hex(name.value)+(context.multi_line?u"\r\n":u"");
                parts.push_back(text);
            }else if(field.tag==0x81){
                const auto reasons=u"CRL Reason="+crl_reasons(field.value,context);
                parts.push_back(context.multi_line?indent(1)+reasons+u"\r\n":reasons);
            }else if(field.tag==0xa2){
                parts.push_back(context.multi_line?indent(1)+u"CRL Issuer:\r\n"+general_names(field.value,context,2):u"CRL Issuer: "+general_names(field.value,context,2));
            }else throw Corrupt{};
        }
        if(context.multi_line){out+=number+u"\r\n";for(const auto& part:parts)out+=part;}
        else {if(!out.empty())out+=u", ";out+=number;for(const auto& part:parts)out+=u": "+part;}
    }
    return out;
}
inline std::u16string financial_criteria(std::span<const std::uint8_t> der,const Context& context){
    auto body=only(der,0x30).value;bool available=false,meets=false;
    for(bool* target:{&available,&meets}){const auto item=next(body);if(item.tag!=0x01 || item.value.size()!=1)throw Corrupt{};*target=item.value[0]!=0;}
    if(!body.empty())throw Corrupt{};
    return join({std::u16string(u"Financial Information=")+(available?u"Available":u"Not Available"),std::u16string(u"Meets Criteria=")+(meets?u"Yes":u"No")},context);
}
// 依結構型別（OID 字串或 X509_* 數值，數值以 "#n" 表示）選擇格式化函式；沒有內建格式時回空值。
inline std::optional<std::u16string> format(std::string_view type,std::span<const std::uint8_t> der,const Context& context){
    using Formatter=std::u16string(*)(std::span<const std::uint8_t>,const Context&);
    static constexpr std::pair<std::string_view,Formatter> table[]{
        {"2.5.29.15",key_usage},{"#14",key_usage},{"2.5.29.19",basic_constraints},{"#15",basic_constraints},
        {"2.5.29.37",enhanced_key_usage},{"#36",enhanced_key_usage},
        {"2.5.29.17",alternate_name},{"2.5.29.18",alternate_name},{"2.5.29.7",alternate_name},{"2.5.29.8",alternate_name},{"#12",alternate_name},
        {"2.5.29.14",subject_key_identifier},{"2.5.29.35",authority_key_identifier},{"#31",authority_key_identifier},
        {"1.3.6.1.5.5.7.1.1",authority_info_access},{"#32",authority_info_access},{"2.5.29.31",crl_distribution_points},{"#35",crl_distribution_points},
        {"2.16.840.1.113730.1.1",netscape_type},{"1.3.6.1.4.1.311.2.1.27",financial_criteria},{"#2002",financial_criteria}};
    for(const auto& [name,formatter]:table)if(name==type){if(der.empty())throw Corrupt{0x80070057U};return formatter(der,context);}
    return std::nullopt;
}
}
