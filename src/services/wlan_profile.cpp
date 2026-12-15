#include "wlan_profile.hpp"
#include "x64arm/data_protection.hpp"
#include "x64arm/unicode.hpp"
#include "windows_sddl.hpp"
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <algorithm>
#include <chrono>

namespace x64arm::wlan {
namespace {
constexpr std::uint32_t profile_type=0x574c414eU,custom_type=0x574c4355U,security_type=0x574c5343U,bad_profile=1206,invalid_schema=0x80001;
using Document=std::unique_ptr<xmlDoc,decltype(&xmlFreeDoc)>;
Document document(std::string_view input){
    require(input.size()<=4*1024*1024,8);Document doc(xmlReadMemory(input.data(),static_cast<int>(input.size()),"wlan-profile.xml","UTF-8",XML_PARSE_NONET|XML_PARSE_NOBLANKS|XML_PARSE_NOERROR|XML_PARSE_NOWARNING),xmlFreeDoc);
    require(doc && !doc->intSubset && !doc->extSubset,bad_profile,invalid_schema);
    const auto root=xmlDocGetRootElement(doc.get());require(root && xmlStrEqual(root->name,BAD_CAST "WLANProfile") && root->ns && xmlStrEqual(root->ns->href,BAD_CAST "http://www.microsoft.com/networking/WLAN/profile/v1"),bad_profile,invalid_schema);return doc;
}
xmlNode* child(xmlNode* parent,const char* name,bool needed=true){
    xmlNode* result=nullptr;if(parent)for(auto* n=parent->children;n;n=n->next)if(n->type==XML_ELEMENT_NODE && xmlStrEqual(n->name,BAD_CAST name)){
        require(!result,bad_profile,invalid_schema);result=n;
    }
    require(result || !needed,bad_profile,invalid_schema);return result;
}
std::string content(xmlNode* node){if(!node)return {};xmlChar* p=xmlNodeGetContent(node);std::string value=p?reinterpret_cast<const char*>(p):"";xmlFree(p);return value;}
std::string field(xmlNode* parent,const char* name,bool needed=true){return content(child(parent,name,needed));}
bool boolean(std::string_view value){require(value=="true" || value=="false" || value=="1" || value=="0",bad_profile,invalid_schema);return value=="true" || value=="1";}
std::string hex(std::span<const std::uint8_t> bytes){std::string out;out.reserve(bytes.size()*2);for(auto c:bytes){out+="0123456789ABCDEF"[c>>4];out+="0123456789ABCDEF"[c&15];}return out;}
Bytes unhex(std::string_view s){
    require(!(s.size()%2),bad_profile,invalid_schema);Bytes b;
    const auto digit=[](char c)->int{if(c>='0' && c<='9')return c-'0';if(c>='a' && c<='f')return c-'a'+10;if(c>='A' && c<='F')return c-'A'+10;return -1;};
    for(std::size_t i=0;i<s.size();i+=2){const auto a=digit(s[i]),c=digit(s[i+1]);require(a>=0 && c>=0,bad_profile,invalid_schema);b.push_back(static_cast<std::uint8_t>((a<<4)|c));}return b;
}
std::string serialize(xmlDoc* doc){xmlChar* buffer=nullptr;int size=0;xmlDocDumpFormatMemoryEnc(doc,&buffer,&size,"UTF-8",0);require(buffer && size>=0,8);std::string result(reinterpret_cast<const char*>(buffer),static_cast<std::size_t>(size));xmlFree(buffer);return result;}
xmlNode* shared_key(xmlDoc* doc){return child(child(child(xmlDocGetRootElement(doc),"MSM"),"security"),"sharedKey",false);}
void key_valid(const Profile& p,const std::string& key){
    if(!p.connection.cipher)return;
    if(p.key_type=="passPhrase")require(key.size()>=8 && key.size()<=63 && std::all_of(key.begin(),key.end(),[](unsigned char c){return c>=32 && c<=126;}),bad_profile,0x40004);
    else if(p.key_type=="networkKey"){
        if(p.connection.cipher==0x101)require(key.size()==10 || key.size()==26,bad_profile,0x40003);
        else require(key.size()==64,bad_profile,0x40004);(void)unhex(key);
    }else throw Error{bad_profile,invalid_schema};
}
void put(Bytes& b,std::uint64_t n,unsigned size){for(unsigned i=0;i<size;++i)b.push_back(static_cast<std::uint8_t>(n>>(i*8)));}
Bytes encode(const Profile& p){Bytes bytes{'W','L','P','R',1,0,0,0};put(bytes,p.flags,4);put(bytes,p.order,8);put(bytes,p.descriptor.size(),4);put(bytes,p.xml.size(),4);bytes.insert(bytes.end(),p.descriptor.begin(),p.descriptor.end());bytes.insert(bytes.end(),p.xml.begin(),p.xml.end());return bytes;}
Profile decode(const Bytes& b){
    require(b.size()>=28 && std::equal(b.begin(),b.begin()+8,std::array<std::uint8_t,8>{'W','L','P','R',1,0,0,0}.begin()),13);
    const auto get=[&](unsigned at,unsigned size){std::uint64_t n=0;for(unsigned i=0;i<size;++i)n|=std::uint64_t{b[at+i]}<<(i*8);return n;};
    const auto sd=get(20,4),xml=get(24,4);require(sd<=65536 && xml<=4*1024*1024 && 28+sd+xml==b.size(),13);
    auto result=parse_profile(std::string_view(reinterpret_cast<const char*>(b.data()+28+sd),static_cast<std::size_t>(xml)));
    result.flags=static_cast<std::uint32_t>(get(8,4));require(result.flags<=2,13);result.order=get(12,8);result.descriptor.assign(b.begin()+28,b.begin()+static_cast<std::ptrdiff_t>(28+sd));
    (void)security::parse_relative_descriptor(result.descriptor);return result;
}
void store_check(std::uint32_t code){if(code==0x80090016U)code=1168;if(code==0x8009000fU)code=183;if(code==0x80090005U)code=13;check(code);}
}
Profile parse_profile(std::string_view input){
    auto doc=document(input);const auto root=xmlDocGetRootElement(doc.get());Profile p;p.xml=input;p.name=utf8_to_utf16(field(root,"name"));
    require(!p.name.empty() && p.name.size()<256,bad_profile,0x80003);
    const auto ssid_config=child(root,"SSIDConfig"),ssid=child(ssid_config,"SSID");const auto hex_name=field(ssid,"hex",false),name=field(ssid,"name",false);
    p.connection.ssid=hex_name.empty()?Bytes(name.begin(),name.end()):unhex(hex_name);
    require(!p.connection.ssid.empty() && p.connection.ssid.size()<=32,bad_profile,0x80013);
    if(!hex_name.empty() && !name.empty())require(p.connection.ssid==Bytes(name.begin(),name.end()),bad_profile,0x80013);
    const auto type=field(root,"connectionType"),mode=field(root,"connectionMode");require(type=="ESS" || type=="IBSS",bad_profile,0x8000d);require(mode=="auto" || mode=="manual",bad_profile,invalid_schema);
    p.connection.bss_type=type=="ESS"?1:2;p.automatic=mode=="auto";if(auto* n=child(ssid_config,"nonBroadcast",false))p.hidden=boolean(content(n));
    require(type!="IBSS" || (!p.automatic && !p.hidden),bad_profile,0x8000e);p.connection.flags=p.hidden?1U:0U;
    auto* sec=child(child(root,"MSM"),"security");auto* ae=child(sec,"authEncryption");const auto auth=field(ae,"authentication"),cipher=field(ae,"encryption");
    if(auto* n=child(ae,"useOneX",false);n && boolean(content(n)))throw Error{1169,0x40013};
    if(auto* n=child(ae,"FIPSMode",false);n && boolean(content(n)))throw Error{1169,0x40013};
    if(auth=="open")p.connection.auth=1;else if(auth=="shared")p.connection.auth=2;else if(auth=="WPAPSK")p.connection.auth=4;else if(auth=="WPA2PSK")p.connection.auth=7;else if(auth=="WPA3SAE")p.connection.auth=9;else throw Error{1169,0x40023};
    if(cipher=="none")p.connection.cipher=0;else if(cipher=="WEP")p.connection.cipher=0x101;else if(cipher=="TKIP")p.connection.cipher=2;else if(cipher=="AES")p.connection.cipher=4;else throw Error{1169,0x40024};
    require((p.connection.auth==1 && (p.connection.cipher==0 || p.connection.cipher==0x101)) || (p.connection.auth==2 && p.connection.cipher==0x101) || (p.connection.auth>=4 && (p.connection.cipher==2 || p.connection.cipher==4)),bad_profile,0x40009);
    if(auto* key=child(sec,"sharedKey",false)){p.key_type=field(key,"keyType");p.key=field(key,"keyMaterial");p.key_protected=boolean(field(key,"protected"));require(p.connection.cipher!=0,bad_profile,invalid_schema);if(!p.key_protected)key_valid(p,p.key);else (void)unhex(p.key);}
    else require(!p.connection.cipher,bad_profile,0x40004);
    return p;
}
std::string profile_key(const Profile& p,const PrivateKeyStoreContext& context){
    if(!p.key_protected)return p.key;
    auto plain=unprotect_sandbox_data(context,unhex(p.key));require(plain.bytes.size()>=2 && !(plain.bytes.size()%2) && !plain.bytes.back() && !plain.bytes[plain.bytes.size()-2],13);
    std::u16string text;for(std::size_t i=0;i+2<plain.bytes.size();i+=2)text.push_back(static_cast<char16_t>(plain.bytes[i]|std::uint16_t{plain.bytes[i+1]}<<8));
    const auto result=utf16_to_utf8(text);key_valid(p,result);return result;
}
// 以純文字取代元素內容：xmlNodeSetContent 會把 & 當實體參照解析，名稱或金鑰含 & 時會改變內容。
void set_text(xmlNodePtr node,const std::string& text){require(node,13);xmlNodeSetContent(node,nullptr);if(!text.empty())xmlNodeAddContent(node,BAD_CAST text.c_str());}
std::string profile_xml(const Profile& p,const PrivateKeyStoreContext& context,bool plaintext,bool renew){
    if(p.key.empty())return p.xml;auto doc=document(p.xml);auto* key=shared_key(doc.get());require(key,13);
    auto material=p.key;
    if(plaintext)material=profile_key(p,context);
    else if(!p.key_protected || renew)material=hex(protect_sandbox_data(context,utf16_bytes(utf8_to_utf16(profile_key(p,context))),u"WLAN profile key",!(p.flags&2U)));
    xmlNodeSetContent(child(key,"protected"),BAD_CAST (plaintext?"false":"true"));set_text(child(key,"keyMaterial"),material);return serialize(doc.get());
}
std::string rename_profile_xml(const Profile& p,std::u16string_view name,bool automatic){auto doc=document(p.xml);const auto root=xmlDocGetRootElement(doc.get());const auto utf8=utf16_to_utf8(name);set_text(child(root,"name"),utf8);xmlNodeSetContent(child(root,"connectionMode"),BAD_CAST (automatic?"auto":"manual"));return serialize(doc.get());}
Profiles::Profiles(const ReadOnlyFiles& files,const VirtualToken& caller,std::string sid,std::string interface):files_(files),caller_(caller),sid_(std::move(sid)),interface_(std::move(interface)){
    VirtualToken service;service.user={sddl_sid("SY"),7};service.primary_group=service.user.sid;service.owner=service.user.sid;service.integrity=0x4000;
    files_.set_security_context(service,service.user.sid,service.user.sid);
}
std::string Profiles::key(std::u16string_view name)const{return interface_+":"+utf16_to_utf8(name);}
bool Profiles::administrator()const{return caller_.user.sid==sddl_sid("SY") || security::token_sid_matches(caller_,sddl_sid("BA"),false);}
std::uint32_t Profiles::access(const Profile& p,std::uint32_t desired)const{
    const auto result=security::access_check(caller_,security::parse_relative_descriptor(p.descriptor),desired,{read_access,write_access,execute_access,write_access});check(result.error);return result.granted;
}
std::optional<Profile> Profiles::load(std::u16string_view name,bool machine){
    Bytes bytes;const auto code=private_key_store_read(context(),profile_type,key(name),machine,bytes);if(code==0x80090016U)return {};
    store_check(code);auto p=decode(bytes);require(p.name==name && bool(p.flags&2U)!=machine,13);return p;
}
Profile Profiles::get(std::u16string_view name,std::uint32_t desired){
    require(!name.empty() && name.size()<256);auto value=load(name,false);if(!value)value=load(name,true);require(value.has_value(),1168);(void)access(*value,desired);return *value;
}
std::vector<Profile> Profiles::list(){
    std::vector<Profile> result;
    for(const bool machine:{false,true}){std::vector<std::string> names;store_check(private_key_store_list(context(),profile_type,machine,names));
        for(const auto& name:names)if(name.starts_with(interface_+":")){auto p=load(utf8_to_utf16(name.substr(interface_.size()+1)),machine);if(!p)continue;
            try{(void)access(*p,read_access);}catch(const Error& e){if(e.code==5)continue;throw;}
            if(std::none_of(result.begin(),result.end(),[&](const auto& other){return p->name==other.name;}))result.push_back(std::move(*p));}}
    std::stable_sort(result.begin(),result.end(),[](const auto& a,const auto& b){if(bool(a.flags&1)!=bool(b.flags&1))return bool(a.flags&1);return a.order>b.order;});return result;
}
void Profiles::save(Profile p,bool overwrite,std::optional<std::string> security_text){
    require(p.flags<=2);if(p.flags==1)require(overwrite && administrator(),5);
    auto prior=load(p.name,false);if(!prior)prior=load(p.name,true);
    if(prior){require(overwrite && p.flags==prior->flags,183);require(!(prior->flags&1U) || p.flags==1,5);(void)access(*prior,write_access);p.order=prior->order;p.descriptor=prior->descriptor;}
    else {p.order=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count());p.descriptor=sddl_descriptor("O:"+sid_+"D:P(A;;0x70023;;;"+((p.flags&2U)?sid_:std::string("WD"))+")(A;;0x70023;;;SY)(A;;0x70023;;;BA)");}
    if(!(p.flags&2U) && security_text)p.descriptor=sddl_descriptor(*security_text);
    p.xml=profile_xml(p,context(),false,true);const auto bytes=encode(p);
    store_check(private_key_store_write(context(),profile_type,key(p.name),!(p.flags&2U),bytes,!prior.has_value()));
    // WlanSetProfile 會把設定檔的自訂使用者資料重設為空。
    // 只清除這個設定檔所屬範圍的資料（同名的另一範圍設定檔保留自己的自訂資料）。
    if(const auto code=private_key_store_delete(context(),custom_type,key(p.name),!(p.flags&2U));code!=0x80090016U)store_check(code);
}
void Profiles::erase(std::u16string_view name){
    const auto p=get(name,write_access);require(!(p.flags&1U),5);store_check(private_key_store_delete(context(),profile_type,key(name),!(p.flags&2U)));
    const auto code=private_key_store_delete(context(),custom_type,key(name),!(p.flags&2U));if(code!=0x80090016U)store_check(code);
}
Bytes Profiles::custom_data(std::u16string_view name){
    const auto p=get(name,read_access);Bytes bytes;const auto code=private_key_store_read(context(),custom_type,key(name),!(p.flags&2U),bytes);
    if(code==0x80090016U)throw Error{2}; // ERROR_FILE_NOT_FOUND：尚未設定
    store_check(code);return bytes;
}
void Profiles::set_custom_data(std::u16string_view name,std::span<const std::uint8_t> data){
    const auto p=get(name,write_access);require(data.size()<=1024*1024,8);const bool machine=!(p.flags&2U);
    if(data.empty()){const auto code=private_key_store_delete(context(),custom_type,key(name),machine);if(code!=0x80090016U)store_check(code);return;}
    Bytes existing;const auto code=private_key_store_read(context(),custom_type,key(name),machine,existing);if(code && code!=0x80090016U)store_check(code);
    store_check(private_key_store_write(context(),custom_type,key(name),machine,data,code==0x80090016U));
}
void Profiles::rename(std::u16string_view from,std::u16string_view to){
    // 群組原則設定檔不可改名；新名稱已存在時回 ERROR_ALREADY_EXISTS。保留順序、權限與自訂使用者資料。
    require(!to.empty() && to.size()<256);auto p=get(from,write_access);require(!(p.flags&1U),5);
    if(from==to)return;
    require(!load(to,false) && !load(to,true),183);
    const bool machine=!(p.flags&2U);Bytes custom;const auto custom_code=private_key_store_read(context(),custom_type,key(from),machine,custom);
    if(custom_code && custom_code!=0x80090016U)store_check(custom_code);
    auto renamed=parse_profile(rename_profile_xml(p,to,p.automatic));require(renamed.name==to,1206);renamed.flags=p.flags;renamed.order=p.order;renamed.descriptor=p.descriptor;
    store_check(private_key_store_write(context(),profile_type,key(to),machine,encode(renamed),true));
    if(!custom_code)store_check(private_key_store_write(context(),custom_type,key(to),machine,custom,true));
    store_check(private_key_store_delete(context(),profile_type,key(from),machine));
    if(!custom_code)store_check(private_key_store_delete(context(),custom_type,key(from),machine));
}
void Profiles::set_options(std::u16string_view name,bool automatic,bool hidden){
    // 需要 WLAN_WRITE_ACCESS；群組原則設定檔不可修改（ERROR_ACCESS_DENIED）。改寫後重新剖析，確認仍是有效的設定檔。
    auto p=get(name,write_access);require(!(p.flags&1U),5);
    auto doc=document(p.xml);const auto root=xmlDocGetRootElement(doc.get());
    xmlNodeSetContent(child(root,"connectionMode"),BAD_CAST (automatic?"auto":"manual"));
    const auto ssid_config=child(root,"SSIDConfig");
    if(auto* broadcast=child(ssid_config,"nonBroadcast",false))xmlNodeSetContent(broadcast,BAD_CAST (hidden?"true":"false"));
    else if(hidden)require(xmlNewChild(ssid_config,root->ns,BAD_CAST "nonBroadcast",BAD_CAST "true")!=nullptr,8);
    auto updated=parse_profile(serialize(doc.get()));require(updated.name==p.name,1206);
    updated.flags=p.flags;updated.order=p.order;updated.descriptor=p.descriptor;
    store_check(private_key_store_write(context(),profile_type,key(p.name),!(p.flags&2U),encode(updated),false));
}
void Profiles::reorder(const std::vector<std::u16string>& names){
    // 新順序必須與目前清單一對一相符（不可重複、缺漏或多出）；群組原則設定檔位置不可變。改變全體使用者設定檔的相對順序或把它往後移，
    // 需要 wlan_secure_all_user_profiles_order（8）的 WLAN_WRITE_ACCESS。
    const auto current=list();require(!names.empty() && names.size()==current.size());
    std::vector<Profile> ordered;ordered.reserve(names.size());
    for(const auto& name:names){
        require(std::none_of(ordered.begin(),ordered.end(),[&](const auto& p){return p.name==name;}));
        const auto found=std::find_if(current.begin(),current.end(),[&](const auto& p){return p.name==name;});require(found!=current.end(),1168);ordered.push_back(*found);
    }
    for(std::size_t i=0;i<current.size();++i)if((current[i].flags&1U) || (ordered[i].flags&1U))require(current[i].name==ordered[i].name);
    std::vector<std::u16string> before,after;
    for(const auto& p:current)if(!p.flags)before.push_back(p.name);
    for(const auto& p:ordered)if(!p.flags)after.push_back(p.name);
    bool moved_down=before!=after;
    for(std::size_t i=0;i<ordered.size() && !moved_down;++i)if(!ordered[i].flags){
        const auto old=static_cast<std::size_t>(std::find_if(current.begin(),current.end(),[&](const auto& p){return p.name==ordered[i].name;})-current.begin());moved_down=i>old;}
    if(moved_down)require((security_access(8)&write_access)==write_access,5);
    const auto base=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    for(std::size_t i=0;i<ordered.size();++i){
        auto& p=ordered[i];if(p.flags&1U)continue;
        p.order=base-i; // 權限由 wlan_secure_all_user_profiles_order 決定，與個別設定檔的 DACL 無關
        store_check(private_key_store_write(context(),profile_type,key(p.name),!(p.flags&2U),encode(p),false));
    }
}
namespace {
// Native Wifi 預設權限的近似：所有人可讀，系統管理員與網路設定操作員可寫；介面屬性、IHV 控制與新增設定檔的物件所有人可執行。
std::string default_security(std::uint32_t object){
    const auto everyone=object==6 || object==7 || object==9 || object==10?"0x20021":"0x20001";
    return std::string("O:BAG:SYD:(A;;")+everyone+";;;WD)(A;;0x70023;;;BA)(A;;0x70023;;;NO)(A;;0x70023;;;SY)";
}
}
std::string Profiles::security(std::uint32_t object,bool& user_set){
    require(object<17);Bytes bytes;const auto code=private_key_store_read(context(),security_type,"security:"+std::to_string(object),true,bytes);
    if(code==0x80090016U){user_set=false;return default_security(object);}
    store_check(code);user_set=true;return std::string(bytes.begin(),bytes.end());
}
std::uint32_t Profiles::security_access(std::uint32_t object){
    bool user_set=false;const auto descriptor=sddl_descriptor(security(object,user_set));
    const auto result=security::access_check(caller_,security::parse_relative_descriptor(descriptor),0x2000000U,{read_access,write_access,execute_access,write_access});
    check(result.error);
    // 回報 WLAN_READ_ACCESS／WLAN_EXECUTE_ACCESS／WLAN_WRITE_ACCESS 之一（各自包含較低等級）。
    if((result.granted&write_access)==write_access)return write_access;
    if((result.granted&execute_access)==execute_access)return execute_access;
    if((result.granted&read_access)==read_access)return read_access;
    return 0;
}
void Profiles::set_security(std::uint32_t object,const std::string& sddl){
    require(object<17 && !sddl.empty() && sddl.size()<=65536);(void)sddl_descriptor(sddl); // 無法解析的 SDDL 由 SecurityDescriptorError 回報
    require((security_access(object)&write_access)==write_access,5);
    const std::string name="security:"+std::to_string(object);Bytes existing;const auto code=private_key_store_read(context(),security_type,name,true,existing);
    if(code && code!=0x80090016U)store_check(code);
    store_check(private_key_store_write(context(),security_type,name,true,std::span(reinterpret_cast<const std::uint8_t*>(sddl.data()),sddl.size()),code==0x80090016U));
}
}
