// msdrm.dll 的發行授權（IL）模型與 XrML 組字／解析、憑證本文、儲存區記錄格式。
// 由 windows_msdrm.cpp 在 msdrm_xrml.inc 之後、同一個匿名命名空間內引入。

// ---- 旗標、列舉與其他錯誤碼（msdrmdefs.h／msdrm.h；DRM_STATUS_MSG 採 SDK 與 WPF 的編號，mingw 標頭的順序不同）----
constexpr std::uint32_t activate_machine=0x1U,activate_group=0x2U,activate_temporary=0x4U,activate_cancel=0x8U,activate_silent=0x10U,
    activate_all=0x7FU;
constexpr std::uint32_t al_nonsilent=0x1U,al_nopersist=0x2U,al_cancel=0x4U,al_all=0x1FU;
constexpr std::uint32_t sign_online=0x1U,sign_offline=0x2U,sign_cancel=0x4U,sign_server=0x8U,sign_auto_key=0x10U,sign_owner_nopersist=0x20U,
    sign_reuse_key=0x40U;
constexpr std::uint32_t el_machine=0x1U,el_group=0x2U,el_group_name=0x4U,el_group_lid=0x8U,el_specified_group=0x10U,el_eul=0x20U,
    el_eul_lid=0x40U,el_clc=0x80U,el_clc_lid=0x100U,el_specified_clc=0x200U,el_revocation=0x400U,el_revocation_lid=0x800U,
    el_expired=0x1000U,el_issuer_name=0x2000U,el_template=0x4000U,el_template_lid=0x8000U;
constexpr std::uint32_t service_activation=0x1U,service_certification=0x2U,service_publishing=0x4U,service_clientlicensor=0x8U,
    service_silent=0x10U,location_internet=0x1U,location_enterprise=0x2U;
constexpr std::uint32_t msg_activate_machine=0,msg_activate_group=1,msg_acquire_license=2,msg_acquire_advisory=3,msg_sign=4,
    msg_acquire_clc=5,msg_acquire_template=6;
constexpr std::uint32_t encoding_string=1,encoding_uint=4;
constexpr std::uint32_t e_invalid_algorithm=0x8004CF09U,e_incompatible=0x8004CF0EU,e_crypto_unsupported=0x8004CF14U,
    e_bind_no_rights_group=0x8004CF30U,e_id_mismatch=0x8004CF35U,e_no_license=0x8004CF3CU,e_service_not_found=0x8004CF48U,
    e_invalid_email=0x8004CF4BU,e_not_set=0x8004CF4EU;
constexpr std::uint32_t s_already_activated=0x0004CF01U;
constexpr std::uint32_t store_type=0x10020U;   // private_key_store 的 AD RMS 記錄類型（自訂）

// ---- 儲存區記錄：依序以 32 位元小端長度為前綴的欄位 ----
inline Bytes bytes_of(std::string_view s){return Bytes(s.begin(),s.end());}
inline std::string text_of(const Bytes& b){return std::string(b.begin(),b.end());}
inline Bytes pack(const std::vector<Bytes>& fields){
    Bytes out;
    for(const auto& f:fields){
        need(f.size()<=UINT32_MAX,e_outofmemory);const auto n=static_cast<std::uint32_t>(f.size());
        for(unsigned i=0;i<4;++i)out.push_back(static_cast<std::uint8_t>(n>>(8*i)));
        out.insert(out.end(),f.begin(),f.end());
    }
    return out;
}
inline std::vector<Bytes> unpack(const Bytes& raw){
    std::vector<Bytes> out;std::size_t at=0;
    while(at<raw.size()){
        need(raw.size()-at>=4,e_fail);std::uint32_t n=0;for(unsigned i=0;i<4;++i)n|=std::uint32_t{raw[at+i]}<<(8*i);at+=4;
        need(raw.size()-at>=n,e_fail);out.emplace_back(raw.begin()+static_cast<std::ptrdiff_t>(at),raw.begin()+static_cast<std::ptrdiff_t>(at+n));at+=n;
        need(out.size()<=64,e_fail);
    }
    return out;
}

