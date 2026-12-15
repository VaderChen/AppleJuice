// msdrm.dll 內嵌的本機 AD RMS 伺服器：儲存區、伺服器金鑰與 SLC、機器憑證、RAC、CLC、EUL 與擁有者授權的簽發，以及繫結檢查。
// 由 windows_msdrm.cpp 在 msdrm_license.inc 之後、同一個匿名命名空間內引入。

constexpr std::uint32_t store_missing=0x80090016U,store_exists=0x8009000FU;
constexpr std::int64_t day=86400;
constexpr std::string_view slc_type="Server-Licensor-Certificate",spc_type="Security-Processor-Certificate",
    rac_type="Rights-Account-Certificate",clc_type="Client-Licensor-Certificate",il_type="Microsoft Rights Label",
    eul_type="Microsoft Use License",template_type="Microsoft Rights Template";
inline bool missing(std::uint32_t status){return status==store_missing || status==2 || status==3;}

// ---- 儲存區：private_key_store 類型 0x10020；NOPERSIST 記錄只留在本程序的記憶體 ----
struct Store {
    PrivateKeyStoreContext context;std::map<std::string,Bytes>* temporary{};
    static void check(std::uint32_t status){if(status)fail(status>0xFFFFU?status:(0x80070000U|status));}
    std::optional<Bytes> persistent(const std::string& name,bool machine=false) const {
        Bytes out;const auto status=private_key_store_read(context,store_type,name,machine,out);
        if(missing(status))return std::nullopt;
        check(status);return out;
    }
    std::optional<Bytes> read(const std::string& name) const {
        if(const auto t=temporary->find(name);t!=temporary->end())return t->second;
        return persistent(name);
    }
    // 只建立新記錄；已存在時回傳 false（伺服器金鑰不可被另一個程序覆寫）。
    bool create(const std::string& name,const Bytes& data,bool machine){
        const auto status=private_key_store_write(context,store_type,name,machine,data,true);
        if(status==store_exists)return false;
        check(status);return true;
    }
    void write(const std::string& name,const Bytes& data,bool persist){
        if(!persist){(*temporary)[name]=data;return;}
        temporary->erase(name);
        auto status=private_key_store_write(context,store_type,name,false,data,true);
        if(status==store_exists)status=private_key_store_write(context,store_type,name,false,data,false);
        check(status);
    }
    bool erase(const std::string& name){
        bool found=temporary->erase(name)>0;const auto status=private_key_store_delete(context,store_type,name,false);
        if(!status)found=true;else if(!missing(status))check(status);
        return found;
    }
    // 名稱以 prefix 開頭的記錄，依名稱排序；同名時以記憶體中的記錄為準。
    std::vector<std::pair<std::string,Bytes>> list(std::string_view prefix) const {
        std::vector<std::string> names;check(private_key_store_list(context,store_type,false,names));
        std::map<std::string,Bytes> out;
        for(const auto& n:names)if(n.starts_with(prefix))if(auto v=persistent(n))out[n]=std::move(*v);
        for(const auto& [n,v]:*temporary)if(n.starts_with(prefix))out[n]=v;
        return {out.begin(),out.end()};
    }
};

