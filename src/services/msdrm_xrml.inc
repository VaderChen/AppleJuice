// msdrm.dll 的 XrML 文件模型：錯誤碼、時間、XML 組字與解析（libxml2）、憑證鏈切分、簽章與金鑰運算（OpenSSL）、授權查詢樹。
// 由 windows_msdrm.cpp 在匿名命名空間內引入。

using Bytes=std::vector<std::uint8_t>;
struct Failure {std::uint32_t code;};
[[noreturn]] inline void fail(std::uint32_t code){throw Failure{code};}
inline void need(bool value,std::uint32_t code){if(!value)fail(code);}

// 一般 HRESULT；ERROR_INSUFFICIENT_BUFFER 用於緩衝區太小（官方文件沒有規定，本實作的選擇）。
constexpr std::uint32_t e_fail=0x80004005U,e_invalidarg=0x80070057U,e_notimpl=0x80004001U,e_outofmemory=0x8007000EU,
    e_insufficient=0x8007007AU;
// msdrmerror.h（數值依 .NET RightsManagementFailureCode 與 msdrmerror.h 的對照）。
constexpr std::uint32_t e_invalid_license=0x8004CF00U,e_invalid_signature=0x8004CF02U,e_encrypt_not_permitted=0x8004CF04U,
    e_right_not_granted=0x8004CF05U,e_invalid_version=0x8004CF06U,e_invalid_encoding=0x8004CF07U,e_env_not_loaded=0x8004CF0AU,
    e_env_cannot_load=0x8004CF0BU,e_library_fail=0x8004CF0FU,e_principal_failure=0x8004CF10U,e_bad_query=0x8004CF12U,
    e_key_type_unsupported=0x8004CF13U,e_no_results=0x8004CF16U,e_bind_validity=0x8004CF18U,e_bind_broken_chain=0x8004CF19U,
    e_bind_principal=0x8004CF22U,e_invalid_handle=0x8004CF2CU,e_bind_work_missing=0x8004CF31U,e_no_more_data=0x8004CF33U,
    e_record_not_found=0x8004CF3AU,e_no_connect=0x8004CF3BU,e_needs_machine=0x8004CF3DU,e_needs_group=0x8004CF3EU,
    e_activation_failed=0x8004CF40U,e_use_default=0x8004CF49U,e_metadata_not_set=0x8004CF4FU,e_revocation_not_set=0x8004CF50U,
    e_invalid_timeinfo=0x8004CF51U,e_right_not_set=0x8004CF52U,e_invalid_template=0x8004CF54U,e_invalid_keylength=0x8004CF55U,
    e_invalid_clc=0x8004CF58U,e_not_a_chain=0x8004CF5EU,e_request_denied=0x8004CF5FU,e_global_option_set=0x8004CF74U,
    e_owner_license_not_found=0x8004CF75U,e_invalid_window=0x8004CF76U,e_window_registration_failed=0x8004CF77U;
constexpr std::uint32_t s_completed=0x0004CF04U;

// ---- 文字 ----
inline std::string narrow(std::u16string_view text){try{return utf16_to_utf8(text);}catch(const std::invalid_argument&){fail(e_invalidarg);}}
inline std::u16string widen(std::string_view text){try{return utf8_to_utf16(text);}catch(const std::invalid_argument&){fail(e_invalid_license);}}
inline char16_t fold(char16_t c){return c>=u'A' && c<=u'Z'?static_cast<char16_t>(c+32):c;}
inline bool same(std::u16string_view a,std::u16string_view b){
    if(a.size()!=b.size())return false;
    for(std::size_t i=0;i<a.size();++i)if(fold(a[i])!=fold(b[i]))return false;
    return true;
}
inline std::string lower(std::string text){for(auto& c:text)if(c>='A' && c<='Z')c=static_cast<char>(c+32);return text;}
inline bool same(std::string_view a,std::string_view b){return lower(std::string(a))==lower(std::string(b));}
inline std::string trim(std::string text){
    const auto first=text.find_first_not_of(" \t\r\n");if(first==std::string::npos)return {};
    return text.substr(first,text.find_last_not_of(" \t\r\n")-first+1);
}
inline std::string escape(std::string_view text){
    std::string out;out.reserve(text.size());
    for(const char c:text){
        switch(c){case '&':out+="&amp;";break;case '<':out+="&lt;";break;case '>':out+="&gt;";break;
            case '"':out+="&quot;";break;case '\'':out+="&apos;";break;
            case '\t':out+="&#9;";break;case '\n':out+="&#10;";break;case '\r':out+="&#13;";break;default:out+=c;}
    }
    return out;
}
// 寫入 XrML 的客體字串：XML 1.0 不允許的字元（控制字元、U+FFFE、U+FFFF）與孤立代理字元為 E_INVALIDARG。
inline std::string xml_text(std::u16string_view text){
    for(const char16_t c:text)need((c>=0x20 || c==u'\t' || c==u'\n' || c==u'\r') && c!=0xFFFE && c!=0xFFFF,e_invalidarg);
    return escape(narrow(text));
}
// 權利名稱成為 RIGHTSLIST 下的元素名稱：限 ASCII 的 XML 名稱（字母或底線開頭，之後字母、數字、底線、連字號、句點），不以 xml 開頭。
inline bool right_name(std::u16string_view name){
    if(name.empty() || name.size()>256)return false;
    const auto letter=[](char16_t c){return (c>=u'A' && c<=u'Z') || (c>=u'a' && c<=u'z') || c==u'_';};
    if(!letter(name[0]))return false;
    for(const char16_t c:name)if(!letter(c) && !(c>=u'0' && c<=u'9') && c!=u'-' && c!=u'.')return false;
    return !(name.size()>=3 && fold(name[0])==u'x' && fold(name[1])==u'm' && fold(name[2])==u'l');
}

