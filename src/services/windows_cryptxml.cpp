// cryptxml.dll：W3C XML 數位簽章（XMLDSig 1.0）的編碼、解碼、簽署與驗證。
// - 文件以 libxml2 的 DOM 保存（輸入拒絕 DTD、不連網），客體看到的 CRYPT_XML_DOC_CTXT／SIGNATURE／REFERENCE／OBJECT 結構配置在
//   客體堆積，位址同時是 HCRYPTXML；每次變更後重寫內容，結構位址在文件關閉前不變，字串保留到 CryptXmlClose 才一併釋放。
//   解碼文件開啟後內容不再變動，指標陣列與 Encoded／DigestValue 等內容也保留到關閉；編碼時每次修改（建立參照、加入物件、提供雜湊、
//   簽署）重新配置指標陣列與內容區塊，先前取得的陣列指標在下一次修改後失效。修改失敗時撤回本次加入文件的節點。
// - 演算法：雜湊 SHA-1／256／384／512；簽章 RSA（PKCS#1 v1.5）、DSA-SHA1、ECDSA（P-256／384／521，簽章值為 r||s）、HMAC（可截短，
//   HMACOutputLength 以位元計）。正規化與轉換：Canonical XML 1.0、Exclusive C14N（各含 #WithComments，Exclusive 支援
//   InclusiveNamespaces PrefixList）、enveloped-signature、base64。CRYPT_XML_FLAG_DISABLE_EXTENSIONS 只是不載入已註冊的擴充，本引擎
//   本來就只有內建實作，因此接受但不影響結果。
// - 參照：URI 為空字串（整份文件，不含註解）、#xpointer(/)、#id、#xpointer(id('id')) 在文件內解析（Id／ID／id 或 xml:id，重複則
//   CRYPT_XML_E_NON_UNIQUE_ID）；其他 URI 或沒有 URI 由應用程式以 CryptXmlDigestReference 提供資料。解碼時內部參照在開啟時即計算並比對
//   （CRYPT_XML_STATUS_INTERNAL_REFERENCE、DIGEST_VALID／ERROR_DIGEST_INVALID），外部參照在提供資料前為 ERROR_NOT_RESOLVED。
// - 轉換鏈：預設只有內建轉換；OpenTo* 指定 CRYPT_XML_TRANSFORM_CHAIN_CONFIG 時只接受其中的 URI，pfnCreateTransform 為本引擎內建項目
//   （CryptXmlGetTransforms 傳回者）時直接在宿主端處理，否則呼叫客體的轉換：輸入以本引擎的資料提供者（internal-cryptxml-provider）
//   交給客體，再從客體填入的輸出提供者讀到結束並關閉。客體直接呼叫內建 pfnCreateTransform 時，輸出提供者第一次讀取才向輸入提供者
//   讀完全部資料並套用轉換；此時沒有所屬簽章，enveloped-signature 不移除任何節點。
// - 簽署：先計算 Manifest 參照，再計算 SignedInfo 參照（內部參照每次 CryptXmlSign 重新計算，應用程式已用 CryptXmlDigestReference
//   提供的值保留），正規化 SignedInfo 後簽署。金鑰為 CryptoAPI（AT_KEYEXCHANGE／AT_SIGNATURE）或 NCrypt（CERT_NCRYPT_KEY_SPEC）；
//   HMAC 用 CryptXmlSetHMACSecret 的密鑰（複製保存）。CRYPT_XML_SIGN_ADD_KEYVALUE 依金鑰寫入 RSA／DSA／ECDSA KeyValue（ECDSA 預設
//   RFC 4050 格式，CRYPT_XML_FLAG_ECDSA_DSIG11 改用 XMLDSig 1.1 ECKeyValue）。找不到憑證時本引擎不顯示選擇視窗。
// - 驗章：hKey 為 BCrypt 公鑰；NULL 時用 KeyInfo 的 KeyValue 匯入的金鑰（解碼時匯入，CRYPT_XML_STATUS_KEY_AVAILABLE，金鑰隨文件
//   關閉釋放）。簽章不符回 CRYPT_XML_E_INVALID_SIGNATURE 並設定 CRYPT_XML_STATUS_ERROR_SIGNATURE_INVALID。
// - CryptXmlClose：文件（解碼）或簽章（編碼開啟的）handle 釋放整份文件；其餘子 handle 屬於文件，關閉時不做事。
// - 限制：不支援 XPath／XSLT 轉換與 RetrievalMethod 解析（保留為自訂項目）；CryptXmlEncode 只輸出 UTF-8、UTF-16LE、UTF-16BE。
#include "x64arm/windows_services.hpp"
#include "x64arm/crypto.hpp"
#include "x64arm/ncrypt.hpp"
#include "x64arm/unicode.hpp"
#include "service_callback_task.hpp"
#include "cng_asymmetric.hpp"
#include <libxml/c14n.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/dsa.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <algorithm>
#include <cctype>
#include <climits>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace x64arm {
namespace {
using Bytes=std::vector<std::uint8_t>;
constexpr std::uint32_t e_large=0x80092101U,e_too_many_transforms=0x80092102U,e_encoding=0x80092103U,e_algorithm=0x80092104U,
    e_transform=0x80092105U,e_handle=0x80092106U,e_operation=0x80092107U,e_unresolved=0x80092108U,e_invalid_signature=0x8009210AU,
    e_hash_failed=0x8009210BU,e_sign_failed=0x8009210CU,e_verify_failed=0x8009210DU,e_too_many_signatures=0x8009210EU,
    e_invalid_keyvalue=0x8009210FU,e_unexpected_xml=0x80092110U,e_signer=0x80092111U,e_non_unique_id=0x80092112U;
constexpr std::uint32_t e_invalidarg=0x80070057U,e_outofmemory=0x8007000EU,nte_bad_algid=0x80090008U,nte_bad_uid=0x80090001U,
    nte_no_key=0x8009000DU,nte_bad_key=0x80090003U,nte_invalid_handle=0x80090026U,nte_bad_key_state=0x8009000BU,nte_perm=0x80090010U;
constexpr std::uint32_t flag_create_object=1U,flag_dsig11=0x04000000U,flag_name=0x08000000U,flag_disable_extensions=0x10000000U,
    flag_ncname=0x20000000U,flag_always_encoded=0x40000000U,flag_no_serialize=0x80000000U;
constexpr std::uint32_t status_not_resolved=1U,status_digest_invalid=2U,status_bad_algorithm=5U,status_bad_transform=8U,
    status_signature_invalid=0x10000U,status_keyinfo=0x20000U;
constexpr std::uint32_t info_internal=1U,info_key=2U,info_digest_valid=8U,info_signature_valid=0x10000U,info_encode=0x80000000U;
constexpr std::size_t host_limit=256U*1024U*1024U;
constexpr std::uint32_t chunk=65536U;
constexpr const char* ds="http://www.w3.org/2000/09/xmldsig#";
constexpr const char* ds_more="http://www.w3.org/2001/04/xmldsig-more#";
constexpr const char* ds11="http://www.w3.org/2009/xmldsig11#";
constexpr const char* exc_ns="http://www.w3.org/2001/10/xml-exc-c14n#";
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
void need(bool value,std::uint32_t code){if(!value)fail(code);}
// 客體提供的 UTF-16 字串轉為 UTF-8；含孤立代理字元時為 E_INVALIDARG（轉換例外不逃出服務）。
std::string guest_utf8(std::u16string_view text){try{return utf16_to_utf8(text);}catch(const std::invalid_argument&){fail(e_invalidarg);}}

enum class Family {Hash,Rsa,Dsa,Ecdsa,Hmac};
struct Algorithm {const char* uri;const char* name;std::uint32_t group;const char* cng;const char* extra;Family family;};
constexpr Algorithm algorithms[]{
    {"http://www.w3.org/2000/09/xmldsig#sha1","sha1",1,"SHA1",nullptr,Family::Hash},
    {"http://www.w3.org/2001/04/xmlenc#sha256","sha256",1,"SHA256",nullptr,Family::Hash},
    {"http://www.w3.org/2001/04/xmldsig-more#sha384","sha384",1,"SHA384",nullptr,Family::Hash},
    {"http://www.w3.org/2001/04/xmlenc#sha512","sha512",1,"SHA512",nullptr,Family::Hash},
    {"http://www.w3.org/2000/09/xmldsig#rsa-sha1","rsa-sha1",2,"SHA1","RSA",Family::Rsa},
    {"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256","rsa-sha256",2,"SHA256","RSA",Family::Rsa},
    {"http://www.w3.org/2001/04/xmldsig-more#rsa-sha384","rsa-sha384",2,"SHA384","RSA",Family::Rsa},
    {"http://www.w3.org/2001/04/xmldsig-more#rsa-sha512","rsa-sha512",2,"SHA512","RSA",Family::Rsa},
    {"http://www.w3.org/2000/09/xmldsig#dsa-sha1","dsa-sha1",2,"SHA1","DSA",Family::Dsa},
    {"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha1","ecdsa-sha1",2,"SHA1","ECDSA",Family::Ecdsa},
    {"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256","ecdsa-sha256",2,"SHA256","ECDSA",Family::Ecdsa},
    {"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha384","ecdsa-sha384",2,"SHA384","ECDSA",Family::Ecdsa},
    {"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha512","ecdsa-sha512",2,"SHA512","ECDSA",Family::Ecdsa},
    {"http://www.w3.org/2000/09/xmldsig#hmac-sha1","hmac-sha1",2,"SHA1",nullptr,Family::Hmac},
    {"http://www.w3.org/2001/04/xmldsig-more#hmac-sha256","hmac-sha256",2,"SHA256",nullptr,Family::Hmac},
    {"http://www.w3.org/2001/04/xmldsig-more#hmac-sha384","hmac-sha384",2,"SHA384",nullptr,Family::Hmac},
    {"http://www.w3.org/2001/04/xmldsig-more#hmac-sha512","hmac-sha512",2,"SHA512",nullptr,Family::Hmac},
};
const Algorithm* find_algorithm(std::string_view uri,std::uint32_t group){
    for(const auto& a:algorithms)if(uri==a.uri && (!group || a.group==group))return &a;
    return nullptr;
}
enum class Step {Enveloped,C14n,C14nComments,Exclusive,ExclusiveComments,Base64};
struct StepName {const char* uri;Step step;std::uint32_t flags;};
constexpr StepName steps[]{
    {"http://www.w3.org/2000/09/xmldsig#enveloped-signature",Step::Enveloped,2},
    {"http://www.w3.org/TR/2001/REC-xml-c14n-20010315",Step::C14n,2},
    {"http://www.w3.org/TR/2001/REC-xml-c14n-20010315#WithComments",Step::C14nComments,2},
    {"http://www.w3.org/2001/10/xml-exc-c14n#",Step::Exclusive,2},
    {"http://www.w3.org/2001/10/xml-exc-c14n#WithComments",Step::ExclusiveComments,2},
    {"http://www.w3.org/2000/09/xmldsig#base64",Step::Base64,1},
};
// 簽章演算法使用的雜湊（同一 CNG 雜湊名稱的雜湊演算法）。
const Algorithm& hash_for(const Algorithm& signature){
    for(const auto& d:algorithms)if(d.group==1 && std::string_view(d.cng)==signature.cng)return d;
    fail(e_algorithm);
}
std::optional<Step> builtin_step(std::string_view uri){for(const auto& s:steps)if(uri==s.uri)return s.step;return std::nullopt;}
bool canonicalization(Step s){return s!=Step::Enveloped && s!=Step::Base64;}
struct Curve {const char* group;const char* urn;unsigned width;};
constexpr Curve curves[]{{"prime256v1","urn:oid:1.2.840.10045.3.1.7",32},{"secp384r1","urn:oid:1.3.132.0.34",48},{"secp521r1","urn:oid:1.3.132.0.35",66}};

// libxml2 輔助
using Doc=std::shared_ptr<xmlDoc>;
const xmlChar* x(const char* s){return reinterpret_cast<const xmlChar*>(s);}
std::string u8(const xmlChar* s){return s?std::string(reinterpret_cast<const char*>(s)):std::string{};}
constexpr int parse_options=XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING;
Doc parse(std::span<const std::uint8_t> bytes,std::uint32_t charset){
    need(bytes.size()<=static_cast<std::size_t>(INT_MAX),e_large);need(!bytes.empty(),e_unexpected_xml);
    const char* encoding=charset==1?"UTF-8":charset==2?"UTF-16LE":charset==3?"UTF-16BE":nullptr;
    auto* raw=xmlReadMemory(reinterpret_cast<const char*>(bytes.data()),static_cast<int>(bytes.size()),nullptr,encoding,parse_options);
    need(raw!=nullptr,e_unexpected_xml);Doc doc(raw,xmlFreeDoc);
    need(!doc->intSubset && !doc->extSubset && xmlDocGetRootElement(doc.get()),e_unexpected_xml); // 拒絕 DTD（實體展開）
    return doc;
}
// 在文件某節點的範圍內解析 UTF-8 片段（繼承該處的命名空間）。libxml2 會以 doc->encoding 解讀片段，片段一律是 UTF-8，
// 因此解析期間暫時清除文件的編碼名稱，結束（含失敗）後還原。
xmlNodePtr parse_fragment(xmlNodePtr context,const std::string& text){
    need(text.size()<=static_cast<std::size_t>(INT_MAX),e_large);const auto doc=context->doc;need(doc!=nullptr,e_unexpected_xml);
    struct Encoding {xmlDocPtr doc;const xmlChar* saved;~Encoding(){doc->encoding=saved;}} restore{doc,doc->encoding};doc->encoding=nullptr;
    xmlNodePtr list=nullptr;const auto result=xmlParseInNodeContext(context,text.data(),static_cast<int>(text.size()),parse_options,&list);
    if(result!=XML_ERR_OK){if(list)xmlFreeNodeList(list);fail(e_unexpected_xml);}
    return list;
}
// 未指定 CRYPT_XML_PROPERTY_XML_OUTPUT_CHARSET 時，Encoded 片段的字元集繼承開啟的文件：明確指定的字元集照用；AUTO 依 BOM，
// 其次依開頭位元組（沒有 BOM 的 UTF-16），最後依宣告的編碼，都不是 UTF-16 時用 UTF-8。
std::uint32_t inherited_charset(std::span<const std::uint8_t> b,std::uint32_t charset,xmlDocPtr doc){
    if(charset>=1 && charset<=3)return charset;
    if(b.size()>=2 && b[0]==0xff && b[1]==0xfe)return 2;
    if(b.size()>=2 && b[0]==0xfe && b[1]==0xff)return 3;
    if(b.size()>=2 && !b[0] && b[1])return 3;
    if(b.size()>=2 && b[0] && !b[1])return 2;
    std::string e=doc?u8(doc->encoding):std::string{};for(auto& ch:e)ch=static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if(e=="utf-16be")return 3;
    if(e=="utf-16le" || e=="utf-16")return 2;
    return 1;
}
// 失敗時依相反順序撤回已完成的修改（文件節點與模型）；commit 後不再撤回。撤回動作不丟例外。
struct Rollback {
    std::vector<std::function<void()>> steps;
    Rollback()=default;Rollback(const Rollback&)=delete;Rollback& operator=(const Rollback&)=delete;
    void add(std::function<void()> step){steps.push_back(std::move(step));}
    void commit(){steps.clear();}
    ~Rollback(){for(auto it=steps.rbegin();it!=steps.rend();++it)(*it)();}
};
// CryptXmlSign 的節點替換：舊節點先取下保留，成功才釋放；失敗（含簽署協程中的失敗）時移除新節點並把舊節點放回原位。
// 保留文件的 shared_ptr，釋放節點時文件（及其字典）仍然存在。加入的節點彼此不巢狀。
struct NodeSwap {
    struct Saved {xmlNodePtr node,parent,next;};
    Doc doc;std::vector<Saved> removed;std::vector<xmlNodePtr> added;bool settled{};
    explicit NodeSwap(Doc owner):doc(std::move(owner)){}
    NodeSwap(const NodeSwap&)=delete;NodeSwap& operator=(const NodeSwap&)=delete;
    void remove(xmlNodePtr n){removed.push_back({n,n->parent,n->next});xmlUnlinkNode(n);}
    void add(xmlNodePtr n){added.push_back(n);}
    void replace(xmlNodePtr from,xmlNodePtr to){std::replace(added.begin(),added.end(),from,to);}
    void commit(){for(const auto& saved:removed)xmlFreeNode(saved.node);removed.clear();added.clear();settled=true;}
    void rollback(){
        for(auto it=added.rbegin();it!=added.rend();++it){xmlUnlinkNode(*it);xmlFreeNode(*it);}
        for(auto it=removed.rbegin();it!=removed.rend();++it){if(it->next)xmlAddPrevSibling(it->next,it->node);else xmlAddChild(it->parent,it->node);}
        removed.clear();added.clear();settled=true;
    }
    ~NodeSwap(){if(!settled)rollback();}
};
std::optional<std::string> attribute(xmlNodePtr n,const char* name){
    xmlChar* v=xmlGetNoNsProp(n,x(name));if(!v)return std::nullopt;std::string out=u8(v);xmlFree(v);return out;
}
std::string content(xmlNodePtr n){xmlChar* v=xmlNodeGetContent(n);std::string out=u8(v);if(v)xmlFree(v);return out;}
bool named(xmlNodePtr n,const char* local,const char* ns=ds){
    return n && n->type==XML_ELEMENT_NODE && n->ns && u8(n->ns->href)==ns && u8(n->name)==local;
}
std::vector<xmlNodePtr> elements(xmlNodePtr n){
    std::vector<xmlNodePtr> out;if(!n)return out;for(auto c=n->children;c;c=c->next)if(c->type==XML_ELEMENT_NODE)out.push_back(c);return out;
}
xmlNodePtr child(xmlNodePtr n,const char* local,const char* ns=ds){for(const auto c:elements(n))if(named(c,local,ns))return c;return nullptr;}
std::string dump(xmlNodePtr n){
    std::unique_ptr<xmlBuffer,decltype(&xmlBufferFree)> buffer(xmlBufferCreate(),xmlBufferFree);need(bool(buffer),e_outofmemory);
    need(xmlNodeDump(buffer.get(),n->doc,n,0,0)>=0,e_encoding);
    return std::string(reinterpret_cast<const char*>(xmlBufferContent(buffer.get())),static_cast<std::size_t>(xmlBufferLength(buffer.get())));
}
bool id_attribute(xmlAttrPtr a){
    const auto name=u8(a->name);if(!a->ns)return name=="Id" || name=="ID" || name=="id";
    return name=="id" && u8(a->ns->href)=="http://www.w3.org/XML/1998/namespace";
}
// 以 Id 屬性找元素；同一值出現在兩個元素為 CRYPT_XML_E_NON_UNIQUE_ID。
xmlNodePtr find_id(xmlDocPtr doc,std::string_view id){
    xmlNodePtr found=nullptr;std::vector<xmlNodePtr> stack{xmlDocGetRootElement(doc)};
    while(!stack.empty()){
        const auto n=stack.back();stack.pop_back();if(!n)continue;
        for(auto a=n->properties;a;a=a->next){
            if(!id_attribute(a))continue;
            xmlChar* v=xmlNodeListGetString(doc,a->children,1);const bool same=u8(v)==id;if(v)xmlFree(v);
            if(same){need(!found || found==n,e_non_unique_id);found=n;}
        }
        for(auto c=n->last;c;c=c->prev)if(c->type==XML_ELEMENT_NODE)stack.push_back(c);
    }
    return found;
}
Bytes base64(std::string_view text){
    Bytes out;std::uint32_t acc=0;unsigned bits=0;std::size_t pad=0,count=0;
    for(const char c:text){
        if(c==' ' || c=='\t' || c=='\r' || c=='\n')continue;
        ++count;if(c=='='){++pad;continue;}
        need(!pad,e_unexpected_xml);
        const int v=c>='A' && c<='Z'?c-'A':c>='a' && c<='z'?c-'a'+26:c>='0' && c<='9'?c-'0'+52:c=='+'?62:c=='/'?63:-1;
        need(v>=0,e_unexpected_xml);
        acc=(acc<<6)|static_cast<std::uint32_t>(v);bits+=6;
        if(bits>=8){bits-=8;out.push_back(static_cast<std::uint8_t>(acc>>bits));acc&=(1U<<bits)-1U;}
    }
    need(count%4==0 && pad<=2,e_unexpected_xml);return out;
}
std::string encode64(std::span<const std::uint8_t> b){return crypto_base64_encode(b);}
std::u16string utf16_of(std::span<const std::uint8_t> b,bool big){
    std::u16string out(b.size()/2,u'\0');
    for(std::size_t i=0;i<out.size();++i)out[i]=static_cast<char16_t>(big?(b[2*i]<<8)|b[2*i+1]:b[2*i]|(b[2*i+1]<<8));
    return out;
}
// 客體提供的 XML 片段（CRYPT_XML_BLOB）轉為 UTF-8；AUTO 依 BOM 判斷。
std::string to_utf8(std::span<const std::uint8_t> b,std::uint32_t charset){
    need(charset<=3,e_invalidarg);
    if(!charset){
        if(b.size()>=2 && b[0]==0xff && b[1]==0xfe){charset=2;b=b.subspan(2);}
        else if(b.size()>=2 && b[0]==0xfe && b[1]==0xff){charset=3;b=b.subspan(2);}
        else charset=1;
    }
    if(charset==1){if(b.size()>=3 && b[0]==0xef && b[1]==0xbb && b[2]==0xbf)b=b.subspan(3);return std::string(b.begin(),b.end());}
    need(b.size()%2==0,e_encoding);
    auto text=utf16_of(b,charset==3);if(!text.empty() && text.front()==u'\xFEFF')text.erase(0,1); // 明確指定 UTF-16 時也略過 BOM
    try{return utf16_to_utf8(text);}catch(const std::exception&){fail(e_encoding);}
}
Bytes from_utf8(const std::string& text,std::uint32_t charset){
    if(charset<=1)return Bytes(text.begin(),text.end());
    auto bytes=utf16_bytes(utf8_to_utf16(text));
    if(charset==3)for(std::size_t i=0;i+1<bytes.size();i+=2)std::swap(bytes[i],bytes[i+1]);
    return bytes;
}

// 節點集合或八位元組串流（XMLDSig 的轉換資料模型）。
struct Data {Doc owner;xmlDocPtr doc{};xmlNodePtr root{};std::vector<xmlNodePtr> excluded;bool comments{},nodes{};Bytes octets;};
Data octet_data(Bytes b){Data d;d.octets=std::move(b);return d;}
Data node_data(xmlDocPtr doc,xmlNodePtr root,bool comments){Data d;d.doc=doc;d.root=root;d.comments=comments;d.nodes=true;return d;}
int visible(void* user,xmlNodePtr node,xmlNodePtr parent){
    const auto& d=*static_cast<const Data*>(user);if(!node)return 0;
    if(node->type==XML_COMMENT_NODE && !d.comments)return 0;
    xmlNodePtr at=node->type==XML_NAMESPACE_DECL || node->type==XML_ATTRIBUTE_NODE?parent:node;
    for(;at;at=at->parent){
        if(std::find(d.excluded.begin(),d.excluded.end(),at)!=d.excluded.end())return 0;
        if(at==d.root)return 1;
    }
    return d.root?0:1;
}
Data as_nodes(Data d){
    if(d.nodes)return d;
    auto doc=parse(d.octets,0);Data out=node_data(doc.get(),nullptr,true);out.owner=std::move(doc);return out;
}
std::vector<std::string> prefixes(xmlNodePtr method){
    std::vector<std::string> out;if(!method)return out;
    const auto list=child(method,"InclusiveNamespaces",exc_ns);if(!list)return out;
    const auto text=attribute(list,"PrefixList").value_or("");std::string token;
    for(const char c:text+" "){if(c==' ' || c=='\t' || c=='\r' || c=='\n'){if(!token.empty())out.push_back(std::move(token));token.clear();}else token.push_back(c);}
    return out;
}
Bytes canonical(const Data& d,Step step,xmlNodePtr method){
    const bool exclusive=step==Step::Exclusive || step==Step::ExclusiveComments;
    const bool comments=step==Step::C14nComments || step==Step::ExclusiveComments;
    const auto names=exclusive?prefixes(method):std::vector<std::string>{};
    std::vector<xmlChar*> list;for(const auto& p:names)list.push_back(const_cast<xmlChar*>(x(p.c_str())));list.push_back(nullptr);
    xmlOutputBufferPtr buffer=xmlAllocOutputBuffer(nullptr);need(buffer!=nullptr,e_outofmemory);
    const int result=xmlC14NExecute(d.doc,visible,const_cast<Data*>(&d),exclusive?XML_C14N_EXCLUSIVE_1_0:XML_C14N_1_0,
        exclusive && !names.empty()?list.data():nullptr,comments?1:0,buffer);
    Bytes out;
    if(result>=0){const auto* p=xmlOutputBufferGetContent(buffer);out.assign(p,p+xmlOutputBufferGetSize(buffer));}
    xmlOutputBufferClose(buffer);need(result>=0,e_transform);return out;
}
void visible_text(const Data& d,xmlNodePtr n,std::string& out){
    for(auto c=n;c;c=c->next){
        if((c->type==XML_TEXT_NODE || c->type==XML_CDATA_SECTION_NODE) && visible(const_cast<Data*>(&d),c,c->parent))out+=u8(c->content);
        if(c->type==XML_ELEMENT_NODE)visible_text(d,c->children,out);
    }
}
Data apply(Data d,Step step,xmlNodePtr method,xmlNodePtr signature){
    if(step==Step::Enveloped){d=as_nodes(std::move(d));if(signature && signature->doc==d.doc)d.excluded.push_back(signature);return d;}
    if(step==Step::Base64){
        std::string text;
        if(d.nodes)visible_text(d,d.root?d.root:xmlDocGetRootElement(d.doc),text);else text.assign(d.octets.begin(),d.octets.end());
        return octet_data(base64(text));
    }
    d=as_nodes(std::move(d));return octet_data(canonical(d,step,method));
}
Bytes finish(Data d){if(!d.nodes)return std::move(d.octets);return canonical(d,Step::C14n,nullptr);}
Bytes digest_of(const Algorithm& a,std::span<const std::uint8_t> data){
    try{CryptoHash hash(a.cng,false,{});hash.update(data);return hash.digest();}catch(const std::exception&){fail(e_hash_failed);}
}

// 文件模型（元素指標屬於 Context::doc）。
struct Ref {
    xmlNodePtr element{},digest_method{},digest_value{};std::uint64_t block{},transform_array{};
    std::vector<xmlNodePtr> transforms;Bytes digest;bool supplied{};std::uint32_t error{},info{};
};
struct Obj {xmlNodePtr element{},manifest{};std::uint64_t block{};std::vector<std::shared_ptr<Ref>> refs;bool reference_object{};};
struct Sig {
    xmlNodePtr element{},signed_info{};std::uint64_t block{};std::vector<std::shared_ptr<Ref>> refs;std::vector<std::shared_ptr<Obj>> objects;
    Bytes value,secret;bool has_secret{},signed_value{};std::uint32_t error{},info{};std::uint64_t verify_key{};
};
struct Custom {std::string uri;std::uint64_t create{};bool builtin{};};
struct Context {
    Doc doc;bool encode{},closed{};std::uint32_t flags{},charset{1},hmac_bits{},busy{};std::uint64_t block{},config{};std::size_t limit{host_limit};
    std::optional<std::vector<Custom>> transforms;std::vector<std::shared_ptr<Sig>> signatures;
    // blocks：文件存續期間不變的區塊（結構、字串、轉換陣列）；generation：最近一次發布的陣列與 Encoded 內容（下一次發布後釋放）。
    std::vector<std::uint64_t> blocks,generation,keys;std::map<std::u16string,std::uint64_t> strings;
};
// 解碼、DigestReference 與簽署呼叫客體轉換／提供者期間，同一文件的修改（建立參照、加入物件、簽署、提供資料、設定 HMAC 密鑰）回
// CRYPT_XML_E_OPERATION，續行持有的元素不會被替換或釋放。
struct Busy {Context& c;explicit Busy(Context& value):c(value){++c.busy;}~Busy(){--c.busy;}Busy(const Busy&)=delete;Busy& operator=(const Busy&)=delete;};
std::uint32_t errors(const Sig& s){
    auto e=s.error;for(const auto& r:s.refs)e|=r->error;for(const auto& o:s.objects)for(const auto& r:o->refs)e|=r->error;return e;
}
std::uint64_t align_up(std::uint64_t v,std::uint64_t a){return (v+a-1)/a*a;}
// 客體結構版面（x86／x64）。
struct Layout {
    std::uint64_t u;
    std::uint64_t blob()const{return u==4?12U:16U;}
    std::uint64_t data()const{return 2*u;}
    std::uint64_t alg()const{return 2*u+blob();}
    std::uint64_t ref_dm()const{return 5*u;}
    std::uint64_t ref_dv()const{return ref_dm()+alg();}
    std::uint64_t ref_ct()const{return ref_dv()+data();}
    std::uint64_t ref_rg()const{return align_up(ref_ct()+4,u);}
    std::uint64_t ref_size()const{return ref_rg()+u;}
    std::uint64_t si_cref()const{return 2*u+2*alg();}
    std::uint64_t si_rgp()const{return align_up(si_cref()+4,u);}
    std::uint64_t si_size()const{return si_rgp()+u+blob();}
    std::uint64_t sig_sv()const{return 3*u+si_size();}
    std::uint64_t sig_pki()const{return sig_sv()+data();}
    std::uint64_t sig_rgp()const{return align_up(sig_pki()+u+4,u);}
    std::uint64_t sig_size()const{return sig_rgp()+u;}
    std::uint64_t obj_size()const{return 7*u+blob();}
    std::uint64_t key_item()const{return 2*u+7*data();}
    std::uint64_t x509_item()const{return u+blob();}
    std::uint64_t info_cng()const{return align_up(3*u+4,u);}
    std::uint64_t info_flags()const{return info_cng()+2*u;}
    std::uint64_t info_padding()const{return align_up(info_flags()+8,u);}
    std::uint64_t info_size()const{return info_padding()+2*u;}
    std::uint64_t transform_pfn()const{return align_up(2*u+8,u);}
    std::uint64_t transform_size()const{return transform_pfn()+u;}
};

// 客體結構的寫入（解碼與編碼共用）。結構區塊位址固定；每次發布重寫內容，指標陣列與 Encoded 內容配置新的區塊，發布成功後釋放上一次的
// （先前取得的陣列指標在下一次修改後失效）。字串與參照的轉換陣列在文件存續期間保留（客體轉換執行期間仍會使用）。
class Publisher {
public:
    Publisher(GuestMemory& memory,unsigned unit,Context& context,std::function<std::uint64_t(std::uint64_t)> allocate,std::function<void(std::uint64_t)> release)
        :m_(memory),l_{unit},c_(context),raw_(std::move(allocate)),release_(std::move(release)){}
    void all(){
        try{for(const auto& s:c_.signatures)signature(*s);document();}
        catch(...){c_.generation.insert(c_.generation.end(),fresh_.begin(),fresh_.end());fresh_.clear();throw;}
        for(const auto a:c_.generation)release_(a);
        c_.generation=std::move(fresh_);fresh_.clear();
    }
    void document(){
        const auto at=c_.block;zero(at,5*l_.u);d32(at,5*l_.u);ptr(at+l_.u,at);ptr(at+2*l_.u,c_.config);
        d32(at+3*l_.u,c_.signatures.size());
        std::vector<std::uint64_t> list;for(const auto& s:c_.signatures)list.push_back(s->block);ptr(at+4*l_.u,pointers(list));
    }
    void signature(Sig& s){
        const auto at=s.block;zero(at,l_.sig_size());d32(at,l_.sig_size());ptr(at+l_.u,at);ptr(at+2*l_.u,text(attribute(s.element,"Id")));
        const auto si=at+3*l_.u;d32(si,l_.si_size());ptr(si+l_.u,text(attribute(s.signed_info,"Id")));
        algorithm(si+2*l_.u,child(s.signed_info,"CanonicalizationMethod"));algorithm(si+2*l_.u+l_.alg(),child(s.signed_info,"SignatureMethod"));
        std::vector<std::uint64_t> refs;for(const auto& r:s.refs){reference(*r);refs.push_back(r->block);}
        d32(si+l_.si_cref(),refs.size());ptr(si+l_.si_rgp(),pointers(refs));xml_blob(si+l_.si_rgp()+l_.u,dump(s.signed_info));
        data_blob(at+l_.sig_sv(),s.value);ptr(at+l_.sig_pki(),key_info(child(s.element,"KeyInfo"),s.verify_key));
        std::vector<std::uint64_t> objects;for(const auto& o:s.objects){object(*o);objects.push_back(o->block);}
        d32(at+l_.sig_pki()+l_.u,objects.size());ptr(at+l_.sig_rgp(),pointers(objects));
    }
    void reference(Ref& r){
        const auto at=r.block;zero(at,l_.ref_size());d32(at,l_.ref_size());ptr(at+l_.u,at);
        ptr(at+2*l_.u,text(attribute(r.element,"Id")));ptr(at+3*l_.u,text(attribute(r.element,"URI")));ptr(at+4*l_.u,text(attribute(r.element,"Type")));
        algorithm(at+l_.ref_dm(),r.digest_method);data_blob(at+l_.ref_dv(),r.digest);d32(at+l_.ref_ct(),r.transforms.size());
        if(!r.transforms.empty() && !r.transform_array){
            // 轉換在參照建立後不再改變：陣列只寫一次並保留到文件關閉。
            persist_=true;
            try{const auto list=alloc_(r.transforms.size()*l_.alg());for(std::size_t i=0;i<r.transforms.size();++i)algorithm(list+i*l_.alg(),r.transforms[i]);r.transform_array=list;}
            catch(...){persist_=false;throw;}
            persist_=false;
        }
        ptr(at+l_.ref_rg(),r.transform_array);
    }
    void object(Obj& o){
        const auto at=o.block;zero(at,l_.obj_size());d32(at,l_.obj_size());ptr(at+l_.u,at);
        ptr(at+2*l_.u,text(attribute(o.element,"Id")));ptr(at+3*l_.u,text(attribute(o.element,"MimeType")));ptr(at+4*l_.u,text(attribute(o.element,"Encoding")));
        std::vector<std::uint64_t> refs;for(const auto& r:o.refs){reference(*r);refs.push_back(r->block);}
        d32(at+5*l_.u,refs.size());ptr(at+6*l_.u,pointers(refs));xml_blob(at+7*l_.u,dump(o.element));
    }
    std::uint64_t text(const std::optional<std::string>& s){
        if(!s)return 0;auto w=utf8_to_utf16(*s);if(const auto f=c_.strings.find(w);f!=c_.strings.end())return f->second;
        auto b=utf16_bytes(w);b.push_back(0);b.push_back(0);
        const bool was=persist_;persist_=true;std::uint64_t a{};
        try{a=bytes(b);}catch(...){persist_=was;throw;}
        persist_=was;c_.strings.emplace(std::move(w),a);return a;
    }
private:
    GuestMemory& m_;Layout l_;Context& c_;std::function<std::uint64_t(std::uint64_t)> raw_;std::function<void(std::uint64_t)> release_;
    std::vector<std::uint64_t> fresh_;bool persist_{};
    std::uint64_t alloc_(std::uint64_t size){
        auto& list=persist_?c_.blocks:fresh_;list.reserve(list.size()+1);
        const auto a=raw_(size);list.push_back(a);return a;
    }
    std::uint8_t bits()const{return static_cast<std::uint8_t>(l_.u*8);}
    void ptr(std::uint64_t at,std::uint64_t v){m_.store(GuestAddress{at},bits(),v);}
    void d32(std::uint64_t at,std::uint64_t v){m_.store(GuestAddress{at},32,v&0xffffffffU);}
    void zero(std::uint64_t at,std::uint64_t size){m_.write(GuestAddress{at},Bytes(static_cast<std::size_t>(size),0));}
    std::uint64_t bytes(std::span<const std::uint8_t> b){if(b.empty())return 0;const auto a=alloc_(b.size());m_.write(GuestAddress{a},b);return a;}
    std::uint64_t pointers(const std::vector<std::uint64_t>& list){
        if(list.empty())return 0;const auto a=alloc_(list.size()*l_.u);for(std::size_t i=0;i<list.size();++i)ptr(a+i*l_.u,list[i]);return a;
    }
    void data_blob(std::uint64_t at,std::span<const std::uint8_t> b){d32(at,b.size());ptr(at+l_.u,bytes(b));}
    void xml_blob(std::uint64_t at,const std::string& xml){const auto b=from_utf8(xml,c_.charset);d32(at,c_.charset);d32(at+4,b.size());ptr(at+8,bytes(b));}
    void algorithm(std::uint64_t at,xmlNodePtr method){
        zero(at,l_.alg());d32(at,l_.alg());if(!method)return;
        ptr(at+l_.u,text(attribute(method,"Algorithm")));xml_blob(at+2*l_.u,dump(method));
    }
    void key_value(std::uint64_t at,xmlNodePtr kv);
    void x509(std::uint64_t at,xmlNodePtr data);
    std::uint64_t key_info(xmlNodePtr element,std::uint64_t key){
        if(!element)return 0;
        const auto items=elements(element);std::uint64_t list=0;
        if(!items.empty()){list=alloc_(items.size()*l_.key_item());zero(list,items.size()*l_.key_item());}
        for(std::size_t i=0;i<items.size();++i){
            const auto at=list+i*l_.key_item();const auto c=items[i];
            if(named(c,"KeyName")){d32(at,1);ptr(at+l_.u,text(content(c)));}
            else if(named(c,"KeyValue")){d32(at,2);key_value(at+l_.u,c);}
            else if(named(c,"RetrievalMethod")){d32(at,3);xml_blob(at+l_.u,dump(c));}
            else if(named(c,"X509Data")){d32(at,4);x509(at+l_.u,c);}
            else{d32(at,5);xml_blob(at+l_.u,dump(c));}
        }
        const auto info=alloc_(5*l_.u);zero(info,5*l_.u);d32(info,5*l_.u);ptr(info+l_.u,text(attribute(element,"Id")));
        d32(info+2*l_.u,items.size());ptr(info+3*l_.u,list);ptr(info+4*l_.u,key);return info;
    }
};
// KeyValue 的內容（RSA：Modulus、Exponent；DSA：P、Q、G、Y、J、Seed、PgenCounter；EC：曲線 URN、X、Y）。
struct KeyModel {std::uint32_t type{};std::vector<Bytes> parts;std::string curve;xmlNodePtr custom{};};
const Curve* curve_by_urn(std::string_view urn){for(const auto& c:curves)if(urn==c.urn)return &c;return nullptr;}
// xs:nonNegativeInteger（RFC 4050 的座標 Value）：前後空白摺疊，只接受十進位數字。
Bytes decimal(std::string text){
    const auto space=[](char c){return c==' ' || c=='\t' || c=='\r' || c=='\n';};
    while(!text.empty() && space(text.back()))text.pop_back();
    std::size_t start=0;while(start<text.size() && space(text[start]))++start;text.erase(0,start);
    need(!text.empty() && text.size()<=4096 && std::all_of(text.begin(),text.end(),[](char c){return c>='0' && c<='9';}),e_invalid_keyvalue);
    BIGNUM* raw=nullptr;const int parsed=BN_dec2bn(&raw,text.c_str());const cng::Big b(raw,BN_clear_free);
    need(b && parsed==static_cast<int>(text.size()),e_invalid_keyvalue);
    Bytes out(static_cast<std::size_t>(BN_num_bytes(b.get())));BN_bn2bin(b.get(),out.data());return out;
}
KeyModel key_model(xmlNodePtr kv){
    KeyModel k;const auto items=elements(kv);need(items.size()==1,e_invalid_keyvalue);const auto c=items[0];
    const auto part=[&](const char* local,bool required){const auto e=child(c,local);need(e || !required,e_invalid_keyvalue);k.parts.push_back(e?base64(content(e)):Bytes{});};
    if(named(c,"RSAKeyValue")){k.type=2;part("Modulus",true);part("Exponent",true);}
    else if(named(c,"DSAKeyValue")){k.type=1;for(const auto* n:{"P","Q","G","Y","J","Seed","PgenCounter"})part(n,std::string_view(n)=="Y");}
    else if(named(c,"ECDSAKeyValue",ds_more)){
        k.type=3;const auto domain=child(c,"DomainParameters",ds_more);const auto curve=domain?child(domain,"NamedCurve",ds_more):nullptr;
        const auto pub=child(c,"PublicKey",ds_more);need(curve && pub,e_invalid_keyvalue);k.curve=attribute(curve,"URN").value_or("");
        const auto px=child(pub,"X",ds_more),py=child(pub,"Y",ds_more);need(px && py,e_invalid_keyvalue);
        k.parts.push_back(decimal(attribute(px,"Value").value_or("")));k.parts.push_back(decimal(attribute(py,"Value").value_or("")));
    }else if(named(c,"ECKeyValue",ds11)){
        k.type=3;const auto curve=child(c,"NamedCurve",ds11);const auto pub=child(c,"PublicKey",ds11);need(curve && pub,e_invalid_keyvalue);
        k.curve=attribute(curve,"URI").value_or("");const auto point=base64(content(pub));need(point.size()>=3 && point[0]==4 && point.size()%2==1,e_invalid_keyvalue);
        const auto half=(point.size()-1)/2;k.parts.emplace_back(point.begin()+1,point.begin()+1+static_cast<std::ptrdiff_t>(half));k.parts.emplace_back(point.begin()+1+static_cast<std::ptrdiff_t>(half),point.end());
    }else{k.type=4;k.custom=c;}
    return k;
}
void Publisher::key_value(std::uint64_t at,xmlNodePtr kv){
    KeyModel k;try{k=key_model(kv);}catch(const Failure&){d32(at,4);xml_blob(at+l_.u,dump(kv));return;}
    d32(at,k.type);const auto body=at+l_.u;
    if(k.type==4){xml_blob(body,dump(k.custom));return;}
    if(k.type==3){ptr(body,text(k.curve));data_blob(body+l_.u,k.parts[0]);data_blob(body+l_.u+l_.data(),k.parts[1]);return;}
    for(std::size_t i=0;i<k.parts.size();++i)data_blob(body+i*l_.data(),k.parts[i]);
}
void Publisher::x509(std::uint64_t at,xmlNodePtr data){
    const auto items=elements(data);std::uint64_t list=0;
    if(!items.empty()){list=alloc_(items.size()*l_.x509_item());zero(list,items.size()*l_.x509_item());}
    for(std::size_t i=0;i<items.size();++i){
        const auto item=list+i*l_.x509_item();const auto c=items[i];
        const auto decoded=[&]{try{return base64(content(c));}catch(const Failure&){return Bytes{};}};
        if(named(c,"X509IssuerSerial")){
            d32(item,1);const auto issuer=child(c,"X509IssuerName"),serial=child(c,"X509SerialNumber");
            ptr(item+l_.u,issuer?text(content(issuer)):0);ptr(item+2*l_.u,serial?text(content(serial)):0);
        }else if(named(c,"X509SKI")){d32(item,2);data_blob(item+l_.u,decoded());}
        else if(named(c,"X509SubjectName")){d32(item,3);ptr(item+l_.u,text(content(c)));}
        else if(named(c,"X509Certificate")){d32(item,4);data_blob(item+l_.u,decoded());}
        else if(named(c,"X509CRL")){d32(item,5);data_blob(item+l_.u,decoded());}
        else{d32(item,6);xml_blob(item+l_.u,dump(c));}
    }
    d32(at,items.size());ptr(at+l_.u,list);
}

// 公鑰（KeyValue 或 CryptXmlImportPublicKey 的 CRYPT_XML_KEY_VALUE）→ OpenSSL 金鑰。
cng::Key build_key(const KeyModel& k){
    std::unique_ptr<OSSL_PARAM_BLD,decltype(&OSSL_PARAM_BLD_free)> builder(OSSL_PARAM_BLD_new(),OSSL_PARAM_BLD_free);need(bool(builder),e_outofmemory);
    std::vector<cng::Big> numbers;
    const auto number=[&](const Bytes& b){
        need(!b.empty() && b.size()<=2048,e_invalid_keyvalue);
        numbers.emplace_back(BN_bin2bn(b.data(),static_cast<int>(b.size()),nullptr),BN_clear_free);need(bool(numbers.back()),e_outofmemory);return numbers.back().get();};
    const char* type=nullptr;Bytes point;
    if(k.type==2){
        need(k.parts.size()>=2,e_invalid_keyvalue);type="RSA";
        need(OSSL_PARAM_BLD_push_BN(builder.get(),OSSL_PKEY_PARAM_RSA_N,number(k.parts[0]))==1 && OSSL_PARAM_BLD_push_BN(builder.get(),OSSL_PKEY_PARAM_RSA_E,number(k.parts[1]))==1,e_invalid_keyvalue);
    }else if(k.type==1){
        need(k.parts.size()>=4,e_invalid_keyvalue);type="DSA";
        need(OSSL_PARAM_BLD_push_BN(builder.get(),OSSL_PKEY_PARAM_FFC_P,number(k.parts[0]))==1 && OSSL_PARAM_BLD_push_BN(builder.get(),OSSL_PKEY_PARAM_FFC_Q,number(k.parts[1]))==1 &&
             OSSL_PARAM_BLD_push_BN(builder.get(),OSSL_PKEY_PARAM_FFC_G,number(k.parts[2]))==1 && OSSL_PARAM_BLD_push_BN(builder.get(),OSSL_PKEY_PARAM_PUB_KEY,number(k.parts[3]))==1,e_invalid_keyvalue);
    }else if(k.type==3){
        const auto* c=curve_by_urn(k.curve);need(c && k.parts.size()>=2,e_invalid_keyvalue);type="EC";
        point.push_back(4);
        for(const auto& coordinate:{k.parts[0],k.parts[1]}){
            auto value=coordinate;while(value.size()>c->width && value.front()==0)value.erase(value.begin());need(value.size()<=c->width,e_invalid_keyvalue);
            point.insert(point.end(),c->width-value.size(),0);point.insert(point.end(),value.begin(),value.end());
        }
        need(OSSL_PARAM_BLD_push_utf8_string(builder.get(),OSSL_PKEY_PARAM_GROUP_NAME,c->group,0)==1 &&
             OSSL_PARAM_BLD_push_octet_string(builder.get(),OSSL_PKEY_PARAM_PUB_KEY,point.data(),point.size())==1,e_invalid_keyvalue);
    }else fail(e_invalid_keyvalue);
    OSSL_PARAM* params=OSSL_PARAM_BLD_to_param(builder.get());need(params!=nullptr,e_outofmemory);
    std::unique_ptr<OSSL_PARAM,decltype(&OSSL_PARAM_free)> hold(params,OSSL_PARAM_free);
    cng::Context ctx(EVP_PKEY_CTX_new_from_name(nullptr,type,nullptr),EVP_PKEY_CTX_free);EVP_PKEY* raw=nullptr;
    need(ctx && EVP_PKEY_fromdata_init(ctx.get())==1 && EVP_PKEY_fromdata(ctx.get(),&raw,EVP_PKEY_PUBLIC_KEY,params)==1 && raw,e_invalid_keyvalue);
    cng::Key key(raw,EVP_PKEY_free);
    try{cng::validate(key.get(),false);}catch(const cng::Error&){fail(e_invalid_keyvalue);}
    return key;
}
std::string key_algorithm(EVP_PKEY* key){
    if(EVP_PKEY_is_a(key,"DSA"))return "DSA";
    try{return cng::algorithm(key);}catch(const cng::Error&){fail(e_invalid_keyvalue);}
}
Bytes big_param(EVP_PKEY* key,const char* name){
    BIGNUM* b=nullptr;need(EVP_PKEY_get_bn_param(key,name,&b)==1 && b,e_invalid_keyvalue);
    Bytes out(static_cast<std::size_t>(BN_num_bytes(b)));BN_bn2bin(b,out.data());BN_free(b);return out;
}
std::string group_of(EVP_PKEY* key){
    char group[80]{};std::size_t length{};need(EVP_PKEY_get_utf8_string_param(key,OSSL_PKEY_PARAM_GROUP_NAME,group,sizeof(group),&length)==1,e_invalid_keyvalue);return group;
}
std::string decimal_text(const Bytes& b){
    cng::Big n(BN_bin2bn(b.data(),static_cast<int>(b.size()),nullptr),BN_clear_free);need(bool(n),e_outofmemory);
    char* text=BN_bn2dec(n.get());need(text!=nullptr,e_outofmemory);std::string out(text);OPENSSL_free(text);return out;
}
// CRYPT_XML_SIGN_ADD_KEYVALUE：依簽署金鑰的公開部分寫入 KeyValue。
void add_key_value(xmlNodePtr info,xmlNsPtr ns,EVP_PKEY* key,bool dsig11){
    const auto kv=xmlNewChild(info,ns,x("KeyValue"),nullptr);need(kv!=nullptr,e_outofmemory);
    const auto add=[&](xmlNodePtr parent,xmlNsPtr space,const char* name,const Bytes& value){need(xmlNewChild(parent,space,x(name),x(encode64(value).c_str()))!=nullptr,e_outofmemory);};
    if(EVP_PKEY_is_a(key,"RSA")){
        const auto e=xmlNewChild(kv,ns,x("RSAKeyValue"),nullptr);need(e!=nullptr,e_outofmemory);
        add(e,ns,"Modulus",big_param(key,OSSL_PKEY_PARAM_RSA_N));add(e,ns,"Exponent",big_param(key,OSSL_PKEY_PARAM_RSA_E));return;
    }
    if(EVP_PKEY_is_a(key,"DSA")){
        const auto e=xmlNewChild(kv,ns,x("DSAKeyValue"),nullptr);need(e!=nullptr,e_outofmemory);
        add(e,ns,"P",big_param(key,OSSL_PKEY_PARAM_FFC_P));add(e,ns,"Q",big_param(key,OSSL_PKEY_PARAM_FFC_Q));
        add(e,ns,"G",big_param(key,OSSL_PKEY_PARAM_FFC_G));add(e,ns,"Y",big_param(key,OSSL_PKEY_PARAM_PUB_KEY));return;
    }
    need(EVP_PKEY_is_a(key,"EC")!=0,e_invalid_keyvalue);
    const auto group=group_of(key);const Curve* curve=nullptr;for(const auto& c:curves)if(group==c.group)curve=&c;need(curve!=nullptr,e_invalid_keyvalue);
    const auto px=big_param(key,OSSL_PKEY_PARAM_EC_PUB_X),py=big_param(key,OSSL_PKEY_PARAM_EC_PUB_Y);
    if(dsig11){
        const auto e=xmlNewChild(kv,nullptr,x("ECKeyValue"),nullptr);need(e!=nullptr,e_outofmemory);const auto n=xmlNewNs(e,x(ds11),x("dsig11"));xmlSetNs(e,n);
        const auto named_curve=xmlNewChild(e,n,x("NamedCurve"),nullptr);need(named_curve!=nullptr,e_outofmemory);xmlSetProp(named_curve,x("URI"),x(curve->urn));
        Bytes point{4};for(const auto* c:{&px,&py}){point.insert(point.end(),curve->width-c->size(),0);point.insert(point.end(),c->begin(),c->end());}
        add(e,n,"PublicKey",point);return;
    }
    const auto e=xmlNewChild(kv,nullptr,x("ECDSAKeyValue"),nullptr);need(e!=nullptr,e_outofmemory);const auto n=xmlNewNs(e,x(ds_more),nullptr);xmlSetNs(e,n);
    const auto domain=xmlNewChild(e,n,x("DomainParameters"),nullptr);need(domain!=nullptr,e_outofmemory);
    const auto named_curve=xmlNewChild(domain,n,x("NamedCurve"),nullptr);need(named_curve!=nullptr,e_outofmemory);xmlSetProp(named_curve,x("URN"),x(curve->urn));
    const auto pub=xmlNewChild(e,n,x("PublicKey"),nullptr);need(pub!=nullptr,e_outofmemory);
    for(const auto& [local,value]:{std::pair<const char*,const Bytes*>{"X",&px},{"Y",&py}}){
        const auto c=xmlNewChild(pub,n,x(local),nullptr);need(c!=nullptr,e_outofmemory);xmlSetProp(c,x("Value"),x(decimal_text(*value).c_str()));
    }
}
unsigned dsa_width(EVP_PKEY* key){return static_cast<unsigned>(big_param(key,OSSL_PKEY_PARAM_FFC_Q).size());}
// 簽章值（XMLDSig 格式：RSA 為大端序整數；DSA／ECDSA 為等長的 r||s）。
Bytes sign_value(EVP_PKEY* key,const Algorithm& a,std::span<const std::uint8_t> hash){
    if(a.family==Family::Rsa){
        need(EVP_PKEY_is_a(key,"RSA")!=0,nte_bad_algid);cng::SignatureOptions options;options.padding=2;options.digest=EVP_get_digestbyname(a.cng);
        try{return cng::sign(key,hash,options);}catch(const cng::Error&){fail(e_sign_failed);}
    }
    if(a.family==Family::Ecdsa){need(EVP_PKEY_is_a(key,"EC")!=0,nte_bad_algid);try{return cng::sign(key,hash,{});}catch(const cng::Error&){fail(e_sign_failed);}}
    need(a.family==Family::Dsa && EVP_PKEY_is_a(key,"DSA")!=0,nte_bad_algid);
    cng::Context ctx(EVP_PKEY_CTX_new(key,nullptr),EVP_PKEY_CTX_free);std::size_t n=0;
    need(ctx && EVP_PKEY_sign_init(ctx.get())>0 && EVP_PKEY_sign(ctx.get(),nullptr,&n,hash.data(),hash.size())>0,e_sign_failed);
    Bytes der(n);need(EVP_PKEY_sign(ctx.get(),der.data(),&n,hash.data(),hash.size())>0,e_sign_failed);der.resize(n);
    const auto* p=der.data();std::unique_ptr<DSA_SIG,decltype(&DSA_SIG_free)> sig(d2i_DSA_SIG(nullptr,&p,static_cast<long>(der.size())),DSA_SIG_free);
    need(bool(sig),e_sign_failed);const BIGNUM* r{};const BIGNUM* s{};DSA_SIG_get0(sig.get(),&r,&s);const auto width=dsa_width(key);
    auto out=cng::number(r,width);const auto tail=cng::number(s,width);out.insert(out.end(),tail.begin(),tail.end());return out;
}
bool verify_value(EVP_PKEY* key,const Algorithm& a,std::span<const std::uint8_t> hash,std::span<const std::uint8_t> value){
    if(a.family==Family::Rsa || a.family==Family::Ecdsa){
        need(EVP_PKEY_is_a(key,a.family==Family::Rsa?"RSA":"EC")!=0,e_verify_failed);cng::SignatureOptions options;
        if(a.family==Family::Rsa){options.padding=2;options.digest=EVP_get_digestbyname(a.cng);}
        try{cng::verify(key,hash,value,options);return true;}catch(const cng::Error&){return false;}
    }
    need(a.family==Family::Dsa && EVP_PKEY_is_a(key,"DSA")!=0,e_verify_failed);
    const auto width=dsa_width(key);if(value.size()!=2*width)return false;
    std::unique_ptr<DSA_SIG,decltype(&DSA_SIG_free)> sig(DSA_SIG_new(),DSA_SIG_free);need(bool(sig),e_outofmemory);
    BIGNUM* r=BN_bin2bn(value.data(),static_cast<int>(width),nullptr);BIGNUM* s=BN_bin2bn(value.data()+width,static_cast<int>(width),nullptr);
    if(!r || !s || DSA_SIG_set0(sig.get(),r,s)!=1){BN_free(r);BN_free(s);fail(e_outofmemory);}
    const auto n=i2d_DSA_SIG(sig.get(),nullptr);need(n>0,e_verify_failed);Bytes der(static_cast<std::size_t>(n));auto* p=der.data();need(i2d_DSA_SIG(sig.get(),&p)==n,e_verify_failed);
    cng::Context ctx(EVP_PKEY_CTX_new(key,nullptr),EVP_PKEY_CTX_free);
    need(ctx && EVP_PKEY_verify_init(ctx.get())>0,e_verify_failed);
    const bool ok=EVP_PKEY_verify(ctx.get(),der.data(),der.size(),hash.data(),hash.size())==1;ERR_clear_error();return ok;
}
// HMAC（HMACOutputLength 以位元計；沒有該元素時為完整長度，否則須為 8 的倍數且不小於 80 位元與一半雜湊長度，明確寫 0 也不接受）。
Bytes hmac(const Algorithm& a,std::span<const std::uint8_t> secret,std::span<const std::uint8_t> data,std::optional<std::uint32_t> bits_out){
    Bytes out;try{CryptoHash mac(a.cng,true,secret);mac.update(data);out=mac.digest();}catch(const std::exception&){fail(e_hash_failed);}
    if(bits_out){need(*bits_out%8==0 && *bits_out<=out.size()*8 && *bits_out>=std::max<std::size_t>(80,out.size()*4),e_algorithm);out.resize(*bits_out/8);}
    return out;
}
// HMACOutputLength（xs:integer：前後空白摺疊、可有正號與前置零）；格式不符為 CRYPT_XML_E_UNEXPECTED_XML，沒有元素時為 nullopt。
std::optional<std::uint32_t> hmac_length(xmlNodePtr method){
    const auto e=child(method,"HMACOutputLength");if(!e)return std::nullopt;auto text=content(e);
    const auto space=[](char c){return c==' ' || c=='\t' || c=='\r' || c=='\n';};
    while(!text.empty() && space(text.back()))text.pop_back();
    std::size_t start=0;while(start<text.size() && space(text[start]))++start;text.erase(0,start);
    if(!text.empty() && text.front()=='+')text.erase(0,1);
    while(text.size()>1 && text.front()=='0')text.erase(0,1);
    need(!text.empty() && text.size()<=6 && std::all_of(text.begin(),text.end(),[](char c){return c>='0' && c<='9';}),e_unexpected_xml);
    return static_cast<std::uint32_t>(std::stoul(text));
}

// 解碼：讀取 Signature 元素的結構（不合 XMLDSig 結構為 CRYPT_XML_E_UNEXPECTED_XML）。
std::shared_ptr<Ref> read_reference(xmlNodePtr e){
    auto r=std::make_shared<Ref>();r->element=e;const auto kids=elements(e);std::size_t i=0;
    if(i<kids.size() && named(kids[i],"Transforms")){
        for(const auto t:elements(kids[i])){need(named(t,"Transform") && attribute(t,"Algorithm").has_value(),e_unexpected_xml);r->transforms.push_back(t);}
        need(r->transforms.size()<=16,e_too_many_transforms);++i;
    }
    need(i+2==kids.size() && named(kids[i],"DigestMethod") && attribute(kids[i],"Algorithm").has_value() && named(kids[i+1],"DigestValue"),e_unexpected_xml);
    r->digest_method=kids[i];r->digest_value=kids[i+1];r->digest=base64(content(kids[i+1]));need(r->digest.size()<=128,e_unexpected_xml);
    return r;
}
std::shared_ptr<Sig> read_signature(xmlNodePtr e){
    auto s=std::make_shared<Sig>();s->element=e;const auto kids=elements(e);
    need(kids.size()>=2 && named(kids[0],"SignedInfo") && named(kids[1],"SignatureValue"),e_unexpected_xml);
    s->signed_info=kids[0];s->value=base64(content(kids[1]));need(s->value.size()<=2048,e_unexpected_xml);
    std::size_t i=2;if(i<kids.size() && named(kids[i],"KeyInfo"))++i;
    for(;i<kids.size();++i){
        need(named(kids[i],"Object") && s->objects.size()<256,e_unexpected_xml);
        auto o=std::make_shared<Obj>();o->element=kids[i];o->manifest=child(kids[i],"Manifest");
        if(o->manifest)for(const auto r:elements(o->manifest)){need(named(r,"Reference"),e_unexpected_xml);o->refs.push_back(read_reference(r));}
        s->objects.push_back(std::move(o));
    }
    const auto info=elements(s->signed_info);
    need(info.size()>=3 && named(info[0],"CanonicalizationMethod") && attribute(info[0],"Algorithm").has_value() &&
         named(info[1],"SignatureMethod") && attribute(info[1],"Algorithm").has_value(),e_unexpected_xml);
    for(std::size_t k=2;k<info.size();++k){need(named(info[k],"Reference") && s->refs.size()<32760,e_unexpected_xml);s->refs.push_back(read_reference(info[k]));}
    return s;
}
// 參照解析：內部 URI 傳回節點集合，沒有 URI 或外部 URI 傳回空值（由應用程式提供資料）。
std::optional<Data> dereference(const Context& c,const Ref& r){
    const auto uri=attribute(r.element,"URI");if(!uri)return std::nullopt;
    if(uri->empty())return node_data(c.doc.get(),nullptr,false);
    if(*uri=="#xpointer(/)")return node_data(c.doc.get(),nullptr,true);
    if((*uri)[0]!='#')return std::nullopt;
    auto id=uri->substr(1);bool comments=false;
    if(id.starts_with("xpointer(id(") && id.ends_with("))")){
        id=id.substr(12,id.size()-14);need(id.size()>=2 && (id.front()=='\'' || id.front()=='"') && id.back()==id.front(),e_unresolved);
        id=id.substr(1,id.size()-2);comments=true;
    }
    const auto element=find_id(c.doc.get(),id);need(element!=nullptr,e_unresolved);return node_data(c.doc.get(),element,comments);
}
// 轉換的可用性：沒有指定轉換鏈時只接受內建；指定時只接受其中的 URI。傳回客體 pfnCreateTransform（0 表示宿主端內建）。
std::uint64_t transform_entry(const Context& c,const std::string& uri){
    if(!c.transforms){need(builtin_step(uri).has_value(),e_transform);return 0;}
    const auto found=std::find_if(c.transforms->begin(),c.transforms->end(),[&](const Custom& t){return t.uri==uri;});
    need(found!=c.transforms->end(),e_transform);
    if(found->builtin){need(builtin_step(uri).has_value(),e_transform);return 0;}
    need(found->create!=0,e_transform);return found->create;
}

// 客體轉換與資料提供者的呼叫環境。scratch 依序為輸入提供者、輸出提供者、讀取數、緩衝區。
struct Env {
    GuestMemory& m;unsigned u;struct CryptxmlState& s;std::uint64_t read_entry,close_entry;std::function<std::uint64_t()> scratch;
};
}