// ---- 伺服器環境 ----
struct Context {
    Store store;std::int64_t now{};std::string email,sid;   // 目前使用者的預設身分（小寫 name@domain）與 SID 字串
    std::function<Bytes(unsigned)> rsa;std::function<void(std::span<std::uint8_t>)> random;
    std::string guid() const {std::array<std::uint8_t,16> r{};random(r);return guid_text(r);}
    Bytes content_key() const {Bytes k(16);random(k);return k;}
};
struct Authority {Bytes der;PublicKey key;std::string slc;Identity identity;};
inline Identity server_identity(const std::string& id,const PublicKey& key){
    return {"Server","MS-GUID",id,"Local Rights Management Server","URL","http://localhost/_wmcs",key};
}
inline std::u16string chain_text(const std::string& utf8){return widen(utf8);}
// 伺服器金鑰與自簽 SLC 放在 machine 範圍（寫入失敗時改用使用者範圍）；第一次使用時產生，之後所有程序共用。
inline Authority authority(Context& c){
    const auto from=[](const Bytes& raw){
        const auto fields=unpack(raw);need(fields.size()>=2,e_fail);
        Authority a{fields[0],public_of(fields[0]),text_of(fields[1]),{}};
        const auto doc=parse(widen(a.slc));a.identity=identity_of(issued_principal(*doc));a.identity.key=a.key;
        return a;
    };
    for(const bool machine:{true,false}){
        try{if(const auto raw=c.store.persistent("server",machine))return from(*raw);}catch(const Failure&){if(!machine)throw;}
    }
    const auto der=c.rsa(2048);const auto key=public_of(der);const auto id=c.guid();const auto identity=server_identity(id,key);
    const auto slc=signed_document(certificate_body(slc_type,id,c.now,std::nullopt,identity,identity,""),der);
    const auto record=pack({der,bytes_of(slc)});
    for(const bool machine:{true,false}){
        try{
            if(c.store.create("server",record,machine))return from(record);
            if(const auto raw=c.store.persistent("server",machine))return from(*raw);   // 另一個程序剛建立
        }catch(const Failure&){if(!machine)throw;}
    }
    fail(e_fail);
}
// 鏈中第一份文件的狀態：根為本機伺服器的金鑰。
inline std::uint32_t verify_chain(const std::vector<std::shared_ptr<Doc>>& docs,const Authority& a,std::int64_t now,bool validity){
    if(docs.empty())return e_not_a_chain;
    return chain_status(docs,a.key,now,validity);
}
struct Holder {Bytes der;std::string chain;std::shared_ptr<Doc> doc;std::string name;bool temporary{};};
inline Holder holder_of(const Bytes& raw){
    const auto fields=unpack(raw);need(fields.size()>=2,e_fail);
    Holder h{fields[0],text_of(fields[1]),{},{},fields.size()>=3 && text_of(fields[2])=="1"};
    h.doc=parse_chain(widen(h.chain)).front();h.name=lower(holder_name(*h.doc));
    return h;
}
inline bool usable(const Holder& h,const Authority& a,std::int64_t now){
    try{return verify_chain(parse_chain(widen(h.chain)),a,now,true)==0;}catch(const Failure&){return false;}
}
inline std::optional<std::int64_t> issued_of(const Doc& d){return parse_time(content(child(d.body,"ISSUEDTIME")));}

// ---- 機器憑證（SPC）：每位使用者一份 ----
inline std::optional<Holder> machine_certificate(Context& c,const Authority& a){
    const auto raw=c.store.read("machine");if(!raw)return std::nullopt;
    try{auto h=holder_of(*raw);if(usable(h,a,c.now))return h;}catch(const Failure&){}
    return std::nullopt;
}
inline Holder machine_activation(Context& c,const Authority& a){
    const auto der=c.rsa(2048);const auto id=c.guid();
    Identity subject{"Machine","MS-GUID",c.guid(),c.email,"",{},public_of(der)};
    const auto cert=signed_document(certificate_body(spc_type,id,c.now,std::nullopt,a.identity,subject,""),a.der);
    Holder h{der,cert+a.slc,{},{},false};c.store.write("machine",pack({der,bytes_of(h.chain)}),true);
    h.doc=parse_chain(widen(h.chain)).front();h.name=lower(holder_name(*h.doc));
    return h;
}