// ---- 時間（自 1970-01-01 起的 UTC 秒數；XrML 以「YYYY-MM-DDTHH:MM」表示，讀取也接受秒與結尾的 Z）----
// 範圍為 1601-01-01 到 9999-12-31T23:59:59（四位數年份），超出者為無效時間。
using SystemTime=std::array<std::uint16_t,8>;
constexpr std::int64_t min_time=-INT64_C(11644473600),max_time=INT64_C(253402300799);
inline std::int64_t days_from_civil(std::int64_t y,std::int64_t m,std::int64_t d){
    y-=m<=2?1:0;const std::int64_t era=(y>=0?y:y-399)/400;const std::int64_t yoe=y-era*400;
    const std::int64_t doy=(153*(m>2?m-3:m+9)+2)/5+d-1;const std::int64_t doe=yoe*365+yoe/4-yoe/100+doy;
    return era*146097+doe-719468;
}
inline void civil_from_days(std::int64_t z,std::int64_t& y,std::int64_t& m,std::int64_t& d){
    z+=719468;const std::int64_t era=(z>=0?z:z-146096)/146097;const std::int64_t doe=z-era*146097;
    const std::int64_t yoe=(doe-doe/1460+doe/36524-doe/146096)/365;y=yoe+era*400;
    const std::int64_t doy=doe-(365*yoe+yoe/4-yoe/100);const std::int64_t mp=(5*doy+2)/153;
    d=doy-(153*mp+2)/5+1;m=mp<10?mp+3:mp-9;if(m<=2)++y;
}
inline std::int64_t month_days(std::int64_t y,std::int64_t m){
    static constexpr std::array<std::int64_t,12> days{31,28,31,30,31,30,31,31,30,31,30,31};
    const bool leap=(y%4==0 && y%100!=0) || y%400==0;return m==2 && leap?29:days[static_cast<std::size_t>(m-1)];
}
inline SystemTime to_systemtime(std::int64_t t){
    const std::int64_t days=t>=0?t/86400:-((-t+86399)/86400);const std::int64_t rest=t-days*86400;
    std::int64_t y{},m{},d{};civil_from_days(days,y,m,d);const std::int64_t dow=((days%7)+7+4)%7;
    const auto w=[](std::int64_t v){return static_cast<std::uint16_t>(v);};
    return {w(y),w(m),w(dow),w(d),w(rest/3600),w(rest/60%60),w(rest%60),0};
}
inline std::optional<std::int64_t> from_systemtime(const SystemTime& s){
    const std::int64_t y=s[0],m=s[1],d=s[3];
    if(y<1601 || y>9999 || m<1 || m>12 || d<1 || d>month_days(y,m) || s[4]>23 || s[5]>59 || s[6]>59 || s[7]>999)return std::nullopt;
    return days_from_civil(y,m,d)*86400+s[4]*3600+s[5]*60+s[6];
}
inline std::string time_text(std::int64_t t){
    need(t>=min_time && t<=max_time,e_fail);
    const auto s=to_systemtime(t);char buffer[32];
    std::snprintf(buffer,sizeof buffer,"%04u-%02u-%02uT%02u:%02u",unsigned{s[0]},unsigned{s[1]},unsigned{s[3]},unsigned{s[4]},unsigned{s[5]});
    return buffer;
}
inline std::optional<std::int64_t> parse_time(std::string_view text){
    unsigned y=0,mo=0,d=0,h=0,mi=0,sec=0;char tail[4]{};
    const std::string value(text);
    const int n=std::sscanf(value.c_str(),"%4u-%2u-%2uT%2u:%2u:%2u%3s",&y,&mo,&d,&h,&mi,&sec,tail);
    if(n<5)return std::nullopt;
    if(n==5 && value.size()>16 && value.substr(16)!="Z")return std::nullopt;
    if(n==7 && std::string_view(tail)!="Z")return std::nullopt;
    const auto w=[](unsigned v){return static_cast<std::uint16_t>(v);};
    return from_systemtime({w(y),w(mo),0,w(d),w(h),w(mi),w(n>=6?sec:0),0});
}