struct CryptxmlState {
    enum class Kind {Document,Signature,Reference,Object};
    struct Handle {std::shared_ptr<Context> context;Kind kind{};std::shared_ptr<Sig> sig;std::shared_ptr<Ref> ref;std::shared_ptr<Obj> obj;};
    struct Pending {Step step{};std::string encoded;std::uint64_t state{},read{},close{};std::uint32_t buffer{};};
    struct Stream {Bytes bytes;std::size_t at{};std::optional<Pending> pending;bool busy{};};
    std::map<std::uint64_t,Handle> handles;std::map<std::uint64_t,Stream> streams;std::uint64_t next_stream{0x5c000001U};
    std::uint64_t table{},config{};std::vector<std::uint64_t> infos;
};

namespace {
// 從客體提供者讀到結束（pcbRead 為 0），一律呼叫 pfnClose；任何失敗 HRESULT 原樣傳回。
service_callback::Task<Bytes> pull(Env& env,std::uint64_t state,std::uint64_t read,std::uint64_t close,std::uint64_t buffer,std::uint64_t count,
                                   std::uint32_t size,std::size_t limit){
    Bytes out;std::uint32_t failure=read?0U:e_invalidarg;
    while(!failure){
        env.m.store(GuestAddress{count},32,0);
        const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(read,{state,buffer,size,count}));
        if(hr&0x80000000U){failure=hr;break;}
        const auto n=static_cast<std::uint32_t>(env.m.load(GuestAddress{count},32));if(!n)break;
        if(n>size){failure=e_invalidarg;break;}if(out.size()+n>limit){failure=e_large;break;}
        Bytes piece(n);env.m.read(GuestAddress{buffer},piece);out.insert(out.end(),piece.begin(),piece.end());
    }
    if(close)(void)co_await service_callback::call(close,{state});
    if(failure)throw Failure{failure};
    co_return out;
}
service_callback::Task<Bytes> guest_transform(Env& env,std::uint64_t create,std::uint64_t algorithm,Bytes input,std::size_t limit){
    const auto base=env.scratch();const auto in=base,out=base+4ULL*env.u,count=base+8ULL*env.u,buffer=count+8;
    const auto bits=static_cast<std::uint8_t>(env.u*8);const auto token=env.s.next_stream++;
    env.s.streams[token].bytes=std::move(input);
    struct Drop {CryptxmlState& s;std::uint64_t token;~Drop(){s.streams.erase(token);}} drop{env.s,token};
    env.m.store(GuestAddress{in},bits,token);env.m.store(GuestAddress{in+env.u},32,chunk);
    env.m.store(GuestAddress{in+2ULL*env.u},bits,env.read_entry);env.m.store(GuestAddress{in+3ULL*env.u},bits,env.close_entry);
    env.m.write(GuestAddress{out},Bytes(4ULL*env.u,0));
    const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(create,{algorithm,in,out}));
    if(hr&0x80000000U)throw Failure{hr};
    const auto state=env.m.load(GuestAddress{out},bits),read=env.m.load(GuestAddress{out+2ULL*env.u},bits),close=env.m.load(GuestAddress{out+3ULL*env.u},bits);
    co_return co_await pull(env,state,read,close,buffer,count,chunk,limit);
}
// 依參照的轉換順序處理資料，最後的節點集合以 Canonical XML 1.0（不含註解）轉為八位元組。
service_callback::Task<Bytes> run_chain(Env& env,const Context& c,const Ref& r,Data data,xmlNodePtr signature){
    const Layout l{env.u};
    for(std::size_t i=0;i<r.transforms.size();++i){
        const auto method=r.transforms[i];const auto uri=attribute(method,"Algorithm").value_or("");
        const auto create=transform_entry(c,uri);
        if(create){
            need(r.transform_array!=0,e_transform);auto input=finish(std::move(data));
            data=octet_data(co_await guest_transform(env,create,r.transform_array+i*l.alg(),std::move(input),c.limit));continue;
        }
        data=apply(std::move(data),*builtin_step(uri),method,signature);
    }
    co_return finish(std::move(data));
}
// 參照資料的雜湊。data 為空表示由文件解析（外部參照丟出 CRYPT_XML_E_UNRESOLVED_REFERENCE）；transformed 表示資料已轉換。
service_callback::Task<Bytes> reference_digest(Env& env,const Context& c,const Ref& r,xmlNodePtr signature,std::optional<Bytes> supplied,bool transformed){
    const auto* a=find_algorithm(attribute(r.digest_method,"Algorithm").value_or(""),1);need(a!=nullptr,e_algorithm);
    if(supplied && transformed)co_return digest_of(*a,*supplied);
    Data data;
    if(supplied)data=octet_data(std::move(*supplied));
    else{auto found=dereference(c,r);need(found.has_value(),e_unresolved);data=std::move(*found);}
    const auto octets=co_await run_chain(env,c,r,std::move(data),signature);
    co_return digest_of(*a,octets);
}
// 解碼時的參照檢查（演算法、轉換、內部參照的雜湊比對）。
service_callback::Task<int> check_reference(Env& env,const Context& c,Ref& r,xmlNodePtr signature){
    if(!find_algorithm(attribute(r.digest_method,"Algorithm").value_or(""),1)){r.error|=status_bad_algorithm;co_return 0;}
    for(const auto t:r.transforms){try{(void)transform_entry(c,attribute(t,"Algorithm").value_or(""));}catch(const Failure&){r.error|=status_bad_transform;}}
    if(r.error)co_return 0;
    std::optional<Data> data;
    try{data=dereference(c,r);}catch(const Failure&){r.error|=status_not_resolved;co_return 0;}
    if(!data){r.error|=status_not_resolved;co_return 0;}
    r.info|=info_internal;
    std::optional<Bytes> value;std::uint32_t failure=0;
    try{value=co_await reference_digest(env,c,r,signature,std::nullopt,false);}catch(const Failure& f){failure=f.code;}
    if(failure==e_large || failure==e_outofmemory)throw Failure{failure};
    if(!value){r.error|=status_bad_transform;co_return 0;}
    if(*value==r.digest)r.info|=info_digest_valid;else r.error|=status_digest_invalid;
    co_return 0;
}
// CRYPT_XML_PROPERTY 陣列。
struct Properties {std::optional<std::uint64_t> heap;std::optional<std::string> location;std::optional<std::uint32_t> signatures,charset,hmac;std::optional<bool> declaration;};
Properties read_properties(GuestMemory& m,unsigned u,std::uint64_t array,std::uint64_t count){
    Properties p;need(!count || array,e_invalidarg);need(count<=64,e_invalidarg);const auto bits=static_cast<std::uint8_t>(u*8);
    for(std::uint64_t i=0;i<count;++i){
        const auto at=array+i*3ULL*u;const auto id=static_cast<std::uint32_t>(m.load(GuestAddress{at},32));
        const auto value=m.load(GuestAddress{at+u},bits);const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{at+2ULL*u},32));
        const auto dword=[&]{need(value && size>=4,e_invalidarg);return static_cast<std::uint32_t>(m.load(GuestAddress{value},32));};
        switch(id){
        case 1:need(value && size>=4,e_invalidarg);p.heap=size>=8 && u==8?m.load(GuestAddress{value},64):dword();break;
        case 2:{
            need(value!=0,e_invalidarg);const auto text=size==u?m.load(GuestAddress{value},bits):value;need(text!=0,e_invalidarg);
            const auto where=read_utf16_truncated(m,GuestAddress{text},1025);need(where.size()<=1024,e_invalidarg);p.location=guest_utf8(where);break;
        }
        case 3:p.signatures=dword();break;
        case 4:p.declaration=dword()!=0;break;
        case 5:p.charset=dword();need(*p.charset<=3,e_invalidarg);break;
        case 6:p.hmac=dword();break;
        default:fail(e_invalidarg);
        }
    }
    return p;
}
struct AlgorithmInput {std::string uri,encoded;};
AlgorithmInput read_algorithm(GuestMemory& m,unsigned u,std::uint64_t at){
    need(at!=0,e_invalidarg);const auto bits=static_cast<std::uint8_t>(u*8);
    const auto uri=m.load(GuestAddress{at+u},bits);need(uri!=0,e_invalidarg);
    const auto text=read_utf16_truncated(m,GuestAddress{uri},2049);need(!text.empty() && text.size()<=2048,e_invalidarg);
    AlgorithmInput out{guest_utf8(text),{}};
    const auto charset=static_cast<std::uint32_t>(m.load(GuestAddress{at+2ULL*u},32)),size=static_cast<std::uint32_t>(m.load(GuestAddress{at+2ULL*u+4},32));
    if(size){const auto data=m.load(GuestAddress{at+2ULL*u+8},bits);need(data && size<=1024U*1024U,e_invalidarg);Bytes b(size);m.read(GuestAddress{data},b);out.encoded=to_utf8(b,charset);}
    return out;
}
// 以 CRYPT_XML_ALGORITHM 建立方法元素：Encoded 為完整的同名元素時取代空元素（保留其中的命名空間宣告），否則作為子內容加入。
xmlNodePtr fill_method(xmlNodePtr element,const AlgorithmInput& in){
    if(!in.encoded.empty()){
        const auto list=parse_fragment(element,in.encoded);
        std::vector<xmlNodePtr> nodes;for(auto n=list;n;n=n->next)nodes.push_back(n);
        xmlNodePtr only=nullptr;std::size_t count=0;
        for(const auto n:nodes){if(n->type==XML_ELEMENT_NODE){only=n;++count;}else if(!xmlIsBlankNode(n))count+=2;}
        if(count==1 && u8(only->name)==u8(element->name)){
            for(const auto n:nodes)if(n!=only){xmlUnlinkNode(n);xmlFreeNode(n);}
            const auto original_ns=element->ns;
            xmlUnlinkNode(only);xmlReplaceNode(element,only);xmlFreeNode(element);if(!only->ns)xmlSetNs(only,original_ns);
            element=only;
        }else if(list)xmlAddChildList(element,list);
    }
    xmlSetProp(element,x("Algorithm"),x(in.uri.c_str()));return element;
}
std::string random_id(){
    std::array<std::uint8_t,16> b{};need(RAND_bytes(b.data(),static_cast<int>(b.size()))==1,e_outofmemory);
    static constexpr char hex[]="0123456789abcdef";std::string out="id-";
    for(std::size_t i=0;i<b.size();++i){if(i==4 || i==6 || i==8 || i==10)out.push_back('-');out.push_back(hex[b[i]>>4]);out.push_back(hex[b[i]&15]);}
    return out;
}
void check_id(const Context& c,const std::string& id){
    need(id.size()<=256,e_invalidarg);
    if(c.flags&flag_ncname)need(xmlValidateNCName(x(id.c_str()),0)==0,e_invalidarg);
    if(c.flags&flag_name)need(xmlValidateNameValue(x(id.c_str()))!=0,e_invalidarg);
    if(!id.empty())need(find_id(c.doc.get(),id)==nullptr,e_non_unique_id);
}
xmlNodePtr location(xmlDocPtr doc,const std::string& where){
    if(where.empty())return xmlDocGetRootElement(doc);
    if(where[0]=='#'){const auto e=find_id(doc,where.substr(1));need(e!=nullptr,e_unresolved);return e;}
    need(where[0]=='/',e_invalidarg);xmlNodePtr at=nullptr;std::size_t start=1;
    while(start<=where.size()){
        const auto end=std::min(where.find('/',start),where.size());const auto name=where.substr(start,end-start);need(!name.empty(),e_invalidarg);
        xmlNodePtr next=nullptr;
        if(!at){const auto root=xmlDocGetRootElement(doc);if(root && u8(root->name)==name)next=root;}
        else for(const auto c:elements(at))if(u8(c->name)==name){next=c;break;}
        need(next!=nullptr,e_unresolved);at=next;start=end+1;
    }
    need(at!=nullptr,e_invalidarg);return at;
}
xmlNsPtr ds_namespace(xmlNodePtr n){const auto ns=xmlSearchNsByHref(n->doc,n,x(ds));need(ns!=nullptr,e_unexpected_xml);return ns;}
}