// ---- 使用者身分、RAC 與 CLC ----
inline Identity user_identity(const std::string& email,const std::u16string& provider,const std::string& sid,const PublicKey& key){
    const bool passport=same(provider,u"PassportAuthProvider");
    return {"Group-Identity",passport?"Passport":"Windows",passport?email:sid,email,"SMTP",email,key};
}
inline std::string rac_prefix(const std::string& email){return "rac:"+lower(email)+"|";}
inline std::string clc_prefix(const std::string& email){return "clc:"+lower(email)+"|";}
// 同一身分可有多份 RAC／CLC：選擇有效且簽發時間最晚者。
inline std::optional<Holder> newest(Context& c,const Authority& a,std::string_view prefix){
    std::optional<Holder> best;std::int64_t when=INT64_MIN;
    for(const auto& [name,raw]:c.store.list(prefix)){
        try{
            auto h=holder_of(raw);if(!usable(h,a,c.now))continue;
            const auto t=issued_of(*h.doc).value_or(0);if(!best || t>=when){when=t;best=std::move(h);}
        }catch(const Failure&){}
    }
    return best;
}
inline Holder issue_rac(Context& c,const Authority& a,const std::string& email,const std::u16string& provider,bool temporary){
    const auto der=c.rsa(2048);const auto id=c.guid();const auto until=c.now+(temporary?15*60:365*day);
    const auto cert=signed_document(certificate_body(rac_type,id,c.now,until,a.identity,user_identity(email,provider,c.sid,public_of(der)),""),a.der);
    Holder h{der,cert+a.slc,{},lower(email),temporary};
    c.store.write(rac_prefix(email)+id,pack({der,bytes_of(h.chain),bytes_of(temporary?"1":"0")}),true);
    h.doc=parse_chain(widen(h.chain)).front();
    return h;
}
// CLC 的 WORK 授予持有者 ISSUE 權利，繫結 CLC 時以此檢查（DRMGetSignedIssuanceLicenseEx）。
inline Holder issue_clc(Context& c,const Authority& a,const Holder& rac,bool persist){
    const auto der=c.rsa(2048);const auto id=c.guid();
    Identity subject=identity_of(issued_principal(*rac.doc));subject.key=public_of(der);
    const std::string work="<WORK><RIGHTSGROUP name=\"Main-Rights\"><RIGHTSLIST><ISSUE><CONDITIONLIST><ACCESS><PRINCIPAL internal-id=\"1\"/>"
        "</ACCESS></CONDITIONLIST></ISSUE></RIGHTSLIST></RIGHTSGROUP></WORK>";
    const auto cert=signed_document(certificate_body(clc_type,id,c.now,c.now+365*day,a.identity,subject,work),a.der);
    Holder h{der,cert+a.slc,{},rac.name,false};
    c.store.write(clc_prefix(rac.name)+id,pack({der,bytes_of(h.chain)}),persist);
    h.doc=parse_chain(widen(h.chain)).front();
    return h;
}
// 依公開金鑰在 RAC／CLC 記錄中找出私密金鑰。
inline std::optional<Holder> holder_by_key(Context& c,std::string_view prefix,const PublicKey& key){
    for(const auto& [name,raw]:c.store.list(prefix)){
        try{auto h=holder_of(raw);if(holder_key(*h.doc)==key)return h;}catch(const Failure&){}
    }
    return std::nullopt;
}

// ---- 授權 ----
// IL 中授予使用者的權利：Internal Anyone、名稱（SMTP）或 SID 相符者；IL 的擁有者另外取得 OWNER。
inline std::vector<std::shared_ptr<Right>> rights_for(const License& l,const std::string& email,const std::string& sid){
    // 名稱與 SID 都只在非空時比對（Passport 的 RAC 沒有 SID，本實作產生的擁有者多半沒有 ID）。
    const auto is_user=[&](const User& u){
        return (!u.name.empty() && same(narrow(u.name),email)) || (!u.id.empty() && !sid.empty() && same(narrow(u.id),sid));
    };
    const bool owner=l.owner && is_user(*l.owner);
    const auto matches=[&](const User& u){
        if(same(u.type,u"Internal"))return same(u.id,u"Anyone") || (same(u.id,u"Owner") && owner);
        return is_user(u);
    };
    std::vector<std::shared_ptr<Right>> out;
    const auto add=[&](const std::shared_ptr<Right>& r){
        for(const auto& o:out)if(same(o->name,r->name) && o->from==r->from && o->until==r->until)return;
        out.push_back(r);
    };
    for(const auto& g:l.grants)if(matches(*g.user))for(const auto& r:g.rights)add(r);
    if(owner)add(std::make_shared<Right>(Right{u"OWNER",{},{},{}}));
    return out;
}
// 使用授權（EUL）與擁有者授權：發給持有者的 RAC 金鑰，內容金鑰以 RAC 公開金鑰封裝。
inline std::string issue_eul(Context& c,const License& source,const Identity& issuer,const Bytes& signer,const Identity& holder,
                             const std::vector<std::shared_ptr<Right>>& rights,const Bytes& key,std::string_view algorithm){
    License l=source;l.reuse_key.reset();l.owner_license.clear();
    if(l.interval){const auto limit=std::min(c.now+std::int64_t{l.interval}*day,max_time);l.until=l.until?std::min(*l.until,limit):limit;}
    std::string list;for(const auto& r:rights)list+=right_xml(*r,"<PRINCIPAL internal-id=\"1\"/>");
    BodyParts parts{std::string(eul_type),c.guid(),principal_xml("ISSUER",issuer),
        "<ISSUEDPRINCIPALS>"+principal_xml("PRINCIPAL",holder," internal-id=\"1\"")+"</ISSUEDPRINCIPALS>",
        enabling_xml(seal(*holder.key,key),algorithm),c.now};
    return signed_document(body_xml(l,parts,list),signer);
}
inline std::string eul_name(const Doc& eul){return "eul:"+lower(license_id(eul));}
inline Bytes eul_record(const std::string& chain,const Doc& eul){
    const auto id=child(child(child(eul.body,"WORK"),"OBJECT"),"ID");
    return pack({bytes_of(chain),bytes_of(content(id)),bytes_of(attr(id,"type").value_or(""))});
}
// IL 的內容金鑰：以伺服器私密金鑰解開 ENABLINGBITS。別的伺服器簽發的 IL 無法解開（E_DRM_NO_CONNECT）。
inline std::pair<Bytes,std::string> il_key(const Doc& il,const Authority& a){
    const auto sealed=sealed_of(il);if(!sealed)fail(e_invalid_license);
    const auto key=unseal(a.der,sealed->blob);if(!key)fail(e_no_connect);
    return {*key,sealed->algorithm};
}