// ---- XML ----
// signed_begin／signed_end：已簽署文件中 BODY 元素的原文範圍（沒有 SIGNATURE 時為空）。
struct Doc {std::shared_ptr<xmlDoc> xml;std::string text;xmlNodePtr body{};std::size_t signed_begin{},signed_end{};};
inline std::string name_of(xmlNodePtr n){return n && n->name?std::string(reinterpret_cast<const char*>(n->name)):std::string{};}
inline std::vector<xmlNodePtr> elements(xmlNodePtr n){
    std::vector<xmlNodePtr> out;if(!n)return out;
    for(auto c=n->children;c;c=c->next)if(c->type==XML_ELEMENT_NODE)out.push_back(c);
    return out;
}
inline std::vector<xmlNodePtr> children(xmlNodePtr n,std::string_view name){
    std::vector<xmlNodePtr> out;for(const auto c:elements(n))if(same(name_of(c),name))out.push_back(c);return out;
}
inline xmlNodePtr child(xmlNodePtr n,std::string_view name){for(const auto c:elements(n))if(same(name_of(c),name))return c;return nullptr;}
inline std::optional<std::string> attr(xmlNodePtr n,const char* name){
    if(!n)return std::nullopt;xmlChar* v=xmlGetProp(n,reinterpret_cast<const xmlChar*>(name));if(!v)return std::nullopt;
    std::string out(reinterpret_cast<const char*>(v));xmlFree(v);return out;
}
inline std::string content(xmlNodePtr n){
    if(!n)return {};xmlChar* v=xmlNodeGetContent(n);std::string out=v?std::string(reinterpret_cast<const char*>(v)):std::string{};
    if(v)xmlFree(v);return trim(std::move(out));
}
// 結構元素以名稱精確比對（區分大小寫、沒有命名空間）。
inline bool exact(xmlNodePtr n,const char* name){return n && n->type==XML_ELEMENT_NODE && !n->ns && name_of(n)==name;}
// SIGNATURE 內只允許元素與文字，且沒有以 SIGNATURE 開頭的元素名稱，原文中最後一個「<SIGNATURE」因此是頂層的 SIGNATURE。
inline bool plain_signature(xmlNodePtr n){
    for(auto c=n->children;c;c=c->next){
        if(c->type==XML_ELEMENT_NODE){if(name_of(c).starts_with("SIGNATURE") || !plain_signature(c))return false;}
        else if(c->type!=XML_TEXT_NODE)return false;
    }
    return true;
}
// 簽署的原文：第一個「<BODY」（文件層級只有 XML 宣告與根元素，根元素的開始標記不含「<」）到頂層 SIGNATURE 之前的
// 「</BODY>」（兩者之間只能是字面空白）。結構檢查保證此範圍正是解析出的 BODY 元素。
inline std::optional<std::pair<std::size_t,std::size_t>> signed_range(const std::string& t){
    const auto first=t.find("<BODY");const auto signature=t.rfind("<SIGNATURE");
    if(first==std::string::npos || signature==std::string::npos || signature<=first)return std::nullopt;
    const auto space=[](char c){return c==' ' || c=='\t' || c=='\r' || c=='\n';};
    std::size_t p=signature;while(p>first && space(t[p-1]))--p;
    if(p==first || t[p-1]!='>')return std::nullopt;
    const std::size_t end=p;--p;while(p>first && space(t[p-1]))--p;
    if(p<first+6 || t.compare(p-6,6,"</BODY")!=0)return std::nullopt;
    return std::pair{first,end};
}
// 根元素為 XrML，其下只有空白文字、一個 BODY 與（已簽署時）緊接的一個 SIGNATURE；不允許 DOCTYPE 與文件層級的註解或處理指令。
inline std::shared_ptr<Doc> parse(std::u16string_view text){
    static std::once_flag initialized;std::call_once(initialized,[]{xmlInitParser();});
    auto utf8=narrow(text);need(!utf8.empty() && utf8.size()<=static_cast<std::size_t>(INT_MAX),e_invalid_license);
    xmlDoc* raw=xmlReadMemory(utf8.data(),static_cast<int>(utf8.size()),nullptr,"UTF-8",XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING);
    need(raw!=nullptr,e_invalid_license);
    auto doc=std::make_shared<Doc>();doc->xml=std::shared_ptr<xmlDoc>(raw,[](xmlDoc* d){xmlFreeDoc(d);});
    const auto root=xmlDocGetRootElement(raw);need(exact(root,"XrML") && !raw->intSubset && !raw->extSubset,e_invalid_license);
    for(auto c=raw->children;c;c=c->next)need(c==root,e_invalid_license);
    xmlNodePtr signature=nullptr;
    for(auto c=root->children;c;c=c->next){
        if(c->type==XML_TEXT_NODE){need(xmlIsBlankNode(c)!=0,e_invalid_license);continue;}
        if(!doc->body){need(exact(c,"BODY"),e_invalid_license);doc->body=c;continue;}
        need(!signature && exact(c,"SIGNATURE") && plain_signature(c),e_invalid_license);signature=c;
    }
    need(doc->body!=nullptr,e_invalid_license);doc->text=std::move(utf8);
    if(signature){const auto range=signed_range(doc->text);need(range.has_value(),e_invalid_license);doc->signed_begin=range->first;doc->signed_end=range->second;}
    return doc;
}
inline std::string body_type(const Doc& d){return attr(d.body,"type").value_or("");}
inline std::string license_id(const Doc& d){return content(child(child(child(d.body,"DESCRIPTOR"),"OBJECT"),"ID"));}