// ---- 發行授權模型 ----
struct User {std::u16string name,id,type;};
inline bool same_user(const User& a,const User& b){return same(a.name,b.name) && same(a.id,b.id) && same(a.type,b.type);}
struct Right {std::u16string name;std::optional<std::int64_t> from,until;std::vector<std::pair<std::u16string,std::u16string>> extended;};
struct Grant {std::shared_ptr<User> user;std::vector<std::shared_ptr<Right>> rights;};
struct Meta {std::u16string content_id,content_id_type,sku_id,sku_id_type,content_type,content_name;};
struct Revocation {std::u16string id,id_type,url,name,public_key;SystemTime frequency{};};
struct Policy {std::uint32_t type{};bool exclusion{};std::u16string name,min_version,max_version,public_key,digest_algorithm;Bytes digest;};
struct Point {std::u16string name,url;};
struct License {
    std::string id;   // 範本或簽署後授權的 DESCRIPTOR／OBJECT／ID（MS-GUID）
    std::optional<std::int64_t> from,until;std::shared_ptr<User> owner;std::vector<Grant> grants;std::optional<Meta> meta;
    std::vector<std::pair<std::uint32_t,std::pair<std::u16string,std::u16string>>> names;   // LCID → 名稱、描述
    std::optional<Revocation> revocation;std::vector<Policy> policies;std::vector<std::pair<std::u16string,std::u16string>> app_data;
    std::uint32_t interval{};std::map<std::uint32_t,Point> points;bool official{};
    std::optional<Bytes> reuse_key;std::string reuse_type;   // 由已簽署 IL 加上 OWNER／VIEWRIGHTSDATA／EDITRIGHTSDATA 繫結建立時沿用的內容金鑰
    std::u16string owner_license;   // 離線簽署後的擁有者授權（憑證鏈）
};
inline void add_grant(License& l,const std::shared_ptr<User>& u,const std::shared_ptr<Right>& r){
    for(auto& g:l.grants)if(same_user(*g.user,*u)){g.rights.push_back(r);return;}
    l.grants.push_back({u,{r}});
}
constexpr std::array<const char*,3> point_types{"License-Acquisition-URL","Publishing-URL","Referral-Info"};

// 不修剪空白的文字內容（使用者提供的值原樣保留）。
inline std::string raw(xmlNodePtr n){
    if(!n)return {};xmlChar* v=xmlNodeGetContent(n);std::string out=v?std::string(reinterpret_cast<const char*>(v)):std::string{};if(v)xmlFree(v);return out;
}
// 時間元素：存在但無法解析時為 E_DRM_INVALID_LICENSE（不當成沒有限制）。
inline std::optional<std::int64_t> time_of(xmlNodePtr n){
    if(!n)return std::nullopt;const auto t=parse_time(content(n));need(t.has_value(),e_invalid_license);return t;
}
inline std::string time_element(std::string_view tag,std::int64_t t){return "<"+std::string(tag)+">"+time_text(t)+"</"+std::string(tag)+">";}

