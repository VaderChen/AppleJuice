#include "x64arm/socket_namespace.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/network.hpp"
#include "socket_database.hpp"
#include "socket_transport_catalog.hpp"
#include <arpa/inet.h>
#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace x64arm::socket_namespace {
namespace {
constexpr std::size_t limit=8*1024*1024;
const auto index=std::u16string(1,u'\1')+u"\\software\\x64arm\\winsock-namespace";
void number(std::vector<std::uint8_t>& bytes,std::uint64_t n,unsigned size){for(unsigned i=0;i<size;++i)bytes.push_back(static_cast<std::uint8_t>(n>>(8*i)));}
void data(std::vector<std::uint8_t>& bytes,std::span<const std::uint8_t> value){if(value.size()>1024*1024)throw std::length_error("服務資料過大");number(bytes,value.size(),4);bytes.insert(bytes.end(),value.begin(),value.end());}
void text(std::vector<std::uint8_t>& bytes,std::u16string_view value){if(value.size()>4096)throw std::length_error("服務字串過長");number(bytes,value.size(),4);for(auto c:value)number(bytes,c,2);}
struct Reader {
    std::span<const std::uint8_t> bytes;std::size_t at{};
    std::uint64_t number(unsigned size){if(size>bytes.size()-at)throw std::invalid_argument("服務目錄截斷");std::uint64_t n=0;for(unsigned i=0;i<size;++i)n|=std::uint64_t{bytes[at++]}<<(8*i);return n;}
    std::vector<std::uint8_t> data(std::size_t maximum){const auto size=number(4);if(size>maximum || size>bytes.size()-at)throw std::invalid_argument("服務目錄資料無效");std::vector<std::uint8_t> out(bytes.begin()+static_cast<std::ptrdiff_t>(at),bytes.begin()+static_cast<std::ptrdiff_t>(at+size));at+=size;return out;}
    std::u16string text(){const auto size=number(4);if(size>4096 || size>(bytes.size()-at)/2)throw std::invalid_argument("服務目錄字串無效");std::u16string out;for(std::size_t i=0;i<size;++i)out.push_back(static_cast<char16_t>(number(2)));return out;}
};
// 目錄機碼下的二進位值：記帳方式與 catalog 相同（總位元組 16 MiB、值數 4096 上限）。
// LSP 應用程式類別是整台機器的目錄（HKLM），服務類別與服務登錄同在使用者目錄。
const auto machine_index=std::u16string(1,u'\2')+u"\\software\\x64arm\\winsock-catalog";
void store(RegistryState& state,const std::u16string& key_name,const std::u16string& name,std::vector<std::uint8_t> bytes){
    auto& values=state.keys[key_name];const auto old=values.find(name);const auto previous=old==values.end()?0:old->second.bytes.size();
    if(state.bytes<previous || state.bytes-previous+bytes.size()>16*1024*1024 || (old==values.end() && state.values>=4096))throw std::length_error("登錄檔容量不足");
    state.bytes=state.bytes-previous+bytes.size();if(old==values.end())++state.values;values[name]={3,std::move(bytes),{}};
    state.modified_times[key_name]=UINT64_C(116444736000000000)+static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count()/100);
}
const RegistryValue* stored(const RegistryState& state,const std::u16string& key_name,const std::u16string& name){
    const auto key=state.keys.find(key_name);if(key==state.keys.end())return nullptr;const auto value=key->second.find(name);if(value==key->second.end())return nullptr;
    if(value->second.type!=3 || value->second.bytes.size()>limit)throw std::invalid_argument("Winsock 目錄值型別無效");return &value->second;
}
bool identity(const Record& a,const Record& b){return a.service_class==b.service_class && fold(a.name)==fold(b.name) && fold(a.context)==fold(b.context);}