// 憑證鏈是依序串接的 XrML 文件（最不受信任者在前、接近根者在後）。切出頂層元素；頂層的 XML 宣告與註解略過，
// 其他非空白文字、DOCTYPE 或未閉合的標記為 E_DRM_NOT_A_CHAIN。
inline std::vector<std::u16string> split_chain(std::u16string_view s){
    std::vector<std::u16string> out;std::size_t i=0,start=0;std::uint32_t depth=0;
    const auto at=[&](std::size_t p,std::u16string_view prefix){return s.substr(p,prefix.size())==prefix;};
    while(i<s.size()){
        const char16_t c=s[i];
        if(c!=u'<'){need(depth>0 || c==u' ' || c==u'\t' || c==u'\r' || c==u'\n' || c==0xFEFF,e_not_a_chain);++i;continue;}
        if(at(i,u"<!--")){const auto e=s.find(u"-->",i+4);need(e!=s.npos,e_not_a_chain);i=e+3;continue;}
        if(at(i,u"<![CDATA[")){need(depth>0,e_not_a_chain);const auto e=s.find(u"]]>",i+9);need(e!=s.npos,e_not_a_chain);i=e+3;continue;}
        if(at(i,u"<?")){const auto e=s.find(u"?>",i+2);need(e!=s.npos,e_not_a_chain);i=e+2;continue;}
        need(!at(i,u"<!"),e_not_a_chain);
        std::size_t e=i+1;char16_t quote=0;
        for(;e<s.size();++e){const char16_t ch=s[e];if(quote){if(ch==quote)quote=0;}else if(ch==u'"' || ch==u'\'')quote=ch;else if(ch==u'>')break;}
        need(e<s.size() && e>i+1,e_not_a_chain);
        if(s[i+1]==u'/'){need(depth>0,e_not_a_chain);if(--depth==0)out.emplace_back(s.substr(start,e+1-start));}
        else if(s[e-1]==u'/'){if(depth==0)out.emplace_back(s.substr(i,e+1-i));}
        else {if(depth==0)start=i;need(++depth<=4096,e_not_a_chain);}
        i=e+1;
    }
    need(depth==0 && !out.empty(),e_not_a_chain);
    return out;
}