// 使用者：Internal（Anyone／Owner）以外為 Group-Identity；ID 的 type 是使用者 ID 類型（Windows／Passport／Unspecified／Federation／Internal）。
inline std::string user_xml(const User& u,std::string_view tag="PRINCIPAL"){
    std::string out="<"+std::string(tag)+"><OBJECT type=\""+(same(u.type,u"Internal")?"Internal":"Group-Identity")+"\">";
    out+="<ID type=\""+xml_text(u.type)+"\">"+xml_text(u.id)+"</ID>";
    if(!u.name.empty())out+="<NAME>"+xml_text(u.name)+"</NAME>";
    return out+"</OBJECT></"+std::string(tag)+">";
}
inline User user_of(xmlNodePtr principal){
    const auto object=child(principal,"OBJECT");const auto id=child(object,"ID");
    return {widen(raw(child(object,"NAME"))),widen(raw(id)),widen(attr(id,"type").value_or("Unspecified"))};
}
// 權利是 RIGHTSLIST 下以權利名稱為名的元素；ACCESS 指定主體，RANGETIME 是有效期間，PARAMETER 是延伸資訊。
inline std::string right_xml(const Right& r,std::string_view access){
    const auto name=narrow(r.name);
    std::string out="<"+name+"><CONDITIONLIST><ACCESS>"+std::string(access)+"</ACCESS>";
    if(r.from || r.until){out+="<RANGETIME>";if(r.from)out+=time_element("FROM",*r.from);if(r.until)out+=time_element("UNTIL",*r.until);out+="</RANGETIME>";}
    out+="</CONDITIONLIST>";
    for(const auto& [k,v]:r.extended)out+="<PARAMETER name=\""+xml_text(k)+"\"><VALUE encoding=\"string\">"+xml_text(v)+"</VALUE></PARAMETER>";
    return out+"</"+name+">";
}
inline Right right_of(xmlNodePtr n){
    Right r;r.name=widen(name_of(n));
    if(const auto range=child(child(n,"CONDITIONLIST"),"RANGETIME")){r.from=time_of(child(range,"FROM"));r.until=time_of(child(range,"UNTIL"));}
    for(const auto p:children(n,"PARAMETER"))r.extended.emplace_back(widen(attr(p,"name").value_or("")),widen(raw(child(p,"VALUE"))));
    return r;
}
inline std::string frequency_text(const SystemTime& t){std::string out;for(std::size_t i=0;i<t.size();++i){if(i)out+=",";out+=std::to_string(t[i]);}return out;}
inline SystemTime frequency_of(std::string_view text){
    SystemTime t{};std::size_t i=0,at=0;
    while(i<t.size() && at<=text.size()){
        const auto end=std::min(text.find(',',at),text.size());unsigned long v=0;
        for(std::size_t k=at;k<end;++k){if(text[k]<'0' || text[k]>'9' || v>0xFFFFUL)return SystemTime{};v=v*10+static_cast<unsigned long>(text[k]-'0');}
        if(v>0xFFFFUL)return SystemTime{};t[i++]=static_cast<std::uint16_t>(v);at=end+1;
    }
    return t;
}
// WORK 下的 CONDITIONLIST：續約間隔、撤銷清單位置與使用原則。
inline std::string conditions_xml(const License& l){
    std::string out;
    if(l.interval)out+="<INTERVALTIME days=\""+std::to_string(l.interval)+"\"/>";
    if(l.revocation){
        const auto& r=*l.revocation;
        out+="<REVOCATIONINFO frequency=\""+frequency_text(r.frequency)+"\"><OBJECT type=\"Revocation-List\"><ID type=\""+xml_text(r.id_type)+"\">"+xml_text(r.id)+"</ID>";
        if(!r.name.empty())out+="<NAME>"+xml_text(r.name)+"</NAME>";
        out+="<ADDRESS type=\"URL\">"+xml_text(r.url)+"</ADDRESS></OBJECT>";
        if(!r.public_key.empty())out+="<PUBLICKEYTEXT>"+xml_text(r.public_key)+"</PUBLICKEYTEXT>";
        out+="</REVOCATIONINFO>";
    }
    if(!l.policies.empty()){
        out+="<POLICYLIST>";
        for(const auto& p:l.policies){
            out+="<POLICY type=\""+std::to_string(p.type)+"\" exclusion=\""+(p.exclusion?"1":"0")+"\">";
            if(!p.name.empty())out+="<NAME>"+xml_text(p.name)+"</NAME>";
            if(!p.min_version.empty())out+="<MINVERSION>"+xml_text(p.min_version)+"</MINVERSION>";
            if(!p.max_version.empty())out+="<MAXVERSION>"+xml_text(p.max_version)+"</MAXVERSION>";
            if(!p.public_key.empty())out+="<PUBLICKEYTEXT>"+xml_text(p.public_key)+"</PUBLICKEYTEXT>";
            if(!p.digest_algorithm.empty())out+="<DIGEST algorithm=\""+xml_text(p.digest_algorithm)+"\">"+base64(p.digest)+"</DIGEST>";
            out+="</POLICY>";
        }
        out+="</POLICYLIST>";
    }
    return out.empty()?out:"<CONDITIONLIST>"+out+"</CONDITIONLIST>";
}
inline std::string work_xml(const License& l,const std::string& rights){
    std::string out="<WORK>";
    if(l.meta){
        const auto& m=*l.meta;
        out+="<OBJECT type=\""+xml_text(m.content_type)+"\"><ID type=\""+xml_text(m.content_id_type)+"\">"+xml_text(m.content_id)+"</ID>";
        if(!m.content_name.empty())out+="<NAME>"+xml_text(m.content_name)+"</NAME>";
        out+="</OBJECT>";
        if(!m.sku_id.empty() || !m.sku_id_type.empty())out+="<METADATA><SKU type=\""+xml_text(m.sku_id_type)+"\">"+xml_text(m.sku_id)+"</SKU></METADATA>";
    }
    if(l.owner)out+=user_xml(*l.owner,"OWNER");
    out+="<RIGHTSGROUP name=\"Main-Rights\"><RIGHTSLIST>"+rights+"</RIGHTSLIST></RIGHTSGROUP>";
    return out+conditions_xml(l)+"</WORK>";
}
// IL 的權利：每個（使用者、權利）一個元素，ACCESS 內含完整的使用者主體。
inline std::string grant_rights(const License& l){
    std::string out;
    for(const auto& g:l.grants)for(const auto& r:g.rights)out+=right_xml(*r,user_xml(*g.user));
    return out;
}
struct BodyParts {std::string type,id,issuer,principals,enabling;std::int64_t issued{};};
inline std::string body_xml(const License& l,const BodyParts& p,const std::string& rights){
    std::string out="<BODY type=\""+p.type+"\" version=\"3.0\""+(l.official?" official=\"true\"":"")+">"+time_element("ISSUEDTIME",p.issued);
    if(l.from || l.until){
        out+="<VALIDITYTIME>";if(l.from)out+=time_element("FROM",*l.from);if(l.until)out+=time_element("UNTIL",*l.until);out+="</VALIDITYTIME>";
    }
    out+="<DESCRIPTOR><OBJECT type=\""+p.type+"\"><ID type=\"MS-GUID\">"+p.id+"</ID>";
    if(!l.names.empty()){
        out+="<NAME>";
        for(const auto& [lcid,text]:l.names){
            out+="<LOCALE id=\""+std::to_string(lcid)+"\"><NAME>"+xml_text(text.first)+"</NAME>";
            if(!text.second.empty())out+="<DESCRIPTION>"+xml_text(text.second)+"</DESCRIPTION>";
            out+="</LOCALE>";
        }
        out+="</NAME>";
    }
    out+="</OBJECT></DESCRIPTOR>"+p.issuer;
    for(const auto& [kind,point]:l.points){
        if(kind>=point_types.size())continue;
        out+="<DISTRIBUTIONPOINT><OBJECT type=\""+std::string(point_types[kind])+"\"><ID type=\"MS-GUID\">"+p.id+"</ID>";
        if(!point.name.empty())out+="<NAME>"+xml_text(point.name)+"</NAME>";
        out+="<ADDRESS type=\"URL\">"+xml_text(point.url)+"</ADDRESS></OBJECT></DISTRIBUTIONPOINT>";
    }
    out+=p.principals+work_xml(l,rights);
    for(const auto& [k,v]:l.app_data)out+="<AUTHENTICATEDDATA id=\"APPSPECIFIC\" name=\""+xml_text(k)+"\">"+xml_text(v)+"</AUTHENTICATEDDATA>";
    return out+p.enabling+"</BODY>";
}
inline License license_of(const Doc& d){
    License l;const auto b=d.body;
    l.official=same(attr(b,"official").value_or(""),"true");
    if(const auto v=child(b,"VALIDITYTIME")){l.from=time_of(child(v,"FROM"));l.until=time_of(child(v,"UNTIL"));}
    const auto object=child(child(b,"DESCRIPTOR"),"OBJECT");l.id=content(child(object,"ID"));
    for(const auto locale:children(child(object,"NAME"),"LOCALE")){
        const auto id=attr(locale,"id").value_or("0");char* end=nullptr;const auto lcid=std::strtoul(id.c_str(),&end,10);
        if(id.empty() || *end || lcid>0xFFFFFFFFUL)continue;
        l.names.push_back({static_cast<std::uint32_t>(lcid),{widen(raw(child(locale,"NAME"))),widen(raw(child(locale,"DESCRIPTION")))}});
    }
    for(const auto dp:children(b,"DISTRIBUTIONPOINT")){
        const auto o=child(dp,"OBJECT");const auto type=attr(o,"type").value_or("");
        for(std::uint32_t k=0;k<point_types.size();++k)if(same(type,point_types[k]))l.points[k]={widen(raw(child(o,"NAME"))),widen(raw(child(o,"ADDRESS")))};
    }
    const auto work=child(b,"WORK");
    if(const auto o=child(work,"OBJECT")){
        Meta m;const auto id=child(o,"ID");m.content_type=widen(attr(o,"type").value_or(""));m.content_id_type=widen(attr(id,"type").value_or(""));
        m.content_id=widen(raw(id));m.content_name=widen(raw(child(o,"NAME")));
        if(const auto sku=child(child(work,"METADATA"),"SKU")){m.sku_id=widen(raw(sku));m.sku_id_type=widen(attr(sku,"type").value_or(""));}
        l.meta=std::move(m);
    }
    if(const auto owner=child(work,"OWNER"))l.owner=std::make_shared<User>(user_of(owner));
    for(const auto group:children(work,"RIGHTSGROUP"))
        for(const auto r:elements(child(group,"RIGHTSLIST"))){
            const auto right=std::make_shared<Right>(right_of(r));
            for(const auto p:children(child(child(r,"CONDITIONLIST"),"ACCESS"),"PRINCIPAL"))add_grant(l,std::make_shared<User>(user_of(resolve_principal(d,p))),right);
        }
    if(const auto c=child(work,"CONDITIONLIST")){
        if(const auto i=child(c,"INTERVALTIME")){const auto days=attr(i,"days").value_or("0");char* end=nullptr;const auto v=std::strtoul(days.c_str(),&end,10);if(!*end && v<=0xFFFFFFFFUL)l.interval=static_cast<std::uint32_t>(v);}
        if(const auto r=child(c,"REVOCATIONINFO")){
            Revocation v;const auto o=child(r,"OBJECT");const auto id=child(o,"ID");v.id=widen(raw(id));v.id_type=widen(attr(id,"type").value_or(""));
            v.name=widen(raw(child(o,"NAME")));v.url=widen(raw(child(o,"ADDRESS")));v.public_key=widen(raw(child(r,"PUBLICKEYTEXT")));
            v.frequency=frequency_of(attr(r,"frequency").value_or(""));l.revocation=std::move(v);
        }
        for(const auto p:children(child(c,"POLICYLIST"),"POLICY")){
            Policy v;const auto type=attr(p,"type").value_or("");if(type.size()!=1 || type[0]<'0' || type[0]>'3')continue;
            v.type=static_cast<std::uint32_t>(type[0]-'0');v.exclusion=attr(p,"exclusion")==std::optional<std::string>("1");
            v.name=widen(raw(child(p,"NAME")));v.min_version=widen(raw(child(p,"MINVERSION")));v.max_version=widen(raw(child(p,"MAXVERSION")));
            v.public_key=widen(raw(child(p,"PUBLICKEYTEXT")));
            if(const auto digest=child(p,"DIGEST")){v.digest_algorithm=widen(attr(digest,"algorithm").value_or(""));v.digest=unbase64(content(digest)).value_or(Bytes{});}
            l.policies.push_back(std::move(v));
        }
    }
    for(const auto a:children(b,"AUTHENTICATEDDATA"))
        if(attr(a,"id")==std::optional<std::string>("APPSPECIFIC"))l.app_data.emplace_back(widen(attr(a,"name").value_or("")),widen(raw(a)));
    return l;
}

