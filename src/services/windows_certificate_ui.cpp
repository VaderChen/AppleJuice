#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "sandbox_certificate_roots.hpp"
#include "service_callback_task.hpp"
#include "x64arm/http_peer_certificate.hpp"
#include "x64arm/http.hpp"
#include "catalog_codec.hpp"
#include <openssl/pkcs7.h>
#include <openssl/x509v3.h>
#include <openssl/err.h>
#include <chrono>
#include <ctime>
#include <openssl/pem.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/objects.h>
#include <openssl/x509.h>
#include <cstdio>
#include <functional>
#include <memory>

namespace x64arm {
// cryptui 憑證檢視：從客體 CERT_CONTEXT 讀取 DER，以 OpenSSL 解析主要欄位並在擁有者視窗上顯示。
namespace {
std::string bio_text(const std::function<int(BIO*)>& write){
    std::unique_ptr<BIO,decltype(&BIO_free)> bio(BIO_new(BIO_s_mem()),BIO_free);if(!bio || write(bio.get())<0)return {};
    char* data=nullptr;const auto size=BIO_get_mem_data(bio.get(),&data);return size>0?std::string(data,static_cast<std::size_t>(size)):std::string{};
}
std::string hex(std::span<const unsigned char> bytes){
    static constexpr char digits[]="0123456789ABCDEF";std::string out;
    for(std::size_t i=0;i<bytes.size();++i){if(i)out+=' ';out+=digits[bytes[i]>>4];out+=digits[bytes[i]&15];}return out;
}
std::optional<std::u16string> describe(std::span<const std::uint8_t> der){
    const unsigned char* cursor=der.data();
    std::unique_ptr<X509,decltype(&X509_free)> certificate(d2i_X509(nullptr,&cursor,static_cast<long>(der.size())),X509_free);if(!certificate)return std::nullopt;
    const auto name=[&](X509_NAME* value){return bio_text([&](BIO* out){return X509_NAME_print_ex(out,value,0,XN_FLAG_ONELINE&~ASN1_STRFLGS_ESC_MSB);});};
    const auto time=[&](const ASN1_TIME* value){return bio_text([&](BIO* out){return ASN1_TIME_print(out,value);});};
    std::array<unsigned char,EVP_MAX_MD_SIZE> digest{};unsigned length=0;
    std::string text="簽發對象：\n  "+name(X509_get_subject_name(certificate.get()))+"\n\n簽發者：\n  "+name(X509_get_issuer_name(certificate.get()))+
        "\n\n有效期間：\n  "+time(X509_get0_notBefore(certificate.get()))+"\n  至 "+time(X509_get0_notAfter(certificate.get()));
    if(const auto* serial=X509_get0_serialNumber(certificate.get()))text+="\n\n序號：\n  "+hex({serial->data,static_cast<std::size_t>(serial->length)});
    if(const auto* key=X509_get0_pubkey(certificate.get()))text+="\n\n公開金鑰：\n  "+std::string(OBJ_nid2ln(EVP_PKEY_base_id(key)))+"（"+std::to_string(EVP_PKEY_bits(key))+" 位元）";
    if(X509_digest(certificate.get(),EVP_sha1(),digest.data(),&length))text+="\n\nSHA-1 指紋：\n  "+hex({digest.data(),length});
    if(X509_digest(certificate.get(),EVP_sha256(),digest.data(),&length))text+="\n\nSHA-256 指紋：\n  "+hex({digest.data(),length});
    return utf8_to_utf16_lossy(text);
}
// 清單用的一列文字：簽發對象的一般名稱（沒有時取組織單位、組織），後接簽發者。
std::optional<std::u16string> list_entry(std::span<const std::uint8_t> der){
    const unsigned char* cursor=der.data();
    std::unique_ptr<X509,decltype(&X509_free)> certificate(d2i_X509(nullptr,&cursor,static_cast<long>(der.size())),X509_free);if(!certificate)return std::nullopt;
    const auto label=[](const X509_NAME* value){
        std::string out;
        for(const int nid:{NID_commonName,NID_organizationalUnitName,NID_organizationName}){
            const auto at=X509_NAME_get_index_by_NID(value,nid,-1);if(at<0)continue;
            unsigned char* text=nullptr;const auto length=ASN1_STRING_to_UTF8(&text,X509_NAME_ENTRY_get_data(X509_NAME_get_entry(value,at)));
            if(length>0){out.assign(reinterpret_cast<char*>(text),static_cast<std::size_t>(length));OPENSSL_free(text);break;}
        }
        return out.empty()?std::string("(未命名)"):out;
    };
    return utf8_to_utf16_lossy(label(X509_get_subject_name(certificate.get()))+"（簽發者："+label(X509_get_issuer_name(certificate.get()))+"）");
}
// 選取憑證清單的一列：依 dwDontUseColumn 隱藏欄位（1 簽發對象、2 簽發者、4 預定用途、8 易記名稱、0x20 到期日；0x10 位置不顯示）。
// 客體的標題與提示文字：NULL 時用預設值，超過上限時截斷（Windows 不因過長而失敗）；無法讀取時丟 MemoryFault。
std::u16string ui_text(const GuestMemory& memory,std::uint64_t pointer,std::size_t limit,std::u16string_view fallback){
    if(!pointer)return std::u16string(fallback);
    return read_utf16_truncated(memory,GuestAddress{pointer},limit);
}
std::u16string selection_label(std::span<const std::uint8_t> der,std::uint32_t hidden,const std::u16string& friendly){
    const unsigned char* cursor=der.data();
    std::unique_ptr<X509,decltype(&X509_free)> certificate(d2i_X509(nullptr,&cursor,static_cast<long>(der.size())),X509_free);if(!certificate)return u"(無法解碼的憑證)";
    const auto label=[](const X509_NAME* value){
        for(const int nid:{NID_commonName,NID_organizationalUnitName,NID_organizationName}){
            const auto at=X509_NAME_get_index_by_NID(value,nid,-1);if(at<0)continue;unsigned char* text=nullptr;
            const auto length=ASN1_STRING_to_UTF8(&text,X509_NAME_ENTRY_get_data(X509_NAME_get_entry(value,at)));
            if(length>0){std::string out(reinterpret_cast<char*>(text),static_cast<std::size_t>(length));OPENSSL_free(text);return out;}
        }
        return std::string("(未命名)");
    };
    std::vector<std::string> parts;
    if(!(hidden&1U))parts.push_back(label(X509_get_subject_name(certificate.get())));
    if(!(hidden&2U))parts.push_back("簽發者："+label(X509_get_issuer_name(certificate.get())));
    if(!(hidden&4U)){
        std::string purposes;
        if(auto* usage=static_cast<EXTENDED_KEY_USAGE*>(X509_get_ext_d2i(certificate.get(),NID_ext_key_usage,nullptr,nullptr))){
            for(int i=0;i<sk_ASN1_OBJECT_num(usage);++i){const auto* object=sk_ASN1_OBJECT_value(usage,i);const auto nid=OBJ_obj2nid(object);
                char text[96]{};if(nid!=NID_undef)std::snprintf(text,sizeof(text),"%s",OBJ_nid2ln(nid));else OBJ_obj2txt(text,sizeof(text),object,1);
                if(!purposes.empty())purposes+="、";purposes+=text;}
            EXTENDED_KEY_USAGE_free(usage);
        }
        parts.push_back("用途："+(purposes.empty()?std::string("<全部>"):purposes));
    }
    if(!(hidden&8U) && !friendly.empty())parts.push_back("名稱："+utf16_to_utf8_lossy(friendly));
    if(!(hidden&0x20U)){std::tm when{};if(ASN1_TIME_to_tm(X509_get0_notAfter(certificate.get()),&when)==1){char text[32];
        std::snprintf(text,sizeof(text),"到期：%04d/%02d/%02d",when.tm_year+1900,when.tm_mon+1,when.tm_mday);parts.push_back(text);}}
    std::string out;for(const auto& part:parts){if(!out.empty())out+="　│　";out+=part;}
    return utf8_to_utf16_lossy(out.empty()?std::string("(憑證)"):out);
}
struct UiFailure {std::uint32_t code;};
// 匯入時自動選擇存放區：0 自簽（Root）、1 CA（CA）、2 其他終端憑證。
int certificate_kind(std::span<const std::uint8_t> der){
    const unsigned char* cursor=der.data();
    std::unique_ptr<X509,decltype(&X509_free)> certificate(d2i_X509(nullptr,&cursor,static_cast<long>(der.size())),X509_free);
    if(!certificate){ERR_clear_error();return 2;}
    if(X509_check_issued(certificate.get(),certificate.get())==X509_V_OK)return 0;
    return X509_check_ca(certificate.get())>0?1:2;
}
// CryptUIDlgViewContext 的 CRL／CTL 摘要。
std::u16string crl_summary(std::span<const std::uint8_t> der){
    const unsigned char* cursor=der.data();
    std::unique_ptr<X509_CRL,decltype(&X509_CRL_free)> crl(d2i_X509_CRL(nullptr,&cursor,static_cast<long>(der.size())),X509_CRL_free);
    if(!crl){ERR_clear_error();return u"這份憑證撤銷清單無法解碼。";}
    const auto time=[&](const ASN1_TIME* value){return value?bio_text([&](BIO* out){return ASN1_TIME_print(out,value);}):std::string("（未提供）");};
    const auto* revoked=X509_CRL_get_REVOKED(crl.get());
    std::string text="簽發者：\n  "+bio_text([&](BIO* out){return X509_NAME_print_ex(out,X509_CRL_get_issuer(crl.get()),0,XN_FLAG_ONELINE&~ASN1_STRFLGS_ESC_MSB);})+
        "\n\n生效日期：\n  "+time(X509_CRL_get0_lastUpdate(crl.get()))+"\n\n下次更新：\n  "+time(X509_CRL_get0_nextUpdate(crl.get()))+
        "\n\n撤銷的憑證："+std::to_string(revoked?sk_X509_REVOKED_num(revoked):0)+" 張";
    return utf8_to_utf16_lossy(text);
}
std::u16string ctl_summary(std::span<const std::uint8_t> der){
    const unsigned char* cursor=der.data();
    std::unique_ptr<PKCS7,decltype(&PKCS7_free)> message(d2i_PKCS7(nullptr,&cursor,static_cast<long>(der.size())),PKCS7_free);
    // SignedData 的 [0] content 可省略（d.sign 為 NULL），先檢查再讀取。
    if(!message || !PKCS7_type_is_signed(message.get()) || !message->d.sign || !message->d.sign->contents){ERR_clear_error();return u"這份憑證信任清單無法解碼。";}
    auto* signers=PKCS7_get_signer_info(message.get());
    std::string text="簽署者："+std::to_string(signers?sk_PKCS7_SIGNER_INFO_num(signers):0)+" 個";
    auto* inner=message->d.sign->contents;
    // 只有 OpenSSL 不認得的內層型別（CTL 為 1.3.6.1.4.1.311.10.1）才以 ASN1_TYPE（d.other）保存；PKCS #7 系列型別的 d 是其他結構。
    const int inner_nid=OBJ_obj2nid(inner->type);
    const bool inner_other=inner_nid!=NID_pkcs7_data && inner_nid!=NID_pkcs7_signed && inner_nid!=NID_pkcs7_enveloped &&
        inner_nid!=NID_pkcs7_signedAndEnveloped && inner_nid!=NID_pkcs7_digest && inner_nid!=NID_pkcs7_encrypted;
    if(inner_other && inner->d.other && (inner->d.other->type==V_ASN1_SEQUENCE || inner->d.other->type==V_ASN1_OCTET_STRING)){
        // CertificateTrustList ::= SEQUENCE { version INTEGER OPTIONAL, subjectUsage SEQUENCE OF OID, listIdentifier OCTET STRING OPTIONAL,
        //   sequenceNumber INTEGER OPTIONAL, thisUpdate Time, nextUpdate Time OPTIONAL, subjectAlgorithm, trustedSubjects SEQUENCE OF … OPTIONAL, … }
        const auto* string=inner->d.other->type==V_ASN1_SEQUENCE?inner->d.other->value.sequence:inner->d.other->value.octet_string;
        std::span<const std::uint8_t> data(ASN1_STRING_get0_data(string),static_cast<std::size_t>(ASN1_STRING_length(string)));
        // SEQUENCE 形式的值與 CMS 形式（OCTET STRING）的內容都是完整的 CTL SEQUENCE DER。
        std::span<const std::uint8_t> fields;if(const auto outer=catalog_codec::read(data);outer && outer->tag==0x30)fields=outer->value;
        const auto time=[](const catalog_codec::Tlv& item){
            std::string digits(item.value.begin(),item.value.end());
            if(digits.size()<12 || !std::all_of(digits.begin(),digits.begin()+12,[](char c){return c>='0' && c<='9';}))return std::string("（格式不明）");
            if(item.tag==0x17)digits=(digits[0]<'5'?"20":"19")+digits;
            if(digits.size()<14)return digits;return digits.substr(0,4)+"/"+digits.substr(4,2)+"/"+digits.substr(6,2)+" "+digits.substr(8,2)+":"+digits.substr(10,2)+":"+digits.substr(12,2)+" UTC";};
        auto item=catalog_codec::read(fields);if(item && item->tag==0x02)item=catalog_codec::read(fields);
        if(item && item->tag==0x30){
            std::string usages;auto list=item->value;
            while(const auto usage=catalog_codec::read(list)){if(usage->tag!=0x06)break;if(!usages.empty())usages+="、";usages+=catalog_codec::oid_text(usage->value);}
            text+="\n\n用途："+(usages.empty()?std::string("（無）"):usages);
            item=catalog_codec::read(fields);if(item && item->tag==0x04)item=catalog_codec::read(fields);if(item && item->tag==0x02)item=catalog_codec::read(fields);
            if(item && (item->tag==0x17 || item->tag==0x18)){text+="\n\n生效日期：\n  "+time(*item);item=catalog_codec::read(fields);
                if(item && (item->tag==0x17 || item->tag==0x18)){text+="\n\n下次更新：\n  "+time(*item);item=catalog_codec::read(fields);}
                if(item && item->tag==0x30)item=catalog_codec::read(fields); // subjectAlgorithm
                std::size_t count=0;if(item && item->tag==0x30){auto subjects=item->value;while(catalog_codec::read(subjects))++count;}
                text+="\n\n項目："+std::to_string(count)+" 個";}
        }
    }
    return utf8_to_utf16_lossy(text);
}
std::string base64_text(std::span<const std::uint8_t> bytes){
    std::string out(4*((bytes.size()+2)/3)+1,'\0');
    const auto length=EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()),bytes.data(),static_cast<int>(bytes.size()));
    out.resize(length>0?static_cast<std::size_t>(length):0);return out;
}
std::optional<std::vector<std::uint8_t>> base64_bytes(std::string_view text){
    std::string clean;for(const char c:text)if(c!='\r' && c!='\n' && c!=' ' && c!='\t' && c!='\0')clean.push_back(c);
    if(clean.empty() || clean.size()%4)return std::nullopt;
    std::vector<std::uint8_t> out(clean.size()/4*3);
    const auto length=EVP_DecodeBlock(out.data(),reinterpret_cast<const unsigned char*>(clean.data()),static_cast<int>(clean.size()));if(length<0)return std::nullopt;
    std::size_t size=static_cast<std::size_t>(length);if(clean.ends_with("=="))size-=2;else if(clean.ends_with("="))size-=1;out.resize(size);return out;
}
// 憑證的 PEM 文字（與 CryptBinaryToString CRYPT_STRING_BASE64HEADER 相同：每行 64 字元、CRLF）。
std::vector<std::uint8_t> certificate_pem(std::span<const std::uint8_t> der){
    const auto body=base64_text(der);std::string text="-----BEGIN CERTIFICATE-----\r\n";
    for(std::size_t at=0;at<body.size();at+=64){text+=body.substr(at,64);text+="\r\n";}
    text+="-----END CERTIFICATE-----\r\n";return {text.begin(),text.end()};
}
// 舊式 Authenticode 時間戳（szOID_RSA_counterSign 的請求型別 1.3.6.1.4.1.311.3.2.1）：請求為 base64 的
// TimeStampRequest { countersignatureType, content ContentInfo { data, [0] OCTET STRING 簽署者的 encryptedDigest } }，以 POST 送出；
// 回應為 base64 的 PKCS #7 SignedData，其簽署者成為我方第一個簽署者的 counterSignature（1.2.840.113549.1.9.6）未驗證屬性，憑證併入訊息。
template<class Files>
std::vector<std::uint8_t> add_authenticode_timestamp(std::span<const std::uint8_t> message,const std::string& url,Files& files,bool external){
    if(!external)throw UiFailure{50};
    const auto* cursor=message.data();
    std::unique_ptr<PKCS7,decltype(&PKCS7_free)> signed_message(d2i_PKCS7(nullptr,&cursor,static_cast<long>(message.size())),PKCS7_free);
    if(!signed_message || !PKCS7_type_is_signed(signed_message.get())){ERR_clear_error();throw UiFailure{0x8009310bU};}
    auto* signers=PKCS7_get_signer_info(signed_message.get());if(!signers || sk_PKCS7_SIGNER_INFO_num(signers)<1)throw UiFailure{0x8009100eU};
    auto* signer=sk_PKCS7_SIGNER_INFO_value(signers,0);
    const std::span<const std::uint8_t> digest(signer->enc_digest->data,static_cast<std::size_t>(signer->enc_digest->length));
    using namespace catalog_codec;
    const auto request=sequence({oid("1.3.6.1.4.1.311.3.2.1"),sequence({oid("1.2.840.113549.1.7.1"),tlv(0xa0,tlv(0x04,digest))})});
    HttpInput input;input.url=url;input.method="POST";input.headers.emplace_back("Content-Type","application/octet-stream");
    const auto body=base64_text(request);input.body.assign(body.begin(),body.end());
    if(assign_sandbox_certificate_roots(files,input.certificate_roots,url.starts_with("https:")))throw UiFailure{0x80072f8fU};
    const auto response=fetch_native_http(std::move(input),std::chrono::steady_clock::now()+std::chrono::seconds(60));
    if(response.error)throw UiFailure{response.error<=0xffff?0x80070000U|response.error:response.error};
    if(response.status!=200)throw UiFailure{0x80190000U|static_cast<std::uint32_t>(response.status&0xffff)}; // HTTP_E_STATUS_*
    const auto decoded=base64_bytes(std::string_view(reinterpret_cast<const char*>(response.body.data()),response.body.size()));
    if(!decoded)throw UiFailure{0x8009310bU};
    cursor=decoded->data();
    std::unique_ptr<PKCS7,decltype(&PKCS7_free)> stamp(d2i_PKCS7(nullptr,&cursor,static_cast<long>(decoded->size())),PKCS7_free);
    if(!stamp || !PKCS7_type_is_signed(stamp.get())){ERR_clear_error();throw UiFailure{0x8009310bU};}
    auto* stamp_signers=PKCS7_get_signer_info(stamp.get());if(!stamp_signers || sk_PKCS7_SIGNER_INFO_num(stamp_signers)<1)throw UiFailure{0x8009100eU};
    unsigned char* encoded=nullptr;const auto length=i2d_PKCS7_SIGNER_INFO(sk_PKCS7_SIGNER_INFO_value(stamp_signers,0),&encoded);if(length<=0){ERR_clear_error();throw UiFailure{8};}
    std::unique_ptr<unsigned char,void(*)(unsigned char*)> owned(encoded,[](unsigned char* p){OPENSSL_free(p);});
    auto* value=ASN1_STRING_new();
    if(!value || !ASN1_STRING_set(value,encoded,length) || !PKCS7_add_attribute(signer,NID_pkcs9_countersignature,V_ASN1_SEQUENCE,value)){ASN1_STRING_free(value);ERR_clear_error();throw UiFailure{8};}
    if(stamp->d.sign->cert)for(int i=0;i<sk_X509_num(stamp->d.sign->cert);++i)
        if(!PKCS7_add_certificate(signed_message.get(),sk_X509_value(stamp->d.sign->cert,i))){ERR_clear_error();throw UiFailure{8};}
    unsigned char* output=nullptr;const auto output_length=i2d_PKCS7(signed_message.get(),&output);if(output_length<=0){ERR_clear_error();throw UiFailure{8};}
    std::vector<std::uint8_t> result(output,output+output_length);OPENSSL_free(output);return result;
}
}
std::span<const WindowsServiceDescriptor> certificate_ui_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"cryptui.dll","CryptUIDlgViewCertificateW",2},{"cryptui.dll","CryptUIDlgViewCertificateA",2},{"cryptui.dll","CryptUIDlgCertMgr",1},
        // 憑證選取、內容檢視與精靈（cryptui_wizards.inc）。
        {"cryptui.dll","CryptUIDlgSelectCertificateFromStore",7,0,0,0x30},{"cryptui.dll","CryptUIDlgSelectCertificateW",1},{"cryptui.dll","CryptUIDlgSelectCertificateA",1},
        {"cryptui.dll","CryptUIDlgViewContext",6,0,0,0x11},{"cryptui.dll","CryptUIWizExport",5,0,0,0x1},{"cryptui.dll","CryptUIWizImport",5,0,0,0x1},
        {"cryptui.dll","CryptUIWizDigitalSign",5,0,0,0x1},{"cryptui.dll","CryptUIWizFreeDigitalSignContext",1},
        // CryptUIDlgSelectCertificateFromStore 的清單對話框（參照由呼叫端協程持有，對話框回傳索引＋1）。
        {"internal-cryptui","SelectionDialog",6},
        // 共用的文字清單選擇對話框：scarddlg 選卡、newdev DiShowUpdateDevice、bthprops BluetoothSelectDevices（invoke_label_selection）。
        {"internal-selection","SelectionDialog",5},
        // WinINet 的對話框與憑證／安全性資訊入口（wininet_security_ui.inc）。
        {"wininet.dll","InternetErrorDlg",5},{"wininet.dll","InternetConfirmZoneCrossing",4},{"wininet.dll","InternetConfirmZoneCrossingA",4},{"wininet.dll","InternetConfirmZoneCrossingW",4},
        {"wininet.dll","InternetGetSecurityInfoByURL",3},{"wininet.dll","InternetGetSecurityInfoByURLA",3},{"wininet.dll","InternetGetSecurityInfoByURLW",3},
        {"wininet.dll","InternetShowSecurityInfoByURL",2},{"wininet.dll","InternetShowSecurityInfoByURLA",2},{"wininet.dll","InternetShowSecurityInfoByURLW",2},
        {"wininet.dll","InternetGetCertByURL",3},{"wininet.dll","InternetGetCertByURLA",3},
        {"wininet.dll","ShowX509EncodedCertificate",3},{"wininet.dll","ParseX509EncodedCertificateForListBoxEntry",4},{"wininet.dll","ShowClientAuthCerts",1},
        {"wininet.dll","ShowSecurityInfo",2},{"wininet.dll","ShowCertificate",2}
    };return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_certificate_ui(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.family=="internal-selection")return invoke_label_selection(state,memory,service,u"選取項目",u"請選取一個項目。");
    if(service.family=="wininet.dll"){
        try{
            return nested_continuation(state,memory,"WinINet 對話框",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
#include "wininet_security_ui.inc"
            });
        }catch(const MemoryFault&){
            // 回傳 BOOL 的入口設定 LastError；其餘入口直接回傳錯誤碼。
            const WindowsCall call(state,memory,service);const bool boolean=service.symbol.find("ByURL")!=std::string_view::npos;
            if(boolean)last_error_=998;call.return_to(state,boolean?0U:998U);return std::nullopt;
        }
    }
    const WindowsCall arg(state,memory,service);const bool wide=service.symbol.ends_with('W');const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto fail=[&](std::uint32_t error){last_error_=error;arg.return_to(state,0);return std::optional<std::uint32_t>{};};
    try{
#include "cryptui_wizards.inc"
        if(service.symbol=="CryptUIDlgCertMgr"){
            // CRYPTUI_CERT_MGR_STRUCT：dwSize、hwndParent、dwFlags、pwszTitle、pszInitUsageOID。列出受信任根憑證存放區。
            const auto info=arg(0);if(!info || memory.load(GuestAddress{info},32)<3*unit+unit)return fail(87);
            const auto normalized=dialog_owner(memory.load(GuestAddress{info+unit},bits));if(!normalized.has_value())return fail(1400);
            const auto owner=*normalized,title_pointer=memory.load(GuestAddress{info+3*unit},bits);
            if(!native_gui_)return fail(50);
            const auto roots=sandbox_certificate_roots(filesystem_);if(roots.error)return fail(roots.error);
            GuiCertificateManager manager;std::vector<std::u16string> labels;
            {std::unique_ptr<BIO,decltype(&BIO_free)> input(BIO_new_mem_buf(roots.pem.data(),static_cast<int>(roots.pem.size())),BIO_free);
                while(auto* raw=input?PEM_read_bio_X509(input.get(),nullptr,nullptr,nullptr):nullptr){
                    std::unique_ptr<X509,decltype(&X509_free)> certificate(raw,X509_free);unsigned char* der=nullptr;const auto size=i2d_X509(certificate.get(),&der);if(size<=0)continue;
                    manager.certificates.emplace_back(der,der+size);OPENSSL_free(der);
                    std::string label;const auto* subject=X509_get_subject_name(certificate.get());
                    for(const int nid:{NID_commonName,NID_organizationalUnitName,NID_organizationName}){const auto at=X509_NAME_get_index_by_NID(subject,nid,-1);if(at<0)continue;
                        unsigned char* text=nullptr;const auto length=ASN1_STRING_to_UTF8(&text,X509_NAME_ENTRY_get_data(X509_NAME_get_entry(subject,at)));if(length>0){label.assign(reinterpret_cast<char*>(text),static_cast<std::size_t>(length));OPENSSL_free(text);break;}}
                    labels.push_back(utf8_to_utf16_lossy(label.empty()?std::string("(未命名)"):label));
                    if(manager.certificates.size()>=4096)break;
                }}
            std::u16string title=u"憑證";if(title_pointer)title=read_utf16(memory,GuestAddress{title_pointer},1024);
            GuiWindow dialog;dialog.dpi_context=effective_dpi_context();dialog.thread=threads_.current;dialog.title=title;dialog.class_name=u"#32770";dialog.dialog=true;dialog.modal=true;dialog.builtin=true;
            dialog.owner=owner;dialog.width=760;dialog.height=440;dialog.style=0x10000000U;dialog.visible=true;dialog.extra.resize(40);dialog.default_id=3;
            dialog.procedure=resolve("user32.dll","DefDlgProcW").value;dialog.certificate_manager=std::move(manager);
            const auto handle=allocate_gui_window();std::vector<GuiWindowCreation> plans{{handle,std::move(dialog),true}};
            const auto add=[&](std::u16string_view cls,std::u16string text,std::uint32_t id,std::int32_t x,std::int32_t y,std::uint32_t width,std::uint32_t height,std::uint32_t style,const std::vector<std::u16string>* items=nullptr){
                GuiWindow child;child.dpi_context=effective_dpi_context();child.class_name=std::u16string(cls);child.title=std::move(text);child.id=id;child.x=x;child.y=y;child.width=width;child.height=height;
                child.thread=threads_.current;child.parent=handle;child.style=style|0x50000000U;child.visible=true;child.builtin=true;child.control_class=child.class_name;child.procedure=stock_gui_proc(child.class_name,true);
                if(items){for(const auto& label:*items){GuiItem item;item.handle=gui_.next_item++;item.text=label;child.items.push_back(std::move(item));}child.selection=child.items.empty()?-1:0;}
                plans.push_back({allocate_gui_window(),std::move(child),true});
            };
            add(u"static",u"受信任的根憑證授權單位（"+utf8_to_utf16_lossy(std::to_string(labels.size()))+u" 個）",0xffff,20,12,320,22,0);
            add(u"listbox",u"",200,20,40,320,330,0x00a00001U,&labels); // LBS_NOTIFY、WS_VSCROLL、WS_BORDER
            add(u"static",u"選取憑證後按「檢視」顯示詳細內容。",201,360,40,380,330,0);
            add(u"button",u"檢視",3,550,385,90,28,0x00010001U);add(u"button",u"關閉",2,650,385,90,28,0x00010000U);
            return start_gui_creation(state,memory,std::move(plans));
        }
        // CRYPTUI_VIEWCERTIFICATE_STRUCT：dwSize、hwndParent、dwFlags、szTitle、pCertContext……
        const auto info=arg(0);if(!info)return fail(87);
        const std::uint64_t parent_at=unit,flags_at=2*unit,title_at=3*unit,context_at=4*unit;
        if(memory.load(GuestAddress{info},32)<context_at+unit)return fail(87);
        if(arg(1)){memory.check(GuestAddress{arg(1)},4,Access::Write);memory.store(GuestAddress{arg(1)},32,0);}
        const auto normalized=dialog_owner(memory.load(GuestAddress{info+parent_at},bits));if(!normalized.has_value())return fail(1400);
        const auto owner=*normalized;
        (void)flags_at;const auto title_pointer=memory.load(GuestAddress{info+title_at},bits),context=memory.load(GuestAddress{info+context_at},bits);if(!context)return fail(87);
        // CERT_CONTEXT：dwCertEncodingType、pbCertEncoded、cbCertEncoded。
        const auto encoded=memory.load(GuestAddress{context+unit},bits),size=memory.load(GuestAddress{context+2*unit},32);
        if(!encoded || !size || size>1024U*1024U)return fail(87);
        std::vector<std::uint8_t> der(static_cast<std::size_t>(size));memory.read(GuestAddress{encoded},der);
        const auto text=describe(der);if(!text)return fail(0x80092002U); // CRYPT_E_BAD_ENCODE
        std::u16string title=u"憑證";if(title_pointer)title=wide?read_utf16(memory,GuestAddress{title_pointer},1024):ansi_to_utf16_lossy(read_ansi(memory,title_pointer,2048));
        const auto body=utf16_bytes(*text),caption=utf16_bytes(title);
        const auto scratch=allocate_heap(memory,body.size()+caption.size());if(!scratch)return fail(8);
        memory.write(GuestAddress{scratch},body);memory.write(GuestAddress{scratch+body.size()},caption);
        // MessageBoxW 回傳 IDOK(1)，即 CryptUIDlgViewCertificate 的 TRUE。
        start_callbacks(state,memory,{{resolve("user32.dll","MessageBoxW").value,{owner,scratch,scratch+body.size(),0x40U}}},Continuation::ReturnCallbackFreeHeap,scratch);
        return std::nullopt;
    }catch(const MemoryFault&){return fail(998);}catch(const std::bad_alloc&){return fail(8);}
}
std::optional<std::uint32_t> WindowsServices::start_selection_dialog(GuestState& state,GuestMemory& memory,std::uint64_t owner,std::u16string title,std::u16string prompt,
    std::vector<std::u16string> labels,std::vector<std::vector<std::uint8_t>> certificates,std::u16string detail){
    // 選取模式由 windows_gui.cpp 依 certificate_manager.select 處理：清單（200）通知與「檢視」（3）不結束對話框，確定（1）回索引＋1。
    GuiCertificateManager manager;manager.select=true;manager.certificates=std::move(certificates);manager.certificates.resize(labels.size());
    const bool details=!detail.empty();const std::uint32_t width=details?780U:540U;
    GuiWindow dialog;dialog.dpi_context=effective_dpi_context();dialog.thread=threads_.current;dialog.title=std::move(title);dialog.class_name=u"#32770";dialog.dialog=true;dialog.modal=true;dialog.builtin=true;
    dialog.owner=owner;dialog.width=width;dialog.height=470;dialog.style=0x10000000U;dialog.visible=true;dialog.extra.resize(40);dialog.default_id=1;
    dialog.procedure=resolve("user32.dll","DefDlgProcW").value;dialog.certificate_manager=std::move(manager);
    const auto handle=allocate_gui_window();std::vector<GuiWindowCreation> plans{{handle,std::move(dialog),true}};
    const auto add=[&](std::u16string_view cls,std::u16string text,std::uint32_t id,std::int32_t x,std::int32_t y,std::uint32_t w,std::uint32_t h,std::uint32_t style,const std::vector<std::u16string>* items=nullptr){
        GuiWindow child;child.dpi_context=effective_dpi_context();child.class_name=std::u16string(cls);child.title=std::move(text);child.id=id;child.x=x;child.y=y;child.width=w;child.height=h;
        child.thread=threads_.current;child.parent=handle;child.style=style|0x50000000U;child.visible=true;child.builtin=true;child.control_class=child.class_name;child.procedure=stock_gui_proc(child.class_name,true);
        if(items){for(const auto& label:*items){GuiItem item;item.handle=gui_.next_item++;item.text=label;child.items.push_back(std::move(item));}child.selection=child.items.empty()?-1:0;}
        plans.push_back({allocate_gui_window(),std::move(child),true});
    };
    add(u"static",std::move(prompt),0xffff,20,12,width-40,22,0);
    add(u"listbox",u"",200,20,40,details?440U:width-40,340,0x00a00001U,&labels); // LBS_NOTIFY、WS_VSCROLL、WS_BORDER
    if(details){add(u"static",std::move(detail),201,480,40,280,340,0);add(u"button",u"檢視",3,460,400,90,28,0x00010000U);}
    add(u"button",u"確定",1,static_cast<std::int32_t>(width)-220,400,90,28,0x00010001U);add(u"button",u"取消",2,static_cast<std::int32_t>(width)-120,400,90,28,0x00010000U);
    return start_gui_creation(state,memory,std::move(plans));
}
std::optional<std::uint64_t> WindowsServices::dialog_owner(std::uint64_t owner){
    if(!owner || owner==gui_.desktop)return 0;
    // 子視窗不能當擁有者：與 DialogBox 相同改用頂層祖先，模態期間才會停用整個框架。
    if(const auto local=gui_expand_short_window(gui_,owner);gui_.windows.contains(local)){const auto root=gui_root_window(local);return root?root:local;}
    if(shared_gui_window(owner,false))return 0;
    return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::invoke_label_selection(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,std::u16string title,std::u16string prompt){
    // SelectionDialog(hwnd, title, prompt, labels（count 個連續的 UTF-16 字串）, count)：回所選項目的索引＋1，取消或關閉為 0；失敗回 0 並設定 last error。
    const WindowsCall arg(state,memory,service);
    const auto fail=[&](std::uint32_t error){last_error_=error;arg.return_to(state,0);return std::optional<std::uint32_t>{};};
    try{
        const auto count=arg(4);
        if(count>4096 || (count && !arg(3)))return fail(87);
        // 桌面視窗（GetDesktopWindow）與其他程序的視窗作擁有者時等同沒有擁有者；短控制代碼先展開。
        const auto normalized=dialog_owner(arg(0));if(!normalized.has_value())return fail(1400);const auto owner=*normalized;
        if(!native_gui_)return fail(50);
        std::vector<std::u16string> labels;std::uint64_t at=arg(3);
        for(std::uint64_t i=0;i<count;++i){auto label=read_utf16(memory,GuestAddress{at},4096);at+=(label.size()+1)*2;labels.push_back(std::move(label));}
        // 標題與提示超過上限時截斷（與 cryptui 的清單對話框相同）。
        if(arg(1))title=read_utf16_truncated(memory,GuestAddress{arg(1)},1024);
        if(arg(2))prompt=read_utf16_truncated(memory,GuestAddress{arg(2)},4096);
        return start_selection_dialog(state,memory,owner,std::move(title),std::move(prompt),std::move(labels),{},{});
    }catch(const MemoryFault&){return fail(998);}
    catch(const HostCallFault&){return fail(87);}
    catch(const std::invalid_argument&){return fail(87);} // 標籤超過 4096 字元
}
void WindowsServices::show_certificate_selection(std::uint64_t dialog){
    const auto& certificates=gui_.windows.at(dialog).certificate_manager->certificates;std::int32_t selected=-1;std::uint64_t detail=0;
    for(const auto& [child,window]:gui_.windows){if(window.parent!=dialog)continue;if(window.id==200)selected=window.selection;else if(window.id==201)detail=child;}
    if(!detail)return;
    auto& label=gui_.windows.at(detail);
    if(selected<0 || static_cast<std::size_t>(selected)>=certificates.size())label.title=u"請先在左側清單選取一張憑證。";
    else if(const auto text=describe(certificates[static_cast<std::size_t>(selected)]))label.title=*text;else label.title=u"這張憑證無法解碼。";
    present_gui(detail);
}
}