// ---- 金鑰與簽章 ----
using Pkey=std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)>;
struct PublicKey {Bytes modulus;std::uint32_t exponent{};bool operator==(const PublicKey&) const=default;};
inline Pkey private_key(const Bytes& der){
    const unsigned char* at=der.data();Pkey key(d2i_AutoPrivateKey(nullptr,&at,static_cast<long>(der.size())),EVP_PKEY_free);
    need(key!=nullptr,e_fail);return key;
}
inline PublicKey public_of(const Bytes& der){
    const auto key=private_key(der);BIGNUM* n=nullptr;BIGNUM* e=nullptr;
    const bool ok=EVP_PKEY_get_bn_param(key.get(),OSSL_PKEY_PARAM_RSA_N,&n)==1 && EVP_PKEY_get_bn_param(key.get(),OSSL_PKEY_PARAM_RSA_E,&e)==1;
    PublicKey out;
    if(ok){out.modulus.resize(static_cast<std::size_t>(BN_num_bytes(n)));BN_bn2bin(n,out.modulus.data());out.exponent=static_cast<std::uint32_t>(BN_get_word(e));}
    BN_free(n);BN_free(e);need(ok && !out.modulus.empty() && out.exponent!=0,e_fail);
    return out;
}
inline Pkey public_key(const PublicKey& k){
    need(!k.modulus.empty() && k.modulus.size()<=1024 && k.exponent!=0,e_invalid_license);
    std::unique_ptr<OSSL_PARAM_BLD,decltype(&OSSL_PARAM_BLD_free)> builder(OSSL_PARAM_BLD_new(),OSSL_PARAM_BLD_free);
    std::unique_ptr<BIGNUM,decltype(&BN_free)> n(BN_bin2bn(k.modulus.data(),static_cast<int>(k.modulus.size()),nullptr),BN_free),e(BN_new(),BN_free);
    need(builder && n && e && BN_set_word(e.get(),k.exponent)==1 && OSSL_PARAM_BLD_push_BN(builder.get(),OSSL_PKEY_PARAM_RSA_N,n.get())==1 &&
         OSSL_PARAM_BLD_push_BN(builder.get(),OSSL_PKEY_PARAM_RSA_E,e.get())==1,e_invalid_license);
    std::unique_ptr<OSSL_PARAM,decltype(&OSSL_PARAM_free)> params(OSSL_PARAM_BLD_to_param(builder.get()),OSSL_PARAM_free);
    std::unique_ptr<EVP_PKEY_CTX,decltype(&EVP_PKEY_CTX_free)> context(EVP_PKEY_CTX_new_from_name(nullptr,"RSA",nullptr),EVP_PKEY_CTX_free);
    EVP_PKEY* raw=nullptr;
    need(params && context && EVP_PKEY_fromdata_init(context.get())==1 && EVP_PKEY_fromdata(context.get(),&raw,EVP_PKEY_PUBLIC_KEY,params.get())==1 && raw,e_invalid_license);
    return Pkey(raw,EVP_PKEY_free);
}
// RSA PKCS#1 v1.5（SHA-256）簽章，簽署 BODY 元素的 UTF-8 原文。
inline Bytes sign(const Bytes& der,std::string_view data){
    const auto key=private_key(der);std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    const int size=EVP_PKEY_get_size(key.get());need(context && size>0,e_fail);
    Bytes out(static_cast<std::size_t>(size));std::size_t length=out.size();
    need(EVP_DigestSignInit(context.get(),nullptr,EVP_sha256(),nullptr,key.get())==1 &&
         EVP_DigestSign(context.get(),out.data(),&length,reinterpret_cast<const unsigned char*>(data.data()),data.size())==1,e_fail);
    out.resize(length);return out;
}
inline bool verify(const PublicKey& k,std::string_view data,const Bytes& signature){
    try{
        const auto key=public_key(k);std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(),EVP_MD_CTX_free);
        return context && EVP_DigestVerifyInit(context.get(),nullptr,EVP_sha256(),nullptr,key.get())==1 &&
            EVP_DigestVerify(context.get(),signature.data(),signature.size(),reinterpret_cast<const unsigned char*>(data.data()),data.size())==1;
    }catch(const Failure&){return false;}
}
// 內容金鑰以 RSA-OAEP（SHA-1）封裝給持有者的公開金鑰。
inline Bytes seal(const PublicKey& k,const Bytes& secret){
    const auto key=public_key(k);std::unique_ptr<EVP_PKEY_CTX,decltype(&EVP_PKEY_CTX_free)> context(EVP_PKEY_CTX_new(key.get(),nullptr),EVP_PKEY_CTX_free);
    std::size_t length=0;
    need(context && EVP_PKEY_encrypt_init(context.get())==1 && EVP_PKEY_CTX_set_rsa_padding(context.get(),RSA_PKCS1_OAEP_PADDING)==1 &&
         EVP_PKEY_encrypt(context.get(),nullptr,&length,secret.data(),secret.size())==1,e_fail);
    Bytes out(length);need(EVP_PKEY_encrypt(context.get(),out.data(),&length,secret.data(),secret.size())==1,e_fail);out.resize(length);
    return out;
}
inline std::optional<Bytes> unseal(const Bytes& der,const Bytes& blob){
    const auto key=private_key(der);std::unique_ptr<EVP_PKEY_CTX,decltype(&EVP_PKEY_CTX_free)> context(EVP_PKEY_CTX_new(key.get(),nullptr),EVP_PKEY_CTX_free);
    std::size_t length=0;
    if(!context || EVP_PKEY_decrypt_init(context.get())!=1 || EVP_PKEY_CTX_set_rsa_padding(context.get(),RSA_PKCS1_OAEP_PADDING)!=1 ||
       EVP_PKEY_decrypt(context.get(),nullptr,&length,blob.data(),blob.size())!=1)return std::nullopt;
    Bytes out(length);if(EVP_PKEY_decrypt(context.get(),out.data(),&length,blob.data(),blob.size())!=1)return std::nullopt;
    out.resize(length);return out;
}
inline std::string base64(const Bytes& bytes){return crypto_base64_encode(bytes);}
// 嚴格的 Base64 解碼：略過空白，其他非字母表字元或錯誤的補位回傳 nullopt。
inline std::optional<Bytes> unbase64(std::string_view text){
    Bytes out;std::uint32_t accumulator=0,bits=0,padding=0;
    for(const char c:text){
        if(c==' ' || c=='\t' || c=='\r' || c=='\n')continue;
        if(c=='='){++padding;continue;}
        if(padding)return std::nullopt;
        std::uint32_t v=0;
        if(c>='A' && c<='Z')v=static_cast<std::uint32_t>(c-'A');else if(c>='a' && c<='z')v=static_cast<std::uint32_t>(c-'a'+26);
        else if(c>='0' && c<='9')v=static_cast<std::uint32_t>(c-'0'+52);else if(c=='+')v=62;else if(c=='/')v=63;else return std::nullopt;
        accumulator=(accumulator<<6)|v;bits+=6;
        if(bits>=8){bits-=8;out.push_back(static_cast<std::uint8_t>(accumulator>>bits));accumulator&=(1U<<bits)-1U;}
    }
    if(bits==6 || padding>2 || (padding && (bits==0 || (bits==4)!=(padding==2))))return std::nullopt;
    return out;
}
inline std::string key_xml(const PublicKey& k){
    const Bytes little(k.modulus.rbegin(),k.modulus.rend());
    return "<PUBLICKEY><ALGORITHM>RSA</ALGORITHM><PARAMETER name=\"public-exponent\"><VALUE encoding=\"integer32\">"+std::to_string(k.exponent)+
        "</VALUE></PARAMETER><PARAMETER name=\"modulus\"><VALUE encoding=\"base64\" size=\""+std::to_string(k.modulus.size()*8)+"\">"+
        base64(little)+"</VALUE></PARAMETER></PUBLICKEY>";
}
inline std::optional<PublicKey> key_of(xmlNodePtr n){
    if(!n)return std::nullopt;PublicKey out;
    for(const auto p:children(n,"PARAMETER")){
        const auto name=attr(p,"name").value_or("");const auto value=content(child(p,"VALUE"));
        if(same(name,"public-exponent")){
            char* end=nullptr;const auto v=std::strtoul(value.c_str(),&end,10);if(value.empty() || *end || v==0 || v>0xFFFFFFFFUL)return std::nullopt;
            out.exponent=static_cast<std::uint32_t>(v);
        }else if(same(name,"modulus")){const auto bytes=unbase64(value);if(!bytes || bytes->empty())return std::nullopt;out.modulus.assign(bytes->rbegin(),bytes->rend());}
    }
    while(!out.modulus.empty() && out.modulus.front()==0)out.modulus.erase(out.modulus.begin());
    if(out.modulus.empty() || !out.exponent)return std::nullopt;
    return out;
}
inline Bytes sha256(std::string_view data){CryptoHash h("SHA256",false,{});h.update({reinterpret_cast<const std::uint8_t*>(data.data()),data.size()});return h.digest();}
inline std::string signed_document(const std::string& body,const Bytes& der){
    const auto signature=sign(der,body);
    return "<XrML version=\"1.2\">"+body+"<SIGNATURE><ALGORITHM>RSA PKCS#1-V1.5</ALGORITHM><DIGEST><ALGORITHM>SHA256</ALGORITHM>"
        "<PARAMETER name=\"codingtype\"><VALUE encoding=\"string\">surface-coding</VALUE></PARAMETER><VALUE encoding=\"base64\" size=\"256\">"+
        base64(sha256(body))+"</VALUE></DIGEST><VALUE encoding=\"base64\" size=\""+std::to_string(signature.size()*8)+"\">"+base64(signature)+
        "</VALUE></SIGNATURE></XrML>";
}
inline bool signed_by(const Doc& d,const PublicKey& k){
    if(d.signed_end<=d.signed_begin)return false;
    xmlNodePtr signature=nullptr;for(const auto c:elements(xmlDocGetRootElement(d.xml.get())))if(exact(c,"SIGNATURE"))signature=c;
    xmlNodePtr value=nullptr;if(signature)for(const auto c:elements(signature))if(exact(c,"VALUE"))value=c;
    if(!value)return false;
    const auto bytes=unbase64(content(value));if(!bytes)return false;
    try{return verify(k,std::string_view(d.text).substr(d.signed_begin,d.signed_end-d.signed_begin),*bytes);}catch(const Failure&){return false;}
}
inline std::string guid_text(std::span<const std::uint8_t,16> r){
    char buffer[40];
    std::snprintf(buffer,sizeof buffer,"{%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
        r[0],r[1],r[2],r[3],r[4],r[5],(r[6]&0x0FU)|0x40U,r[7],(r[8]&0x3FU)|0x80U,r[9],r[10],r[11],r[12],r[13],r[14],r[15]);
    return buffer;
}

