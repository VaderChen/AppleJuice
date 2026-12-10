#include "urlmon_uri_parse.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/registry_store.hpp"
#include "x64arm/unicode.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

namespace x64arm {
// IUri／IUriBuilder：客體物件只有 vtable 指標，元件在宿主（urlmon_uri_parse.hpp）。
struct UriObject {std::uint32_t references{1};uri_model::Uri uri;};
struct UriBuilderObject {std::uint32_t references{1};uri_model::Uri uri;std::uint64_t base{};bool modified{};std::map<std::uint32_t,std::uint64_t> strings;};
struct UriState {std::map<std::uint64_t,UriObject> objects;std::map<std::uint64_t,UriBuilderObject> builders;std::uint64_t table{},builder_table{};};
// urlmon 的 IInternetSecurityManager：URL 對應 Internet Explorer 安全區域。
// 本機檔案為「本機電腦」，UNC、不含點的主機名稱與 localhost 為「近端內部網路」，其餘網址為「網際網路」；
// HKCU／HKLM 的 Internet Settings\ZoneMap\Domains 指定優先。
namespace {
constexpr std::uint32_t local_machine=0,intranet=1,internet=3,restricted=4;
constexpr std::uint32_t invalid=0x80070057U,pointer_error=0x80004003U,no_interface=0x80004002U,no_memory=0x8007000eU;
constexpr std::uint32_t default_action=0x800c0011U,insufficient=0x8007007aU;
constexpr std::array<std::uint8_t,16> iid_unknown{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr std::array<std::uint8_t,16> iid_class_factory{1,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
// {79EAC9EE-BAF9-11CE-8C82-00AA004BA90B}
constexpr std::array<std::uint8_t,16> iid_security_manager{0xee,0xc9,0xea,0x79,0xf9,0xba,0xce,0x11,0x8c,0x82,0x00,0xaa,0x00,0x4b,0xa9,0x0b};
// IInternetZoneManager {79EAC9EF-…}、Ex {A4C23339-8E06-431E-9BF4-7E711C085648}、Ex2 {EDC17559-DD5D-4846-8EEF-8BECBA5A4ABF}
constexpr std::array<std::uint8_t,16> iid_zone_manager{0xef,0xc9,0xea,0x79,0xf9,0xba,0xce,0x11,0x8c,0x82,0x00,0xaa,0x00,0x4b,0xa9,0x0b};
constexpr std::array<std::uint8_t,16> iid_zone_manager_ex{0x39,0x33,0xc2,0xa4,0x06,0x8e,0x1e,0x43,0x9b,0xf4,0x7e,0x71,0x1c,0x08,0x56,0x48};
constexpr std::array<std::uint8_t,16> iid_zone_manager_ex2{0x59,0x75,0xc1,0xed,0x5d,0xdd,0x46,0x48,0x8e,0xef,0x8b,0xec,0xba,0x5a,0x4a,0xbf};
// CLSID_InternetSecurityManager {7B8A2D94-0AC9-11D1-896C-00C04FB6BFC4}、CLSID_InternetZoneManager {7B8A2D95-…}
constexpr std::array<std::uint8_t,16> clsid_security_manager{0x94,0x2d,0x8a,0x7b,0xc9,0x0a,0xd1,0x11,0x89,0x6c,0x00,0xc0,0x4f,0xb6,0xbf,0xc4};
constexpr std::array<std::uint8_t,16> clsid_zone_manager{0x95,0x2d,0x8a,0x7b,0xc9,0x0a,0xd1,0x11,0x89,0x6c,0x00,0xc0,0x4f,0xb6,0xbf,0xc4};
bool url_object_supports(unsigned kind,const std::array<std::uint8_t,16>& iid){
    if(iid==iid_unknown)return true;
    return kind==0?iid==iid_security_manager:iid==iid_zone_manager || iid==iid_zone_manager_ex || iid==iid_zone_manager_ex2;
}
// 各區域的預設動作政策（URLPOLICY_ALLOW 0／QUERY 1／DISALLOW 3）；登錄 Zones\<n>\<動作十六進位> 有值時優先。
std::uint32_t default_url_policy(std::uint32_t zone,std::uint32_t action){
    if(action==0x2500)return zone==internet || zone==restricted?0U:3U; // URLACTION_LOWRIGHTS：保護模式只在網際網路與限制的網站開啟
    if(zone==restricted)return 3;
    if(zone==internet){
        if(action==0x1806 || action==0x1601 || action==0x2100)return 1; // 高風險執行、ActiveX 等：詢問
        if(action>=0x1200 && action<0x1300)return 3;                     // 未簽章 ActiveX：禁止
    }
    return 0;
}
// 區域 0～4 的預設屬性（與 Windows 預設的 Zones 登錄相同；登錄有值時優先）。
struct ZoneDefaults {std::u16string_view name,description,icon;std::uint32_t minimum,recommended,current,flags;};
constexpr std::array<ZoneDefaults,5> zone_defaults{{
    {u"Computer",u"Your computer",u"explorer.exe#0100",0,0,0,0x21},
    {u"Local intranet",u"This zone contains all websites that are on your organization's intranet.",u"shell32.dll#0018",0x10000,0x10500,0x10500,0xdb},
    {u"Trusted sites",u"This zone contains websites that you trust not to damage your computer or your files.",u"inetcpl.cpl#00004480",0x10000,0x11000,0x11000,0x47},
    {u"Internet",u"This zone is for Internet websites, except those listed in trusted and restricted zones.",u"inetcpl.cpl#001313",0x11000,0x11500,0x11500,0x1},
    {u"Restricted sites",u"This zone is for websites that might damage your computer or your files.",u"inetcpl.cpl#00004481",0x12000,0x12000,0x12000,0x3}}};
std::u16string lower(std::u16string_view text){std::u16string result(text);for(auto& c:result)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return result;}
struct ParsedUrl {std::u16string scheme,host;bool local{},unc{};};
ParsedUrl parse(std::u16string_view url){
    ParsedUrl result;
    if(url.size()>=2 && ((url[0]>=u'A' && url[0]<=u'Z') || (url[0]>=u'a' && url[0]<=u'z')) && url[1]==u':'){result.scheme=u"file";result.local=true;return result;}
    if(url.starts_with(u"\\\\")){result.scheme=u"file";result.unc=true;const auto end=url.find_first_of(u"\\/",2);result.host=lower(url.substr(2,end==url.npos?url.npos:end-2));return result;}
    const auto colon=url.find(u':');if(colon==url.npos || !colon){result.scheme={};return result;}
    result.scheme=lower(url.substr(0,colon));auto rest=url.substr(colon+1);
    if(rest.starts_with(u"//")){
        rest.remove_prefix(2);const auto end=rest.find_first_of(u"/\\?#");auto authority=rest.substr(0,end);
        if(const auto at=authority.rfind(u'@');at!=authority.npos)authority.remove_prefix(at+1);
        if(authority.starts_with(u"[")){const auto close=authority.find(u']');result.host=lower(authority.substr(0,close==authority.npos?authority.npos:close+1));}
        else {const auto port=authority.find(u':');result.host=lower(authority.substr(0,port));}
    }
    if(result.scheme==u"file"){if(result.host.empty() || result.host==u"localhost")result.local=true;else result.unc=true;}
    return result;
}
}
std::span<const WindowsServiceDescriptor> url_security_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"urlmon.dll","CoInternetCreateSecurityManager",3,0,0,0x4},{"urlmon.dll","CoInternetCreateZoneManager",3,0,0,0x4},{"urlmon.dll","MapBrowserEmulationModeToUserAgent",2},
        {"internal-url-zone","QueryInterface",3},{"internal-url-zone","AddRef",1},{"internal-url-zone","Release",1},
        {"internal-url-zone","GetZoneAttributes",3,0,0,0x2},{"internal-url-zone","SetZoneAttributes",3,0,0,0x2},{"internal-url-zone","GetZoneCustomPolicy",6,0,0,0x22},
        {"internal-url-zone","SetZoneCustomPolicy",6,0,0,0x32},{"internal-url-zone","GetZoneActionPolicy",6,0,0,0x36},{"internal-url-zone","SetZoneActionPolicy",6,0,0,0x36},
        {"internal-url-zone","PromptAction",6,0,0,0x22},{"internal-url-zone","LogAction",5,0,0,0x12},{"internal-url-zone","CreateZoneEnumerator",4,0,0,0x8},
        {"internal-url-zone","GetZoneAt",4,0,0,0x6},{"internal-url-zone","DestroyZoneEnumerator",2,0,0,0x2},{"internal-url-zone","CopyTemplatePoliciesToZone",4,0,0,0xe},
        {"internal-url-zone","GetZoneActionPolicyEx",7,0,0,0x76},{"internal-url-zone","SetZoneActionPolicyEx",7,0,0,0x76},
        {"internal-url-zone","GetZoneAttributesEx",4,0,0,0xa},{"internal-url-zone","GetZoneSecurityState",5,0,0,0x6},{"internal-url-zone","GetIESecurityState",5,0,0,0x12},{"internal-url-zone","FixUnsecureSettings",1},
        {"internal-url-factory","QueryInterface",3},{"internal-url-factory","AddRef",1},{"internal-url-factory","Release",1},
        {"internal-url-factory","CreateInstance",4},{"internal-url-factory","LockServer",2,0,0,0x2},
        {"urlmon.dll","CoInternetParseUrl",7},{"urlmon.dll","CoInternetCombineUrl",7},{"urlmon.dll","CoInternetCompareUrl",3},{"urlmon.dll","IsValidURL",3},
        {"urlmon.dll","FindMimeFromData",8},{"urlmon.dll","ObtainUserAgentString",3},{"urlmon.dll","UrlMkGetSessionOption",5},{"urlmon.dll","UrlMkSetSessionOption",4},
        {"internal-url-security","QueryInterface",3},{"internal-url-security","AddRef",1},{"internal-url-security","Release",1},
        {"internal-url-security","SetSecuritySite",2},{"internal-url-security","GetSecuritySite",2},{"internal-url-security","MapUrlToZone",4},
        {"internal-url-security","GetSecurityId",5},{"internal-url-security","ProcessUrlAction",9},{"internal-url-security","QueryCustomPolicy",8},
        {"internal-url-security","SetZoneMapping",4},{"internal-url-security","GetZoneMappings",4},
        // IUri（28 個方法，依 vtable 順序）與 IUriBuilder（26 個方法）；入口：CreateUri、CreateUriWithFragment、CreateIUriBuilder、CoInternetParseIUri、CoInternetCombineIUri、CoInternetCombineUrlEx。
        {"urlmon.dll","CreateUri",4},{"urlmon.dll","CreateUriWithFragment",5},{"urlmon.dll","CreateIUriBuilder",4},{"urlmon.dll","CoInternetParseIUri",7},
        {"urlmon.dll","CoInternetCombineIUri",5},{"urlmon.dll","CoInternetCombineUrlEx",5},
        {"internal-uri","QueryInterface",3},{"internal-uri","AddRef",1},{"internal-uri","Release",1},{"internal-uri","GetPropertyBSTR",4},{"internal-uri","GetPropertyLength",4},{"internal-uri","GetPropertyDWORD",4},
        {"internal-uri","HasProperty",3},{"internal-uri","GetAbsoluteUri",2},{"internal-uri","GetAuthority",2},{"internal-uri","GetDisplayUri",2},{"internal-uri","GetDomain",2},{"internal-uri","GetExtension",2},
        {"internal-uri","GetFragment",2},{"internal-uri","GetHost",2},{"internal-uri","GetPassword",2},{"internal-uri","GetPath",2},{"internal-uri","GetPathAndQuery",2},{"internal-uri","GetQuery",2},
        {"internal-uri","GetRawUri",2},{"internal-uri","GetSchemeName",2},{"internal-uri","GetUserInfo",2},{"internal-uri","GetUserName",2},{"internal-uri","GetHostType",2},{"internal-uri","GetPort",2},
        {"internal-uri","GetScheme",2},{"internal-uri","GetZone",2},{"internal-uri","GetProperties",2},{"internal-uri","IsEqual",3},
        {"internal-uri-builder","QueryInterface",3},{"internal-uri-builder","AddRef",1},{"internal-uri-builder","Release",1},{"internal-uri-builder","CreateUriSimple",4},{"internal-uri-builder","CreateUri",5},{"internal-uri-builder","CreateUriWithFlags",6},
        {"internal-uri-builder","GetIUri",2},{"internal-uri-builder","SetIUri",2},{"internal-uri-builder","GetFragment",3},{"internal-uri-builder","GetHost",3},{"internal-uri-builder","GetPassword",3},{"internal-uri-builder","GetPath",3},
        {"internal-uri-builder","GetPort",3},{"internal-uri-builder","GetQuery",3},{"internal-uri-builder","GetSchemeName",3},{"internal-uri-builder","GetUserName",3},{"internal-uri-builder","SetFragment",2},{"internal-uri-builder","SetHost",2},
        {"internal-uri-builder","SetPassword",2},{"internal-uri-builder","SetPath",2},{"internal-uri-builder","SetPort",3},{"internal-uri-builder","SetQuery",2},{"internal-uri-builder","SetSchemeName",2},{"internal-uri-builder","SetUserName",2},
        {"internal-uri-builder","RemoveProperties",2},{"internal-uri-builder","HasBeenModified",2}
    };return table;
}
std::uint32_t WindowsServices::url_zone(std::u16string_view url){
    const auto parsed=parse(url);
    if(parsed.local)return local_machine;
    if(parsed.scheme==u"about" || parsed.scheme==u"res" || parsed.scheme==u"mk" || parsed.scheme==u"its" || parsed.scheme==u"ms-its")return local_machine;
    // ZoneMap\Domains：自最長網域往上找，值名稱為 scheme 或 "*"。
    if(!parsed.host.empty() && !parsed.host.starts_with(u"[")){
        if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
        RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
        if(!transaction.error){
            initialize_registry_views(runtime_.registry);
            // 網域鍵為最後兩段（example.com），其下的子鍵為其餘前綴（www），另可用 "*" 子鍵涵蓋所有子網域。
            std::u16string domain=parsed.host,sub;
            if(const auto last=parsed.host.rfind(u'.');last!=parsed.host.npos && last>0)
                if(const auto second=parsed.host.rfind(u'.',last-1);second!=parsed.host.npos){domain=parsed.host.substr(second+1);sub=parsed.host.substr(0,second);}
            for(const auto hive:{1U,2U}){
                const auto root=std::u16string(1,static_cast<char16_t>(hive))+u"\\software\\microsoft\\windows\\currentversion\\internet settings\\zonemap\\domains\\"+domain;
                std::vector<std::u16string> paths;if(!sub.empty())paths.push_back(root+u"\\"+sub);paths.push_back(root+u"\\*");paths.push_back(root);
                for(const auto& path:paths){
                    const auto key=runtime_.registry.keys.find(registry_view_path(path,registry_view(0,x86_)));if(key==runtime_.registry.keys.end())continue;
                    for(const auto& name:{parsed.scheme,std::u16string{u"*"}}){
                        const auto value=key->second.find(name);
                        if(value!=key->second.end() && value->second.type==4 && value->second.bytes.size()==4){
                            const auto zone=std::uint32_t{value->second.bytes[0]}|(std::uint32_t{value->second.bytes[1]}<<8)|(std::uint32_t{value->second.bytes[2]}<<16)|(std::uint32_t{value->second.bytes[3]}<<24);
                            if(zone<=restricted)return zone;
                        }
                    }
                }
            }
        }
    }
    if(parsed.unc)return intranet;
    if(parsed.host==u"localhost" || parsed.host==u"127.0.0.1" || parsed.host==u"[::1]")return intranet;
    if(!parsed.host.empty() && parsed.host.find(u'.')==parsed.host.npos && !parsed.host.starts_with(u"["))return intranet; // PlainHostName 規則。
    return internet;
}
std::uint64_t WindowsServices::create_url_security_object(GuestMemory& memory,unsigned kind){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    static constexpr std::array<std::string_view,3> families{"internal-url-security","internal-url-zone","internal-url-factory"};
    const auto family=kind<2?kind:2U;auto& table=family==0?url_security_table_:family==1?url_zone_table_:url_factory_table_;
    if(!table){
        std::vector<std::uint64_t> entries;for(const auto& row:url_security_service_descriptors())if(row.family==families[family])entries.push_back(resolve(row.family,row.symbol).value);
        const auto created=runtime_allocate(memory,{},entries.size()*unit);for(std::size_t i=0;i<entries.size();++i)memory.store(GuestAddress{created+i*unit},bits,entries[i]);table=created;
    }
    if(url_security_managers_.size()+url_zone_managers_.size()+url_security_factories_.size()>=4096)throw std::bad_alloc{};
    const auto object=allocate_heap(memory,unit);if(!object)throw std::bad_alloc{};memory.store(GuestAddress{object},bits,table);
    if(kind==0)url_security_managers_.emplace(object,UrlSecurityManager{1,0});
    else if(kind==1)url_zone_managers_.emplace(object,1U);
    else url_security_factories_.emplace(object,std::pair<std::uint8_t,std::uint32_t>{static_cast<std::uint8_t>(kind-2),1U});
    return object;
}
// CoCreateInstance／CoGetClassObject 的 CLSID_InternetSecurityManager 與 CLSID_InternetZoneManager（in-process，同步完成）。
bool WindowsServices::begin_url_security_com(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);if(!arg(0))return false;
    std::array<std::uint8_t,16> clsid{};memory.read(GuestAddress{arg(0)},clsid);
    unsigned kind=0;if(clsid==clsid_security_manager)kind=0;else if(clsid==clsid_zone_manager)kind=1;else return false;
    const bool create=service.symbol=="CoCreateInstance";const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto output=arg(4);const auto done=[&](std::uint32_t hr){arg.return_to(state,hr);return true;};
    if(!output)return done(pointer_error);memory.store(GuestAddress{output},bits,0);if(!arg(3))return done(invalid);
    if(!(static_cast<std::uint32_t>(arg(create?2:1))&1U))return done(0x80040154U); // REGDB_E_CLASSNOTREG：只有 in-process 伺服器
    std::array<std::uint8_t,16> iid{};memory.read(GuestAddress{arg(3)},iid);
    try{
        if(!create){if(iid!=iid_unknown && iid!=iid_class_factory)return done(no_interface);memory.store(GuestAddress{output},bits,create_url_security_object(memory,2+kind));return done(0);}
        if(arg(1))return done(0x80040110U); // CLASS_E_NOAGGREGATION
        if(!url_object_supports(kind,iid))return done(no_interface);
        memory.store(GuestAddress{output},bits,create_url_security_object(memory,kind));return done(0);
    }catch(const std::bad_alloc&){return done(no_memory);}
}
std::optional<std::uint32_t> WindowsServices::invoke_url_security(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
#include "windows_urlmon_tools.inc"
#include "windows_urlmon_uri.inc"
        // ---- 區域設定的登錄存取（Zones\<n>；URLZONEREG_DEFAULT 0 先 HKCU 後 HKLM、HKLM 1、HKCU 2）----
        GuestScratch registry_scratch(*this,memory,state);
        const auto root_key=[&](bool machine){return machine?(x86_?0x80000002ULL:0xffffffff80000002ULL):(x86_?0x80000001ULL:0xffffffff80000001ULL);};
        const std::u16string zones_path=u"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings\\Zones";
        const auto zone_key=[&](std::uint32_t zone){return zones_path+u"\\"+utf8_to_utf16(std::to_string(zone));};
        const auto guest_text=[&](std::u16string_view value){const auto at=registry_scratch.text(value);if(!at)throw std::bad_alloc{};return at;};
        const auto guest_block=[&](std::size_t size){const auto at=registry_scratch.allocate(std::max<std::size_t>(size,1));if(!at)throw std::bad_alloc{};return at;};
        const auto reg_read=[&](bool machine,const std::u16string& path,std::u16string_view value,std::uint32_t flags)->std::optional<std::vector<std::uint8_t>>{
            const auto key=guest_text(path),field=guest_text(value),size=guest_block(4);memory.store(GuestAddress{size},32,0);
            if(static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegGetValueW",{root_key(machine),key,field,flags,0,0,size})))return std::nullopt;
            const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{size},32));if(length>65536)return std::nullopt;
            const auto data=guest_block(length);
            if(static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegGetValueW",{root_key(machine),key,field,flags,0,data,size})))return std::nullopt;
            std::vector<std::uint8_t> out(std::min<std::uint64_t>(memory.load(GuestAddress{size},32),length));memory.read(GuestAddress{data},std::span<std::uint8_t>(out));return out;
        };
        const auto lookup=[&](std::uint32_t where,const std::u16string& path,std::u16string_view value,std::uint32_t flags)->std::optional<std::vector<std::uint8_t>>{
            if(where!=1)if(auto found=reg_read(false,path,value,flags))return found;
            if(where!=2)if(auto found=reg_read(true,path,value,flags))return found;
            return std::nullopt;
        };
        const auto reg_write=[&](bool machine,const std::u16string& path,std::u16string_view value,std::uint32_t type,std::span<const std::uint8_t> data)->std::uint32_t{
            const auto block=guest_block(data.size());if(!data.empty())memory.write(GuestAddress{block},data);
            return static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegSetKeyValueW",{root_key(machine),guest_text(path),guest_text(value),type,block,data.size()}));
        };
        const auto key_exists=[&](const std::u16string& path){
            for(const bool machine:{false,true}){const auto handle=guest_block(unit);
                if(!static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegOpenKeyExW",{root_key(machine),guest_text(path),0,0x20019,handle}))){
                    (void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{memory.load(GuestAddress{handle},bits)});return true;}}
            return false;
        };
        const auto as_text=[](const std::vector<std::uint8_t>& data){std::u16string out;for(std::size_t i=0;i+1<data.size();i+=2){const auto c=static_cast<char16_t>(data[i]|(data[i+1]<<8));if(!c)break;out.push_back(c);}return out;};
        const auto as_dword=[](const std::vector<std::uint8_t>& data){return data.size()<4?0U:std::uint32_t{data[0]}|(std::uint32_t{data[1]}<<8)|(std::uint32_t{data[2]}<<16)|(std::uint32_t{data[3]}<<24);};
        const auto dword_bytes=[](std::uint32_t value){return std::vector<std::uint8_t>{static_cast<std::uint8_t>(value),static_cast<std::uint8_t>(value>>8),static_cast<std::uint8_t>(value>>16),static_cast<std::uint8_t>(value>>24)};};
        const auto action_name=[](std::uint32_t action){char buffer[16];std::snprintf(buffer,sizeof buffer,"%X",action);return utf8_to_utf16(buffer);};
        const auto zone_dword=[&](std::uint32_t zone,std::u16string_view value,std::uint32_t fallback){const auto found=lookup(0,zone_key(zone),value,0x10);return found?as_dword(*found):fallback;};
        const auto zone_policy=[&](std::uint32_t zone,std::uint32_t action){const auto found=lookup(0,zone_key(zone),action_name(action),0x10);return found?as_dword(*found):default_url_policy(zone,action);};
        if(name=="CoInternetCreateSecurityManager" || name=="CoInternetCreateZoneManager"){
            // (IServiceProvider*, 介面**, dwReserved)
            if(!arg(1))return finish(pointer_error);memory.check(GuestAddress{arg(1)},unit,Access::Write);memory.store(GuestAddress{arg(1)},bits,0);
            if(arg(2))return finish(invalid);
            memory.store(GuestAddress{arg(1)},bits,create_url_security_object(memory,name=="CoInternetCreateZoneManager"?1U:0U));return finish(0);
        }
        if(service.family=="internal-url-factory"){
            const auto entry=url_security_factories_.find(arg(0));if(entry==url_security_factories_.end())return finish(0x8000ffffU);
            if(name=="QueryInterface"){
                if(!arg(2))return finish(pointer_error);memory.store(GuestAddress{arg(2)},bits,0);if(!arg(1))return finish(invalid);
                std::array<std::uint8_t,16> iid{};memory.read(GuestAddress{arg(1)},iid);if(iid!=iid_unknown && iid!=iid_class_factory)return finish(no_interface);
                ++entry->second.second;memory.store(GuestAddress{arg(2)},bits,arg(0));return finish(0);
            }
            if(name=="AddRef")return finish(++entry->second.second);
            if(name=="Release"){const auto left=--entry->second.second;if(!left){url_security_factories_.erase(entry);(void)free_heap(memory,arg(0),state);}return finish(left);}
            if(name=="LockServer")return finish(0);
            // CreateInstance(pUnkOuter, riid, ppv)
            if(!arg(3))return finish(pointer_error);memory.store(GuestAddress{arg(3)},bits,0);if(arg(1))return finish(0x80040110U);if(!arg(2))return finish(invalid);
            std::array<std::uint8_t,16> iid{};memory.read(GuestAddress{arg(2)},iid);const unsigned kind=entry->second.first;
            if(!url_object_supports(kind,iid))return finish(no_interface);
            memory.store(GuestAddress{arg(3)},bits,create_url_security_object(memory,kind));return finish(0);
        }
        if(service.family=="internal-url-zone"){
            const auto entry=url_zone_managers_.find(arg(0));if(entry==url_zone_managers_.end())return finish(0x8000ffffU);
            if(name=="QueryInterface"){
                if(!arg(2))return finish(pointer_error);memory.store(GuestAddress{arg(2)},bits,0);if(!arg(1))return finish(invalid);
                std::array<std::uint8_t,16> iid{};memory.read(GuestAddress{arg(1)},iid);if(!url_object_supports(1,iid))return finish(no_interface);
                ++entry->second;memory.store(GuestAddress{arg(2)},bits,arg(0));return finish(0);
            }
            if(name=="AddRef")return finish(++entry->second);
            if(name=="Release"){const auto left=--entry->second;if(!left){url_zone_managers_.erase(entry);(void)free_heap(memory,arg(0),state);}return finish(left);}
            constexpr std::uint32_t not_found=0x80070002U,not_implemented=0x80004001U;
            const auto hresult=[](std::uint32_t error){return error?0x80070000U|(error&0xffffU):0U;};
            // ZONEATTRIBUTES：cbSize、szDisplayName[260]、szDescription[200]、szIconPath[260]、MinLevel、Recommended、CurrentLevel、Flags（1460 位元組）。
            constexpr std::uint64_t display_at=4,description_at=524,icon_at=924,levels_at=1444,attributes_size=1460;
            if(name=="GetZoneAttributes" || name=="GetZoneAttributesEx"){
                const auto zone=static_cast<std::uint32_t>(arg(1));const auto out=arg(2);if(!out)return finish(invalid);
                memory.check(GuestAddress{out},attributes_size,Access::Write);
                const auto path=zone_key(zone);const ZoneDefaults* fallback=zone<zone_defaults.size()?&zone_defaults[zone]:nullptr;
                if(!fallback && !key_exists(path))return finish(not_found);
                const auto put=[&](std::uint64_t at,std::size_t limit,std::u16string_view value,std::u16string_view preset){
                    const auto found=lookup(0,path,value,2);auto text=found?as_text(*found):std::u16string(preset);if(text.size()>=limit)text.resize(limit-1);
                    memory.fill(GuestAddress{out+at},0,limit*2);memory.write(GuestAddress{out+at},utf16_bytes(text));};
                put(display_at,260,u"DisplayName",fallback?fallback->name:u"");put(description_at,200,u"Description",fallback?fallback->description:u"");
                put(icon_at,260,u"Icon",fallback?fallback->icon:u"");
                const std::array<std::pair<std::u16string_view,std::uint32_t>,4> levels{{{u"MinLevel",fallback?fallback->minimum:0U},{u"RecommendedLevel",fallback?fallback->recommended:0U},
                    {u"CurrentLevel",fallback?fallback->current:0U},{u"Flags",fallback?fallback->flags:0U}}};
                for(std::size_t i=0;i<levels.size();++i)memory.store(GuestAddress{out+levels_at+i*4},32,zone_dword(zone,levels[i].first,levels[i].second));
                return finish(0);
            }
            if(name=="SetZoneAttributes"){
                const auto zone=static_cast<std::uint32_t>(arg(1));const auto in=arg(2);if(!in)return finish(invalid);
                const auto path=zone_key(zone);std::uint32_t error=0;
                struct Field {std::uint64_t at;std::size_t limit;std::u16string_view value;};
                for(const auto& [at,limit,value]:std::array<Field,3>{{{display_at,260,u"DisplayName"},{description_at,200,u"Description"},{icon_at,260,u"Icon"}}}){
                    auto text=read_utf16(memory,GuestAddress{in+at},limit-1);auto data=utf16_bytes(text);data.push_back(0);data.push_back(0);
                    if(!error)error=reg_write(false,path,value,1,data);}
                const std::array<std::u16string_view,4> names{u"MinLevel",u"RecommendedLevel",u"CurrentLevel",u"Flags"};
                for(std::size_t i=0;i<names.size() && !error;++i)error=reg_write(false,path,names[i],4,dword_bytes(static_cast<std::uint32_t>(memory.load(GuestAddress{in+levels_at+i*4},32))));
                return finish(hresult(error));
            }
            if(name=="GetZoneActionPolicy" || name=="GetZoneActionPolicyEx"){
                // (dwZone, dwAction, pPolicy, cbPolicy, urlZoneReg[, dwFlags])
                const auto zone=static_cast<std::uint32_t>(arg(1)),action=static_cast<std::uint32_t>(arg(2)),capacity=static_cast<std::uint32_t>(arg(4));
                if(!arg(3))return finish(invalid);
                std::vector<std::uint8_t> data;
                if(auto found=lookup(static_cast<std::uint32_t>(arg(5)),zone_key(zone),action_name(action),0xffff))data=std::move(*found);
                else if(zone<zone_defaults.size())data=dword_bytes(default_url_policy(zone,action));
                else return finish(not_found);
                if(capacity<data.size())return finish(invalid);
                memory.write(GuestAddress{arg(3)},data);return finish(0);
            }
            if(name=="SetZoneActionPolicy" || name=="SetZoneActionPolicyEx"){
                const auto zone=static_cast<std::uint32_t>(arg(1)),action=static_cast<std::uint32_t>(arg(2)),size=static_cast<std::uint32_t>(arg(4));
                if(!arg(3) || !size || size>4096)return finish(invalid);
                std::vector<std::uint8_t> data(size);memory.read(GuestAddress{arg(3)},std::span<std::uint8_t>(data));
                return finish(hresult(reg_write(static_cast<std::uint32_t>(arg(5))==1,zone_key(zone),action_name(action),size==4?4U:3U,data)));
            }
            const auto guid_name=[&](std::uint64_t at){
                std::array<std::uint8_t,16> g{};memory.read(GuestAddress{at},g);char buffer[40];
                std::snprintf(buffer,sizeof buffer,"{%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X}",g[3],g[2],g[1],g[0],g[5],g[4],g[7],g[6],g[8],g[9],g[10],g[11],g[12],g[13],g[14],g[15]);
                return utf8_to_utf16(buffer);};
            if(name=="GetZoneCustomPolicy"){
                // (dwZone, guidKey, ppPolicy, pcbPolicy, urlZoneReg)：值為 CoTaskMemAlloc 配置的複本。
                if(!arg(2) || !arg(3) || !arg(4))return finish(invalid);memory.store(GuestAddress{arg(3)},bits,0);memory.store(GuestAddress{arg(4)},32,0);
                const auto found=lookup(static_cast<std::uint32_t>(arg(5)),zone_key(static_cast<std::uint32_t>(arg(1))),guid_name(arg(2)),0xffff);if(!found)return finish(not_found);
                const auto copy=nested_service(state,memory,"ole32.dll","CoTaskMemAlloc",{std::max<std::size_t>(found->size(),1)});if(!copy)return finish(no_memory);
                if(!found->empty())memory.write(GuestAddress{copy},*found);memory.store(GuestAddress{arg(3)},bits,copy);memory.store(GuestAddress{arg(4)},32,found->size());return finish(0);
            }
            if(name=="SetZoneCustomPolicy"){
                const auto size=static_cast<std::uint32_t>(arg(4));if(!arg(2) || !arg(3) || size>65536)return finish(invalid);
                std::vector<std::uint8_t> data(size);if(size)memory.read(GuestAddress{arg(3)},std::span<std::uint8_t>(data));
                return finish(hresult(reg_write(static_cast<std::uint32_t>(arg(5))==1,zone_key(static_cast<std::uint32_t>(arg(1))),guid_name(arg(2)),3,data)));
            }
            // 官方文件註明 PromptAction／LogAction 未實作（E_NOTIMPL）。
            if(name=="PromptAction" || name=="LogAction")return finish(not_implemented);
            if(name=="CreateZoneEnumerator"){
                // (pdwEnum, pdwCount, dwFlags)：區域 0～4 加上 HKCU／HKLM Zones 下其他數字子機碼。
                if(!arg(1) || !arg(2) || static_cast<std::uint32_t>(arg(3)))return finish(invalid);
                if(url_zone_enumerators_.size()>=1024)return finish(no_memory);
                std::vector<std::uint32_t> zones{0,1,2,3,4};
                for(const bool machine:{false,true}){
                    const auto handle=guest_block(unit);
                    if(static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegOpenKeyExW",{root_key(machine),guest_text(zones_path),0,0x20019,handle})))continue;
                    const auto key=memory.load(GuestAddress{handle},bits);const auto buffer=guest_block(512),length=guest_block(4);
                    for(std::uint32_t index=0;index<1024;++index){
                        memory.store(GuestAddress{length},32,256);
                        if(static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegEnumKeyExW",{key,index,buffer,length,0,0,0,0})))break;
                        const auto text=read_utf16(memory,GuestAddress{buffer},256);if(text.empty() || text.size()>9)continue;
                        std::uint32_t zone=0;bool digits=true;for(const auto c:text){if(c<u'0' || c>u'9'){digits=false;break;}zone=zone*10+static_cast<std::uint32_t>(c-u'0');}
                        if(digits && std::find(zones.begin(),zones.end(),zone)==zones.end())zones.push_back(zone);
                    }
                    (void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{key});
                }
                std::sort(zones.begin(),zones.end());
                auto cookie=url_zone_enumerator_next_;while(!cookie || url_zone_enumerators_.contains(cookie))++cookie;url_zone_enumerator_next_=cookie+1;
                memory.store(GuestAddress{arg(1)},32,cookie);memory.store(GuestAddress{arg(2)},32,zones.size());url_zone_enumerators_.emplace(cookie,std::move(zones));return finish(0);
            }
            if(name=="GetZoneAt"){
                const auto found=url_zone_enumerators_.find(static_cast<std::uint32_t>(arg(1)));const auto index=static_cast<std::uint32_t>(arg(2));
                if(!arg(3) || found==url_zone_enumerators_.end() || index>=found->second.size())return finish(invalid);
                memory.store(GuestAddress{arg(3)},32,found->second[index]);return finish(0);
            }
            if(name=="DestroyZoneEnumerator")return finish(url_zone_enumerators_.erase(static_cast<std::uint32_t>(arg(1)))?0U:invalid);
            if(name=="CopyTemplatePoliciesToZone"){
                // (dwTemplate, dwZone, dwReserved)：複製 HKLM\…\TemplatePolicies\<範本> 的 DWORD 政策到 HKCU 的區域，並設定 CurrentLevel。
                // 限制：沙箱沒有內建範本表；範本機碼不存在時只更新 CurrentLevel，未登錄的動作沿用區域預設政策。
                const auto level=static_cast<std::uint32_t>(arg(1)),zone=static_cast<std::uint32_t>(arg(2));
                std::u16string_view template_name;
                switch(level){case 0x10000:template_name=u"Low";break;case 0x10500:template_name=u"MedLow";break;case 0x11000:template_name=u"Medium";break;
                    case 0x11500:template_name=u"MedHigh";break;case 0x12000:template_name=u"High";break;default:return finish(invalid);}
                if(static_cast<std::uint32_t>(arg(3)))return finish(invalid);
                const auto handle=guest_block(unit);std::uint32_t error=0;
                const auto source=u"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings\\TemplatePolicies\\"+std::u16string(template_name);
                if(!static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegOpenKeyExW",{root_key(true),guest_text(source),0,0x20019,handle}))){
                    const auto key=memory.load(GuestAddress{handle},bits);const auto value_name=guest_block(512),value_length=guest_block(4),type=guest_block(4),data=guest_block(4),data_length=guest_block(4);
                    for(std::uint32_t index=0;index<4096 && !error;++index){
                        memory.store(GuestAddress{value_length},32,256);memory.store(GuestAddress{data_length},32,4);
                        const auto status=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegEnumValueW",{key,index,value_name,value_length,0,type,data,data_length}));
                        if(status==259)break;if(status==234)continue; // ERROR_NO_MORE_ITEMS／ERROR_MORE_DATA（非 DWORD 值略過）
                        if(status){error=status;break;}
                        if(memory.load(GuestAddress{type},32)!=4)continue;
                        error=reg_write(false,zone_key(zone),read_utf16(memory,GuestAddress{value_name},256),4,dword_bytes(static_cast<std::uint32_t>(memory.load(GuestAddress{data},32))));
                    }
                    (void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{key});
                }
                if(!error)error=reg_write(false,zone_key(zone),u"CurrentLevel",4,dword_bytes(level));
                return finish(hresult(error));
            }
            // 安全性狀態：目前等級不是自訂且不低於建議等級為 SECURITY_IE_STATE_GREEN（0），否則 RED（1）；「電腦」區域不列入。
            const auto zone_state=[&](std::uint32_t zone)->std::uint32_t{
                if(!zone)return 0;const auto* preset=zone<zone_defaults.size()?&zone_defaults[zone]:nullptr;
                const auto current=zone_dword(zone,u"CurrentLevel",preset?preset->current:0U),recommended=zone_dword(zone,u"RecommendedLevel",preset?preset->recommended:0U);
                return current && current>=recommended?0U:1U;};
            if(name=="GetZoneSecurityState"){
                // (dwZoneIndex, fRespectPolicy, pdwState, pfPolicyEncountered)
                if(!arg(3))return finish(invalid);memory.store(GuestAddress{arg(3)},32,zone_state(static_cast<std::uint32_t>(arg(1))));
                if(arg(4))memory.store(GuestAddress{arg(4)},32,0);return finish(0);
            }
            if(name=="GetIESecurityState"){
                // (fRespectPolicy, pdwState, pfPolicyEncountered, fNoCache)：網際網路相關區域 1～4 任一為 RED 即 RED。
                if(!arg(2))return finish(invalid);std::uint32_t result=0;for(std::uint32_t zone=1;zone<=4;++zone)result|=zone_state(zone);
                memory.store(GuestAddress{arg(2)},32,result);if(arg(3))memory.store(GuestAddress{arg(3)},32,0);return finish(0);
            }
            if(name=="FixUnsecureSettings"){
                std::uint32_t error=0;
                for(std::uint32_t zone=1;zone<=4 && !error;++zone)if(zone_state(zone))error=reg_write(false,zone_key(zone),u"CurrentLevel",4,dword_bytes(zone_dword(zone,u"RecommendedLevel",zone_defaults[zone].recommended)));
                return finish(hresult(error));
            }
            throw HostCallFault("未知的 IInternetZoneManager 方法");
        }
        const auto found=url_security_managers_.find(arg(0));if(found==url_security_managers_.end())return finish(invalid);auto& manager=found->second;
        if(name=="QueryInterface"){
            if(!arg(2))return finish(pointer_error);memory.store(GuestAddress{arg(2)},bits,0);if(!arg(1))return finish(pointer_error);
            std::array<std::uint8_t,16> iid{};memory.read(GuestAddress{arg(1)},iid);
            if(!url_object_supports(0,iid))return finish(no_interface);
            ++manager.references;memory.store(GuestAddress{arg(2)},bits,arg(0));return finish(0);
        }
        if(name=="AddRef")return finish(++manager.references);
        if(name=="Release"){
            const auto count=--manager.references;
            if(!count){const auto site=manager.site;url_security_managers_.erase(found);(void)free_heap(memory,arg(0),state);
                if(site){const auto table=memory.load(GuestAddress{site},bits);start_callbacks(state,memory,{{memory.load(GuestAddress{table+2*unit},bits),{site}}},Continuation::Return,0);return std::nullopt;}}
            return finish(count);
        }
        if(name=="SetSecuritySite"){
            // 保存 IInternetSecurityMgrSite 參照；舊的參照釋放。
            const auto previous=manager.site;manager.site=arg(1);std::vector<GuestCallback> callbacks;
            if(arg(1)){const auto table=memory.load(GuestAddress{arg(1)},bits);callbacks.push_back({memory.load(GuestAddress{table+unit},bits),{arg(1)}});}
            if(previous){const auto table=memory.load(GuestAddress{previous},bits);callbacks.push_back({memory.load(GuestAddress{table+2*unit},bits),{previous}});}
            if(callbacks.empty())return finish(0);start_callbacks(state,memory,std::move(callbacks),Continuation::Return,0);return std::nullopt;
        }
        if(name=="GetSecuritySite"){
            if(!arg(1))return finish(pointer_error);memory.store(GuestAddress{arg(1)},bits,manager.site);if(!manager.site)return finish(0);
            const auto table=memory.load(GuestAddress{manager.site},bits);start_callbacks(state,memory,{{memory.load(GuestAddress{table+unit},bits),{manager.site}}},Continuation::Return,0);return std::nullopt;
        }
        if(name=="QueryCustomPolicy")return finish(default_action);
        if(name=="SetZoneMapping" || name=="GetZoneMappings")return finish(0x80004001U); // 尚未提供 ZoneMap 寫入與 IEnumString 列舉。
        if(!arg(1))return finish(invalid);
        const auto url=read_utf16(memory,GuestAddress{arg(1)},2084);if(url.empty())return finish(invalid);
        const auto zone=url_zone(url);
        if(name=="MapUrlToZone"){if(!arg(2))return finish(invalid);memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,zone);return finish(0);}
        if(name=="GetSecurityId"){
            // 安全識別：scheme:host 位元組後接 4 bytes 區域。
            if(!arg(3))return finish(invalid);memory.check(GuestAddress{arg(3)},4,Access::Write);
            const auto parsed=parse(url);const auto text=utf16_to_utf8((parsed.scheme.empty()?u"file":parsed.scheme)+u":"+parsed.host);
            std::vector<std::uint8_t> bytes(text.begin(),text.end());for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(zone>>(i*8)));
            const auto capacity=memory.load(GuestAddress{arg(3)},32);memory.store(GuestAddress{arg(3)},32,bytes.size());
            if(capacity<bytes.size() || !arg(2))return finish(insufficient);
            memory.write(GuestAddress{arg(2)},bytes);return finish(0);
        }
        // ProcessUrlAction：區域政策（登錄或預設）；允許回 S_OK，需詢問或禁止回 S_FALSE。
        const auto action=static_cast<std::uint32_t>(arg(2));const auto capacity=static_cast<std::uint32_t>(arg(4));
        const auto policy=zone_policy(zone,action);
        if(arg(3)){if(capacity<4)return finish(invalid);memory.check(GuestAddress{arg(3)},4,Access::Write);memory.store(GuestAddress{arg(3)},32,policy);}
        return finish(policy==0?0U:1U);
    }catch(const MemoryFault&){return finish(pointer_error);}catch(const std::bad_alloc&){return finish(no_memory);}
}
}
