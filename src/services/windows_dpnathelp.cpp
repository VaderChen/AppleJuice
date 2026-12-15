// dpnhupnp.dll／dpnhpast.dll：DirectPlay NAT 輔助（IDirectPlayNATHelp；DirectPlayNATHelpCreate、DllGetClassObject、
// DllCanUnloadNow、DllRegisterServer／DllUnregisterServer 與 CLSID_DirectPlayNATHelpUPnP／PAST 的類別工廠）。
// - UPnP 版本以宿主 UPnP IGD 用戶端（upnp_gateway.cpp）在路由器上對映連接埠：GetCaps(DPNHGETCAPS_UPDATESERVERSTATUS)
//   搜尋或確認閘道並取得公開位址；RegisterPorts 在已知閘道時立即以 AddPortMapping 對映（非固定連接埠遇衝突時改試其他
//   外部連接埠；路由器只接受永久租約時改用 0 並由本端計時），DeregisterPorts／Close／最後一次 Release 刪除自己建立的對映。
//   對映記住建立時的閘道，刪除與續約一律送往那裡；程序內以（控制網址、協定、外部連接埠）計數持有者，歸零才刪除。
//   送給路由器的租約上限 7 天，GetCaps 時於路由器端租約剩不到一半時續約（同組連接埠再登錄與延長租約時立即續約），
//   客體租約到期即刪除對映。閘道在程序內共用（30 秒內不重複搜尋失敗的結果）；閘道暫時沒有回應時保留對映狀態。
// - PAST 版本：PAST 是 Windows ICS 專有的閘道協定，宿主環境沒有 PAST 伺服器，因此不會找到閘道；其餘語義（登錄、
//   租約、查詢、錯誤碼）與 UPnP 版本相同。
// - 本機防火牆：macOS 的應用程式防火牆不需要逐埠開放，不回報 DPNHCAPSFLAG_LOCALFIREWALLPRESENT。
// - UPnP 沒有主動通知：有閘道時回報 DPNHCAPSFLAG_NOTALLSUPPORTACTIVENOTIFY，程式應依建議間隔呼叫 GetCaps；
//   SetAlertEvent／SetAlertIOCompletionPort 保存物件但不會發出通知。
// - 比較模式（不允許外部 I/O）視同沒有閘道。
#include "x64arm/windows_services.hpp"
#include "x64arm/registry.hpp"
#include "x64arm/windows_runtime.hpp"
#include "builtin_com_registry.hpp"
#include "dpnathelp_classes.hpp"
#include "upnp_gateway.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace x64arm {
namespace {
using Guid=std::array<std::uint8_t,16>;
using Bytes=std::vector<std::uint8_t>;
using Clock=std::chrono::steady_clock;
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
void need(bool ok,std::uint32_t code){if(!ok)fail(code);}

constexpr std::uint32_t s_ok=0,s_false=1,e_invalidarg=0x80070057U,e_pointer=0x80004003U,e_nointerface=0x80004002U,e_outofmemory=0x8007000EU,
    class_e_noaggregation=0x80040110U,class_e_classnotavailable=0x80040111U;
// MAKE_DPNHSUCCESS／MAKE_DPNHFAILURE：設施 0x15、代碼 0xF000+n
constexpr std::uint32_t dpnhsuccess_addresseschanged=0x0015F010U;
constexpr std::uint32_t dpnherr_alreadyinitialized=0x8015F010U,dpnherr_buffertoosmall=0x8015F020U,dpnherr_invalidflags=0x8015F030U,
    dpnherr_invalidobject=0x8015F040U,dpnherr_nomapping=0x8015F050U,dpnherr_nomappingbutprivate=0x8015F060U,dpnherr_notinitialized=0x8015F070U,
    dpnherr_portalreadyregistered=0x8015F080U,dpnherr_portunavailable=0x8015F090U,dpnherr_servernotavailable=0x8015F0A0U,
    dpnherr_updateserverstatus=0x8015F0C0U;
constexpr std::uint32_t getcaps_updateserverstatus=1;
constexpr std::uint32_t register_tcp=1,register_fixedports=2,register_sharedports=4;
constexpr std::uint32_t addresstype_tcp=1,addresstype_fixedports=2,addresstype_sharedports=4,addresstype_gateway=0x10,addresstype_gatewayislocal=0x20;
constexpr std::uint32_t caps_gatewaypresent=2,caps_gatewayislocal=4,caps_publicaddressavailable=8,caps_notallsupportactivenotify=0x10;
constexpr std::uint32_t initialize_disablegateway=1,initialize_disablefirewall=2;
constexpr std::uint32_t query_tcp=1,query_cachefound=2,query_cachenotfound=4,query_checkforprivatebutunmapped=8;
constexpr std::uint32_t registered_localfirewallremaponly=1;
constexpr std::size_t max_ports=16;          // DPNH_MAX_SIMULTANEOUS_PORTS
constexpr std::uint32_t caps_size=20;       // sizeof(DPNHCAPS)
constexpr std::uint32_t sockaddr_size=16;   // sizeof(SOCKADDR_IN)
constexpr auto upnp_timeout=std::chrono::milliseconds(3000);

constexpr Guid make_guid(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){
    return {static_cast<std::uint8_t>(a),static_cast<std::uint8_t>(a>>8),static_cast<std::uint8_t>(a>>16),static_cast<std::uint8_t>(a>>24),
        static_cast<std::uint8_t>(b),static_cast<std::uint8_t>(b>>8),static_cast<std::uint8_t>(c),static_cast<std::uint8_t>(c>>8),
        d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7]};
}
constexpr Guid iid_unknown=make_guid(0,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Guid iid_class_factory=make_guid(1,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Guid iid_nat_help=make_guid(0x154940b6,0x2278,0x4a2f,{0x91,0x01,0x9b,0xa9,0xf4,0x31,0xf6,0x03});

using Endpoint=std::pair<upnp::Ipv4,std::uint16_t>;
struct Registration {
    std::vector<Endpoint> local;          // 呼叫端順序
    std::uint32_t flags{},lease{};        // lease：毫秒
    Clock::time_point expires{};
    std::uint32_t refs{1};
    bool mapped{};std::uint32_t error{};  // error：上次對映失敗的 DPNHERR
    std::optional<upnp::Gateway> gateway; // 對映所在閘道（建立時的完整資訊；刪除與續約一律送往這裡，與目前共用的閘道無關）
    std::vector<std::uint16_t> external;  // 與 local 對應的外部連接埠
    std::vector<bool> created;            // 本程序持有的對映（DpnathelpState::owned 計數；刪除時只刪這些）
    bool permanent{};                     // 路由器只接受永久租約
    std::uint32_t router_seconds{};       // 送給路由器的租約秒數（永久租約時 0）
    Clock::time_point router_expires{};   // 路由器端租約到期（依它續約，與客體租約分開）
};
struct QueryCache {std::optional<Endpoint> response;bool private_address{};Clock::time_point when{};};
struct NatObject {
    bool upnp{};std::uint32_t refs{1};
    bool initialized{},updated{};std::uint32_t init_flags{};
    std::map<std::uint64_t,Registration> registrations;std::uint64_t next_handle{1};
    std::uint64_t alert_event{},alert_port{},alert_key{};std::uint32_t alert_threads{};
    std::string fingerprint_gateway,fingerprint_registrations;bool fingerprint_known{}; // 閘道／公開位址與各登錄分開比對
    std::map<std::tuple<upnp::Ipv4,std::uint16_t,bool>,QueryCache> queries;
};
std::string protocol(const Registration& r){return (r.flags&register_tcp)?"TCP":"UDP";}
std::uint32_t remaining(const Registration& r,Clock::time_point now){
    if(now>=r.expires)return 0;
    const auto left=std::chrono::duration_cast<std::chrono::milliseconds>(r.expires-now).count();
    return static_cast<std::uint32_t>(std::min<long long>(left,UINT32_MAX-1));
}
bool private_ipv4(const upnp::Ipv4& a){
    return a[0]==10 || a[0]==127 || (a[0]==172 && (a[1]&0xf0)==16) || (a[0]==192 && a[1]==168) || (a[0]==169 && a[1]==254);
}
bool is_local_gateway(const upnp::Gateway& g){return g.address[0]==127 || (g.local!=upnp::Ipv4{} && g.address==g.local);}
}

struct DpnathelpState {
    std::map<std::uint64_t,NatObject> objects;                       // 物件區塊 → 狀態
    std::map<std::uint64_t,std::pair<bool,std::uint32_t>> factories; // 區塊 → {UPnP, 參考數}
    std::map<std::string,std::uint64_t,std::less<>> vtables;
    std::array<std::uint32_t,2> locks{}; // [0] PAST、[1] UPnP
    // 程序共用的閘道
    std::optional<upnp::Gateway> gateway;std::optional<upnp::Ipv4> external;
    Clock::time_point last_search{};bool searched{};
    // 本程序持有的路由器對映（控制網址、協定、外部連接埠）→ 使用中的登錄數；歸零才 DeletePortMapping
    std::map<std::tuple<std::string,std::string,std::uint16_t>,std::uint32_t> owned;
};

namespace {
// 確認或搜尋閘道並更新公開位址
void refresh_gateway(DpnathelpState& s){
    const auto query_external=[&]{
        const auto r=upnp::call(*s.gateway,"GetExternalIPAddress",{},upnp_timeout);
        if(r.error==upnp::transport_error)return false;
        s.external.reset();
        if(!r.error)if(const auto it=r.values.find("NewExternalIPAddress");it!=r.values.end())
            if(const auto ip=upnp::parse_ipv4(it->second);ip && *ip!=upnp::Ipv4{})s.external=*ip;
        return true;
    };
    if(s.gateway){
        if(query_external())return;
        s.gateway.reset();s.external.reset(); // 閘道沒有回應：重新搜尋
    }
    const auto now=Clock::now();
    if(s.searched && now-s.last_search<std::chrono::seconds(30))return;
    s.searched=true;s.last_search=now;
    s.gateway=upnp::discover(std::chrono::milliseconds(4000));
    if(s.gateway && !query_external()){s.gateway.reset();s.external.reset();}
}
upnp::Arguments mapping_key(std::uint16_t port,const std::string& proto){
    return {{"NewRemoteHost",""},{"NewExternalPort",std::to_string(port)},{"NewProtocol",proto}};
}
// 新增（或續約）一筆對映；回傳 UPnP 錯誤碼
std::uint32_t add_mapping(const upnp::Gateway& g,Registration& r,std::uint16_t external,const Endpoint& internal){
    const auto proto=protocol(r);
    const auto description="DPNHUPnP ("+upnp::format_ipv4(internal.first)+":"+std::to_string(internal.second)+") "+
        std::to_string(external)+" {"+proto+"}";
    const auto attempt=[&](std::uint32_t seconds){
        auto args=mapping_key(external,proto);
        args.emplace_back("NewInternalPort",std::to_string(internal.second));args.emplace_back("NewInternalClient",upnp::format_ipv4(internal.first));
        args.emplace_back("NewEnabled","1");args.emplace_back("NewPortMappingDescription",description);
        args.emplace_back("NewLeaseDuration",std::to_string(seconds));
        return upnp::call(g,"AddPortMapping",args,upnp_timeout).error;
    };
    if(!r.permanent){
        // 毫秒換成秒以 64 位元計算（INFINITE 不回繞），並夾在 IGDv2 的上限 604800 秒（7 天）內
        const auto seconds=static_cast<std::uint32_t>(std::clamp<std::uint64_t>((std::uint64_t{r.lease}+999)/1000,1,604800));
        const auto error=attempt(seconds);
        if(!error){r.router_seconds=seconds;return 0;}
        if(error!=725)return error; // OnlyPermanentLeasesSupported
        r.permanent=true;
    }
    const auto error=attempt(0);
    if(!error)r.router_seconds=0;
    return error;
}
using OwnedKey=std::tuple<std::string,std::string,std::uint16_t>;
// 放掉一筆本程序持有的對映；程序內沒有其他登錄使用時才在路由器上刪除
void release_mapping(DpnathelpState& s,const upnp::Gateway& g,const std::string& proto,std::uint16_t external){
    const auto it=s.owned.find(OwnedKey{g.control_url,proto,external});
    if(it!=s.owned.end()){
        if(--it->second)return;
        s.owned.erase(it);
    }
    (void)upnp::call(g,"DeletePortMapping",mapping_key(external,proto),upnp_timeout);
}
// 刪除登錄的對映：送往建立時的閘道（目前共用的閘道暫時不見也照樣嘗試）
void delete_mappings(DpnathelpState& s,Registration& r){
    if(r.mapped && r.gateway)
        for(std::size_t i=0;i<r.external.size() && i<r.created.size();++i)
            if(r.created[i])release_mapping(s,*r.gateway,protocol(r),r.external[i]);
    r.mapped=false;r.external.clear();r.created.clear();r.gateway.reset();
}
// 在閘道上對映一個登錄的全部連接埠；任何一個失敗即撤回本次新增的對映
void map_registration(DpnathelpState& s,const upnp::Gateway& g,Registration& r,Clock::time_point now){
    const auto proto=protocol(r);
    std::vector<std::uint16_t> external(r.local.size());std::vector<bool> created(r.local.size());
    const auto rollback=[&](std::size_t count){
        for(std::size_t j=0;j<count;++j)if(created[j])release_mapping(s,g,proto,external[j]);
    };
    for(std::size_t i=0;i<r.local.size();++i){
        Endpoint internal=r.local[i];if(internal.first==upnp::Ipv4{})internal.first=g.local; // INADDR_ANY：朝向閘道的介面
        std::vector<std::uint16_t> candidates{internal.second};
        if(!(r.flags&register_fixedports))
            for(std::uint32_t k=1;k<8;++k)candidates.push_back(static_cast<std::uint16_t>(1025U+(internal.second*7919U+k*104729U)%64510U));
        bool done=false;std::uint32_t failure=dpnherr_portunavailable;
        for(const auto candidate:candidates){
            const auto existing=upnp::call(g,"GetSpecificPortMappingEntry",mapping_key(candidate,proto),upnp_timeout);
            if(existing.error==upnp::transport_error){failure=dpnherr_servernotavailable;break;}
            if(!existing.error){
                const auto client=existing.values.find("NewInternalClient"),port=existing.values.find("NewInternalPort");
                const bool ours=client!=existing.values.end() && port!=existing.values.end() &&
                    upnp::parse_ipv4(client->second)==std::optional<upnp::Ipv4>(internal.first) && port->second==std::to_string(internal.second);
                if(ours){
                    // 已存在且指向本機同一連接埠：本程序建立的（例如閘道短暫失聯後重新對映）照常持有，其他程式的只共用
                    const auto owned=s.owned.find(OwnedKey{g.control_url,proto,candidate});
                    if(owned!=s.owned.end())++owned->second;
                    external[i]=candidate;created[i]=owned!=s.owned.end();done=true;break;
                }
                continue; // 其他用戶端占用
            }
            const auto error=add_mapping(g,r,candidate,internal);
            if(!error){++s.owned[OwnedKey{g.control_url,proto,candidate}];external[i]=candidate;created[i]=true;done=true;break;}
            if(error==upnp::transport_error){failure=dpnherr_servernotavailable;break;}
            // 718 ConflictInMappingEntry 等：換下一個候選連接埠
        }
        if(!done){rollback(i);r.mapped=false;r.error=failure;r.external.clear();r.created.clear();return;}
    }
    r.mapped=true;r.error=0;r.gateway=g;r.external=std::move(external);r.created=std::move(created);
    r.router_expires=now+std::chrono::seconds(r.router_seconds);
}
// 在建立時的閘道上以目前的租約續約；回傳第一個錯誤（0 成功）
std::uint32_t renew_mappings(Registration& r,Clock::time_point now){
    if(!r.mapped || !r.gateway)return 0;
    const auto& g=*r.gateway;
    for(std::size_t i=0;i<r.external.size() && i<r.created.size();++i)if(r.created[i]){
        Endpoint internal=r.local[i];if(internal.first==upnp::Ipv4{})internal.first=g.local;
        if(const auto error=add_mapping(g,r,r.external[i],internal))return error;
    }
    r.router_expires=now+std::chrono::seconds(r.router_seconds);
    return 0;
}
Bytes sockaddr_in_bytes(const upnp::Ipv4& ip,std::uint16_t port){
    Bytes b(sockaddr_size,0);b[0]=2; // AF_INET
    b[2]=static_cast<std::uint8_t>(port>>8);b[3]=static_cast<std::uint8_t>(port);
    std::copy(ip.begin(),ip.end(),b.begin()+4);return b;
}
}

std::span<const WindowsServiceDescriptor> dpnathelp_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"dpnhupnp.dll","DirectPlayNATHelpCreate",2},{"dpnhupnp.dll","DllGetClassObject",3},{"dpnhupnp.dll","DllCanUnloadNow",0},
        {"dpnhupnp.dll","DllRegisterServer",0},{"dpnhupnp.dll","DllUnregisterServer",0},
        {"dpnhpast.dll","DirectPlayNATHelpCreate",2},{"dpnhpast.dll","DllGetClassObject",3},{"dpnhpast.dll","DllCanUnloadNow",0},
        {"dpnhpast.dll","DllRegisterServer",0},{"dpnhpast.dll","DllUnregisterServer",0},
        {"internal-dpnathelp","QueryInterface",3},{"internal-dpnathelp","AddRef",1},{"internal-dpnathelp","Release",1},
        {"internal-dpnathelp","Initialize",2},{"internal-dpnathelp","Close",2},{"internal-dpnathelp","GetCaps",3},
        {"internal-dpnathelp","RegisterPorts",7},{"internal-dpnathelp","GetRegisteredAddresses",7},{"internal-dpnathelp","DeregisterPorts",3},
        {"internal-dpnathelp","QueryAddress",6},{"internal-dpnathelp","SetAlertEvent",3},{"internal-dpnathelp","SetAlertIOCompletionPort",5},
        {"internal-dpnathelp","ExtendRegisteredPortsLease",4},
        {"internal-dpnathelp-factory","QueryInterface",3},{"internal-dpnathelp-factory","AddRef",1},{"internal-dpnathelp-factory","Release",1},
        {"internal-dpnathelp-factory","CreateInstance",4},{"internal-dpnathelp-factory","LockServer",2},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_dpnathelp(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const std::string_view family=service.family,name=service.symbol;
    const auto done=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!dpnathelp_)dpnathelp_=std::make_shared<DpnathelpState>();
    auto& s=*dpnathelp_;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));};
    const auto store32=[&](std::uint64_t p,std::uint32_t v){memory.store(GuestAddress{p},32,v);};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},bits,v);};
    const auto read_guid=[&](std::uint64_t p){Guid g{};memory.read(GuestAddress{p},g);return g;};
    const auto vtable=[&](std::string_view f)->std::uint64_t{
        if(const auto found=s.vtables.find(f);found!=s.vtables.end())return found->second;
        std::vector<std::string_view> methods;for(const auto& row:dpnathelp_service_descriptors())if(row.family==f)methods.push_back(row.symbol);
        const auto table=runtime_allocate(memory,Bytes(methods.size()*unit,0));need(table!=0,e_outofmemory);
        for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{table+i*unit},bits,resolve(f,methods[i]).value);
        s.vtables.emplace(std::string(f),table);return table;
    };
    const auto create=[&](bool upnp_variant)->std::uint64_t{
        need(s.objects.size()<65536,e_outofmemory);
        const auto table=vtable("internal-dpnathelp");
        const auto block=allocate_heap(memory,unit);need(block!=0,e_outofmemory);
        put_pointer(block,table);
        NatObject o;o.upnp=upnp_variant;s.objects.emplace(block,std::move(o));
        return block;
    };
    // 物件看得到的閘道：PAST 版本、停用閘道支援或不允許外部 I/O 時沒有
    const auto gateway_for=[&](const NatObject& o)->const upnp::Gateway*{
        if(!o.upnp || !o.updated || (o.init_flags&initialize_disablegateway) || !runtime_.network.external_io || !s.gateway)return nullptr;
        return &*s.gateway;
    };
    const auto close_object=[&](NatObject& o){
        for(auto& [handle,r]:o.registrations){(void)handle;delete_mappings(s,r);}
        o.registrations.clear();o.initialized=false;o.updated=false;o.init_flags=0;
        o.fingerprint_gateway.clear();o.fingerprint_registrations.clear();o.fingerprint_known=false;
        o.alert_event=o.alert_port=o.alert_key=0;o.alert_threads=0;o.queries.clear();
    };
    const auto is_class=[&](std::uint64_t p,bool upnp_variant){
        return read_guid(p)==(upnp_variant?dpnathelp::upnp_classes[0].id:dpnathelp::past_classes[0].id);
    };
    try{
        if(family=="dpnhupnp.dll" || family=="dpnhpast.dll"){
            const bool upnp_variant=family=="dpnhupnp.dll";
            if(name=="DllCanUnloadNow"){
                const bool busy=s.locks[upnp_variant?1:0] ||
                    std::any_of(s.objects.begin(),s.objects.end(),[&](const auto& e){return e.second.upnp==upnp_variant;}) ||
                    std::any_of(s.factories.begin(),s.factories.end(),[&](const auto& e){return e.second.first==upnp_variant;});
                return done(busy?s_false:s_ok);
            }
            if(name=="DllRegisterServer" || name=="DllUnregisterServer"){
                if(!runtime_.network.external_io && !registry_file_.empty())throw HostCallFault("比較模式不寫入持久 COM 登錄");
                const auto result=com_registry::update(runtime_.registry,registry_file_,registry_store_cache_,registry_view(0,x86_),
                    upnp_variant?std::span<const com_registry::ClassEntry>(dpnathelp::upnp_classes):std::span<const com_registry::ClassEntry>(dpnathelp::past_classes),
                    upnp_variant?u"dpnhupnp.dll":u"dpnhpast.dll",name=="DllUnregisterServer",runtime_.system_filetime());
                if((result.error&0x80000000U)==0)for(const auto& path:result.changed)poll_registry_notifications(true,path,5);
                return done(result.error);
            }
            if(name=="DllGetClassObject"){
                const auto out=arg(2);need(out!=0,e_pointer);put_pointer(out,0);
                need(arg(0)!=0 && arg(1)!=0,e_pointer);
                if(!is_class(arg(0),upnp_variant))return done(class_e_classnotavailable);
                const auto iid=read_guid(arg(1));
                if(iid!=iid_class_factory && iid!=iid_unknown)return done(e_nointerface);
                need(s.factories.size()<65536,e_outofmemory);
                const auto block=allocate_heap(memory,unit);need(block!=0,e_outofmemory);
                put_pointer(block,vtable("internal-dpnathelp-factory"));s.factories.emplace(block,std::pair{upnp_variant,1U});
                put_pointer(out,block);return done(s_ok);
            }
            // DirectPlayNATHelpCreate(pIID, ppvInterface)
            const auto out=arg(1);need(out!=0 && arg(0)!=0,e_pointer);put_pointer(out,0);
            const auto iid=read_guid(arg(0));
            if(iid!=iid_unknown && iid!=iid_nat_help)return done(e_nointerface);
            put_pointer(out,create(upnp_variant));return done(s_ok);
        }
        if(family=="internal-dpnathelp-factory"){
            const auto found=s.factories.find(arg(0));
            if(found==s.factories.end())return done(e_pointer);
            if(name=="AddRef")return done(++found->second.second);
            if(name=="Release"){
                const auto count=--found->second.second;
                if(!count){s.factories.erase(found);(void)free_heap(memory,arg(0),state);}
                return done(count);
            }
            if(name=="QueryInterface"){
                const auto out=arg(2);need(out!=0,e_pointer);put_pointer(out,0);need(arg(1)!=0,e_pointer);
                const auto iid=read_guid(arg(1));
                if(iid!=iid_class_factory && iid!=iid_unknown)return done(e_nointerface);
                ++found->second.second;put_pointer(out,arg(0));return done(s_ok);
            }
            if(name=="LockServer"){
                auto& count=s.locks[found->second.first?1:0];
                if(static_cast<std::uint32_t>(arg(1))){if(count<UINT32_MAX)++count;}else if(count)--count;
                return done(s_ok);
            }
            // CreateInstance(pUnkOuter, riid, ppv)
            const auto out=arg(3);need(out!=0,e_pointer);put_pointer(out,0);
            if(arg(1))return done(class_e_noaggregation);
            need(arg(2)!=0,e_pointer);
            const auto iid=read_guid(arg(2));
            if(iid!=iid_unknown && iid!=iid_nat_help)return done(e_nointerface);
            put_pointer(out,create(found->second.first));return done(s_ok);
        }

        // ── IDirectPlayNATHelp ──
        const auto block=arg(0);
        const auto found=s.objects.find(block);
        if(found==s.objects.end())return done(dpnherr_invalidobject);
        auto& o=found->second;
        if(name=="AddRef")return done(++o.refs);
        if(name=="Release"){
            const auto count=--o.refs;
            if(!count){close_object(o);s.objects.erase(found);(void)free_heap(memory,block,state);}
            return done(count);
        }
        if(name=="QueryInterface"){
            const auto out=arg(2);need(out!=0,e_pointer);put_pointer(out,0);need(arg(1)!=0,e_pointer);
            const auto iid=read_guid(arg(1));
            if(iid!=iid_unknown && iid!=iid_nat_help)return done(e_nointerface);
            ++o.refs;put_pointer(out,block);return done(s_ok);
        }
        const auto flags_of=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
        if(name=="Initialize"){
            const auto flags=flags_of(1);
            if((flags&~(initialize_disablegateway|initialize_disablefirewall)) ||
               flags==(initialize_disablegateway|initialize_disablefirewall))return done(dpnherr_invalidflags); // 兩者都停用就沒有可用的伺服器
            if(o.initialized)return done(dpnherr_alreadyinitialized);
            o.initialized=true;o.updated=false;o.init_flags=flags;o.fingerprint_known=false;
            return done(s_ok);
        }
        if(name=="Close"){
            if(flags_of(1))return done(dpnherr_invalidflags);
            if(!o.initialized)return done(dpnherr_notinitialized);
            close_object(o);return done(s_ok);
        }
        const auto handle_of=[&](std::uint64_t h)->Registration&{
            const auto it=o.registrations.find(h);if(it==o.registrations.end())fail(e_invalidarg);
            return it->second;
        };
        const auto now=Clock::now();
        // 指紋分兩部分：閘道與公開位址（程序共用，只在 GetCaps 比對後更新）、本物件各登錄的對映
        const auto gateway_print=[&]{
            const auto* g=gateway_for(o);
            return g?g->control_url+"|"+(s.external?upnp::format_ipv4(*s.external):std::string{}):std::string{};
        };
        const auto registration_print=[&]{
            std::string text;
            for(const auto& [handle,r]:o.registrations){
                text+=";"+std::to_string(handle)+(r.mapped?"m":"-");
                for(const auto port:r.external)text+=","+std::to_string(port);
            }
            return text;
        };
        // 程式自己登錄／撤銷造成的變化不算位址變更：只同步登錄部分（閘道或公開位址的變化留給下一次 GetCaps 回報）
        const auto sync_fingerprint=[&]{if(o.fingerprint_known)o.fingerprint_registrations=registration_print();};
        // 續約；暫時性傳輸錯誤保留對映（下次再試），其他錯誤（例如連接埠已被占用）放棄對映並在指紋中反映
        const auto renew=[&](Registration& r){
            if(!r.mapped || r.permanent)return;
            const auto error=renew_mappings(r,now);
            if(!error || error==upnp::transport_error)return;
            delete_mappings(s,r);r.error=dpnherr_portunavailable;
        };
        // 租約維護（GetCaps 時進行）：客體租約到期即刪除對映；路由器端租約剩不到一半時續約
        const auto maintain=[&]{
            for(auto& [handle,r]:o.registrations){
                (void)handle;
                if(now>=r.expires){if(r.mapped)delete_mappings(s,r);continue;}
                if(r.mapped && !r.permanent && r.router_expires-now<std::chrono::milliseconds(std::uint64_t{r.router_seconds}*500))renew(r);
            }
        };
        if(name=="GetCaps"){
            const auto caps=arg(1);const auto flags=flags_of(2);
            need(caps!=0,e_pointer);
            if(load32(caps)!=caps_size)return done(e_invalidarg);
            if(flags&~getcaps_updateserverstatus)return done(dpnherr_invalidflags);
            if(!o.initialized)return done(dpnherr_notinitialized);
            if(flags&getcaps_updateserverstatus){
                const bool search=o.upnp && !(o.init_flags&initialize_disablegateway) && runtime_.network.external_io;
                if(search)refresh_gateway(s);
                o.updated=true;
                const auto* g=gateway_for(o);
                for(auto& [handle,r]:o.registrations){
                    (void)handle;
                    // 閘道已更換：先盡力刪除舊閘道上的對映再遺忘；閘道暫時沒有回應時保留對映狀態
                    if(r.mapped && g && r.gateway && r.gateway->control_url!=g->control_url)delete_mappings(s,r);
                    if(g && !r.mapped && now<r.expires)map_registration(s,*g,r,now);
                }
            }
            const auto* g=gateway_for(o);
            maintain();
            bool changed=false;
            if((flags&getcaps_updateserverstatus) || o.fingerprint_known){
                auto gateway_part=gateway_print();auto registration_part=registration_print();
                changed=o.fingerprint_known && (gateway_part!=o.fingerprint_gateway || registration_part!=o.fingerprint_registrations);
                o.fingerprint_gateway=std::move(gateway_part);o.fingerprint_registrations=std::move(registration_part);o.fingerprint_known=true;
                if(changed)o.queries.clear();
            }
            std::uint32_t result_flags=0,ports=0,min_lease=UINT32_MAX;
            if(g){
                result_flags|=caps_gatewaypresent|caps_notallsupportactivenotify;
                if(is_local_gateway(*g))result_flags|=caps_gatewayislocal;
                if(s.external)result_flags|=caps_publicaddressavailable;
            }
            std::uint32_t min_router=UINT32_MAX; // 路由器端租約剩餘（建議間隔也要趕得上續約）
            for(const auto& [handle,r]:o.registrations){
                (void)handle;ports+=static_cast<std::uint32_t>(r.local.size());min_lease=std::min(min_lease,remaining(r,now));
                if(r.mapped && !r.permanent && r.router_seconds){
                    const auto left=r.router_expires>now?std::chrono::duration_cast<std::chrono::milliseconds>(r.router_expires-now).count():0;
                    min_router=std::min<std::uint32_t>(min_router,static_cast<std::uint32_t>(std::min<long long>(left,UINT32_MAX-1)));
                }
            }
            std::uint32_t interval=60000;
            if(!o.registrations.empty())interval=std::clamp<std::uint32_t>(std::min(min_lease,min_router)/2,1000,60000);
            store32(caps+4,result_flags);store32(caps+8,ports);store32(caps+12,min_lease);store32(caps+16,interval);
            return done(changed?dpnhsuccess_addresseschanged:s_ok);
        }
        if(name=="RegisterPorts"){
            // RegisterPorts(aLocalAddresses, dwAddressesSize, dwNumAddresses, dwLeaseTime, phRegisteredPorts, dwFlags)
            const auto addresses=arg(1);const auto size=flags_of(2),count=flags_of(3),lease=flags_of(4);const auto out=arg(5);const auto flags=flags_of(6);
            need(addresses!=0 && out!=0,e_pointer);
            if(!count || count>max_ports || size!=count*sockaddr_size || !lease)return done(e_invalidarg);
            if(flags&~(register_tcp|register_fixedports|register_sharedports))return done(dpnherr_invalidflags);
            if((flags&register_sharedports) && ((flags&register_tcp) || !(flags&register_fixedports)))return done(dpnherr_invalidflags); // 只限 UDP 固定連接埠
            if(!o.initialized)return done(dpnherr_notinitialized);
            Registration r;r.flags=flags;r.lease=lease;
            for(std::uint32_t i=0;i<count;++i){
                Bytes raw(sockaddr_size);memory.read(GuestAddress{addresses+i*sockaddr_size},raw);
                if(raw[0]!=2 || raw[1]!=0)return done(e_invalidarg); // AF_INET
                const auto port=static_cast<std::uint16_t>((raw[2]<<8)|raw[3]);if(!port)return done(e_invalidarg);
                upnp::Ipv4 ip{raw[4],raw[5],raw[6],raw[7]};
                r.local.emplace_back(ip,port);
            }
            const bool tcp=(flags&register_tcp)!=0;
            for(auto& [handle,other]:o.registrations){
                if(other.local==r.local && other.flags==flags){ // 同一組連接埠再登錄：共用同一個代碼，比照延長租約立即續約
                    ++other.refs;other.lease=lease;other.expires=now+std::chrono::milliseconds(lease);
                    renew(other);sync_fingerprint();
                    put_pointer(out,handle);return done(s_ok);
                }
                if(((other.flags&register_tcp)!=0)!=tcp)continue;
                for(const auto& a:other.local)for(const auto& b:r.local)if(a.second==b.second)return done(dpnherr_portalreadyregistered);
            }
            need(o.registrations.size()<4096,e_outofmemory);
            r.expires=now+std::chrono::milliseconds(lease);
            if(const auto* g=gateway_for(o))map_registration(s,*g,r,now);
            const auto handle=o.next_handle++;
            o.registrations.emplace(handle,std::move(r));
            sync_fingerprint();
            put_pointer(out,handle);return done(s_ok);
        }
        if(name=="GetRegisteredAddresses"){
            // (hRegisteredPorts, paPublicAddresses, pdwPublicAddressesSize, pdwAddressTypeFlags, pdwLeaseTimeRemaining, dwFlags)
            const auto handle=arg(1),buffer=arg(2),size_at=arg(3),type_at=arg(4),lease_at=arg(5);const auto flags=flags_of(6);
            if(flags&~registered_localfirewallremaponly)return done(dpnherr_invalidflags);
            if(buffer && !size_at)return done(e_pointer);
            if(!o.initialized)return done(dpnherr_notinitialized);
            auto& r=handle_of(handle);
            if(!o.updated)return done(dpnherr_updateserverstatus);
            if(flags&registered_localfirewallremaponly)return done(dpnherr_servernotavailable); // 沒有本機防火牆
            const auto* g=gateway_for(o);
            if(!g)return done(dpnherr_servernotavailable);
            if(now>=r.expires && r.mapped)delete_mappings(s,r);
            if(!s.external)return done(dpnherr_nomapping);
            if(!r.mapped || !r.gateway || r.gateway->control_url!=g->control_url)return done(r.error==dpnherr_portunavailable?dpnherr_portunavailable:dpnherr_nomapping);
            std::uint32_t types=addresstype_gateway;
            if(r.flags&register_tcp)types|=addresstype_tcp;
            if(r.flags&register_fixedports)types|=addresstype_fixedports;
            if(r.flags&register_sharedports)types|=addresstype_sharedports;
            if(is_local_gateway(*g))types|=addresstype_gatewayislocal;
            if(type_at)store32(type_at,types);
            if(lease_at)store32(lease_at,remaining(r,now));
            const auto needed=static_cast<std::uint32_t>(r.external.size())*sockaddr_size;
            if(size_at){
                const auto capacity=load32(size_at);store32(size_at,needed);
                if(!buffer || capacity<needed)return done(dpnherr_buffertoosmall);
                for(std::size_t i=0;i<r.external.size();++i)memory.write(GuestAddress{buffer+i*sockaddr_size},sockaddr_in_bytes(*s.external,r.external[i]));
            }
            return done(s_ok);
        }
        if(name=="DeregisterPorts"){
            if(flags_of(2))return done(dpnherr_invalidflags);
            if(!o.initialized)return done(dpnherr_notinitialized);
            const auto it=o.registrations.find(arg(1));
            if(it==o.registrations.end())return done(e_invalidarg);
            if(--it->second.refs)return done(s_ok);
            delete_mappings(s,it->second);o.registrations.erase(it);
            sync_fingerprint();
            return done(s_ok);
        }
        if(name=="ExtendRegisteredPortsLease"){
            if(flags_of(3))return done(dpnherr_invalidflags);
            if(!o.initialized)return done(dpnherr_notinitialized);
            auto& r=handle_of(arg(1));
            if(const auto lease=flags_of(2))r.lease=lease;
            r.expires=now+std::chrono::milliseconds(r.lease);
            renew(r);sync_fingerprint();
            return done(s_ok);
        }
        if(name=="QueryAddress"){
            // (pSourceAddress, pQueryAddress, pResponseAddress, iAddressesSize, dwFlags)
            const auto source=arg(1),query=arg(2),response=arg(3);const auto size=static_cast<std::int32_t>(flags_of(4));const auto flags=flags_of(5);
            need(source!=0 && query!=0 && response!=0,e_pointer);
            if(size!=static_cast<std::int32_t>(sockaddr_size))return done(e_invalidarg);
            if(flags&~(query_tcp|query_cachefound|query_cachenotfound|query_checkforprivatebutunmapped))return done(dpnherr_invalidflags);
            if(!o.initialized)return done(dpnherr_notinitialized);
            if(!o.updated)return done(dpnherr_updateserverstatus);
            Bytes raw(sockaddr_size);memory.read(GuestAddress{query},raw);
            if(raw[0]!=2 || raw[1]!=0)return done(e_invalidarg);
            const upnp::Ipv4 ip{raw[4],raw[5],raw[6],raw[7]};const auto port=static_cast<std::uint16_t>((raw[2]<<8)|raw[3]);
            const bool tcp=(flags&query_tcp)!=0;
            const auto answer=[&](const QueryCache& c){
                if(c.response){memory.write(GuestAddress{response},sockaddr_in_bytes(c.response->first,c.response->second));return done(s_ok);}
                return done(c.private_address && (flags&query_checkforprivatebutunmapped)?dpnherr_nomappingbutprivate:dpnherr_nomapping);
            };
            // 快取一律先查（60 秒內、位址變更時清除）；CACHEFOUND／CACHENOTFOUND 決定本次結果是否保存
            const auto key=std::make_tuple(ip,port,tcp);
            if(const auto cached=o.queries.find(key);cached!=o.queries.end()){
                if(now-cached->second.when<std::chrono::seconds(60))return answer(cached->second);
                o.queries.erase(cached);
            }
            const auto* g=gateway_for(o);
            if(!g)return done(dpnherr_servernotavailable);
            QueryCache c;c.when=now;c.private_address=private_ipv4(ip);
            if(s.external && ip==*s.external){
                const auto entry=upnp::call(*g,"GetSpecificPortMappingEntry",mapping_key(port,tcp?"TCP":"UDP"),upnp_timeout);
                if(!entry.error){
                    const auto client=entry.values.find("NewInternalClient"),internal=entry.values.find("NewInternalPort");
                    if(client!=entry.values.end() && internal!=entry.values.end())
                        if(const auto address=upnp::parse_ipv4(client->second)){
                            unsigned value=0;for(const char ch:internal->second){if(ch<'0' || ch>'9'){value=0;break;}value=value*10+static_cast<unsigned>(ch-'0');if(value>65535){value=0;break;}}
                            if(value)c.response=Endpoint{*address,static_cast<std::uint16_t>(value)};
                        }
                }
            }
            if((c.response && (flags&query_cachefound)) || (!c.response && (flags&query_cachenotfound))){
                if(o.queries.size()>=1024)o.queries.clear();
                o.queries[key]=c;
            }
            return answer(c);
        }
        if(name=="SetAlertEvent"){
            if(flags_of(2))return done(dpnherr_invalidflags);
            if(!o.initialized)return done(dpnherr_notinitialized);
            o.alert_event=arg(1);return done(s_ok);
        }
        if(name=="SetAlertIOCompletionPort"){
            if(flags_of(4))return done(dpnherr_invalidflags);
            if(!o.initialized)return done(dpnherr_notinitialized);
            o.alert_port=arg(1);o.alert_key=flags_of(2);o.alert_threads=flags_of(3);return done(s_ok);
        }
        return done(e_invalidarg);
    }catch(const Failure& f){return done(f.code);}
}
}