// ---- 主體（OBJECT／ID／NAME／ADDRESS 與 PUBLICKEY）----
struct Identity {std::string object_type,id_type,id,name,address_type,address;std::optional<PublicKey> key;};
inline std::string object_xml(const Identity& i){
    std::string out="<OBJECT type=\""+escape(i.object_type)+"\">";
    if(!i.id_type.empty() || !i.id.empty())out+="<ID type=\""+escape(i.id_type)+"\">"+escape(i.id)+"</ID>";
    if(!i.name.empty())out+="<NAME>"+escape(i.name)+"</NAME>";
    if(!i.address.empty())out+="<ADDRESS type=\""+escape(i.address_type)+"\">"+escape(i.address)+"</ADDRESS>";
    return out+"</OBJECT>";
}
inline std::string principal_xml(std::string_view tag,const Identity& i,std::string_view attributes={}){
    return "<"+std::string(tag)+std::string(attributes)+">"+object_xml(i)+(i.key?key_xml(*i.key):std::string{})+"</"+std::string(tag)+">";
}
inline Identity identity_of(xmlNodePtr n){
    Identity out;const auto object=child(n,"OBJECT");out.object_type=attr(object,"type").value_or("");
    const auto id=child(object,"ID");out.id_type=attr(id,"type").value_or("");out.id=content(id);
    out.name=content(child(object,"NAME"));const auto address=child(object,"ADDRESS");
    out.address_type=attr(address,"type").value_or("");out.address=content(address);
    out.key=key_of(child(n,"PUBLICKEY"));
    return out;
}
inline xmlNodePtr issued_principal(const Doc& d){return child(child(d.body,"ISSUEDPRINCIPALS"),"PRINCIPAL");}
inline std::optional<PublicKey> issuer_key(const Doc& d){return key_of(child(child(d.body,"ISSUER"),"PUBLICKEY"));}
inline std::optional<std::int64_t> valid_until(const Doc& d){return parse_time(content(child(child(d.body,"VALIDITYTIME"),"UNTIL")));}
inline std::optional<std::int64_t> valid_from(const Doc& d){return parse_time(content(child(child(d.body,"VALIDITYTIME"),"FROM")));}
inline bool expired(const Doc& d,std::int64_t now){
    const auto validity=child(d.body,"VALIDITYTIME");if(!validity)return false;
    const auto from_node=child(validity,"FROM"),until_node=child(validity,"UNTIL");
    const auto until=valid_until(d);const auto from=valid_from(d);
    if((until_node && !until) || (from_node && !from))return true;
    return (until && *until<now) || (from && *from>now);
}