// ---- 內容金鑰（ENABLINGBITS）----
inline std::string enabling_xml(const Bytes& sealed,std::string_view algorithm){
    return "<ENABLINGBITS type=\"sealed-key\"><VALUE encoding=\"base64\" algorithm=\""+std::string(algorithm)+"\">"+base64(sealed)+"</VALUE></ENABLINGBITS>";
}
struct Sealed {Bytes blob;std::string algorithm;};
inline std::optional<Sealed> sealed_of(const Doc& d){
    const auto value=child(child(d.body,"ENABLINGBITS"),"VALUE");if(!value)return std::nullopt;
    const auto blob=unbase64(content(value));if(!blob || blob->empty())return std::nullopt;
    return Sealed{*blob,attr(value,"algorithm").value_or("AES")};
}

// ---- 憑證（SLC、機器憑證、RAC、CLC）----
inline std::string certificate_body(std::string_view type,const std::string& id,std::int64_t issued,std::optional<std::int64_t> until,
                                    const Identity& issuer,const Identity& subject,const std::string& extra){
    std::string out="<BODY type=\""+std::string(type)+"\" version=\"3.0\">"+time_element("ISSUEDTIME",issued);
    if(until)out+="<VALIDITYTIME>"+time_element("FROM",issued)+time_element("UNTIL",*until)+"</VALIDITYTIME>";
    out+="<DESCRIPTOR><OBJECT type=\""+std::string(type)+"\"><ID type=\"MS-GUID\">"+id+"</ID></OBJECT></DESCRIPTOR>";
    out+=principal_xml("ISSUER",issuer)+"<ISSUEDPRINCIPALS>"+principal_xml("PRINCIPAL",subject," internal-id=\"1\"")+"</ISSUEDPRINCIPALS>";
    return out+extra+"</BODY>";
}
inline std::vector<std::shared_ptr<Doc>> parse_chain(std::u16string_view text){
    std::vector<std::shared_ptr<Doc>> docs;for(const auto& part:split_chain(text))docs.push_back(parse(part));return docs;
}
inline std::optional<PublicKey> holder_key(const Doc& d){return key_of(child(issued_principal(d),"PUBLICKEY"));}
inline std::string holder_name(const Doc& d){return content(child(child(issued_principal(d),"OBJECT"),"NAME"));}
inline std::string issuer_name(const Doc& d){return content(child(child(child(d.body,"ISSUER"),"OBJECT"),"NAME"));}
inline bool body_is(const Doc& d,std::string_view type){return same(body_type(d),type);}
// 版本字串 x.x.x.x（1 到 4 段十進位數字）；比較依各段數值。
inline std::optional<std::array<std::uint32_t,4>> version_of(std::u16string_view text){
    std::array<std::uint32_t,4> v{};std::size_t part=0;bool digit=false;
    for(const char16_t c:text){
        if(c==u'.'){if(!digit || ++part>=v.size())return std::nullopt;digit=false;continue;}
        if(c<u'0' || c>u'9' || v[part]>(0xFFFFFFFFU-9U)/10U)return std::nullopt;
        v[part]=v[part]*10U+static_cast<std::uint32_t>(c-u'0');digit=true;
    }
    if(!digit)return std::nullopt;
    return v;
}