// ---- 繫結 ----
// 權利群組中授予持有者（ACCESS 的主體為 internal-id 參照或與持有者同一公開金鑰）的權利；OWNER 涵蓋所有權利。
// 回傳 0、E_DRM_BIND_VALIDITY_TIME_VIOLATED（只有時間不符）或 E_DRM_RIGHT_NOT_GRANTED。
inline std::uint32_t right_status(const Doc& d,xmlNodePtr group,std::u16string_view right,std::int64_t now,bool ignore_time){
    bool timed=false;
    for(const auto r:elements(child(group,"RIGHTSLIST"))){
        const auto name=widen(name_of(r));if(!same(name,right) && !same(name,u"OWNER"))continue;
        const auto holder=issued_principal(d);bool mine=false;
        for(const auto p:children(child(child(r,"CONDITIONLIST"),"ACCESS"),"PRINCIPAL")){
            const auto resolved=resolve_principal(d,p);
            if(resolved==holder || (holder && key_of(child(resolved,"PUBLICKEY")) && key_of(child(resolved,"PUBLICKEY"))==key_of(child(holder,"PUBLICKEY"))))mine=true;
            else if(same(attr(child(resolved,"OBJECT"),"type").value_or(""),"Internal") && same(content(child(child(resolved,"OBJECT"),"ID")),"Anyone"))mine=true;
        }
        if(!mine)continue;
        if(!ignore_time)if(const auto range=child(child(r,"CONDITIONLIST"),"RANGETIME")){
            const auto from_node=child(range,"FROM"),until_node=child(range,"UNTIL");
            const auto from=parse_time(content(from_node));const auto until=parse_time(content(until_node));
            if((from_node && !from) || (until_node && !until) || (from && *from>now) || (until && *until<now)){timed=true;continue;}
        }
        return 0;
    }
    return timed?e_bind_validity:e_right_not_granted;
}
inline std::vector<std::u16string> split_rights(std::u16string_view list){
    std::vector<std::u16string> out;std::size_t at=0;
    while(at<=list.size()){
        const auto end=std::min(list.find(u',',at),list.size());auto item=std::u16string(list.substr(at,end-at));
        while(!item.empty() && (item.front()==u' ' || item.front()==u'\t'))item.erase(item.begin());
        while(!item.empty() && (item.back()==u' ' || item.back()==u'\t'))item.pop_back();
        need(!item.empty() && right_name(item),e_invalidarg);out.push_back(std::move(item));at=end+1;
        need(out.size()<=64,e_invalidarg);
    }
    return out;
}

// ---- 範本 ----
constexpr std::string_view template_directory="C:/ProgramData/Microsoft/DRM/Server/Templates";
inline std::optional<std::u16string> decode_text(const Bytes& b){
    try{
        if(b.size()>=2 && b[0]==0xFF && b[1]==0xFE){
            std::u16string out;for(std::size_t i=2;i+1<b.size();i+=2)out.push_back(static_cast<char16_t>(b[i]|(b[i+1]<<8)));
            return out;
        }
        std::string_view s(reinterpret_cast<const char*>(b.data()),b.size());
        if(s.starts_with("\xEF\xBB\xBF"))s.remove_prefix(3);
        return utf8_to_utf16(s);
    }catch(const std::invalid_argument&){return std::nullopt;}
}
inline bool template_body(const Doc& d){return body_is(d,template_type) || body_is(d,il_type);}