// 可由名稱查詢的固定服務類別。前四個 GUID 位元組為 SDK 的 SVCID 值。
struct KnownType {std::u16string_view name;std::uint32_t id;};
constexpr KnownType known_types[]{
    {u"hostname",0x2a800},{u"printqueue",0xb0003},{u"fileserver",0xb0004},
    {u"jobserver",0xb0005},{u"gateway",0xb0006},{u"printserver",0xb0007},
    {u"archivequeue",0xb0008},{u"archiveserver",0xb0009},{u"jobqueue",0xb000a},
    {u"administration",0xb000b},{u"snagateway",0xb0021},{u"remotebridge",0xb0024},
    {u"timesyncserver",0xb002d},{u"archiveserversap",0xb002e},{u"advprintserver",0xb0047},
    {u"btrievevap",0xb004b},{u"directoryserver",0xb0278},{u"netware386",0xb0107},
    {u"hpprintserver",0xb030c},{u"snaserver",0xb0444},{u"saaserver",0xb0130}
};
}
namespace {
// 舊式服務型別：HKLM\System\CurrentControlSet\Control\ServiceProvider\ServiceTypes 的直接子鍵，GUID 值為 REG_SZ。
// 登錄 API 保存鍵名的原始大小寫；callback 收到子鍵名稱、其值與解析出的 GUID。
template<class Visit> void visit_legacy_types(const RegistryState& registry,Visit visit){
    static const auto prefix=std::u16string(1,2)+u"\\system\\currentcontrolset\\control\\serviceprovider\\servicetypes\\";
    for(auto it=registry.keys.lower_bound(prefix);it!=registry.keys.end() && it->first.starts_with(prefix);++it){
        const auto name=std::u16string_view(it->first).substr(prefix.size());
        if(name.empty() || name.find(u'\\')!=name.npos)continue;
        const auto guid=it->second.find(u"guid");
        if(guid==it->second.end() || guid->second.type!=1)continue;
        const auto& bytes=guid->second.bytes;
        // 正常 REG_SZ 包含結尾 NUL，部分程式只寫入 38 個可見字元。
        if(bytes.size()!=76 && (bytes.size()!=78 || bytes[76] || bytes[77]))continue;
        std::u16string text;
        for(unsigned i=0;i<76;i+=2)text.push_back(static_cast<char16_t>(bytes[i]|(bytes[i+1]<<8)));
        if(const auto id=parse_windows_guid(text,true))visit(it->first,name,it->second,*id);
    }
}
}
std::vector<ServiceClass> legacy_service_classes(const RegistryState& registry){
    std::vector<ServiceClass> classes;
    visit_legacy_types(registry,[&](const std::u16string& key,std::u16string_view name,const auto&,const WindowsGuid& id){
        const auto display=registry.display_names.find(key);
        classes.push_back({id,display==registry.display_names.end()?std::u16string(name):display->second,{}});
    });
    for(auto& installed:load_classes(registry))classes.push_back(std::move(installed));
    return classes;
}
std::vector<std::pair<std::uint32_t,std::uint16_t>> legacy_service_ports(const RegistryState& registry,const WindowsGuid& id){
    // 服務型別的連接埠：ServiceTypes 子鍵的 TcpPort／UdpPort（REG_DWORD），以及 WSAInstallServiceClass 結構描述中 NS_ALL、NS_TCPIP_LOCAL、
    // NS_DNS 的同名 REG_DWORD（SERVICE_TYPE_VALUE_TCPPORT／UDPPORT）。結果為 (IPPROTO_TCP 6／IPPROTO_UDP 17, 連接埠)，不重複。
    std::vector<std::pair<std::uint32_t,std::uint16_t>> ports;
    const auto add=[&](std::uint32_t protocol,std::span<const std::uint8_t> bytes){
        if(bytes.size()<4)return;
        const auto value=std::uint32_t{bytes[0]}|std::uint32_t{bytes[1]}<<8|std::uint32_t{bytes[2]}<<16|std::uint32_t{bytes[3]}<<24;
        if(value>0xffff)return;
        const std::pair item{protocol,static_cast<std::uint16_t>(value)};
        if(std::find(ports.begin(),ports.end(),item)==ports.end())ports.push_back(item);
    };
    visit_legacy_types(registry,[&](const std::u16string&,std::u16string_view,const auto& values,const WindowsGuid& found){
        if(found!=id)return;
        if(const auto tcp=values.find(u"tcpport");tcp!=values.end() && tcp->second.type==4)add(6,tcp->second.bytes);
        if(const auto udp=values.find(u"udpport");udp!=values.end() && udp->second.type==4)add(17,udp->second.bytes);
    });
    for(const auto& installed:load_classes(registry)){
        if(installed.id!=id)continue;
        for(const auto& info:installed.infos){
            if(info.value_type!=4 || (info.namespace_id!=0 && info.namespace_id!=local_namespace && info.namespace_id!=12))continue;
            const auto name=fold(info.name);
            if(name==u"tcpport")add(6,info.value);else if(name==u"udpport")add(17,info.value);
        }
    }
    return ports;
}
std::optional<WindowsGuid> service_type_by_name(const std::vector<ServiceClass>& classes,std::u16string_view name){
    const auto folded=fold(name);
    for(const auto& item:classes)if(fold(item.name)==folded)return item.id;
    socket_database::Query query;
    query.kind=socket_database::Kind::ServiceName;query.name=utf16_to_utf8(folded);query.has_protocol=true;
    for(const auto* protocol:{"tcp","udp"}){
        query.protocol=protocol;
        const auto result=socket_database::lookup(query);
        if(!result.error)return ole_standard_guid((query.protocol=="tcp"?0x90000U:0xa0000U)|ntohs(static_cast<std::uint16_t>(result.number)));
    }
    for(const auto& item:known_types)if(item.name==folded)return ole_standard_guid(item.id);
    return std::nullopt;
}
std::optional<std::u16string> service_name_by_type(const std::vector<ServiceClass>& classes,const WindowsGuid& id){
    for(const auto& item:classes)if(item.id==id)return item.name;
    for(const auto& item:known_types)if(ole_standard_guid(item.id)==id)return std::u16string(item.name);
    // SVCID_TCP_RR／SVCID_UDP_RR 的 Data3 可帶 DNS RR，連接埠位於 Data1 低半部。
    const auto port=static_cast<std::uint16_t>(id[0]|(id[1]<<8));
    const auto prefix=static_cast<std::uint32_t>(id[2])<<16;
    auto expected=ole_standard_guid(prefix|port);expected[6]=id[6];expected[7]=id[7];
    if((prefix!=0x90000 && prefix!=0xa0000) || expected!=id)return std::nullopt;
    socket_database::Query query;
    query.kind=socket_database::Kind::ServicePort;query.number=htons(port);
    query.has_protocol=true;query.protocol=prefix==0x90000?"tcp":"udp";
    const auto result=socket_database::lookup(query);
    if(result.error)return std::nullopt;
    return utf8_to_utf16(result.name);
}
std::vector<ServiceClass> load_classes(const RegistryState& state){
    const auto* value=stored(state,index,u"classes");if(!value)return {};Reader r{value->bytes};
    if(r.number(8)!=UINT64_C(0x31434e5741523458))throw std::invalid_argument("服務類別目錄版本無效");const auto count=r.number(4);if(count>1024)throw std::invalid_argument("服務類別目錄過大");
    std::vector<ServiceClass> classes;
    for(std::size_t i=0;i<count;++i){ServiceClass item;for(auto& c:item.id)c=static_cast<std::uint8_t>(r.number(1));item.name=r.text();const auto n=r.number(4);if(n>256)throw std::invalid_argument("服務類別項目過多");
        for(std::size_t j=0;j<n;++j){ClassInfo info;info.name=r.text();info.namespace_id=static_cast<std::uint32_t>(r.number(4));info.value_type=static_cast<std::uint32_t>(r.number(4));info.value=r.data(65536);item.infos.push_back(std::move(info));}
        if(std::any_of(classes.begin(),classes.end(),[&](const auto& other){return other.id==item.id;}))throw std::invalid_argument("服務類別重複");classes.push_back(std::move(item));}
    if(r.at!=r.bytes.size())throw std::invalid_argument("服務類別目錄有多餘資料");return classes;
}
void save_classes(RegistryState& state,const std::vector<ServiceClass>& classes){
    if(classes.size()>1024)throw std::length_error("服務類別目錄容量不足");std::vector<std::uint8_t> bytes;number(bytes,UINT64_C(0x31434e5741523458),8);number(bytes,classes.size(),4);
    for(const auto& item:classes){bytes.insert(bytes.end(),item.id.begin(),item.id.end());text(bytes,item.name);if(item.infos.size()>256)throw std::length_error("服務類別項目過多");number(bytes,item.infos.size(),4);
        for(const auto& info:item.infos){text(bytes,info.name);number(bytes,info.namespace_id,4);number(bytes,info.value_type,4);if(info.value.size()>65536)throw std::length_error("服務類別值過大");data(bytes,info.value);}}
    store(state,index,u"classes",std::move(bytes));
}
std::vector<std::uint8_t> class_information(const ServiceClass& item,bool wide,bool x86,std::uint64_t base,std::uint32_t namespace_id){
    // WSASERVICECLASSINFO：lpServiceClassId、lpszServiceClassName、dwCount、lpClassInfos；WSANSCLASSINFO：lpszName、dwNameSpace、dwValueType、dwValueSize、lpValue。
    const unsigned unit=x86?4:8,fixed=x86?16:32,entry=x86?20:32;std::vector<const ClassInfo*> infos;
    for(const auto& info:item.infos)if(!namespace_id || !info.namespace_id || info.namespace_id==namespace_id)infos.push_back(&info);
    std::vector<std::uint8_t> bytes(fixed+entry*infos.size());
    const auto set=[&](std::size_t at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
    const auto append=[&](std::span<const std::uint8_t> value,unsigned alignment){while(bytes.size()%alignment)bytes.push_back(0);const auto at=bytes.size();bytes.insert(bytes.end(),value.begin(),value.end());return at;};
    const auto string=[&](std::u16string_view value){if(wide)return append(utf16_bytes(value),2);const auto s=utf16_to_utf8(value);std::vector<std::uint8_t> narrow(s.begin(),s.end());narrow.push_back(0);return append(narrow,1);};
    set(0,base+append(item.id,4),unit);set(unit,base+string(item.name),unit);set(2*unit,infos.size(),4);set(3*unit,infos.empty()?0:base+fixed,unit);
    for(std::size_t i=0;i<infos.size();++i){const auto at=fixed+entry*i;const auto& info=*infos[i];
        set(at,base+string(info.name),unit);set(at+unit,info.namespace_id,4);set(at+unit+4,info.value_type,4);set(at+unit+8,info.value.size(),4);
        set(at+(x86?16:24),info.value.empty()?0:base+append(info.value,8),unit);}
    return bytes;
}
std::vector<ApplicationCategory> load_categories(const RegistryState& state){
    const auto* value=stored(state,machine_index,u"categories");if(!value)return {};Reader r{value->bytes};
    if(r.number(8)!=UINT64_C(0x31504c5341523458))throw std::invalid_argument("LSP 類別目錄版本無效");const auto count=r.number(4);if(count>4096)throw std::invalid_argument("LSP 類別目錄過大");
    std::vector<ApplicationCategory> items;
    for(std::size_t i=0;i<count;++i){ApplicationCategory item;item.path=r.text();item.extra=r.text();item.categories=static_cast<std::uint32_t>(r.number(4));items.push_back(std::move(item));}
    if(r.at!=r.bytes.size())throw std::invalid_argument("LSP 類別目錄有多餘資料");return items;
}
void save_categories(RegistryState& state,const std::vector<ApplicationCategory>& items){
    if(items.size()>4096)throw std::length_error("LSP 類別目錄容量不足");std::vector<std::uint8_t> bytes;number(bytes,UINT64_C(0x31504c5341523458),8);number(bytes,items.size(),4);
    for(const auto& item:items){text(bytes,item.path);text(bytes,item.extra);number(bytes,item.categories,4);}
    store(state,machine_index,u"categories",std::move(bytes));
}
bool valid_provider_order(const ProviderOrder& order){
    return std::ranges::is_permutation(order,default_protocols,{},std::identity{},&SocketProtocol::catalog);
}
TransportCatalog load_transport_catalog(const RegistryState& state,bool catalog32){
    const auto* value=stored(state,machine_index,catalog32?u"protocol-order32":u"protocol-order64");
    if(!value)return default_protocols;
    ProviderOrder order{};
    if(value->bytes.size()!=4*order.size())throw std::invalid_argument("Winsock 傳輸目錄長度無效");
    Reader reader{value->bytes};
    for(auto& id:order)id=static_cast<std::uint32_t>(reader.number(4));
    if(!valid_provider_order(order))throw std::invalid_argument("Winsock 傳輸目錄識別碼無效");
    TransportCatalog catalog{};
    for(std::size_t i=0;i<order.size();++i)
        catalog[i]=*std::ranges::find(default_protocols,order[i],&SocketProtocol::catalog);
    return catalog;
}
std::uint64_t provider_generation(const RegistryState& state){
    const auto* value=stored(state,machine_index,u"provider-generation");
    if(!value)return 0;
    if(value->bytes.size()!=8)throw std::invalid_argument("Winsock 提供者世代長度無效");
    return Reader{value->bytes}.number(8);
}
void save_provider_order(RegistryState& state,bool catalog32,const ProviderOrder& order){
    std::vector<std::uint8_t> generation;
    number(generation,provider_generation(state)+1,8);
    std::vector<std::uint8_t> bytes;
    for(auto id:order)number(bytes,id,4);
    store(state,machine_index,catalog32?u"protocol-order32":u"protocol-order64",std::move(bytes));
    store(state,machine_index,u"provider-generation",std::move(generation));
}
std::u16string fold(std::u16string_view text){std::u16string result(text);for(auto& c:result)c=unicode_case_unit(c,false);return result;}
bool valid(const Address& a){
    const auto valid=[](const auto& bytes){return bytes.empty() || (bytes.size()==16 && bytes[0]==2 && !bytes[1]) || (bytes.size()==28 && bytes[0]==23 && !bytes[1]);};
    return valid(a.local) && valid(a.remote) && (!a.local.empty() || !a.remote.empty()) && a.type>=1 && a.type<=5 && a.protocol<=INT32_MAX && (a.local.empty() || a.remote.empty() || a.local[0]==a.remote[0]);
}
std::vector<Record> load(const RegistryState& state){
    const auto key=state.keys.find(index);if(key==state.keys.end())return {};const auto value=key->second.find(u"catalog");if(value==key->second.end())return {};
    if(value->second.type!=3 || value->second.bytes.size()>limit)throw std::invalid_argument("服務目錄型別無效");Reader r{value->second.bytes};
    if(r.number(8)!=UINT64_C(0x31534e5741523458))throw std::invalid_argument("服務目錄版本無效");const auto count=r.number(4);if(count>1024)throw std::invalid_argument("服務目錄過大");std::vector<Record> records;
    for(std::size_t i=0;i<count;++i){Record record;for(auto& c:record.service_class)c=static_cast<std::uint8_t>(r.number(1));record.name=r.text();record.context=r.text();record.comment=r.text();const auto flags=r.number(4);if(flags&~7U || record.name.empty())throw std::invalid_argument("服務目錄旗標無效");record.registered=(flags&1)!=0;
        if(flags&2)record.version=std::array{static_cast<std::uint32_t>(r.number(4)),static_cast<std::uint32_t>(r.number(4))};if(flags&4)record.blob=r.data(1024*1024);
        const auto n=r.number(4);if(n>256)throw std::invalid_argument("服務地址過多");for(std::size_t j=0;j<n;++j){Address a;a.type=static_cast<std::uint32_t>(r.number(4));a.protocol=static_cast<std::uint32_t>(r.number(4));a.local=r.data(128);a.remote=r.data(128);if(!valid(a))throw std::invalid_argument("服務地址無效");record.addresses.push_back(std::move(a));}
        if(std::any_of(records.begin(),records.end(),[&](const auto& item){return identity(item,record);}))throw std::invalid_argument("服務目錄身分重複");records.push_back(std::move(record));
    }if(r.at!=r.bytes.size())throw std::invalid_argument("服務目錄有多餘資料");return records;
}
void save(RegistryState& state,const std::vector<Record>& records){
    if(records.size()>1024)throw std::length_error("服務目錄容量不足");std::vector<std::uint8_t> bytes;number(bytes,UINT64_C(0x31534e5741523458),8);number(bytes,records.size(),4);
    for(const auto& r:records){bytes.insert(bytes.end(),r.service_class.begin(),r.service_class.end());text(bytes,r.name);text(bytes,r.context);text(bytes,r.comment);number(bytes,(r.registered?1U:0U)|(r.version?2U:0U)|(r.blob?4U:0U),4);if(r.version)for(auto n:*r.version)number(bytes,n,4);if(r.blob)data(bytes,*r.blob);
        if(r.addresses.size()>256)throw std::length_error("服務地址過多");number(bytes,r.addresses.size(),4);for(const auto& a:r.addresses){if(!valid(a))throw std::invalid_argument("服務地址無效");number(bytes,a.type,4);number(bytes,a.protocol,4);data(bytes,a.local);data(bytes,a.remote);}if(bytes.size()>limit)throw std::length_error("服務目錄容量不足");}
    auto& values=state.keys[index];const auto old=values.find(u"catalog");const auto previous=old==values.end()?0:old->second.bytes.size();if(state.bytes<previous || state.bytes-previous+bytes.size()>16*1024*1024 || (old==values.end() && state.values>=4096))throw std::length_error("登錄檔容量不足");
    state.bytes=state.bytes-previous+bytes.size();if(old==values.end())++state.values;values[u"catalog"]={3,std::move(bytes),{}};state.modified_times[index]=UINT64_C(116444736000000000)+static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count()/100);
}
std::uint32_t change(std::vector<Record>& records,Record request,std::uint32_t operation,bool multiple){
    const auto found=std::find_if(records.begin(),records.end(),[&](const auto& record){return identity(record,request);});
    if(!operation){request.registered=true;std::vector<Address> addresses=multiple && found!=records.end()?found->addresses:std::vector<Address>{};for(auto& a:request.addresses)if(std::find(addresses.begin(),addresses.end(),a)==addresses.end())addresses.push_back(std::move(a));if(addresses.size()>256)return 8;request.addresses=std::move(addresses);if(found==records.end()){if(records.size()>=1024)return 8;records.push_back(std::move(request));}else *found=std::move(request);return 0;}
    if(operation>2)return 10022;if(found==records.end())return 10108;
    if(!multiple){if(operation==2)records.erase(found);else {found->addresses.clear();found->registered=false;}return 0;}
    std::erase_if(found->addresses,[&](const auto& a){return std::find(request.addresses.begin(),request.addresses.end(),a)!=request.addresses.end();});
    if(found->addresses.empty()){if(operation==2)records.erase(found);else found->registered=false;}return 0;
}
std::vector<std::uint8_t> information(const Record& r,bool wide,bool x86,std::uint64_t base,std::uint32_t flags){
    const unsigned unit=x86?4:8,fixed=x86?60:120;std::vector<std::uint8_t> bytes(fixed);
    const auto offset=[&](unsigned field){return field*(x86?4:8);};
    const auto set=[&](std::size_t at,std::uint64_t value,unsigned size=4){for(unsigned i=0;i<size;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
    const auto append=[&](std::span<const std::uint8_t> data,unsigned alignment){while(bytes.size()%alignment)bytes.push_back(0);const auto at=bytes.size();bytes.insert(bytes.end(),data.begin(),data.end());return at;};
    const auto string=[&](unsigned cell,std::u16string_view value){auto data=wide?utf16_bytes(value):std::vector<std::uint8_t>{};if(!wide){const auto s=utf16_to_utf8(value);data.assign(s.begin(),s.end());data.push_back(0);}const auto at=append(data,wide?2:1);set(offset(cell),base+at,unit);};
    set(0,fixed);set(offset(5),r.namespace_id);const auto provider=append(r.namespace_id==nla_namespace?nla_provider_id:provider_id,4);set(offset(6),base+provider,unit);if(!r.context.empty())string(7,r.context);
    if(flags&16)string(1,r.name);if(flags&32){const auto at=append(r.service_class,4);set(offset(2),base+at,unit);}if((flags&64) && r.version){std::vector<std::uint8_t> version;for(auto n:*r.version)number(version,n,4);const auto at=append(version,4);set(offset(3),base+at,unit);}if((flags&128) && !r.comment.empty())string(4,r.comment);
    if((flags&256) && !r.addresses.empty()){
        const unsigned size=x86?24:40;const auto at=append(std::vector<std::uint8_t>(size*r.addresses.size()),unit);set(offset(11),r.addresses.size());set(offset(12),base+at,unit);
        std::vector<std::pair<std::uint32_t,std::uint32_t>> protocols;
        for(std::size_t i=0;i<r.addresses.size();++i){const auto& a=r.addresses[i];auto local=a.local,remote=a.remote;if(local.empty())local=remote;if(remote.empty())remote=local;if(flags&0x8000U)std::swap(local,remote);const auto entry=at+i*size;
            for(unsigned part=0;part<2;++part){const auto& data=part?remote:local;const auto address=append(data,4);set(entry+part*2*unit,base+address,unit);set(entry+part*2*unit+unit,data.size());}set(entry+4*unit,a.type);set(entry+4*unit+4,a.protocol);
            const auto& address=remote.empty()?local:remote;const auto family=static_cast<std::uint32_t>(address[0]|static_cast<unsigned>(address[1])<<8);const auto pair=std::pair{family,a.protocol};if(std::find(protocols.begin(),protocols.end(),pair)==protocols.end())protocols.push_back(pair);
        }std::vector<std::uint8_t> data;for(const auto& p:protocols){number(data,p.first,4);number(data,p.second,4);}const auto p=append(data,4);set(offset(8),protocols.size());set(offset(9),base+p,unit);
    }
    if((flags&512) && r.blob){const auto at=append(std::vector<std::uint8_t>(2*unit),unit);set(offset(14),base+at,unit);set(at,r.blob->size());if(!r.blob->empty()){const auto content=append(*r.blob,1);set(at+unit,base+content,unit);}}
    return bytes;
}
std::vector<std::uint8_t> providers(bool wide,bool x86,std::uint64_t base){
    const unsigned fixed=x86?32:40,unit=x86?4:8;std::vector<std::uint8_t> bytes(2*fixed);
    const auto set=[&](unsigned at,std::uint64_t n,unsigned size=4){for(unsigned i=0;i<size;++i)bytes[at+i]=static_cast<std::uint8_t>(n>>(8*i));};
    for(unsigned i=0;i<2;++i){const auto at=i*fixed;const auto& id=i?nla_provider_id:provider_id;std::copy(id.begin(),id.end(),bytes.begin()+at);set(at+16,i?nla_namespace:local_namespace);set(at+20,1);set(at+24,1);set(at+(x86?28:32),base+bytes.size(),unit);const auto name=i?u"MacWin 網路位置介面":u"MacWin 本機 TCP/IP 服務目錄";
        if(wide){const auto value=utf16_bytes(name);bytes.insert(bytes.end(),value.begin(),value.end());}else{const auto value=utf16_to_utf8(name);bytes.insert(bytes.end(),value.begin(),value.end());bytes.push_back(0);}}
    return bytes;
}
std::vector<Record> nla_records(const NetworkConfiguration& config){
    std::vector<Record> records;
    for(const auto& interface:config.interfaces){
        if(interface.status!=1 || interface.type==24 || interface.addresses.empty())continue;
        Record record;record.namespace_id=nla_namespace;record.service_class=nla_class_id;record.name=utf8_to_utf16(interface.name);record.comment=utf8_to_utf16(interface.description);record.registered=true;
        std::vector<std::uint8_t> blob;
        const auto size=static_cast<unsigned>((20+interface.name.size()+1+3)&~std::size_t{3});
        number(blob,1,4);number(blob,size,4);number(blob,size,4);number(blob,interface.type,4);number(blob,std::min<std::uint64_t>(interface.speed,UINT32_MAX),4);blob.insert(blob.end(),interface.name.begin(),interface.name.end());blob.resize(size);
        number(blob,3,4);number(blob,20,4);number(blob,0,4);number(blob,3,4);number(blob,0,4); // 未測量網際網路可達性，依契約回報 UNKNOWN。
        record.blob=std::move(blob);records.push_back(std::move(record));
    }
    return records;
}
}