// 以鏈驗證 docs[0]：每份文件由其 ISSUER 的公開金鑰簽署；簽署者須是信任的根金鑰，或是鏈中另一份憑證的 ISSUEDPRINCIPALS 主體。
// 回傳 0 或 E_DRM_INVALID_LICENSE_SIGNATURE／E_DRM_BIND_BROKEN_CERT_CHAIN／E_DRM_BIND_VALIDITY_TIME_VIOLATED。
inline std::uint32_t chain_status(const std::vector<std::shared_ptr<Doc>>& docs,const PublicKey& root,std::int64_t now,bool check_validity){
    std::size_t at=0;
    for(std::size_t step=0;step<=docs.size();++step){
        const auto& d=*docs[at];const auto key=issuer_key(d);
        if(!key || !signed_by(d,*key))return e_invalid_signature;
        if(check_validity && expired(d,now))return e_bind_validity;
        if(*key==root)return 0;
        std::optional<std::size_t> next;
        for(std::size_t j=0;j<docs.size() && !next;++j){
            if(j==at)continue;const auto p=issued_principal(*docs[j]);
            if(p && key_of(child(p,"PUBLICKEY"))==key)next=j;
        }
        if(!next)return e_bind_broken_chain;
        at=*next;
    }
    return e_bind_broken_chain;
}