std::span<const WindowsServiceDescriptor> cryptxml_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"cryptxml.dll","CryptXmlAddObject",6,0,0,0xa},{"cryptxml.dll","CryptXmlClose",1},
        {"cryptxml.dll","CryptXmlCreateReference",9,0,0,0x42},{"cryptxml.dll","CryptXmlDigestReference",3,0,0,0x2},
        {"cryptxml.dll","CryptXmlEncode",6,0,0,0xa},{"cryptxml.dll","CryptXmlEnumAlgorithmInfo",4,0,0,0x3},
        {"cryptxml.dll","CryptXmlFindAlgorithmInfo",4,0,0,0xd},{"cryptxml.dll","CryptXmlGetAlgorithmInfo",3,0,0,0x2},
        {"cryptxml.dll","CryptXmlGetDocContext",2},{"cryptxml.dll","CryptXmlGetReference",2},{"cryptxml.dll","CryptXmlGetSignature",2},
        {"cryptxml.dll","CryptXmlGetStatus",2},{"cryptxml.dll","CryptXmlGetTransforms",1},{"cryptxml.dll","CryptXmlImportPublicKey",3,0,0,0x1},
        {"cryptxml.dll","CryptXmlOpenToDecode",6,0,0,0xa},{"cryptxml.dll","CryptXmlOpenToEncode",7,0,0,0x12},
        {"cryptxml.dll","CryptXmlSetHMACSecret",3,0,0,0x4},{"cryptxml.dll","CryptXmlSign",8,0,0,0x1c},
        {"cryptxml.dll","CryptXmlVerifySignature",3,0,0,0x4},
        {"internal-cryptxml-transform","CreateTransform",3},
        {"internal-cryptxml-provider","Read",4,0,0,0x4},{"internal-cryptxml-provider","Close",1},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_cryptxml(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;const auto family=service.family;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const Layout l{unit};
    const auto done=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    static std::once_flag initialized;std::call_once(initialized,[]{xmlInitParser();});
    // 需要呼叫客體函式的入口以協程執行；完成後重入時交回原協程的結果。
    const bool coroutine=family=="internal-cryptxml-provider" || name=="CryptXmlOpenToDecode" || name=="CryptXmlDigestReference" ||
        name=="CryptXmlEncode" || name=="CryptXmlSign" || name=="CryptXmlEnumAlgorithmInfo";
    if(coroutine && service_callback::completed(this,threads_.current,service.symbol,state))
        return nested_continuation(state,memory,service.symbol,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{throw HostCallFault("服務續行重播不應重新建立");});
    if(!cryptxml_)cryptxml_=std::make_shared<CryptxmlState>();
    auto& s=*cryptxml_;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto load=[&](std::uint64_t p){return memory.load(GuestAddress{p},bits);};
    const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));};
    const auto store=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},bits,v);};
    const auto store32=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},32,v&0xffffffffU);};
    const auto output=[&](std::uint64_t p){need(p!=0,e_invalidarg);memory.check(GuestAddress{p},unit,Access::Write);};
    const auto allocator=[this,&memory](Context& c){
        return std::function<std::uint64_t(std::uint64_t)>([this,&memory,&c](std::uint64_t size)->std::uint64_t{
            const auto a=allocate_heap(memory,std::max<std::uint64_t>(size,1));need(a!=0,e_outofmemory);c.blocks.push_back(a);return a;});};
    const auto publish=[this](GuestMemory& m,GuestState& st,Context& c){
        Publisher(m,x86_?4U:8U,c,[this,&m](std::uint64_t n)->std::uint64_t{const auto a=allocate_heap(m,std::max<std::uint64_t>(n,1));need(a!=0,e_outofmemory);return a;},
            [this,&m,&st](std::uint64_t a){(void)free_heap(m,a,st);}).all();};
    const auto destroy=[this](GuestMemory& m,GuestState& st,const std::shared_ptr<Context>& c){
        c->closed=true;auto& table=cryptxml_->handles;
        for(auto it=table.begin();it!=table.end();)it=it->second.context==c?table.erase(it):std::next(it);
        for(const auto b:c->blocks)(void)free_heap(m,b,st);
        for(const auto b:c->generation)(void)free_heap(m,b,st);
        for(const auto k:c->keys)runtime_.crypto_keys.erase(k);
        c->blocks.clear();c->generation.clear();c->keys.clear();c->strings.clear();};
    const auto lookup=[&](std::uint64_t h)->CryptxmlState::Handle{
        const auto found=s.handles.find(h);need(h!=0 && found!=s.handles.end() && !found->second.context->closed,e_handle);return found->second;};
    // 內建演算法表（客體常駐、不釋放），CryptXmlFindAlgorithmInfo／EnumAlgorithmInfo 傳回其中的位址。
    const auto table=[&]{
        if(s.table)return;
        const auto string=[&](const char* t)->std::uint64_t{if(!t)return 0;auto b=utf16_bytes(utf8_to_utf16(t));b.push_back(0);b.push_back(0);
            const auto a=runtime_allocate(memory,b);need(a!=0,e_outofmemory);return a;};
        std::vector<std::uint64_t> infos;
        for(const auto& a:algorithms){
            Bytes block(static_cast<std::size_t>(l.info_size()),0);const auto at=runtime_allocate(memory,block);need(at!=0,e_outofmemory);
            store32(at,l.info_size());store(at+unit,string(a.uri));store(at+2ULL*unit,string(a.name));store32(at+3ULL*unit,a.group);
            store(at+l.info_cng(),string(a.cng));store(at+l.info_cng()+unit,string(a.extra));
            if(a.family==Family::Rsa){
                store32(at+l.info_flags(),2);store32(at+l.info_flags()+4,2); // BCRYPT_PAD_PKCS1
                const auto padding=runtime_allocate(memory,Bytes(unit,0));need(padding!=0,e_outofmemory);store(padding,string(a.cng));store(at+l.info_padding(),padding);
            }
            infos.push_back(at);
        }
        s.infos=std::move(infos);s.table=s.infos.front();};
    const auto transform_config=[&]{
        if(s.config)return;
        const auto entry=resolve("internal-cryptxml-transform","CreateTransform").value;need(entry!=0,e_outofmemory);
        const auto count=std::size(steps);const auto list=runtime_allocate(memory,Bytes(count*unit,0));need(list!=0,e_outofmemory);
        for(std::size_t i=0;i<count;++i){
            const auto info=runtime_allocate(memory,Bytes(static_cast<std::size_t>(l.transform_size()),0));need(info!=0,e_outofmemory);
            auto b=utf16_bytes(utf8_to_utf16(steps[i].uri));b.push_back(0);b.push_back(0);const auto uri=runtime_allocate(memory,b);need(uri!=0,e_outofmemory);
            store32(info,l.transform_size());store(info+unit,uri);store32(info+2ULL*unit,chunk);store32(info+2ULL*unit+4,steps[i].flags);
            store(info+l.transform_pfn(),entry);store(list+i*unit,info);
        }
        const auto config=runtime_allocate(memory,Bytes(unit==4?12U:16U,0));need(config!=0,e_outofmemory);
        store32(config,unit==4?12U:16U);store32(config+4,count);store(config+8,list);s.config=config;};
    // CRYPT_XML_TRANSFORM_CHAIN_CONFIG 的快照（pfnCreateTransform 為內建項目時由宿主端處理）。
    const auto read_config=[&](Context& c,std::uint64_t p){
        c.config=p;if(!p)return;
        const auto count=load32(p+4);const auto list=load(p+8);need(count<=64 && (!count || list),e_invalidarg);
        const auto builtin=resolve("internal-cryptxml-transform","CreateTransform").value;std::vector<Custom> out;
        for(std::uint32_t i=0;i<count;++i){
            const auto info=load(list+i*unit);need(info!=0,e_invalidarg);const auto uri=load(info+unit);need(uri!=0,e_invalidarg);
            const auto text=read_utf16_truncated(memory,GuestAddress{uri},2049);need(!text.empty() && text.size()<=2048,e_invalidarg);
            const auto create=load(info+l.transform_pfn());out.push_back({guest_utf8(text),create,create==builtin});
        }
        c.transforms=std::move(out);};
    const auto read_blob=[&](std::uint64_t p,std::size_t limit)->std::pair<Bytes,std::uint32_t>{
        need(p!=0,e_invalidarg);const auto charset=load32(p),size=load32(p+4);const auto data=load(p+8);
        need(size<=limit,e_large);need(!size || data,e_invalidarg);Bytes b(size);if(size)memory.read(GuestAddress{data},b);return {std::move(b),charset};};
    const auto register_handle=[&](std::uint64_t h,const std::shared_ptr<Context>& c,CryptxmlState::Kind kind,std::shared_ptr<Sig> sig,std::shared_ptr<Ref> ref,std::shared_ptr<Obj> obj){
        s.handles[h]=CryptxmlState::Handle{c,kind,std::move(sig),std::move(ref),std::move(obj)};};

    try{
        if(family=="internal-cryptxml-transform"){
            // 內建轉換的 pfnCreateTransform(pTransform, pProviderIn, pProviderOut)：輸出提供者第一次讀取時才讀取輸入並轉換。
            need(arg(0) && arg(1) && arg(2),e_invalidarg);const auto in=read_algorithm(memory,unit,arg(0));const auto step=builtin_step(in.uri);need(step.has_value(),e_transform);
            memory.check(GuestAddress{arg(2)},4ULL*unit,Access::Write);
            CryptxmlState::Pending p{*step,in.encoded,load(arg(1)),load(arg(1)+2ULL*unit),load(arg(1)+3ULL*unit),load32(arg(1)+unit)};
            need(p.read!=0,e_invalidarg);
            const auto token=s.next_stream++;s.streams[token].pending=std::move(p);
            store(arg(2),token);store32(arg(2)+unit,chunk);store(arg(2)+2ULL*unit,resolve("internal-cryptxml-provider","Read").value);
            store(arg(2)+3ULL*unit,resolve("internal-cryptxml-provider","Close").value);return done(0);
        }
        if(family=="internal-cryptxml-provider"){
            const auto found=s.streams.find(arg(0));
            if(name=="Close"){
                if(found==s.streams.end())return done(e_invalidarg);
                if(!found->second.pending || found->second.busy){s.streams.erase(found);return done(0);}
                const auto pending=*found->second.pending;s.streams.erase(found);
                if(!pending.close)return done(0);
                return nested_continuation(state,memory,service.symbol,[service,pending](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(gs,m,service);(void)co_await service_callback::call(pending.close,{pending.state});call.return_to(gs,0);co_return std::nullopt;});
            }
            // Read(pvCallbackState, pbData, cbData, pcbRead)
            need(found!=s.streams.end() && !found->second.busy,e_invalidarg);need(arg(3)!=0 && (arg(1) || !u32(2)),e_invalidarg);
            const auto token=arg(0);
            if(!found->second.pending){
                auto& st=found->second;const auto n=std::min<std::size_t>(u32(2),st.bytes.size()-st.at);
                if(n)memory.write(GuestAddress{arg(1)},std::span<const std::uint8_t>(st.bytes).subspan(st.at,n));store32(arg(3),n);st.at+=n;return done(0);
            }
            found->second.busy=true;
            return nested_continuation(state,memory,service.symbol,[this,service,token](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(gs,m,service);std::uint32_t hr=0;auto scratch=std::make_shared<std::uint64_t>(0);
                struct Free {WindowsServices& self;GuestMemory& m;GuestState& st;std::shared_ptr<std::uint64_t> a;~Free(){if(*a)(void)self.free_heap(m,*a,st);}} release{*this,m,gs,scratch};
                try{
                    auto env=Env{m,x86_?4U:8U,*cryptxml_,0,0,[this,&m,scratch]()->std::uint64_t{if(!*scratch){*scratch=allocate_heap(m,chunk+8);need(*scratch!=0,e_outofmemory);}return *scratch;}};
                    const auto pending=*cryptxml_->streams.at(token).pending;const auto base=env.scratch();
                    auto input=co_await pull(env,pending.state,pending.read,pending.close,base+8,base,chunk,host_limit);
                    xmlNodePtr method=nullptr;Doc holder;
                    if(!pending.encoded.empty()){
                        try{holder=parse(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(pending.encoded.data()),pending.encoded.size()),1);method=xmlDocGetRootElement(holder.get());}catch(const Failure&){}
                    }
                    auto result=finish(apply(octet_data(std::move(input)),pending.step,method,nullptr));
                    const auto stream=cryptxml_->streams.find(token);
                    if(stream!=cryptxml_->streams.end()){stream->second.bytes=std::move(result);stream->second.at=0;stream->second.pending.reset();stream->second.busy=false;
                        const auto n=std::min<std::size_t>(call(2)&0xffffffffU,stream->second.bytes.size());
                        if(n)m.write(GuestAddress{call(1)},std::span<const std::uint8_t>(stream->second.bytes).subspan(0,n));
                        m.store(GuestAddress{call(3)},32,n);stream->second.at=n;}
                    else hr=e_invalidarg;
                }catch(const Failure& f){hr=f.code;}catch(const MemoryFault&){hr=e_invalidarg;}catch(const std::bad_alloc&){hr=e_outofmemory;}catch(const std::invalid_argument&){hr=e_invalidarg;}
                if(hr){if(const auto stream=cryptxml_->streams.find(token);stream!=cryptxml_->streams.end()){stream->second.busy=false;stream->second.pending.reset();stream->second.bytes.clear();}}
                call.return_to(gs,hr);co_return std::nullopt;});
        }
        if(name=="CryptXmlGetTransforms"){output(arg(0));transform_config();store(arg(0),s.config);return done(0);}
        if(name=="CryptXmlFindAlgorithmInfo"){
            // (dwFindByType, pvFindBy, dwGroupId, dwFlags)：URI／名稱／CNG 雜湊名稱／{CNG 雜湊, 公鑰演算法}；找不到回 NULL。
            if(!arg(1) || (u32(3)&~flag_disable_extensions) || u32(2)>2 || u32(0)<1 || u32(0)>4)return done(0);
            table();std::string first,second;
            if(u32(0)==4){const auto a=load(arg(1)),b=load(arg(1)+unit);if(!a || !b)return done(0);first=utf16_to_utf8_lossy(read_utf16_truncated(memory,GuestAddress{a},256));second=utf16_to_utf8_lossy(read_utf16_truncated(memory,GuestAddress{b},256));}
            else first=utf16_to_utf8_lossy(read_utf16_truncated(memory,GuestAddress{arg(1)},2048)); // 只用來比對 ASCII 名稱，無效字元自然不符
            const auto same=[](std::string_view a,const char* b){return b && a.size()==std::strlen(b) && std::equal(a.begin(),a.end(),b,[](char p,char q){return std::tolower(static_cast<unsigned char>(p))==std::tolower(static_cast<unsigned char>(q));});};
            for(std::size_t i=0;i<std::size(algorithms);++i){
                const auto& a=algorithms[i];if(u32(2) && a.group!=u32(2))continue;
                const bool hit=u32(0)==1?first==a.uri:u32(0)==2?same(first,a.name):u32(0)==3?same(first,a.cng) && a.group==(u32(2)?u32(2):1U):a.group==2 && same(first,a.cng) && same(second,a.extra);
                if(hit)return done(s.infos[i]);
            }
            return done(0);
        }
        if(name=="CryptXmlEnumAlgorithmInfo"){
            // (dwGroupId, dwFlags, pvArg, pfnEnumAlgInfo)：回呼傳回 FALSE 時停止。
            need(arg(3)!=0 && !(u32(1)&~flag_disable_extensions) && u32(0)<=2,e_invalidarg);table();
            std::vector<std::uint64_t> list;for(std::size_t i=0;i<std::size(algorithms);++i)if(!u32(0) || algorithms[i].group==u32(0))list.push_back(s.infos[i]);
            return nested_continuation(state,memory,service.symbol,[service,list](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(gs,m,service);
                for(const auto info:list)if(!(co_await service_callback::call(call(3),{info,call(2)})))break;
                call.return_to(gs,0);co_return std::nullopt;});
        }
        if(name=="CryptXmlGetAlgorithmInfo"){
            // (pXmlAlgorithm, dwFlags, ppAlgInfo)：以 LocalAlloc 傳回單一區塊的複本（含字串與 BCRYPT_PKCS1_PADDING_INFO）。
            need(!(u32(1)&~flag_disable_extensions),e_invalidarg);output(arg(2));store(arg(2),0);
            const auto in=read_algorithm(memory,unit,arg(0));const auto* a=find_algorithm(in.uri,0);need(a!=nullptr,e_algorithm);
            std::vector<std::pair<std::uint64_t,const char*>> strings{{unit,a->uri},{2ULL*unit,a->name},{l.info_cng(),a->cng},{l.info_cng()+unit,a->extra}};
            std::uint64_t size=l.info_size()+(a->family==Family::Rsa?unit:0U);std::vector<Bytes> texts;
            for(const auto& [offset,t]:strings){if(!t){texts.emplace_back();continue;}auto b=utf16_bytes(utf8_to_utf16(t));b.push_back(0);b.push_back(0);size+=b.size();texts.push_back(std::move(b));}
            const auto block=nested_service(state,memory,"kernel32.dll","LocalAlloc",{0x40,size})&(x86_?0xffffffffULL:~0ULL);need(block!=0,e_outofmemory);
            std::uint64_t cursor=l.info_size()+(a->family==Family::Rsa?unit:0U);
            store32(block,l.info_size());store32(block+3ULL*unit,a->group);
            for(std::size_t i=0;i<strings.size();++i){if(texts[i].empty())continue;memory.write(GuestAddress{block+cursor},texts[i]);store(block+strings[i].first,block+cursor);cursor+=texts[i].size();}
            if(a->family==Family::Rsa){store32(block+l.info_flags(),2);store32(block+l.info_flags()+4,2);store(block+l.info_size(),load(block+l.info_cng()));store(block+l.info_padding(),block+l.info_size());}
            store(arg(2),block);return done(0);
        }
        if(name=="CryptXmlImportPublicKey"){
            // (dwFlags, pKeyValue, phKey)：傳回 BCrypt 公鑰 handle（以 BCryptDestroyKey 釋放）。
            need(!(u32(0)&~flag_disable_extensions) && arg(1),e_invalidarg);output(arg(2));store(arg(2),0);
            KeyModel k;k.type=load32(arg(1));const auto body=arg(1)+unit;
            const auto data_blob=[&](std::uint64_t at){const auto size=load32(at);const auto p=load(at+unit);need(size<=8192 && (!size || p),e_invalid_keyvalue);Bytes b(size);if(size)memory.read(GuestAddress{p},b);return b;};
            if(k.type==2){k.parts.push_back(data_blob(body));k.parts.push_back(data_blob(body+l.data()));}
            else if(k.type==1){for(unsigned i=0;i<4;++i)k.parts.push_back(data_blob(body+i*l.data()));}
            else if(k.type==3){const auto curve=load(body);need(curve!=0,e_invalid_keyvalue);k.curve=guest_utf8(read_utf16_truncated(memory,GuestAddress{curve},256));
                k.parts.push_back(data_blob(body+unit));k.parts.push_back(data_blob(body+unit+l.data()));}
            else fail(e_invalid_keyvalue);
            auto key=build_key(k);CryptoKey value;value.algorithm.name=key_algorithm(key.get());value.bits=static_cast<std::uint32_t>(EVP_PKEY_get_bits(key.get()));
            value.finalized=true;value.private_key=false;try{value.der=cng::der(key.get(),false);}catch(const cng::Error&){fail(e_invalid_keyvalue);}
            need(runtime_.crypto_keys.size()<4096,e_outofmemory);const auto handle=runtime_.next_crypto_handle++;runtime_.crypto_keys.emplace(handle,std::move(value));
            store(arg(2),handle);return done(0);
        }
        if(name=="CryptXmlClose"){
            const auto h=lookup(arg(0));
            const bool root=h.kind==CryptxmlState::Kind::Document || (h.kind==CryptxmlState::Kind::Signature && h.context->encode);
            if(root)destroy(memory,state,h.context);return done(0);
        }
        if(name=="CryptXmlGetDocContext"){const auto h=lookup(arg(0));output(arg(1));store(arg(1),h.context->block);return done(0);}
        if(name=="CryptXmlGetSignature"){
            const auto h=lookup(arg(0));need(h.kind==CryptxmlState::Kind::Signature,e_handle);output(arg(1));store(arg(1),h.sig->block);return done(0);
        }
        if(name=="CryptXmlGetReference"){
            const auto h=lookup(arg(0));need(h.kind==CryptxmlState::Kind::Reference,e_handle);output(arg(1));store(arg(1),h.ref->block);return done(0);
        }
        if(name=="CryptXmlGetStatus"){
            // (hCryptXml, pStatus)：文件為各簽章的聯集；簽章含其參照的錯誤；物件為 Manifest 參照的聯集。
            const auto h=lookup(arg(0));need(arg(1)!=0,e_invalidarg);std::uint32_t error=0,info=0;
            switch(h.kind){
            case CryptxmlState::Kind::Document:for(const auto& sg:h.context->signatures){error|=errors(*sg);info|=sg->info;}break;
            case CryptxmlState::Kind::Signature:error=errors(*h.sig);info=h.sig->info;break;
            case CryptxmlState::Kind::Reference:error=h.ref->error;info=h.ref->info;break;
            case CryptxmlState::Kind::Object:for(const auto& r:h.obj->refs){error|=r->error;info|=r->info;}break;
            }
            if(h.context->encode)info|=info_encode;
            store32(arg(1),12);store32(arg(1)+4,error);store32(arg(1)+8,info);return done(0);
        }
        if(name=="CryptXmlSetHMACSecret"){
            // (hSignature, pbSecret, cbSecret)：複製密鑰，供之後的 CryptXmlSign／CryptXmlVerifySignature。
            const auto h=lookup(arg(0));need(h.kind==CryptxmlState::Kind::Signature,e_handle);need(!h.context->busy,e_operation);need(u32(2)<=1024U*1024U && (!u32(2) || arg(1)),e_invalidarg);
            Bytes secret(u32(2));if(!secret.empty())memory.read(GuestAddress{arg(1)},secret);
            if(!h.sig->secret.empty())OPENSSL_cleanse(h.sig->secret.data(),h.sig->secret.size());
            h.sig->secret=std::move(secret);h.sig->has_secret=true;return done(0);
        }
        if(name=="CryptXmlOpenToEncode"){
            // (pConfig, dwFlags, wszId, rgProperty, cProperty, pEncoded, phSignature)
            const auto flags=u32(1);need(!(flags&~(flag_no_serialize|flag_disable_extensions|flag_ncname|flag_name|flag_dsig11)),e_invalidarg);output(arg(6));store(arg(6),0);
            auto c=std::make_shared<Context>();c->encode=true;c->flags=flags;read_config(*c,arg(0));
            const auto props=read_properties(memory,unit,arg(3),u32(4));
            if(props.heap)c->limit=static_cast<std::size_t>(std::min<std::uint64_t>(*props.heap,host_limit));
            if(props.hmac)c->hmac_bits=*props.hmac;
            xmlNodePtr parent=nullptr;
            if(arg(5)){auto [bytes,charset]=read_blob(arg(5),c->limit);c->doc=parse(bytes,charset);c->charset=inherited_charset(bytes,charset,c->doc.get());parent=location(c->doc.get(),props.location.value_or(""));}
            else{auto* raw=xmlNewDoc(x("1.0"));need(raw!=nullptr,e_outofmemory);c->doc=Doc(raw,xmlFreeDoc);}
            if(props.charset && *props.charset)c->charset=*props.charset;
            const auto sig_element=xmlNewDocNode(c->doc.get(),nullptr,x("Signature"),nullptr);need(sig_element!=nullptr,e_outofmemory);
            const auto ns=xmlNewNs(sig_element,x(ds),nullptr);xmlSetNs(sig_element,ns);
            if(parent)xmlAddChild(parent,sig_element);else xmlDocSetRootElement(c->doc.get(),sig_element);
            std::string id;
            if(!arg(2))id=random_id();
            else{const auto text=read_utf16_truncated(memory,GuestAddress{arg(2)},258);need(text.size()<=256,e_invalidarg);id=guest_utf8(text);if(!id.empty())check_id(*c,id);} // 空字串不產生 Id 屬性
            if(!id.empty())xmlSetProp(sig_element,x("Id"),x(id.c_str()));
            auto sig=std::make_shared<Sig>();sig->element=sig_element;sig->signed_info=xmlNewChild(sig_element,ns,x("SignedInfo"),nullptr);need(sig->signed_info!=nullptr,e_outofmemory);
            c->signatures.push_back(sig);
            auto alloc=allocator(*c);
            try{c->block=alloc(5ULL*unit);sig->block=alloc(l.sig_size());publish(memory,state,*c);}
            catch(...){for(const auto b:c->blocks)(void)free_heap(memory,b,state);for(const auto b:c->generation)(void)free_heap(memory,b,state);throw;}
            register_handle(c->block,c,CryptxmlState::Kind::Document,nullptr,nullptr,nullptr);register_handle(sig->block,c,CryptxmlState::Kind::Signature,sig,nullptr,nullptr);
            store(arg(6),sig->block);return done(0);
        }
        if(name=="CryptXmlCreateReference"){
            // (hCryptXml, dwFlags, wszId, wszURI, wszType, pDigestMethod, cTransform, rgTransform, phReference)
            const auto h=lookup(arg(0));auto& c=*h.context;need(c.encode && !c.busy,e_operation);
            need(h.kind==CryptxmlState::Kind::Signature || (h.kind==CryptxmlState::Kind::Object && h.obj->reference_object),e_operation);
            const auto flags=u32(1);need(!(flags&~flag_create_object) && (!(flags&flag_create_object) || h.kind==CryptxmlState::Kind::Signature),e_invalidarg);
            output(arg(8));store(arg(8),0);
            const auto digest=read_algorithm(memory,unit,arg(5));need(find_algorithm(digest.uri,1)!=nullptr,e_algorithm);
            need(u32(6)<=16,e_too_many_transforms);need(!u32(6) || arg(7),e_invalidarg);
            std::vector<AlgorithmInput> transforms;for(std::uint32_t i=0;i<u32(6);++i){transforms.push_back(read_algorithm(memory,unit,arg(7)+i*l.alg()));(void)transform_entry(c,transforms.back().uri);}
            const auto text=[&](unsigned i)->std::optional<std::string>{if(!arg(i))return std::nullopt;const auto t=read_utf16_truncated(memory,GuestAddress{arg(i)},8193);need(t.size()<=8192,e_invalidarg);return guest_utf8(t);};
            const auto id=text(2),uri=text(3),type=text(4);if(id)check_id(c,*id);
            auto& sig=*h.sig;std::shared_ptr<Obj> object;std::string object_id;
            if(flags&flag_create_object){
                need(uri && uri->size()>1 && (*uri)[0]=='#',e_invalidarg);object_id=uri->substr(1);check_id(c,object_id);need(id!=object_id,e_non_unique_id);need(sig.objects.size()<256,e_large);
            }
            const auto owner=h.kind==CryptxmlState::Kind::Object?h.obj:nullptr;
            need((owner?owner->refs.size():sig.refs.size())<32760,e_large);
            auto alloc=allocator(c);
            // 失敗時撤回本次加入文件與模型的 Manifest／Reference／Object，不留下半成品。
            Rollback undo;
            xmlNodePtr container=sig.signed_info;
            if(owner){if(!owner->manifest){const auto manifest=xmlNewDocNode(c.doc.get(),ds_namespace(owner->element),x("Manifest"),nullptr);need(manifest!=nullptr,e_outofmemory);
                    if(owner->element->children)xmlAddPrevSibling(owner->element->children,manifest);else xmlAddChild(owner->element,manifest);owner->manifest=manifest;
                    undo.add([owner,manifest]{owner->manifest=nullptr;xmlUnlinkNode(manifest);xmlFreeNode(manifest);});}
                container=owner->manifest;}
            const auto ns=ds_namespace(container);auto r=std::make_shared<Ref>();
            r->element=xmlNewChild(container,ns,x("Reference"),nullptr);need(r->element!=nullptr,e_outofmemory);
            undo.add([created=r->element]{xmlUnlinkNode(created);xmlFreeNode(created);});
            if(id)xmlSetProp(r->element,x("Id"),x(id->c_str()));if(uri)xmlSetProp(r->element,x("URI"),x(uri->c_str()));if(type)xmlSetProp(r->element,x("Type"),x(type->c_str()));
            if(!transforms.empty()){
                const auto list=xmlNewChild(r->element,ns,x("Transforms"),nullptr);need(list!=nullptr,e_outofmemory);
                for(const auto& t:transforms){const auto e=xmlNewChild(list,ns,x("Transform"),nullptr);need(e!=nullptr,e_outofmemory);r->transforms.push_back(fill_method(e,t));}
            }
            const auto method=xmlNewChild(r->element,ns,x("DigestMethod"),nullptr);need(method!=nullptr,e_outofmemory);r->digest_method=fill_method(method,digest);
            r->digest_value=xmlNewChild(r->element,ns,x("DigestValue"),nullptr);need(r->digest_value!=nullptr,e_outofmemory);
            r->block=alloc(l.ref_size());
            if(owner){owner->refs.push_back(r);undo.add([owner]{owner->refs.pop_back();});}else{sig.refs.push_back(r);undo.add([&sig]{sig.refs.pop_back();});}
            std::uint64_t result=r->block;
            if(flags&flag_create_object){
                object=std::make_shared<Obj>();object->reference_object=true;object->element=xmlNewChild(sig.element,ds_namespace(sig.element),x("Object"),nullptr);
                need(object->element!=nullptr,e_outofmemory);undo.add([created=object->element]{xmlUnlinkNode(created);xmlFreeNode(created);});
                xmlSetProp(object->element,x("Id"),x(object_id.c_str()));object->block=alloc(l.obj_size());
                sig.objects.push_back(object);undo.add([&sig]{sig.objects.pop_back();});result=object->block;
            }
            publish(memory,state,c);undo.commit();
            register_handle(r->block,h.context,CryptxmlState::Kind::Reference,h.sig,r,nullptr);
            if(object)register_handle(object->block,h.context,CryptxmlState::Kind::Object,h.sig,nullptr,object);
            store(arg(8),result);return done(0);
        }
        if(name=="CryptXmlAddObject"){
            // (hSignatureOrObject, dwFlags, rgProperty, cProperty, pEncoded, ppObject)
            const auto h=lookup(arg(0));auto& c=*h.context;need(c.encode && !c.busy,e_operation);
            need(h.kind==CryptxmlState::Kind::Signature || (h.kind==CryptxmlState::Kind::Object && h.obj->reference_object),e_operation);
            need(!(u32(1)&~1U),e_invalidarg);(void)read_properties(memory,unit,arg(2),u32(3));
            if(h.kind==CryptxmlState::Kind::Object)need(!arg(5),e_invalidarg);else if(arg(5)){output(arg(5));store(arg(5),0);}
            auto [bytes,charset]=read_blob(arg(4),c.limit);const auto text=to_utf8(bytes,charset);
            const auto target=h.kind==CryptxmlState::Kind::Object?h.obj->element:h.sig->element;
            const auto list=parse_fragment(target,text);
            std::unique_ptr<xmlNode,decltype(&xmlFreeNodeList)> held(list,xmlFreeNodeList);
            auto alloc=allocator(c);
            if(h.kind==CryptxmlState::Kind::Object){
                // 內容加在 Manifest 之後（物件的現有內容之後）。發布失敗時移除加入的節點；第一個文字節點可能併入原本最後的文字節點，一併還原其內容。
                for(auto n=list;n;n=n->next)if(n->type==XML_ELEMENT_NODE)for(auto a=n->properties;a;a=a->next)if(id_attribute(a)){xmlChar* v=xmlNodeListGetString(c.doc.get(),a->children,1);const auto value=u8(v);if(v)xmlFree(v);check_id(c,value);}
                const auto before=target->last;std::optional<std::string> before_text;if(before && before->type==XML_TEXT_NODE)before_text=u8(before->content);
                xmlAddChildList(target,held.release());
                try{publish(memory,state,c);}
                catch(...){
                    for(auto n=before?before->next:target->children;n;){const auto next=n->next;xmlUnlinkNode(n);xmlFreeNode(n);n=next;}
                    if(before_text)xmlNodeSetContent(before,x(before_text->c_str()));
                    throw;
                }
                return done(0);
            }
            xmlNodePtr element=nullptr;std::size_t count=0;
            for(auto n=list;n;n=n->next){if(n->type==XML_ELEMENT_NODE){element=n;++count;}else if(!xmlIsBlankNode(n))count+=2;}
            need(count==1 && u8(element->name)=="Object",e_unexpected_xml);need(h.sig->objects.size()<256,e_large);
            if(const auto oid=attribute(element,"Id"))check_id(c,*oid);
            // Object 元素從解析結果取出（其餘空白節點仍由 held 釋放），先讀完 Manifest 參照並配置區塊，最後才接入文件。
            const auto rest=element==list?element->next:list;(void)held.release();xmlUnlinkNode(element);held.reset(rest);
            std::unique_ptr<xmlNode,decltype(&xmlFreeNode)> owned(element,xmlFreeNode);
            xmlSetNs(element,ds_namespace(target));
            auto o=std::make_shared<Obj>();o->element=element;o->manifest=child(element,"Manifest");
            if(o->manifest)for(const auto r:elements(o->manifest)){need(named(r,"Reference"),e_unexpected_xml);o->refs.push_back(read_reference(r));}
            for(const auto& ref:o->refs)ref->block=alloc(l.ref_size());
            o->block=alloc(l.obj_size());
            xmlAddChild(target,owned.release());h.sig->objects.push_back(o);
            try{publish(memory,state,c);}catch(...){h.sig->objects.pop_back();xmlUnlinkNode(element);xmlFreeNode(element);throw;}
            register_handle(o->block,h.context,CryptxmlState::Kind::Object,h.sig,nullptr,o);
            for(const auto& r:o->refs)register_handle(r->block,h.context,CryptxmlState::Kind::Reference,h.sig,r,nullptr);
            if(arg(5))store(arg(5),o->block);return done(0);
        }
        if(name=="CryptXmlVerifySignature"){
            // (hSignature, hKey, dwFlags)：只驗 SignedInfo 的簽章值；參照的雜湊結果由 CryptXmlGetStatus 取得。
            const auto h=lookup(arg(0));need(h.kind==CryptxmlState::Kind::Signature,e_handle);need(!(u32(2)&~flag_disable_extensions),e_invalidarg);
            auto& sig=*h.sig;auto& c=*h.context;const auto method=child(sig.signed_info,"SignatureMethod");need(method!=nullptr,e_operation);
            const auto* a=find_algorithm(attribute(method,"Algorithm").value_or(""),2);need(a!=nullptr,e_algorithm);
            const auto canon_method=child(sig.signed_info,"CanonicalizationMethod");need(canon_method!=nullptr,e_operation);
            const auto canon=builtin_step(attribute(canon_method,"Algorithm").value_or(""));need(canon && canonicalization(*canon),e_algorithm);
            const auto signed_bytes=canonical(node_data(c.doc.get(),sig.signed_info,true),*canon,canon_method);
            bool valid=false;
            if(a->family==Family::Hmac){
                need(!arg(1),e_invalidarg);need(sig.has_secret,nte_no_key);
                Bytes expected;
                try{expected=hmac(*a,sig.secret,signed_bytes,hmac_length(method));}
                catch(const Failure& f){
                    // HMACOutputLength 格式不符或截短過多（不安全）：簽章無效。
                    if(f.code!=e_unexpected_xml && f.code!=e_algorithm)throw;
                    sig.error|=status_signature_invalid;sig.info&=~info_signature_valid;return done(e_invalid_signature);
                }
                valid=expected.size()==sig.value.size() && CRYPTO_memcmp(expected.data(),sig.value.data(),expected.size())==0;
            }else{
                const auto key_handle=arg(1)?arg(1):sig.verify_key;need(key_handle!=0,e_signer);
                const auto found=runtime_.crypto_keys.find(key_handle);need(found!=runtime_.crypto_keys.end() && !found->second.der.empty(),nte_invalid_handle);
                cng::Key key(nullptr,EVP_PKEY_free);try{key=cng::decode(found->second.der,found->second.private_key);}catch(const cng::Error&){fail(nte_bad_key);}
                valid=verify_value(key.get(),*a,digest_of(hash_for(*a),signed_bytes),sig.value);
            }
            if(valid){sig.info|=info_signature_valid;sig.error&=~status_signature_invalid;}
            else{sig.error|=status_signature_invalid;sig.info&=~info_signature_valid;}
            return done(valid?0U:e_invalid_signature);
        }
        if(name=="CryptXmlOpenToDecode"){
            // (pConfig, dwFlags, rgProperty, cProperty, pEncoded, phCryptXml)
            const auto flags=u32(1);need(!(flags&~(flag_no_serialize|flag_disable_extensions|flag_always_encoded|flag_ncname|flag_name|flag_dsig11)),e_invalidarg);
            output(arg(5));store(arg(5),0);
            auto c=std::make_shared<Context>();c->flags=flags;read_config(*c,arg(0));
            const auto props=read_properties(memory,unit,arg(2),u32(3));
            if(props.heap)c->limit=static_cast<std::size_t>(std::min<std::uint64_t>(*props.heap,host_limit));
            auto [bytes,charset]=read_blob(arg(4),c->limit);c->doc=parse(bytes,charset);c->charset=props.charset && *props.charset?*props.charset:inherited_charset(bytes,charset,c->doc.get());
            std::vector<xmlNodePtr> found;std::vector<xmlNodePtr> stack{xmlDocGetRootElement(c->doc.get())};
            while(!stack.empty()){const auto n=stack.back();stack.pop_back();if(named(n,"Signature")){found.push_back(n);continue;}for(auto k=n->last;k;k=k->prev)if(k->type==XML_ELEMENT_NODE)stack.push_back(k);}
            need(found.size()<=props.signatures.value_or(16),e_too_many_signatures);
            for(const auto e:found)c->signatures.push_back(read_signature(e));
            auto alloc=allocator(*c);
            try{
                c->block=alloc(5ULL*unit);
                for(const auto& sg:c->signatures){
                    sg->block=alloc(l.sig_size());for(const auto& r:sg->refs)r->block=alloc(l.ref_size());
                    for(const auto& o:sg->objects){o->block=alloc(l.obj_size());for(const auto& r:o->refs)r->block=alloc(l.ref_size());}
                    // 演算法支援與 KeyValue 的金鑰匯入。
                    const auto canon=builtin_step(attribute(child(sg->signed_info,"CanonicalizationMethod"),"Algorithm").value_or(""));
                    if(!canon || !canonicalization(*canon) || !find_algorithm(attribute(child(sg->signed_info,"SignatureMethod"),"Algorithm").value_or(""),2))sg->error|=status_bad_algorithm;
                    if(const auto info=child(sg->element,"KeyInfo")){
                        try{
                            for(const auto item:elements(info))if(named(item,"KeyValue")){
                                auto key=build_key(key_model(item));CryptoKey value;value.algorithm.name=key_algorithm(key.get());value.bits=static_cast<std::uint32_t>(EVP_PKEY_get_bits(key.get()));
                                value.finalized=true;value.der=cng::der(key.get(),false);need(runtime_.crypto_keys.size()<4096,e_outofmemory);
                                const auto handle=runtime_.next_crypto_handle++;runtime_.crypto_keys.emplace(handle,std::move(value));c->keys.push_back(handle);
                                sg->verify_key=handle;sg->info|=info_key;break;
                            }
                        }catch(const Failure&){sg->error|=status_keyinfo;}catch(const cng::Error&){sg->error|=status_keyinfo;}
                    }
                }
                publish(memory,state,*c);
            }catch(...){
                for(const auto b:c->blocks)(void)free_heap(memory,b,state);for(const auto b:c->generation)(void)free_heap(memory,b,state);
                for(const auto k:c->keys)runtime_.crypto_keys.erase(k);throw;
            }
            register_handle(c->block,c,CryptxmlState::Kind::Document,nullptr,nullptr,nullptr);
            for(const auto& sg:c->signatures){
                register_handle(sg->block,c,CryptxmlState::Kind::Signature,sg,nullptr,nullptr);
                for(const auto& r:sg->refs)register_handle(r->block,c,CryptxmlState::Kind::Reference,sg,r,nullptr);
                for(const auto& o:sg->objects){register_handle(o->block,c,CryptxmlState::Kind::Object,sg,nullptr,o);for(const auto& r:o->refs)register_handle(r->block,c,CryptxmlState::Kind::Reference,sg,r,nullptr);}
            }
            // 內部參照的雜湊比對（可能呼叫客體轉換），完成後才交出 handle。
            return nested_continuation(state,memory,service.symbol,[this,service,c,destroy](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(gs,m,service);std::uint32_t hr=0;const Busy hold(*c);auto scratch=std::make_shared<std::uint64_t>(0);
                struct Free {WindowsServices& self;GuestMemory& m;GuestState& st;std::shared_ptr<std::uint64_t> a;~Free(){if(*a)(void)self.free_heap(m,*a,st);}} release{*this,m,gs,scratch};
                try{
                    auto env=Env{m,x86_?4U:8U,*cryptxml_,resolve("internal-cryptxml-provider","Read").value,resolve("internal-cryptxml-provider","Close").value,
                        [this,&m,scratch]()->std::uint64_t{if(!*scratch){*scratch=allocate_heap(m,8ULL*(x86_?4U:8U)+8+chunk);need(*scratch!=0,e_outofmemory);}return *scratch;}};
                    for(const auto& sg:c->signatures){
                        for(const auto& o:sg->objects)for(const auto& r:o->refs){(void)co_await check_reference(env,*c,*r,sg->element);need(!c->closed,e_handle);}
                        for(const auto& r:sg->refs){(void)co_await check_reference(env,*c,*r,sg->element);need(!c->closed,e_handle);}
                    }
                    // 客體結構在開啟時已發布；內部參照的檢查只改變狀態（CryptXmlGetStatus），不重新發布。
                    m.store(GuestAddress{call(5)},x86_?32:64,c->block);
                }catch(const Failure& f){hr=f.code;}catch(const MemoryFault&){hr=e_invalidarg;}catch(const std::bad_alloc&){hr=e_outofmemory;}catch(const std::invalid_argument&){hr=e_invalidarg;}
                if(hr && !c->closed)destroy(m,gs,c);
                call.return_to(gs,hr);co_return std::nullopt;});
        }
        if(name=="CryptXmlDigestReference"){
            // (hReference, dwFlags, pDataProviderIn)：一律呼叫提供者的 pfnClose；handle、旗標或文件狀態不符時也先關閉提供者再傳回錯誤。
            const auto provider=arg(2);std::uint64_t p_state=0,p_read=0,p_close=0;std::uint32_t requested=0;bool readable=false;
            if(provider){try{p_state=load(provider);requested=load32(provider+unit);p_read=load(provider+2ULL*unit);p_close=load(provider+3ULL*unit);readable=true;}catch(const MemoryFault&){}}
            std::uint32_t rejected=0;CryptxmlState::Handle h;
            try{h=lookup(arg(0));need(h.kind==CryptxmlState::Kind::Reference,e_handle);need(!h.context->busy,e_operation);need(!(u32(1)&~1U) && readable,e_invalidarg);}
            catch(const Failure& f){rejected=f.code;}
            if(rejected){
                if(!p_close)return done(rejected);
                return nested_continuation(state,memory,service.symbol,[service,p_state,p_close,rejected](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(gs,m,service);(void)co_await service_callback::call(p_close,{p_state});call.return_to(gs,rejected);co_return std::nullopt;});
            }
            const auto size=std::clamp<std::uint32_t>(requested,1U,1024U*1024U);
            const bool transformed=u32(1)&1U;
            return nested_continuation(state,memory,service.symbol,[this,service,h,p_state,p_read,p_close,size,transformed,publish](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(gs,m,service);std::uint32_t hr=0;const Busy hold(*h.context);auto scratch=std::make_shared<std::uint64_t>(0),buffer=std::make_shared<std::uint64_t>(0);
                struct Free {WindowsServices& self;GuestMemory& m;GuestState& st;std::shared_ptr<std::uint64_t> a,b;~Free(){if(*a)(void)self.free_heap(m,*a,st);if(*b)(void)self.free_heap(m,*b,st);}} release{*this,m,gs,scratch,buffer};
                try{
                    const unsigned width=x86_?4U:8U;
                    auto env=Env{m,width,*cryptxml_,resolve("internal-cryptxml-provider","Read").value,resolve("internal-cryptxml-provider","Close").value,
                        [this,&m,scratch,width]()->std::uint64_t{if(!*scratch){*scratch=allocate_heap(m,8ULL*width+8+chunk);need(*scratch!=0,e_outofmemory);}return *scratch;}};
                    *buffer=allocate_heap(m,size+8ULL);
                    if(!*buffer){if(p_close)(void)co_await service_callback::call(p_close,{p_state});fail(e_outofmemory);}
                    auto data=co_await pull(env,p_state,p_read,p_close,*buffer+8,*buffer,size,h.context->limit);
                    need(!h.context->closed,e_handle);
                    auto& r=*h.ref;
                    const auto value=co_await reference_digest(env,*h.context,r,h.sig->element,std::move(data),transformed);
                    need(!h.context->closed,e_handle);
                    if(h.context->encode){
                        r.digest=value;r.supplied=true;r.error=0;r.info|=info_digest_valid;xmlNodeSetContent(r.digest_value,x(encode64(value).c_str()));
                        publish(m,gs,*h.context); // DigestValue 改變
                    }else{
                        // 解碼結構不變，不重新發布（應用程式先前取得的指標保持有效）；結果由 CryptXmlGetStatus 取得。
                        r.error&=~(status_not_resolved|status_digest_invalid);r.info&=~info_digest_valid;
                        if(value==r.digest)r.info|=info_digest_valid;else r.error|=status_digest_invalid;
                    }
                }catch(const Failure& f){hr=f.code;}catch(const MemoryFault&){hr=e_invalidarg;}catch(const std::bad_alloc&){hr=e_outofmemory;}catch(const std::invalid_argument&){hr=e_invalidarg;}
                call.return_to(gs,hr);co_return std::nullopt;});
        }
        if(name=="CryptXmlEncode"){
            // (hCryptXml, dwCharset, rgProperty, cProperty, pvCallbackState, pfnWrite)：簽章或文件 handle 輸出整份文件，參照／物件只輸出該元素。
            const auto h=lookup(arg(0)); // CRYPT_XML_FLAG_NO_SERIALIZE 只關閉多執行緒互斥，與輸出無關
            need(u32(1)>=1 && u32(1)<=3 && arg(5),e_invalidarg);const auto props=read_properties(memory,unit,arg(2),u32(3));
            std::string text;const bool whole=h.kind==CryptxmlState::Kind::Document || h.kind==CryptxmlState::Kind::Signature;
            if(whole){
                if(props.declaration.value_or(true))text=u32(1)==1?"<?xml version=\"1.0\" encoding=\"utf-8\"?>":"<?xml version=\"1.0\" encoding=\"utf-16\"?>";
                for(auto n=h.context->doc->children;n;n=n->next)if(n->type!=XML_DTD_NODE){if(!text.empty())text+="\n";text+=dump(n);}
            }else text=dump(h.kind==CryptxmlState::Kind::Reference?h.ref->element:h.obj->element);
            auto bytes=from_utf8(text,u32(1));
            if(whole && u32(1)!=1){const Bytes bom=u32(1)==2?Bytes{0xff,0xfe}:Bytes{0xfe,0xff};bytes.insert(bytes.begin(),bom.begin(),bom.end());}
            return nested_continuation(state,memory,service.symbol,[this,service,bytes](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(gs,m,service);std::uint32_t hr=0;
                const auto buffer=allocate_heap(m,std::min<std::size_t>(std::max<std::size_t>(bytes.size(),1),chunk));
                struct Free {WindowsServices& self;GuestMemory& m;GuestState& st;std::uint64_t a;~Free(){if(a)(void)self.free_heap(m,a,st);}} release{*this,m,gs,buffer};
                if(!buffer)hr=e_outofmemory;
                for(std::size_t at=0;!hr && at<bytes.size();){
                    const auto n=std::min<std::size_t>(chunk,bytes.size()-at);m.write(GuestAddress{buffer},std::span<const std::uint8_t>(bytes).subspan(at,n));
                    const auto result=static_cast<std::uint32_t>(co_await service_callback::call(call(5),{call(4),buffer,n}));
                    if(result&0x80000000U)hr=result;at+=n;
                }
                call.return_to(gs,hr);co_return std::nullopt;});
        }
        if(name=="CryptXmlSign"){
            // (hSignature, hKey, dwKeySpec, dwFlags, dwKeyInfoSpec, pvKeyInfoSpec, pSignatureMethod, pCanonicalization)
            const auto h=lookup(arg(0));need(h.kind==CryptxmlState::Kind::Signature && h.context->encode && !h.context->busy,e_operation);
            const auto flags=u32(3);need(!(flags&~(1U|flag_disable_extensions|flag_dsig11)) && u32(4)<=2,e_invalidarg);
            need(!(u32(4)==1 && (flags&1U)),e_invalidarg);need(arg(6) && arg(7),e_invalidarg);
            const auto method_in=read_algorithm(memory,unit,arg(6)),canon_in=read_algorithm(memory,unit,arg(7));
            const auto* a=find_algorithm(method_in.uri,2);need(a!=nullptr,e_algorithm);
            const auto canon=builtin_step(canon_in.uri);need(canon && canonicalization(*canon),e_algorithm);
            auto& sig=*h.sig;auto& c=*h.context;
            // 簽署金鑰：HMAC 用 CryptXmlSetHMACSecret 的密鑰；其餘為 CryptoAPI（AT_*）或 NCrypt（CERT_NCRYPT_KEY_SPEC）私鑰。
            cng::Key key(nullptr,EVP_PKEY_free);
            if(a->family==Family::Hmac){need(!arg(1),e_invalidarg);need(sig.has_secret,nte_no_key);need(!(flags&1U),e_invalidarg);}
            else{
                need(arg(1)!=0,e_invalidarg);const auto spec=u32(2);Bytes der;
                if(spec==0xffffffffU){
                    const auto found=runtime_.storage_crypto_keys.find(arg(1));need(found!=runtime_.storage_crypto_keys.end(),nte_invalid_handle);
                    need(found->second.finalized && found->second.private_key,nte_bad_key_state);need((found->second.usage&2U)!=0,nte_perm);der=found->second.der;
                }else{
                    need(spec==1 || spec==2,e_invalidarg);const auto found=runtime_.legacy_crypto_user_keys.find({arg(1),spec});
                    need(found!=runtime_.legacy_crypto_user_keys.end() && found->second.private_key,runtime_.crypt_providers.contains(arg(1))?nte_no_key:nte_bad_uid);der=found->second.der;
                }
                const auto* cursor=der.data();key.reset(d2i_AutoPrivateKey(nullptr,&cursor,static_cast<long>(der.size())));
                if(!key || cursor!=der.data()+der.size()){ERR_clear_error();fail(nte_bad_key);}
                need(a->family==Family::Rsa?EVP_PKEY_is_a(key.get(),"RSA")!=0:a->family==Family::Ecdsa?EVP_PKEY_is_a(key.get(),"EC")!=0:EVP_PKEY_is_a(key.get(),"DSA")!=0,nte_bad_algid);
            }
            // 方法元素（取代先前簽署留下的）與 KeyInfo。舊節點先取下保留，簽署完成才釋放；任何一步失敗都放回原狀。
            const auto ns=ds_namespace(sig.signed_info);auto swap=std::make_shared<NodeSwap>(c.doc);
            for(const auto* local:{"CanonicalizationMethod","SignatureMethod"})if(const auto old=child(sig.signed_info,local))swap->remove(old);
            const auto canon_element=xmlNewDocNode(c.doc.get(),ns,x("CanonicalizationMethod"),nullptr);if(canon_element)swap->add(canon_element);
            const auto method_element=xmlNewDocNode(c.doc.get(),ns,x("SignatureMethod"),nullptr);if(method_element)swap->add(method_element);
            need(canon_element && method_element,e_outofmemory);
            if(sig.signed_info->children){xmlAddPrevSibling(sig.signed_info->children,canon_element);}else xmlAddChild(sig.signed_info,canon_element);
            xmlAddNextSibling(canon_element,method_element);
            const auto canon_node=fill_method(canon_element,canon_in);swap->replace(canon_element,canon_node);
            const auto method_node=fill_method(method_element,method_in);swap->replace(method_element,method_node);
            if(a->family==Family::Hmac && c.hmac_bits && !child(method_node,"HMACOutputLength"))
                need(xmlNewChild(method_node,ns,x("HMACOutputLength"),x(std::to_string(c.hmac_bits).c_str()))!=nullptr,e_outofmemory);
            auto value_element=child(sig.element,"SignatureValue");
            if(!value_element){value_element=xmlNewDocNode(c.doc.get(),ns,x("SignatureValue"),nullptr);need(value_element!=nullptr,e_outofmemory);swap->add(value_element);xmlAddNextSibling(sig.signed_info,value_element);}
            if(const auto old=child(sig.element,"KeyInfo"))swap->remove(old);
            xmlNodePtr key_info=nullptr;
            const auto new_key_info=[&]{key_info=xmlNewDocNode(c.doc.get(),ns,x("KeyInfo"),nullptr);need(key_info!=nullptr,e_outofmemory);swap->add(key_info);xmlAddNextSibling(value_element,key_info);};
            if(u32(4)==1){
                // CRYPT_XML_KEYINFO_SPEC_ENCODED：pvKeyInfoSpec 為 KeyInfo 元素（或其內容）的 CRYPT_XML_BLOB。
                need(arg(5)!=0,e_invalidarg);auto [bytes,charset]=read_blob(arg(5),c.limit);const auto text=to_utf8(bytes,charset);
                new_key_info();const auto list=parse_fragment(key_info,text);
                std::vector<xmlNodePtr> nodes;for(auto n=list;n;n=n->next)nodes.push_back(n);
                xmlNodePtr only=nullptr;std::size_t count=0;for(const auto n:nodes){if(n->type==XML_ELEMENT_NODE){only=n;++count;}else if(!xmlIsBlankNode(n))count+=2;}
                if(count==1 && named(only,"KeyInfo")){for(const auto n:nodes)if(n!=only){xmlUnlinkNode(n);xmlFreeNode(n);}xmlUnlinkNode(only);xmlReplaceNode(key_info,only);swap->replace(key_info,only);xmlFreeNode(key_info);key_info=only;}
                else if(list)xmlAddChildList(key_info,list);
            }else if(u32(4)==2){
                // CRYPT_XML_KEYINFO_SPEC_PARAM：CRYPT_XML_KEYINFO_PARAM（Id、KeyName、SKI、SubjectName、憑證、CRL）。
                need(arg(5)!=0,e_invalidarg);const auto p=arg(5);new_key_info();
                const auto wide=[&](std::uint64_t at)->std::optional<std::string>{const auto t=load(at);if(!t)return std::nullopt;const auto w=read_utf16_truncated(memory,GuestAddress{t},8193);need(w.size()<=8192,e_invalidarg);return guest_utf8(w);};
                const auto blob=[&](std::uint64_t at){const auto size=load32(at);const auto data=load(at+unit);need(size<=c.limit && (!size || data),e_invalidarg);Bytes b(size);if(size)memory.read(GuestAddress{data},b);return b;};
                if(const auto id=wide(p)){check_id(c,*id);xmlSetProp(key_info,x("Id"),x(id->c_str()));}
                if(const auto key_name=wide(p+unit))need(xmlNewTextChild(key_info,ns,x("KeyName"),x(key_name->c_str()))!=nullptr,e_outofmemory);
                const auto ski=blob(p+2ULL*unit);const auto subject=wide(p+2ULL*unit+l.data());
                const auto cert_at=p+2ULL*unit+l.data()+unit;const auto cert_count=load32(cert_at),crl_count=load32(cert_at+2ULL*unit);
                const auto certs=load(cert_at+unit),crls=load(cert_at+3ULL*unit);need(cert_count<=1024 && crl_count<=1024 && (!cert_count || certs) && (!crl_count || crls),e_invalidarg);
                if(!ski.empty() || subject || cert_count || crl_count){
                    const auto data=xmlNewChild(key_info,ns,x("X509Data"),nullptr);need(data!=nullptr,e_outofmemory);
                    if(!ski.empty())need(xmlNewChild(data,ns,x("X509SKI"),x(encode64(ski).c_str()))!=nullptr,e_outofmemory);
                    if(subject)need(xmlNewTextChild(data,ns,x("X509SubjectName"),x(subject->c_str()))!=nullptr,e_outofmemory);
                    for(std::uint32_t i=0;i<cert_count;++i)need(xmlNewChild(data,ns,x("X509Certificate"),x(encode64(blob(certs+i*l.data())).c_str()))!=nullptr,e_outofmemory);
                    for(std::uint32_t i=0;i<crl_count;++i)need(xmlNewChild(data,ns,x("X509CRL"),x(encode64(blob(crls+i*l.data())).c_str()))!=nullptr,e_outofmemory);
                }
            }
            if(flags&1U){if(!key_info)new_key_info();add_key_value(key_info,ns,key.get(),((flags|c.flags)&flag_dsig11)!=0);} // OpenToEncode 也可指定 DSIG11
            std::shared_ptr<EVP_PKEY> shared_key(key.release(),EVP_PKEY_free);
            return nested_continuation(state,memory,service.symbol,[this,service,h,a,canon_node,method_node,value_element,shared_key,swap,step=*canon,publish](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(gs,m,service);std::uint32_t hr=0;const Busy hold(*h.context);auto scratch=std::make_shared<std::uint64_t>(0);
                struct Free {WindowsServices& self;GuestMemory& m;GuestState& st;std::shared_ptr<std::uint64_t> a;~Free(){if(*a)(void)self.free_heap(m,*a,st);}} release{*this,m,gs,scratch};
                try{
                    const unsigned width=x86_?4U:8U;auto& c=*h.context;auto& sig=*h.sig;
                    auto env=Env{m,width,*cryptxml_,resolve("internal-cryptxml-provider","Read").value,resolve("internal-cryptxml-provider","Close").value,
                        [this,&m,scratch,width]()->std::uint64_t{if(!*scratch){*scratch=allocate_heap(m,8ULL*width+8+chunk);need(*scratch!=0,e_outofmemory);}return *scratch;}};
                    publish(m,gs,c); // 轉換陣列（客體轉換的 pTransform）
                    // 先算 Manifest 參照，再算 SignedInfo 參照；外部參照必須已由 CryptXmlDigestReference 提供。
                    std::vector<std::shared_ptr<Ref>> order;for(const auto& o:sig.objects)for(const auto& r:o->refs)order.push_back(r);for(const auto& r:sig.refs)order.push_back(r);
                    for(const auto& r:order){
                        if(r->supplied)continue;
                        need(dereference(c,*r).has_value(),e_unresolved);
                        const auto value=co_await reference_digest(env,c,*r,sig.element,std::nullopt,false);need(!c.closed,e_handle);
                        r->digest=value;r->info|=info_digest_valid|info_internal;r->error=0;xmlNodeSetContent(r->digest_value,x(encode64(value).c_str()));
                    }
                    const auto signed_bytes=canonical(node_data(c.doc.get(),sig.signed_info,true),step,canon_node);
                    Bytes value;
                    if(a->family==Family::Hmac)value=hmac(*a,sig.secret,signed_bytes,hmac_length(method_node));
                    else value=sign_value(shared_key.get(),*a,digest_of(hash_for(*a),signed_bytes));
                    need(value.size()<=2048,e_sign_failed);
                    xmlNodeSetContent(value_element,x(encode64(value).c_str()));sig.value=std::move(value);sig.signed_value=true;sig.info|=info_signature_valid;sig.error=0;
                    swap->commit();publish(m,gs,c);
                }catch(const Failure& f){hr=f.code;}catch(const MemoryFault&){hr=e_invalidarg;}catch(const std::bad_alloc&){hr=e_outofmemory;}catch(const std::invalid_argument&){hr=e_invalidarg;}
                if(hr && !swap->settled){
                    // 簽署失敗：放回先前的方法元素與 KeyInfo，並讓客體結構回到對應內容（盡力而為）。
                    swap->rollback();
                    if(!h.context->closed){try{publish(m,gs,*h.context);}catch(const Failure&){}catch(const MemoryFault&){}catch(const std::bad_alloc&){}}
                }
                call.return_to(gs,hr);co_return std::nullopt;});
        }
        return done(e_invalidarg);
    }catch(const Failure& f){return done(f.code);}
    catch(const cng::Error& e){return done(e.code);}
    catch(const MemoryFault&){return done(e_invalidarg);}
    catch(const std::invalid_argument&){return done(e_invalidarg);}
    catch(const std::bad_alloc&){return done(e_outofmemory);}
}
}