// ---- 授權查詢樹（DRMGetUnboundLicense*／DRMGetBoundLicense*）----
// 物件類型對應到目前元素下一層的 XrML 子元素；權利是 RIGHTSLIST 的子元素（元素名稱即權利名稱）。ACCESS 下以 internal-id
// 參照的 PRINCIPAL 解析為 ISSUEDPRINCIPALS 中的同一主體。不認得的查詢字串為 E_DRM_BAD_GETINFO_QUERY。
inline xmlNodePtr resolve_principal(const Doc& d,xmlNodePtr p){
    if(child(p,"OBJECT"))return p;const auto id=attr(p,"internal-id");if(!id)return p;
    for(const auto q:children(child(d.body,"ISSUEDPRINCIPALS"),"PRINCIPAL"))if(attr(q,"internal-id")==id)return q;
    return p;
}
inline std::vector<xmlNodePtr> query_objects(const Doc& d,xmlNodePtr n,std::u16string_view query){
    const auto type=lower(narrow(query));std::vector<xmlNodePtr> out;
    const auto add=[&](xmlNodePtr parent,std::string_view name){for(const auto c:children(parent,name))out.push_back(c);};
    if(type=="issuer")add(n,"ISSUER");
    else if(type=="issued-principal")add(child(n,"ISSUEDPRINCIPALS"),"PRINCIPAL");
    else if(type=="distribution-point")add(n,"DISTRIBUTIONPOINT");
    else if(type=="work")add(n,"WORK");
    else if(type=="owner")add(n,"OWNER");
    else if(type=="rights-group")add(n,"RIGHTSGROUP");
    else if(type=="right"){for(const auto c:elements(child(n,"RIGHTSLIST")))out.push_back(c);}
    else if(type=="condition-list")add(n,"CONDITIONLIST");
    else if(type=="access-condition")add(n,"ACCESS");
    else if(type=="principal"){for(const auto c:children(n,"PRINCIPAL"))out.push_back(resolve_principal(d,c));}
    else if(type=="group-identity-principal"){
        for(const auto c:children(n,"PRINCIPAL")){const auto p=resolve_principal(d,c);if(same(attr(child(p,"OBJECT"),"type").value_or(""),"Group-Identity"))out.push_back(p);}
    }
    else if(type=="rangetime-condition")add(n,"RANGETIME");
    else if(type=="intervaltime-condition")add(n,"INTERVALTIME");
    else if(type=="os-exclusion-condition"){for(const auto c:children(child(n,"POLICYLIST"),"POLICY"))if(attr(c,"type")==std::optional<std::string>("3"))out.push_back(c);}
    else if(type=="revocation-condition")add(n,"REVOCATIONINFO");
    else if(type=="first-use-tag")add(n,"FIRSTUSETAG");
    else fail(e_bad_query);
    return out;
}
struct Value {std::uint32_t encoding{};Bytes data;};
inline Value text_value(std::string_view text){
    const auto wide=widen(text);Value v{1,Bytes((wide.size()+1)*2)};
    for(std::size_t i=0;i<wide.size();++i){v.data[2*i]=static_cast<std::uint8_t>(wide[i]&0xFF);v.data[2*i+1]=static_cast<std::uint8_t>(wide[i]>>8);}
    return v;
}
inline Value time_value(std::int64_t t){
    const auto s=to_systemtime(t);Value v{3,Bytes(16)};
    for(std::size_t i=0;i<8;++i){v.data[2*i]=static_cast<std::uint8_t>(s[i]&0xFF);v.data[2*i+1]=static_cast<std::uint8_t>(s[i]>>8);}
    return v;
}
inline Value uint_value(std::uint32_t value){
    return {4,{static_cast<std::uint8_t>(value),static_cast<std::uint8_t>(value>>8),static_cast<std::uint8_t>(value>>16),static_cast<std::uint8_t>(value>>24)}};
}
inline std::vector<Value> query_attributes(const Doc& d,xmlNodePtr n,std::u16string_view query){
    const auto type=lower(narrow(query));std::vector<Value> out;
    const auto object=n==d.body?child(child(n,"DESCRIPTOR"),"OBJECT"):child(n,"OBJECT");
    const auto text=[&](xmlNodePtr e){if(e)out.push_back(text_value(content(e)));};
    const auto attribute=[&](xmlNodePtr e,const char* a){if(const auto v=attr(e,a))out.push_back(text_value(*v));};
    const auto moment=[&](xmlNodePtr e){if(e)if(const auto v=parse_time(content(e)))out.push_back(time_value(*v));};
    if(type=="name"){
        if(n->parent && n->parent->type==XML_ELEMENT_NODE && same(name_of(n->parent),"RIGHTSLIST"))out.push_back(text_value(name_of(n)));
        else if(same(name_of(n),"RIGHTSGROUP"))attribute(n,"name");
        else if(const auto name=child(object,"NAME")){
            const auto locales=children(name,"LOCALE");
            if(locales.empty())text(name);else for(const auto l:locales)text(child(l,"NAME"));
        }
    }
    else if(type=="id-type")attribute(child(object,"ID"),"type");
    else if(type=="id-value")text(child(object,"ID"));
    else if(type=="object-type")attribute(object,"type");
    else if(type=="address-type")attribute(child(object,"ADDRESS"),"type");
    else if(type=="address-value")text(child(object,"ADDRESS"));
    else if(type=="issued-time")moment(child(n,"ISSUEDTIME"));
    else if(type=="valid-from")moment(child(child(n,"VALIDITYTIME"),"FROM"));
    else if(type=="valid-until")moment(child(child(n,"VALIDITYTIME"),"UNTIL"));
    else if(type=="from-time")moment(child(n,"FROM"));
    else if(type=="until-time")moment(child(n,"UNTIL"));
    else if(type=="appdata-name" || type=="appdata-value"){
        for(const auto a:children(n,"AUTHENTICATEDDATA"))if(attr(a,"id")==std::optional<std::string>("APPSPECIFIC")){if(type=="appdata-name")attribute(a,"name");else text(a);}
    }
    else if(type=="sku-type")attribute(child(child(n,"METADATA"),"SKU"),"type");
    else if(type=="sku-value")text(child(child(n,"METADATA"),"SKU"));
    else if(type=="rights-parameter-name" || type=="rights-parameter-value"){
        for(const auto p:children(n,"PARAMETER")){if(type=="rights-parameter-name")attribute(p,"name");else text(child(p,"VALUE"));}
    }
    else if(type=="intervaltime-interval"){
        if(const auto v=attr(n,"days")){char* end=nullptr;const auto days=std::strtoul(v->c_str(),&end,10);if(!v->empty() && !*end && days<=0xFFFFFFFFUL)out.push_back(uint_value(static_cast<std::uint32_t>(days)));}
    }
    else if(type=="min-version")text(child(n,"MINVERSION"));
    else if(type=="max-version")text(child(n,"MAXVERSION"));
    else if(type=="refresh-period")attribute(n,"frequency");
    else fail(e_bad_query);
    return out;
}
