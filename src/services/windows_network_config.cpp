#include "x64arm/windows_services.hpp"
#include "x64arm/startup_profile.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/registry_store.hpp"
#include "x64arm/security_descriptor.hpp"
#include "iphelper_legacy.hpp"
#include "service_callback_task.hpp"
#include "netio_interface_name.h"
#include "netio_mib.h"
#include "token_elevation.hpp"
#include <bit>
#include <sys/file.h>
#include <sys/stat.h>
#include "ipv4_prefix.h"
#include "winhttp_proxy_settings.hpp"
#include "x64arm/dhcp_lease.hpp"
#include "../platform/network_statistics.hpp"
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <dirent.h>
#include <fcntl.h>
#include "x64arm/shared_event.hpp"
#include <net/if.h>
#include <resolv.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <net/if_dl.h>
#include <net/route.h>
#include <netinet/tcp.h>
#include <netinet/tcp_fsm.h>
#include <netinet/in.h>
#include <netinet6/in6_var.h>
#include <sys/sysctl.h>
#include <notify.h>
#else
#include <netpacket/packet.h>
#endif
#include <algorithm>
#include <bit>
#include <set>
#include <cstring>
#include <cerrno>
#include <ctime>
#include <cstdio>
#include <cctype>
#include <random>
#include <chrono>
#include <thread>

namespace x64arm {
namespace {
std::uint64_t interface_luid(const NetworkInterface& item){return (std::uint64_t{item.type}<<48)|(std::uint64_t{item.index}<<24);}
std::uint64_t read_interface_name(const GuestMemory& memory,std::uint64_t address,bool wide){
    char name[257];
    if(!address)return 0;
    for(unsigned i=0;i<sizeof name;i++){
        auto unit=memory.load(GuestAddress{address+i*(wide?2u:1u)},wide?16:8);
        if(unit>127)return 0;
        name[i]=static_cast<char>(unit);
        if(!unit)return netio_parse_name(name);
    }
    return 0;
}
unsigned write_interface_name(GuestMemory& memory,std::uint64_t address,std::uint64_t length,bool wide,std::uint64_t luid){
    char name[32];
    auto size=netio_format_name(luid,name);
    if(!size || !address)return 87;
    if(size>length)return 8;
    if(wide)memory.write(GuestAddress{address},utf16_bytes(utf8_to_utf16(name)));
    else memory.write(GuestAddress{address},{reinterpret_cast<const std::uint8_t*>(name),size});
    return 0;
}
std::uint64_t mib_status(const WindowsServiceDescriptor& service,std::uint64_t error){
    if(service.family!="netio.sys" || !error)return error;
    switch(error){
    case 2:case 1168:return 0xc0000225u; // STATUS_NOT_FOUND
    case 6:return 0xc0000008u; // STATUS_INVALID_HANDLE
    case 5:return 0xc0000022u; // STATUS_ACCESS_DENIED
    case 21:return 0xc00000a3u; // STATUS_DEVICE_NOT_READY
    case 67:return 0xc00000ccu; // STATUS_BAD_NETWORK_NAME
    case 5010:return 0xc000022bu; // STATUS_OBJECTID_EXISTS
    case 13:return 0xc000003eu; // STATUS_DATA_ERROR
    case 31:return 0xc0000001u; // STATUS_UNSUCCESSFUL
    case 50:return 0xc00000bbu; // STATUS_NOT_SUPPORTED
    case 1231:return 0xc000023cu; // STATUS_NETWORK_UNREACHABLE
    case 1237:return 0xc000022du; // STATUS_RETRY
    case 997:return 0x103u; // STATUS_PENDING
    case 998:return 0xc0000005u; // STATUS_ACCESS_VIOLATION
    default:return netio_identity_status(true,static_cast<unsigned>(error));
    }
}
constexpr unsigned unicast_row_size=netio_unicast_size;
std::array<std::uint8_t,unicast_row_size> unicast_row(const NetworkInterface& item,const InterfaceAddress& address){
    std::array<std::uint8_t,unicast_row_size> bytes{};
    const auto put=[&](unsigned at,std::uint64_t value,unsigned width=4){for(unsigned i=0;i<width;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
    std::copy(address.bytes.begin(),address.bytes.end(),bytes.begin());
    put(32,interface_luid(item),8);put(40,item.index);
    // 未有可靠來源的 origin／建立時間保持 Other／0；租約沿用共用 DHCP 快照。
    const bool dhcp=address.bytes[0]==2 && item.dhcp_enabled && item.lease_expires>0;
    const auto lifetime=dhcp?static_cast<std::uint32_t>(std::clamp<std::int64_t>(item.lease_expires-std::time(nullptr),0,UINT32_MAX)):UINT32_MAX;
    put(44,dhcp?3:0);put(48,dhcp?3:0);put(52,lifetime);put(56,lifetime);
    bytes[60]=address.prefix;put(64,item.status==1?4:0);
    if(address.bytes[0]==23)std::copy_n(address.bytes.begin()+24,4,bytes.begin()+68);
    return bytes;
}
std::array<std::uint8_t,16> interface_guid(const NetworkInterface& item){
    return network_interface_guid(item.name);
}
// 介面沒有獨立設定時，具閘道者才沿用全域 DNS。宿主缺少服務資訊則保留原回退。
std::span<const std::vector<std::uint8_t>> adapter_dns_servers(const NetworkConfiguration& config,const NetworkInterface& item){
    if(item.type==24 || item.status!=1)return {};
    const auto dns=config.interface_dns.find(item.index);
    if(dns!=config.interface_dns.end() && dns->second.configured)return dns->second.servers;
    if(!config.metadata_available || !item.gateways.empty() || !item.ipv6_gateways.empty())return config.dns;
    return {};
}
// 介面所連網路的識別（MIB_IF_ROW2.NetworkGuid）：運作中且有預設閘道的介面，由 IPv4／IPv6 閘道與 DHCP 伺服器位址穩定衍生，
// 同一網路上的多個介面得到相同 GUID；沒有連線或沒有閘道時為全零。限制：Windows 以閘道 MAC 等網路位置資訊識別，這裡只用位址。
std::array<std::uint8_t,16> network_guid(const NetworkInterface& item){
    std::array<std::uint8_t,16> value{};
    if(item.status!=1 || (item.gateways.empty() && item.ipv6_gateways.empty()))return value;
    std::string seed="x64arm-network-";
    for(const auto& gateway:item.gateways)seed.append(reinterpret_cast<const char*>(gateway.data()),gateway.size());
    if(!item.ipv6_gateways.empty() && item.ipv6_gateways.front().size()>=24)seed.append(reinterpret_cast<const char*>(item.ipv6_gateways.front().data()+8),16);
    seed.append(reinterpret_cast<const char*>(item.dhcp_server.data()),item.dhcp_server.size());
    for(unsigned half=0;half<2;++half){
        std::uint64_t hash=14695981039346656037ULL;
        for(const auto c:std::to_string(half)+seed){hash^=static_cast<unsigned char>(c);hash*=1099511628211ULL;}
        for(unsigned i=0;i<8;++i)value[half*8+i]=static_cast<std::uint8_t>(hash>>(8*i));
    }
    value[7]=(value[7]&15)|0x80;value[8]=(value[8]&63)|0x80;return value;
}
std::vector<std::uint8_t> interface_row(const NetworkInterface& item,bool statistics){
    std::vector<std::uint8_t> bytes(1352);const auto put=[&](unsigned at,std::uint64_t value,unsigned count){for(unsigned i=0;i<count;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(i*8));};
    put(0,interface_luid(item),8);put(8,item.index,4);const auto guid=interface_guid(item);std::copy(guid.begin(),guid.end(),bytes.begin()+12);
    const auto name=utf16_bytes(utf8_to_utf16(item.name).substr(0,256));std::copy(name.begin(),name.end(),bytes.begin()+28);
    const auto description=utf16_bytes(utf8_to_utf16(item.description.empty()?item.name:item.description).substr(0,256));std::copy(description.begin(),description.end(),bytes.begin()+542);
    put(1056,item.physical.size(),4);std::copy(item.physical.begin(),item.physical.end(),bytes.begin()+1060);
    // 無永久 MAC 的可靠查詢時保留未知，不以目前的隨機 MAC 偽造。
    put(1124,item.mtu,4);put(1128,item.type,4);put(1132,item.type==131?1:0,4);put(1136,item.type==24?17:item.type==131?15:0,4);
    put(1144,item.type==24?1:item.type==131?3:2,4);put(1148,0,4);
    bytes[1152]=static_cast<std::uint8_t>((item.hardware?5:0)|(item.media_state==2?16:0));
    put(1156,item.status,4);put(1160,item.admin_status,4);put(1164,item.media_state,4);put(1184,1,4);
    {const auto network=network_guid(item);std::copy(network.begin(),network.end(),bytes.begin()+1168);}
    put(1192,item.speed,8);put(1200,item.speed,8);if(statistics)for(unsigned i=0;i<item.statistics.size();++i)put(1208+i*8,item.statistics[i],8);return bytes;
}
// 常態收發只需要位址的固定欄位。只有對外傳回可變長度時才配置向量。
std::array<std::uint8_t,28> socket_ip_bytes(const sockaddr* value) {
    std::array<std::uint8_t,28> result{};
    if (!value) return result;
    if (value->sa_family==AF_INET) {result[0]=2;std::memcpy(result.data()+4,&reinterpret_cast<const sockaddr_in*>(value)->sin_addr,4);}
    else if (value->sa_family==AF_INET6) {
        result[0]=23;const auto* address=reinterpret_cast<const sockaddr_in6*>(value);
        std::memcpy(result.data()+8,&address->sin6_addr,16);std::memcpy(result.data()+24,&address->sin6_scope_id,4);
    }
    return result;
}
std::vector<std::uint8_t> socket_bytes(const sockaddr* value) {
    const auto bytes=socket_ip_bytes(value);
    if(!bytes[0])return {};
    return {bytes.begin(),bytes.begin()+(bytes[0]==2?16:28)};
}
// 宿主核心（KAME）把連結本機／介面本機範圍的 IPv6 位址的 scope 放在位址第 2～3 位元組；Windows SOCKADDR_IN6 位元組改放 sin6_scope_id。
void clear_embedded_scope(std::vector<std::uint8_t>& bytes){
    if(bytes.size()<28 || bytes[0]!=23)return;
    const bool scoped=(bytes[8]==0xfe && (bytes[9]&0xc0)==0x80) || (bytes[8]==0xff && ((bytes[9]&15)==1 || (bytes[9]&15)==2));
    if(!scoped || (!bytes[10] && !bytes[11]))return;
    const auto scope=static_cast<std::uint32_t>(bytes[10])<<8|bytes[11];bytes[10]=bytes[11]=0;
    if(!bytes[24] && !bytes[25] && !bytes[26] && !bytes[27])for(unsigned i=0;i<4;++i)bytes[24+i]=static_cast<std::uint8_t>(scope>>(8*i));
}
std::optional<std::vector<std::uint8_t>> ipv4_snapshot(){
    ifaddrs* list=nullptr;if(::getifaddrs(&list))return {};
    struct Free {ifaddrs* p;~Free(){::freeifaddrs(p);}} cleanup{list};
    std::set<std::vector<std::uint8_t>> entries;
    for(auto* p=list;p;p=p->ifa_next){
        if(!p->ifa_name || !p->ifa_addr || p->ifa_addr->sa_family!=AF_INET)continue;
        std::vector<std::uint8_t> value(p->ifa_name,p->ifa_name+std::strlen(p->ifa_name));value.push_back(0);
        for(const auto* at:{p->ifa_addr,p->ifa_netmask}){auto bytes=socket_bytes(at);value.insert(value.end(),bytes.begin(),bytes.end());}
        entries.insert(std::move(value));
    }
    std::vector<std::uint8_t> result;for(const auto& e:entries){for(unsigned i=0;i<4;++i)result.push_back(static_cast<std::uint8_t>(e.size()>>(i*8)));result.insert(result.end(),e.begin(),e.end());}return result;
}
// 宿主網路設定變更：configd 於介面、位址、路由或 DNS 變更時發出此通知；
// notify_check 只讀共享記憶體不進核心，可在每次查詢時核對。無法登錄時每次查詢都視為已變更。
std::uint64_t host_network_generation() {
    static std::mutex lock;
    const std::lock_guard guard(lock);
#if defined(__APPLE__)
    static int token=NOTIFY_TOKEN_INVALID;
    static const bool registered=::notify_register_check("com.apple.system.config.network_change",&token)==NOTIFY_STATUS_OK;
    static std::uint64_t generation=0;
    int changed=1;
    if(!registered || ::notify_check(token,&changed)!=NOTIFY_STATUS_OK || changed)++generation;
    return generation;
#else
    static std::uint64_t generation=0;return ++generation;
#endif
}
// 介面統計、速率與最後變更時間：快照重用期間仍按需重讀，計數器不會停留在擷取當下。
void refresh_interface_statistics(std::vector<NetworkInterface>& interfaces) {
#if defined(__APPLE__)
    // NET_RT_IFLIST2 提供 if_data64；非 platform binary 的 byte 計數仍受
    // 核心 ALIGN_BYTES 的 1 KiB／32-bit 限制，忠實保留宿主快照。
    int mib[]={CTL_NET,PF_ROUTE,0,0,NET_RT_IFLIST2,0};std::size_t required=0;
    timeval boot{};std::size_t boot_size=sizeof(boot);
    const bool has_boot=::sysctlbyname("kern.boottime",&boot,&boot_size,nullptr,0)==0;
    if(::sysctl(mib,6,nullptr,&required,nullptr,0)==0 && required<=16*1024*1024){
        std::vector<std::uint8_t> data(required);if(::sysctl(mib,6,data.data(),&required,nullptr,0)==0){
            for(std::size_t at=0;at+4<=required;){std::uint16_t length=0;std::memcpy(&length,data.data()+at,2);if(length<4 || length>required-at)break;
                if(data[at+3]==RTM_IFINFO2 && length>=sizeof(if_msghdr2)){if_msghdr2 info{};std::memcpy(&info,data.data()+at,sizeof(info));
                    const auto found=std::find_if(interfaces.begin(),interfaces.end(),[&](const auto& p){return p.index==info.ifm_index;});
                    if(found!=interfaces.end()){auto& item=*found;const auto& d=info.ifm_data;item.statistics_available=true;item.speed=d.ifi_baudrate;auto& s=item.statistics;
                        if(d.ifi_type)item.type=d.ifi_type;
                        item.hardware=item.type==6 || item.type==71;
                        if(has_boot && d.ifi_lastchange.tv_sec>=boot.tv_sec){
                            // XNU 只在秒數加上 boottime_sec()；微秒仍是開機後的時間。
                            const auto elapsed=(static_cast<std::int64_t>(d.ifi_lastchange.tv_sec)-boot.tv_sec)*100+
                                static_cast<std::int64_t>(d.ifi_lastchange.tv_usec)/10000;
                            item.last_change=static_cast<std::uint32_t>(std::max<std::int64_t>(0,elapsed));
                        }
                        s[0]=d.ifi_ibytes;s[1]=d.ifi_ipackets>=d.ifi_imcasts?d.ifi_ipackets-d.ifi_imcasts:0;s[2]=d.ifi_imcasts;s[3]=d.ifi_iqdrops;s[4]=d.ifi_ierrors;s[5]=d.ifi_noproto;
                        s[9]=d.ifi_obytes;s[10]=d.ifi_opackets>=d.ifi_omcasts?d.ifi_opackets-d.ifi_omcasts:0;s[11]=d.ifi_omcasts;s[12]=static_cast<std::uint64_t>(std::max(0,info.ifm_snd_drops));s[13]=d.ifi_oerrors;s[17]=static_cast<std::uint64_t>(std::max(0,info.ifm_snd_len));
                    }
                }at+=length;
            }
        }
    }
#endif
}
// macOS 的 IPv6 任播標記屬於個別位址；同一張介面可同時有單播與任播。
using NativeAnycast=std::map<std::string,std::set<std::vector<std::uint8_t>>,std::less<>>;
using NativeDadStates=std::map<std::pair<std::string,std::vector<std::uint8_t>>,unsigned>;
thread_local NativeDadStates native_dad_states;
const NativeAnycast* native_anycast(std::uint64_t generation,const ifaddrs* list=nullptr){
    struct Cache{std::optional<std::uint64_t> generation;NativeAnycast addresses;};
    static thread_local Cache cache;
    if(!list && cache.generation==generation)return &cache.addresses;
    NativeAnycast result;NativeDadStates dad;
#if defined(__APPLE__)
    ifaddrs* owned=nullptr;
    if(!list){if(::getifaddrs(&owned))return nullptr;list=owned;}
    struct Release{ifaddrs* p;~Release(){if(p)::freeifaddrs(p);}} release{owned};
    const int fd=::socket(AF_INET6,SOCK_DGRAM,0);
    struct Close{int fd;~Close(){if(fd>=0)::close(fd);}} close{fd};
    for(const auto* entry=list;entry;entry=entry->ifa_next){
        if(!entry->ifa_addr || entry->ifa_addr->sa_family!=AF_INET6 || !entry->ifa_name)continue;
        in6_ifreq req{};std::strncpy(req.ifr_name,entry->ifa_name,sizeof(req.ifr_name)-1);
        std::memcpy(&req.ifr_ifru.ifru_addr,entry->ifa_addr,sizeof(sockaddr_in6));
        if(fd<0)return nullptr;
        if(::ioctl(fd,SIOCGIFAFLAG_IN6,&req)){
            if(errno==EADDRNOTAVAIL || errno==ENXIO || errno==ENODEV)continue;
            return nullptr;
        }
        const auto flags=req.ifr_ifru.ifru_flags6;
        auto address=socket_bytes(entry->ifa_addr);clear_embedded_scope(address);
        if(flags&(IN6_IFF_DUPLICATED|IN6_IFF_TENTATIVE|IN6_IFF_DEPRECATED))
            dad[{entry->ifa_name,address}]=(flags&IN6_IFF_DUPLICATED)?2u:(flags&IN6_IFF_TENTATIVE)?1u:3u;
        if(req.ifr_ifru.ifru_flags6&IN6_IFF_ANYCAST){
            auto bytes=socket_bytes(entry->ifa_addr);clear_embedded_scope(bytes);
            result[entry->ifa_name].insert(std::move(bytes));
        }
    }
#endif
    native_dad_states=std::move(dad);cache.addresses=std::move(result);cache.generation=generation;return &cache.addresses;
}
bool capture(NetworkConfiguration& result) {
    startup_profile::Scope phase("network_startup","capture",true);
    const auto generation=host_network_generation();
    ifaddrs* list=nullptr;if (::getifaddrs(&list)!=0) return false;
    struct FreeList {ifaddrs* value;~FreeList(){::freeifaddrs(value);}} cleanup{list};
    const auto* anycast=native_anycast(generation,list);
    std::map<std::string,NetworkInterface> interfaces;
    const auto control=::socket(AF_INET,SOCK_DGRAM,0);
    struct CloseSocket {int value;~CloseSocket(){if(value>=0)::close(value);}} socket{control};
    for (auto* entry=list;entry;entry=entry->ifa_next) {
        if (!entry->ifa_name || !entry->ifa_addr) continue;
        const auto [position,inserted]=interfaces.try_emplace(entry->ifa_name);
        auto& item=position->second;
        if(inserted){
            item.name=entry->ifa_name;item.index=::if_nametoindex(entry->ifa_name);
            ifreq request{};std::strncpy(request.ifr_name,entry->ifa_name,sizeof(request.ifr_name)-1);
            if(control>=0 && ::ioctl(control,SIOCGIFMTU,&request)==0 && request.ifr_mtu>0)item.mtu=static_cast<std::uint32_t>(request.ifr_mtu);
        }
        item.type=entry->ifa_flags&IFF_LOOPBACK?24U:entry->ifa_flags&IFF_POINTOPOINT?131U:6U;
        item.admin_status=entry->ifa_flags&IFF_UP?1U:2U;item.media_state=entry->ifa_flags&IFF_RUNNING?1U:2U;
        item.status=item.admin_status==1 && item.media_state==1?1U:2U;item.multicast=(entry->ifa_flags&IFF_MULTICAST)!=0;item.hardware=item.type==6;

        auto bytes=socket_bytes(entry->ifa_addr);
        if (!bytes.empty()) {
            if(bytes[0]==23 && anycast){
                const auto it=anycast->find(item.name);
                if(it!=anycast->end()){
                    auto canonical=bytes;clear_embedded_scope(canonical);
                    if(it->second.contains(canonical))continue;
                }
            }
            clear_embedded_scope(bytes);
            const auto mask=socket_bytes(entry->ifa_netmask);unsigned prefix=0;
            if (!mask.empty()) {
                const auto begin=bytes[0]==2?4U:8U,end=bytes[0]==2?8U:24U;bool ended=false;
                for (unsigned i=begin;i<end && !ended;++i) for (int bit=7;bit>=0;--bit) {if (!(mask[i]&(1U<<bit))) {ended=true;break;}++prefix;}
            }
            item.addresses.push_back({std::move(bytes),static_cast<std::uint8_t>(prefix)});
        }
#if defined(__APPLE__)
        if (entry->ifa_addr->sa_family==AF_LINK) {
            const auto* link=reinterpret_cast<const sockaddr_dl*>(entry->ifa_addr);const auto* address=reinterpret_cast<const std::uint8_t*>(LLADDR(link));
            item.physical.assign(address,address+std::min<unsigned>(8,link->sdl_alen));
        }
#else
        if (entry->ifa_addr->sa_family==AF_PACKET) {
            const auto* link=reinterpret_cast<const sockaddr_ll*>(entry->ifa_addr);item.physical.assign(link->sll_addr,link->sll_addr+std::min<unsigned>(8,link->sll_halen));
        }
#endif
    }
    NetworkConfiguration snapshot;
    for (auto& [name,item]:interfaces) {(void)name;if(item.index)snapshot.interfaces.push_back(std::move(item));}
    refresh_interface_statistics(snapshot.interfaces);
    bool dns_captured=false;
    snapshot.metadata_available=iphelper::capture_metadata(snapshot,&dns_captured);
    // SystemConfiguration 的 DNS 陣列原本會取代 resolver 結果（含空陣列）。
    // 只有沒有有效陣列時才讀 resolver，保留缺少／失敗時的原回退行為。
    if(!dns_captured){
    {startup_profile::Scope resolver_phase("network_startup","resolver",true);
    struct __res_state resolver{};
    if (::res_ninit(&resolver)==0) {
#if defined(__APPLE__)
        std::array<res_sockaddr_union,16> servers{};const auto count=::res_getservers(&resolver,servers.data(),static_cast<int>(servers.size()));
        for (int i=0;i<std::min<int>(count,static_cast<int>(servers.size()));++i) {auto bytes=socket_bytes(reinterpret_cast<const sockaddr*>(&servers[static_cast<std::size_t>(i)]));if(!bytes.empty())snapshot.dns.push_back(std::move(bytes));}
        ::res_ndestroy(&resolver);
#else
        for (int i=0;i<resolver.nscount;++i) {auto bytes=socket_bytes(reinterpret_cast<const sockaddr*>(&resolver.nsaddr_list[i]));if(!bytes.empty())snapshot.dns.push_back(std::move(bytes));}
        ::res_nclose(&resolver);
#endif
    }}
    }
    snapshot.captured=true;snapshot.host_generation=generation;result=std::move(snapshot);return true;
}
// 快照重用：宿主設定未變更時沿用先前擷取的介面、DNS 與 DHCP metadata，只在需要時重讀統計；
// 比較模式（external_io 關閉）維持只擷取一次，不讀宿主變更。
bool refresh_configuration(NetworkConfiguration& config,bool external_io,bool statistics,bool descriptions=false) {
    static const bool cached=[] {const auto* setting=std::getenv("X64ARM_NETWORK_SNAPSHOT_CACHE");return !setting || std::string_view(setting)!="0";}();
    const auto ensure_descriptions=[&]{if(descriptions && !config.descriptions_loaded){iphelper::capture_interface_descriptions(config);config.descriptions_loaded=true;}return true;};
    if(!cached)return ((external_io || !config.captured)?capture(config):true) && ensure_descriptions();
    if(!config.captured || (external_io && config.host_generation!=host_network_generation())){if(!capture(config))return false;}
    else if(statistics && external_io)refresh_interface_statistics(config.interfaces);
    return ensure_descriptions();
}
#if defined(__APPLE__)
// 路由訊息（rt_msghdr 與 RTAX_* 位址）轉成 MIB_IPFORWARD_ROW2（104 位元組）；GetBestRoute2 與 GetIpForwardTable2 共用。
// 前置位址依遮罩清除主機位元；有 RTF_GATEWAY 才填 NextHop，否則只填位址家族（未指定位址）。
std::uint32_t encode_route_row(const NetworkInterface& interface,const rt_msghdr& header,const std::array<sockaddr_storage,RTAX_MAX>& addresses,
                               std::uint8_t family,std::array<std::uint8_t,104>& row){
    const auto put=[&](std::size_t at,std::uint64_t value,unsigned count) {for(unsigned i=0;i<count;++i)row.at(at+i)=static_cast<std::uint8_t>(value>>(i*8));};
    auto prefix_address=socket_bytes(reinterpret_cast<const sockaddr*>(&addresses[RTAX_DST]));
    if(prefix_address.empty())return 13;
    clear_embedded_scope(prefix_address);
    std::copy(prefix_address.begin(),prefix_address.end(),row.begin()+12);
    const auto begin=family==2?4U:8U,total=family==2?32U:128U;
    unsigned prefix=header.rtm_flags&RTF_HOST?total:0;
    if(!(header.rtm_flags&RTF_HOST) && (static_cast<unsigned>(header.rtm_addrs)&RTA_NETMASK)) {
        // 路由遮罩的 sa_len 可短於完整位址（後續位元組視為 0）。
        const auto* mask=reinterpret_cast<const std::uint8_t*>(&addresses[RTAX_NETMASK]);const unsigned length=mask[0];bool ended=false;
        for(unsigned bit=0;bit<total;++bit) {
            const auto at=begin+bit/8;const bool set=at<length && (mask[at]&(0x80U>>(bit%8)))!=0;
            if(!set)ended=true;else if(ended)return 50;else ++prefix;
        }
    }
    for(unsigned bit=prefix;bit<total;++bit)row[12+begin+bit/8]&=static_cast<std::uint8_t>(~(0x80U>>(bit%8)));
    row[40]=static_cast<std::uint8_t>(prefix);row[44]=family;
    if(header.rtm_flags&RTF_GATEWAY) {
        auto gateway=socket_bytes(reinterpret_cast<const sockaddr*>(&addresses[RTAX_GATEWAY]));
        if(!gateway.empty() && gateway[0]==family){clear_embedded_scope(gateway);std::copy(gateway.begin(),gateway.end(),row.begin()+44);}
    }
    put(0,(std::uint64_t{interface.type}<<48)|(std::uint64_t{interface.index}<<24),8);put(8,interface.index,4);
    row[72]=static_cast<std::uint8_t>(prefix);
    const auto expiry=header.rtm_rmx.rmx_expire;
    const auto lifetime=expiry?static_cast<std::uint32_t>(std::max<std::int64_t>(0,static_cast<std::int64_t>(expiry)-std::time(nullptr))):UINT32_MAX;
    put(76,lifetime,4);put(80,lifetime,4);put(84,header.rtm_rmx.rmx_hopcount,4);
    put(88,header.rtm_flags&RTF_GATEWAY?header.rtm_flags&RTF_STATIC?3U:1U:2U,4);
    row[92]=interface.type==24;row[95]=!expiry;put(100,header.rtm_flags&RTF_GATEWAY?0U:1U,4);
    return 0;
}
#endif
NetworkRoute query_route(const NetworkConfiguration& config,std::uint64_t luid,std::uint32_t index,
                         std::span<const std::uint8_t> source,std::span<const std::uint8_t> destination) {
    NetworkRoute result;
    if(luid) {
        const auto item=std::find_if(config.interfaces.begin(),config.interfaces.end(),[&](const auto& item){return ((std::uint64_t{item.type}<<48)|(std::uint64_t{item.index}<<24))==luid;});
        if(item==config.interfaces.end()){result.status=2;return result;}index=item->index;
    } else if(index && std::none_of(config.interfaces.begin(),config.interfaces.end(),[&](const auto& item){return item.index==index;})) {result.status=2;return result;}
    const auto family=destination[0];
    if((family!=2 && family!=23) || destination[1] || (!source.empty() && (source[0]!=family || source[1]))) {result.status=87;return result;}
#if defined(__APPLE__)
    const auto native_address=[&](std::span<const std::uint8_t> bytes) {
        sockaddr_storage value{};
        if(family==2) {auto& ip=reinterpret_cast<sockaddr_in&>(value);ip.sin_len=sizeof(ip);ip.sin_family=AF_INET;std::memcpy(&ip.sin_addr,bytes.data()+4,4);}
        else {auto& ip=reinterpret_cast<sockaddr_in6&>(value);ip.sin6_len=sizeof(ip);ip.sin6_family=AF_INET6;std::memcpy(&ip.sin6_addr,bytes.data()+8,16);std::memcpy(&ip.sin6_scope_id,bytes.data()+24,4);}
        return value;
    };
    const auto close=[](int* fd){if(*fd>=0)::close(*fd);delete fd;};
    const std::unique_ptr<int,decltype(close)> routing(new int(::socket(PF_ROUTE,SOCK_RAW,0)),close);
    if(*routing<0){result.status=50;return result;}
    timeval timeout{0,250000};::setsockopt(*routing,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
    rt_msghdr header{};header.rtm_type=RTM_GET;header.rtm_version=RTM_VERSION;header.rtm_seq=1;header.rtm_pid=::getpid();
    header.rtm_flags=RTF_UP|(index?RTF_IFSCOPE:0);header.rtm_index=static_cast<unsigned short>(index);header.rtm_addrs=RTA_DST|RTA_IFP;
    std::array<std::uint8_t,2048> bytes{};std::size_t used=sizeof(header);
    const auto append=[&](const void* value,std::size_t size){std::memcpy(bytes.data()+used,value,size);used+=(size+3)&~std::size_t{3};};
    auto target=native_address(destination);append(&target,reinterpret_cast<sockaddr*>(&target)->sa_len);
    sockaddr_dl link{};link.sdl_len=sizeof(link);link.sdl_family=AF_LINK;append(&link,sizeof(link));
    header.rtm_msglen=static_cast<unsigned short>(used);std::memcpy(bytes.data(),&header,sizeof(header));
    if(::write(*routing,bytes.data(),used)!=static_cast<ssize_t>(used)){result.status=errno==ESRCH?1168U:1231U;return result;}
    bool received=false;
    for(unsigned attempt=0;attempt<16;++attempt) {
        const auto count=::read(*routing,bytes.data(),bytes.size());
        if(count<0 && errno==EINTR)continue;
        if(count<static_cast<ssize_t>(sizeof(header)))break;
        std::memcpy(&header,bytes.data(),sizeof(header));
        if(header.rtm_seq!=1 || header.rtm_pid!=::getpid() || header.rtm_type!=RTM_GET)continue;
        if(header.rtm_errno || header.rtm_msglen>count || header.rtm_msglen<sizeof(header))break;
        received=true;break;
    }
    if(!received || (header.rtm_flags&(RTF_REJECT|RTF_BLACKHOLE))){result.status=1231;return result;}
    std::array<sockaddr_storage,RTAX_MAX> addresses{};std::size_t at=sizeof(header);
    for(unsigned i=0;i<RTAX_MAX;++i)if(static_cast<unsigned>(header.rtm_addrs)&(1U<<i)) {
        if(at+2>header.rtm_msglen){result.status=13;return result;}
        const auto size=bytes[at];const auto padded=size?(size+3U)&~3U:4U;
        if(at+padded>header.rtm_msglen || size>sizeof(sockaddr_storage)){result.status=13;return result;}
        std::memcpy(&addresses[i],bytes.data()+at,size);at+=padded;
    }
    const auto interface=std::find_if(config.interfaces.begin(),config.interfaces.end(),[&](const auto& item){return item.index==header.rtm_index;});
    if(interface==config.interfaces.end() || (index && index!=interface->index)){result.status=2;return result;}
    // UDP connect 僅查詢核心選出的本機來源位址，不傳送客體封包。
    const int af=family==2?AF_INET:AF_INET6;
    const std::unique_ptr<int,decltype(close)> probe(new int(::socket(af,SOCK_DGRAM,0)),close);
    if(*probe<0){result.status=50;return result;}
    const auto chosen=interface->index;
    if(::setsockopt(*probe,family==2?IPPROTO_IP:IPPROTO_IPV6,family==2?IP_BOUND_IF:IPV6_BOUND_IF,&chosen,sizeof(chosen))!=0){result.status=1231;return result;}
    if(!source.empty()) {const auto address=native_address(source);if(::bind(*probe,reinterpret_cast<const sockaddr*>(&address),reinterpret_cast<const sockaddr*>(&address)->sa_len)!=0){result.status=87;return result;}}
    if(family==2)reinterpret_cast<sockaddr_in&>(target).sin_port=htons(9);else reinterpret_cast<sockaddr_in6&>(target).sin6_port=htons(9);
    if(::connect(*probe,reinterpret_cast<const sockaddr*>(&target),reinterpret_cast<const sockaddr*>(&target)->sa_len)!=0){result.status=1231;return result;}
    sockaddr_storage selected{};socklen_t size=sizeof(selected);
    if(::getsockname(*probe,reinterpret_cast<sockaddr*>(&selected),&size)!=0){result.status=1231;return result;}
    auto selected_bytes=socket_bytes(reinterpret_cast<sockaddr*>(&selected));std::copy(selected_bytes.begin(),selected_bytes.end(),result.source.begin());
    result.status=encode_route_row(*interface,header,addresses,family,result.row);
#else
    (void)source;result.status=50;
#endif
    return result;
}
#include "windows_route_table.inc"
}
bool snapshot_network_configuration(NetworkConfiguration& result){return capture(result);}
bool WindowsServices::address_notification_waiting() const {
    return !mib_notifications_.empty() || std::any_of(address_notifications_.begin(),address_notifications_.end(),[](const auto& item){return item.second.pending;});
}
void WindowsServices::poll_address_notifications(GuestMemory& memory){
    if(!mib_notifications_.empty())poll_mib_notifications(memory);
    if(std::none_of(address_notifications_.begin(),address_notifications_.end(),[](const auto& item){return item.second.pending;}))return;
    const auto now=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    if(now<address_poll_time_)return;address_poll_time_=now+100;
    std::optional<std::vector<std::uint8_t>> addresses,routes;bool addresses_read=false,routes_read=false;
    for(auto& [handle,watch]:address_notifications_){
        (void)handle;if(!watch.pending)continue;
        auto& snapshot=watch.routes?routes:addresses;auto& read=watch.routes?routes_read:addresses_read;
        if(!read){snapshot=watch.routes?ipv4_route_snapshot():ipv4_unicast_snapshot();read=true;}
        if(!snapshot || watch.snapshot==*snapshot)continue;
        if(watch.persistent){
            watch.snapshot=*snapshot;
            if(const auto e=runtime_.wait_objects.find(watch.event);e!=runtime_.wait_objects.end())e->second.set_signal(true);
            runtime_.network.configuration->captured=false;runtime_.network.configuration->routes.clear();continue;
        }
        watch.pending=false;
        memory.store(GuestAddress{watch.overlapped},x86_?32:64,0);
        if(const auto e=runtime_.wait_objects.find(watch.event);e!=runtime_.wait_objects.end())e->second.set_signal(true);
        runtime_.network.configuration->captured=false;runtime_.network.configuration->routes.clear();
    }
}
// invoke_network_config 的描述項：登錄與處理函式放在同一個檔案（群組＝路由單位）。
std::span<const WindowsServiceDescriptor> network_config_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"iphlpapi.dll","GetAdaptersAddresses",5},{"iphlpapi.dll","GetExtendedTcpTable",6,0,0,60},{"iphlpapi.dll","GetTcpTable",3,0,0,4},{"iphlpapi.dll","GetExtendedUdpTable",6,0,0,60},{"iphlpapi.dll","GetUdpTable",3,0,0,4},{"iphlpapi.dll","GetUdp6Table",3,0,0,4},{"iphlpapi.dll","GetAdaptersInfo",2},{"iphlpapi.dll","GetAdapterOrderMap",0},
        {"iphlpapi.dll","GetNetworkParams",2},{"iphlpapi.dll","GetIpAddrTable",3},{"iphlpapi.dll","GetIpForwardTable",3},{"iphlpapi.dll","IpReleaseAddress",1},
        {"iphlpapi.dll","IpRenewAddress",1},{"iphlpapi.dll","GetIfEntry",1},{"iphlpapi.dll","GetIfTable",3},
        {"iphlpapi.dll","GetInterfaceInfo",2},
#define NETIO_INTERFACE(name,count) {"iphlpapi.dll",#name,count}, {"netio.sys",#name,count}
        NETIO_INTERFACE(ConvertInterfaceAliasToLuid,2),
        NETIO_INTERFACE(ConvertInterfaceGuidToLuid,2),
        NETIO_INTERFACE(ConvertInterfaceIndexToLuid,2),
        NETIO_INTERFACE(ConvertInterfaceLuidToAlias,3),
        NETIO_INTERFACE(ConvertInterfaceLuidToGuid,2),
        NETIO_INTERFACE(ConvertInterfaceLuidToIndex,2),
        NETIO_INTERFACE(ConvertInterfaceLuidToNameA,3),
        NETIO_INTERFACE(ConvertInterfaceLuidToNameW,3),
        NETIO_INTERFACE(ConvertInterfaceNameToLuidA,2),
        NETIO_INTERFACE(ConvertInterfaceNameToLuidW,2),
        NETIO_INTERFACE(if_indextoname,2),
        NETIO_INTERFACE(if_nametoindex,1),
        NETIO_INTERFACE(GetIfTable2,1),
        NETIO_INTERFACE(GetIfTable2Ex,2),
        NETIO_INTERFACE(GetIfEntry2,1),
        NETIO_INTERFACE(GetIfEntry2Ex,2),
        NETIO_INTERFACE(FreeMibTable,1),
        NETIO_INTERFACE(GetIfStackTable,1),
        NETIO_INTERFACE(GetInvertedIfStackTable,1),
        {"ndis.sys","NdisIfAddIfStackEntry",2,0,0,3},{"ndis.sys","NdisIfDeleteIfStackEntry",2,0,0,3},
        NETIO_INTERFACE(CreateAnycastIpAddressEntry,1),
        NETIO_INTERFACE(DeleteAnycastIpAddressEntry,1),
        NETIO_INTERFACE(GetAnycastIpAddressEntry,1),
        NETIO_INTERFACE(GetIpPathEntry,1),
        {"iphlpapi.dll","GetIpPathTable",2,0,0,1},{"netio.sys","GetIpPathTable",2,0,0,1},
        {"iphlpapi.dll","FlushIpPathTable",1,0,0,1},{"netio.sys","FlushIpPathTable",1,0,0,1},
        NETIO_INTERFACE(GetMulticastIpAddressEntry,1),
        {"iphlpapi.dll","GetMulticastIpAddressTable",2,0,0,1},{"netio.sys","GetMulticastIpAddressTable",2,0,0,1},
        {"iphlpapi.dll","GetAnycastIpAddressTable",2,0,0,1},{"netio.sys","GetAnycastIpAddressTable",2,0,0,1},
        NETIO_INTERFACE(CreateUnicastIpAddressEntry,1),
        NETIO_INTERFACE(SetUnicastIpAddressEntry,1),
        NETIO_INTERFACE(DeleteUnicastIpAddressEntry,1),
        {"iphlpapi.dll","AddIPAddress",5,0,0,7},{"iphlpapi.dll","DeleteIPAddress",1,0,0,1},
        NETIO_INTERFACE(GetUnicastIpAddressTable,2),
        NETIO_INTERFACE(GetUnicastIpAddressEntry,1),
        NETIO_INTERFACE(InitializeUnicastIpAddressEntry,1),
        NETIO_INTERFACE(InitializeIpInterfaceEntry,1),
        NETIO_INTERFACE(InitializeIpForwardEntry,1),
        NETIO_INTERFACE(CreateIpForwardEntry2,1),
        NETIO_INTERFACE(SetIpForwardEntry2,1),
        NETIO_INTERFACE(DeleteIpForwardEntry2,1),
        {"iphlpapi.dll","CreateIpForwardEntry",1},{"iphlpapi.dll","SetIpForwardEntry",1},{"iphlpapi.dll","DeleteIpForwardEntry",1},
        NETIO_INTERFACE(CreateIpNetEntry2,1),
        NETIO_INTERFACE(SetIpNetEntry2,1),
        NETIO_INTERFACE(DeleteIpNetEntry2,1),
        NETIO_INTERFACE(GetIpNetEntry2,1),
        NETIO_INTERFACE(ResolveIpNetEntry2,2),
        {"iphlpapi.dll","GetIpNetTable2",2,0,0,1},{"netio.sys","GetIpNetTable2",2,0,0,1},
        {"iphlpapi.dll","FlushIpNetTable2",2,0,0,3},{"netio.sys","FlushIpNetTable2",2,0,0,3},
        {"iphlpapi.dll","CreateIpNetEntry",1},{"iphlpapi.dll","SetIpNetEntry",1},
        {"iphlpapi.dll","DeleteIpNetEntry",1},{"iphlpapi.dll","FlushIpNetTable",1,0,0,1},
        {"netio.sys","GetBestInterface",2,0,0,1},{"netio.sys","GetBestInterfaceEx",2},
        {"netio.sys","GetBestRoute2",7,0,0,0x12},
#undef NETIO_INTERFACE
        {"iphlpapi.dll","ConvertLengthToIpv4Mask",2,0,0,1},{"iphlpapi.dll","ConvertIpv4MaskToLength",2,0,0,1},
        {"winhttp.dll","WinHttpGetIEProxyConfigForCurrentUser",1},{"winhttp.dll","WinHttpGetDefaultProxyConfiguration",1},
        {"winhttp.dll","WinHttpSetDefaultProxyConfiguration",1},{"iphlpapi.dll","GetBestRoute2",7,0,0,0x12},{"dhcpcsvc.dll","DhcpCApiInitialize",1},{"dhcpcsvc.dll","DhcpCApiCleanup",0},
        {"dhcpcsvc.dll","DhcpRegisterParamChange",6,1U<<4,0,0x1},{"dhcpcsvc.dll","DhcpDeRegisterParamChange",3,0,0,0x1},{"dhcpcsvc.dll","DhcpUndoRequestParams",4,0,0,0x1},
        {"dhcpcsvc.dll","McastApiStartup",1},{"dhcpcsvc.dll","McastApiCleanup",0},{"dhcpcsvc.dll","McastGenUID",1},{"dhcpcsvc.dll","McastEnumerateScopes",5,0,0,0x3},
        {"dhcpcsvc6.dll","Dhcpv6CApiInitialize",1},{"dhcpcsvc6.dll","Dhcpv6CApiCleanup",0},{"dhcpcsvc6.dll","Dhcpv6RequestParams",7,1U<<4,0,0x1},
        {"dhcpcsvc6.dll","Dhcpv6RequestPrefix",4},{"dhcpcsvc6.dll","Dhcpv6RenewPrefix",5,0,0,0x10},{"dhcpcsvc6.dll","Dhcpv6ReleasePrefix",3},
        {"dhcpcsvc.dll","McastRequestAddress",5,0,0,0x1},{"dhcpcsvc.dll","McastRenewAddress",4,0,0,0x1},{"dhcpcsvc.dll","McastReleaseAddress",3,0,0,0x1},
        {"winhttp.dll","WinHttpReadProxySettings",7,0,0,0xc},{"winhttp.dll","WinHttpWriteProxySettings",3,0,0,2},
        {"winhttp.dll","WinHttpGetProxySettingsVersion",2},{"winhttp.dll","WinHttpFreeProxySettings",1},
        {"dhcpcsvc.dll","DhcpRequestParams",9,(1U<<4)|(1U<<5)},{"iphlpapi.dll","GetBestInterface",2,0,0,1},{"iphlpapi.dll","GetBestInterfaceEx",2},{"iphlpapi.dll","NotifyAddrChange",2},
        {"iphlpapi.dll","NotifyRouteChange",2},{"iphlpapi.dll","CancelIPChangeNotify",1},
        {"iphlpapi.dll","SendARP",4,0,0,3},{"iphlpapi.dll","GetIpNetTable",3,0,0,4},
    };return table;
}
#include "netio_stack.inc"
#include "netio_records.inc"
#include "netio_global_settings.inc"
#include "windows_ip_neighbors.inc"
#include "netio_interface_settings.inc"
#include "netio_forward.inc"
#include "netio_paths.inc"
#include "netio_anycast.inc"
#include "netio_unicast.inc"
#include "netio_multicast.inc"
#include "windows_ip_neighbor_calls.inc"
std::uint32_t WindowsServices::publish_mib_table(GuestState& state,GuestMemory& memory,std::uint64_t output,
                                                 std::size_t count,std::span<const std::uint8_t> rows,unsigned row_offset){
    const auto base=allocate_heap(memory,row_offset+rows.size());
    if(!base)return 8;
    try{
        memory.store(GuestAddress{base},row_offset==4?32:64,count);
        if(!rows.empty())memory.write(GuestAddress{base+row_offset},rows);
        runtime_.network.addresses.insert(base);
        memory.store(GuestAddress{output},x86_?32:64,base);
    }catch(...){
        runtime_.network.addresses.erase(base);
        (void)free_heap(memory,base,state);
        throw;
    }
    return 0;
}
std::optional<std::uint32_t> WindowsServices::invoke_network_config(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    const WindowsCall arg(state,memory,service);std::uint64_t result=0;
    if(service.symbol=="SendARP" || service.symbol.find("IpNet")!=std::string_view::npos)
        return invoke_ip_neighbor(state,memory,service);
    if(service.symbol=="ConvertLengthToIpv4Mask" || service.symbol=="ConvertIpv4MaskToLength"){
        try {
            if(!arg(1))result=87;
            else if(service.symbol=="ConvertLengthToIpv4Mask"){
                const auto length=static_cast<std::uint32_t>(arg(0));
                memory.store(GuestAddress{arg(1)},32,x64arm_ipv4_mask(length));
                if(length>32)result=87;
            }else {
                const auto length=x64arm_ipv4_length(static_cast<std::uint32_t>(arg(0)));
                if(length==UINT32_MAX)result=87;else memory.store(GuestAddress{arg(1)},8,length);
            }
        }catch(const MemoryFault&){result=87;}
        arg.return_to(state,result);return std::nullopt;
    }
    if(service.symbol=="GetExtendedTcpTable" || service.symbol=="GetTcpTable"){arg.return_to(state,tcp_table_call(memory,arg,service.symbol));return std::nullopt;}
    if(service.symbol=="GetExtendedUdpTable" || service.symbol=="GetUdpTable" || service.symbol=="GetUdp6Table"){arg.return_to(state,udp_table_call(memory,arg,service.symbol));return std::nullopt;}
    if(service.family=="dhcpcsvc.dll"){
        struct Error {std::uint32_t code;};const auto require=[](bool ok,std::uint32_t code=87){if(!ok)throw Error{code};};
        try {
            if(service.symbol=="DhcpCApiInitialize"){require(arg(0));memory.check(GuestAddress{arg(0)},4,Access::Write);require(runtime_.dhcp_startups<UINT32_MAX,8);++runtime_.dhcp_startups;memory.store(GuestAddress{arg(0)},32,2);}
            else if(service.symbol=="DhcpCApiCleanup"){if(runtime_.dhcp_startups)--runtime_.dhcp_startups;}
            else if(service.symbol=="DhcpRegisterParamChange" || service.symbol=="DhcpDeRegisterParamChange" || service.symbol=="DhcpUndoRequestParams"){
                // DHCP 用戶端 API v2 的參數變更只提供事件通知（DHCPCAPI_REGISTER_HANDLE_EVENT）：事件由本 API 建立，DhcpDeRegisterParamChange 解除登錄並關閉它。
                // 宿主的 DHCP 用戶端沒有選項層級的變更通知，以 IPv4 單播位址設定的變化（租約取得、更新或改變）近似參數變更，沿用 NotifyAddrChange 的共用輪詢；
                // 位址不變而只有選項改變時不會觸發。持續性要求（DHCPCAPI_REQUEST_PERSISTENT）在 DhcpRequestParams 不受支援，
                // 因此不會有可復原的持續性要求，DhcpUndoRequestParams 驗證引數後即完成。
                require(runtime_.dhcp_startups!=0,5023);const auto flags=static_cast<std::uint32_t>(arg(0));require(!arg(1));
                const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
                if(service.symbol=="DhcpDeRegisterParamChange"){
                    require(!flags && arg(2));
                    const auto found=std::find_if(address_notifications_.begin(),address_notifications_.end(),[&](const auto& p){return p.second.persistent && p.second.event==arg(2);});
                    require(found!=address_notifications_.end());address_notifications_.erase(found);
                    (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{arg(2)});
                }else if(service.symbol=="DhcpUndoRequestParams"){
                    // AdapterName 已不使用，但仍須少於 256 個字元；RequestIdStr 須是可列印字串，不可含逗號、反斜線或冒號。
                    require(!flags && arg(3));if(arg(2))require(read_utf16(memory,GuestAddress{arg(2)},256).size()<256);
                    const auto id=read_utf16(memory,GuestAddress{arg(3)},256);
                    require(!id.empty() && std::none_of(id.begin(),id.end(),[](char16_t c){return c<0x20 || c==0x7f || c==u',' || c==u'\\' || c==u':';}));
                }else{
                    // (Flags, Reserved, AdapterName, ClassId（保留，須為 NULL）, DHCPCAPI_PARAMS_ARRAY Params（以值傳遞）, LPHANDLE Handle)
                    require(flags==1 && arg(2) && !arg(3) && arg(5));
                    const auto name=read_utf16(memory,GuestAddress{arg(2)},256);require(!name.empty() && name.size()<256);
                    const auto count=x86_?static_cast<std::uint32_t>(arg(4)):static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)},32));
                    const auto pointer=x86_?arg(4)>>32:memory.load(GuestAddress{arg(4)+8},64);require(count<=255 && (!count || pointer));
                    for(std::uint32_t i=0;i<count;++i)require(memory.load(GuestAddress{pointer+i*(x86_?20U:32U)+4},32)<=255); // DHCPCAPI_PARAMS.OptionId（x86 20／x64 32 位元組）
                    memory.check(GuestAddress{arg(5)},unit,Access::Write);require(address_notifications_.size()<1024,8);
                    if(!runtime_.network.external_io)throw HostCallFault("compare 不支援原生網路變更監聽");
                    const auto snapshot=ipv4_unicast_snapshot();require(snapshot.has_value(),232);
                    const auto event=nested_service(state,memory,"kernel32.dll","CreateEventW",{0,0,0,0});require(event!=0,8);
                    address_notifications_[next_address_notification_++]={0,event,*snapshot,true,false,true};
                    memory.store(GuestAddress{arg(5)},bits,event);
                }
            }
            else if(service.symbol.starts_with("Mcast")){
                // MADCAP 用戶端（madcapcl.h）：未實作 RFC 2730 協定，視為網路上沒有 MADCAP 伺服器——範圍列舉為空，位址要求／更新／釋放等不到回應（ERROR_TIMEOUT）。
                // McastGenUID 產生 17 位元組（MCAST_CLIENT_ID_LEN）的隨機識別碼。
                const unsigned unit=x86_?4:8;
                if(service.symbol=="McastApiStartup"){
                    // Version 輸入要求的版本（0 表示自動協商為版本 1），輸出一律為 MCAST_API_CURRENT_VERSION（1）。
                    require(arg(0));const auto requested=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)},32));memory.check(GuestAddress{arg(0)},4,Access::Write);
                    memory.store(GuestAddress{arg(0)},32,1);require(requested<=1,50);require(runtime_.mcast_startups<UINT32_MAX,1450);++runtime_.mcast_startups;
                }else if(service.symbol=="McastApiCleanup"){if(runtime_.mcast_startups)--runtime_.mcast_startups;}
                else if(service.symbol=="McastGenUID"){
                    require(arg(0));const auto buffer=memory.load(GuestAddress{arg(0)},static_cast<std::uint8_t>(unit*8));
                    const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+unit},32));require(buffer && length>=17);
                    memory.check(GuestAddress{arg(0)+unit},4,Access::Write);memory.check(GuestAddress{buffer},17,Access::Write);
                    require(fill_random(memory,buffer,17),31);memory.store(GuestAddress{arg(0)+unit},32,17);
                }else{
                    require(runtime_.mcast_startups!=0,21); // ERROR_NOT_READY：尚未呼叫 McastApiStartup
                    const auto family=static_cast<std::uint16_t>(arg(0));require(family==2 || family==23);
                    if(service.symbol=="McastEnumerateScopes"){
                        // (AddrFamily, ReQuery, pScopeList, pScopeLen, pScopeCount)：pScopeList 為 NULL 時只回報所需大小。
                        require(arg(3));memory.check(GuestAddress{arg(3)},4,Access::Write);if(arg(4))memory.check(GuestAddress{arg(4)},4,Access::Write);
                        memory.store(GuestAddress{arg(3)},32,0);if(arg(4))memory.store(GuestAddress{arg(4)},32,0);
                    }else{
                        // MCAST_CLIENT_UID 必須是已產生的識別碼；MCAST_LEASE_REQUEST（x86 40／x64 48 位元組）的 AddrCount 不可小於 MinAddrCount。
                        require(arg(1));const auto uid=memory.load(GuestAddress{arg(1)},static_cast<std::uint8_t>(unit*8));
                        const auto uid_length=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+unit},32));require(uid && uid_length);memory.check(GuestAddress{uid},uid_length,Access::Read);
                        const bool request=service.symbol=="McastRequestAddress";const unsigned lease=request?3U:2U;
                        if(request){require(arg(2));memory.check(GuestAddress{arg(2)},48,Access::Read);}
                        require(arg(lease));memory.check(GuestAddress{arg(lease)},x86_?40U:48U,Access::Read);
                        const auto minimum=memory.load(GuestAddress{arg(lease)+32},16),wanted=memory.load(GuestAddress{arg(lease)+34},16);
                        require(service.symbol=="McastReleaseAddress" || (wanted && minimum<=wanted));
                        if(service.symbol!="McastReleaseAddress"){
                            // MCAST_LEASE_RESPONSE：呼叫端配置 pAddrBuf（x86 位移 28／x64 32）。
                            require(arg(lease+1));memory.check(GuestAddress{arg(lease+1)},x86_?32U:40U,Access::Write);
                            require(memory.load(GuestAddress{arg(lease+1)+(x86_?28U:32U)},static_cast<std::uint8_t>(unit*8))!=0);
                        }
                        throw Error{1460};
                    }
                }
            }
            else {
                require(runtime_.dhcp_startups!=0,5023);require(static_cast<std::uint32_t>(arg(0))==2 && !arg(1) && !arg(8),static_cast<std::uint32_t>(arg(0))&1?50:87);require(arg(2) && arg(7));
                const auto name=utf16_to_utf8(read_utf16(memory,GuestAddress{arg(2)},256));require(!name.empty() && name.size()<256);const unsigned unit=x86_?4:8,bits=x86_?32:64;
                struct Param {std::uint64_t record;std::uint8_t option;bool vendor;};std::vector<Param> received;std::map<std::uint8_t,std::vector<std::uint8_t>> send;std::vector<std::uint8_t> vendor_send,class_id,requested;
                const auto array=[&](unsigned index,bool output){const auto value=arg(index);const auto count=x86_?static_cast<std::uint32_t>(value):memory.load(GuestAddress{value},32);const auto pointer=x86_?value>>32:memory.load(GuestAddress{value+8},64);require(count<=255 && (!count || pointer));const unsigned stride=x86_?20:32;
                    for(std::uint32_t i=0;i<count;++i){const auto at=pointer+i*stride;const auto flags=memory.load(GuestAddress{at},32),option=memory.load(GuestAddress{at+4},32),vendor=memory.load(GuestAddress{at+8},32);const auto data=memory.load(GuestAddress{at+(x86_?12:16)},static_cast<std::uint8_t>(bits)),size=memory.load(GuestAddress{at+(x86_?16:24)},32);require(!flags && option>0 && option<255 && vendor<=1);
                        if(output){require(!data && !size);memory.check(GuestAddress{at+(x86_?12:16)},x86_?8:16,Access::Write);received.push_back({at,static_cast<std::uint8_t>(option),vendor!=0});requested.push_back(vendor?43:static_cast<std::uint8_t>(option));}
                        else {require(size<=255 && (!size || data));std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));memory.read(GuestAddress{data},bytes);if(vendor){require(vendor_send.size()+2+bytes.size()<=255);vendor_send.push_back(static_cast<std::uint8_t>(option));vendor_send.push_back(static_cast<std::uint8_t>(size));vendor_send.insert(vendor_send.end(),bytes.begin(),bytes.end());}else{require(option!=53 && option!=54 && option!=55 && option!=57 && option!=61);require(!send.contains(static_cast<std::uint8_t>(option)));send[static_cast<std::uint8_t>(option)]=std::move(bytes);}}
                    }};array(4,false);array(5,true);if(!vendor_send.empty()){require(!send.contains(43));send[43]=vendor_send;}
                if(arg(3)){const auto flags=memory.load(GuestAddress{arg(3)},32),size=memory.load(GuestAddress{arg(3)+unit*2},32),pointer=memory.load(GuestAddress{arg(3)+unit},static_cast<std::uint8_t>(bits));require(!flags && size<=255 && (!size || pointer));class_id.resize(static_cast<std::size_t>(size));memory.read(GuestAddress{pointer},class_id);require(!send.contains(60));}
                const auto capacity=memory.load(GuestAddress{arg(7)},32);memory.check(GuestAddress{arg(7)},4,Access::Write);if(!runtime_.network.external_io)throw HostCallFault("compare 不允許原生 DHCP 查詢");auto& config=*runtime_.network.configuration;require(capture(config),232);require(config.metadata_available,50);
                const auto adapter=std::find_if(config.interfaces.begin(),config.interfaces.end(),[&](const auto& item){if(item.name==name)return true;const auto guid=interface_guid(item);char text[39];std::snprintf(text,sizeof(text),"{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x}",guid[3],guid[2],guid[1],guid[0],guid[5],guid[4],guid[7],guid[6],guid[8],guid[9],guid[10],guid[11],guid[12],guid[13],guid[14],guid[15]);std::string normalized=name;std::transform(normalized.begin(),normalized.end(),normalized.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});return normalized==text;});require(adapter!=config.interfaces.end(),1168);require(adapter->dhcp_enabled,232);auto options=adapter->dhcp_options;
                const auto vendor_options=[](const auto& options){std::map<std::uint8_t,std::vector<std::uint8_t>> values;const auto found=options.find(43);if(found==options.end())return values;const auto& bytes=found->second;for(std::size_t at=0;at<bytes.size();){const auto code=bytes[at++];if(!code)continue;if(code==255)break;if(at>=bytes.size() || bytes[at]>bytes.size()-at-1)throw Error{13};const auto size=bytes[at++];auto& value=values[code];value.insert(value.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at),bytes.begin()+static_cast<std::ptrdiff_t>(at+size));at+=size;}return values;};auto vendor=vendor_options(options);
                if(!send.empty() || !class_id.empty() || std::any_of(received.begin(),received.end(),[&](const auto& item){return !(item.vendor?vendor:options).contains(item.option);})){std::sort(requested.begin(),requested.end());requested.erase(std::unique(requested.begin(),requested.end()),requested.end());const auto status=iphelper::dhcp_inform(*adapter,requested,send,class_id,options);require(status==0,status);vendor=vendor_options(options);}
                std::size_t needed=0;for(const auto& item:received){const auto& values=item.vendor?vendor:options;const auto found=values.find(item.option);if(found!=values.end())needed+=found->second.size();}require(needed<=output_limit,8);memory.store(GuestAddress{arg(7)},32,needed);require(needed<=capacity && (!needed || arg(6)),234);if(needed)memory.check(GuestAddress{arg(6)},needed,Access::Write);std::size_t offset=0;
                for(const auto& item:received){const auto& values=item.vendor?vendor:options;const auto found=values.find(item.option);const auto size=found==values.end()?0:found->second.size();memory.store(GuestAddress{item.record+(x86_?12:16)},static_cast<std::uint8_t>(bits),size?arg(6)+offset:0);memory.store(GuestAddress{item.record+(x86_?16:24)},32,size);if(size){memory.write(GuestAddress{arg(6)+offset},found->second);offset+=size;}}
            }
        }catch(const Error& error){result=error.code;}catch(const MemoryFault&){result=87;}catch(const std::invalid_argument&){result=87;}catch(const std::bad_alloc&){result=8;}
        arg.return_to(state,result);return std::nullopt;
    }
    if(service.family=="dhcpcsvc6.dll"){
        // DHCPv6 用戶端 API：參數查詢以真正的 Information-Request（無狀態 DHCPv6）取得，前置碼委派以 Solicit／Advertise／Request／Reply、
        // Renew 或 Rebind、Release 與伺服器交換（RFC 8415）。用戶端 DUID 為介面 MAC 的 DUID-LL。限制：沒有宿主 DHCPv6 租約的快取可讀，
        // forceNewInform 為 FALSE 時也一律送出新的查詢；前置碼委派的 classId 只驗證（文件說明不支援 User Class）；回應等待最多 3 秒。
        struct Error {std::uint32_t code;};const auto require=[](bool ok,std::uint32_t code=87){if(!ok)throw Error{code};};
        const auto& symbol=service.symbol;const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
        try{
            if(symbol=="Dhcpv6CApiInitialize"){
                if(arg(0)){memory.check(GuestAddress{arg(0)},4,Access::Write);memory.store(GuestAddress{arg(0)},32,1);}
                if(runtime_.dhcpv6_startups<UINT32_MAX)++runtime_.dhcpv6_startups;
            }else if(symbol=="Dhcpv6CApiCleanup"){if(runtime_.dhcpv6_startups)--runtime_.dhcpv6_startups;}
            else{
                const bool params=symbol=="Dhcpv6RequestParams";if(params)require(!arg(1));
                const unsigned name_at=params?2U:0U,class_at=params?3U:1U;require(arg(name_at));
                auto name=utf16_to_utf8(read_utf16(memory,GuestAddress{arg(name_at)},256));
                // adapterName 為 {xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}；格式錯誤回 ERROR_INVALID_NAME。
                const bool guid_form=name.size()==38 && name.front()=='{' && name.back()=='}' && [&]{for(std::size_t i=1;i<37;++i){const auto c=static_cast<unsigned char>(name[i]);
                    if(i==9 || i==14 || i==19 || i==24){if(c!='-')return false;}else if(!std::isxdigit(c))return false;}return true;}();
                require(guid_form,123);std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
                std::vector<std::uint8_t> class_id;
                if(arg(class_at)){ // DHCPV6CAPI_CLASSID｛Flags（須為 0）, Data, nBytesData｝
                    const auto flags=memory.load(GuestAddress{arg(class_at)},32),pointer=memory.load(GuestAddress{arg(class_at)+unit},bits),size=memory.load(GuestAddress{arg(class_at)+unit*2},32);
                    require(!flags && size<=255 && (!size || pointer));class_id.resize(static_cast<std::size_t>(size));if(size)memory.read(GuestAddress{pointer},class_id);
                }
                // 前置碼租約資訊（time_t 為 64 位元，x86 以 8 位元組對齊）：nPrefixes、prefixArray、iaid、T1、T2、MaxLeaseExpirationTime、LastRenewalTime、status、ServerId、ServerIdLen。
                const unsigned o_array=unit,o_iaid=2*unit,o_t1=x86_?16U:24U,o_status=o_t1+32,o_server=x86_?52U:64U,o_server_length=o_server+unit;
                const auto lease=params?0:arg(2);
                if(!params){require(lease);memory.check(GuestAddress{lease},x86_?64U:80U,Access::Read);}
                if(symbol=="Dhcpv6RequestPrefix" || symbol=="Dhcpv6RenewPrefix")require(arg(3));
                if(params){require(arg(5) && arg(6));memory.check(GuestAddress{arg(6)},4,Access::Write);}
                std::uint32_t capacity=0,iaid=0,server_capacity=0;std::uint64_t prefix_array=0,server_buffer=0;
                if(!params){
                    capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{lease},32));prefix_array=memory.load(GuestAddress{lease+o_array},bits);
                    iaid=static_cast<std::uint32_t>(memory.load(GuestAddress{lease+o_iaid},32));server_buffer=memory.load(GuestAddress{lease+o_server},bits);
                    server_capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{lease+o_server_length},32));
                    require(iaid && capacity<=64 && (!capacity || prefix_array) && server_capacity<=130 && (!server_capacity || server_buffer)); // DUID 最長 130 位元組（RFC 8415 第 11.1 節）
                    if(capacity)memory.check(GuestAddress{prefix_array},capacity*32U,Access::Read);
                }
                if(!runtime_.network.external_io)throw HostCallFault("compare 不允許原生 DHCPv6 交換");
                auto& config=*runtime_.network.configuration;require(capture(config),232);
                const auto adapter=std::find_if(config.interfaces.begin(),config.interfaces.end(),[&](const auto& item){const auto guid=interface_guid(item);char text[39];
                    std::snprintf(text,sizeof(text),"{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x}",guid[3],guid[2],guid[1],guid[0],guid[5],guid[4],guid[7],guid[6],guid[8],guid[9],guid[10],guid[11],guid[12],guid[13],guid[14],guid[15]);
                    return name==text;});
                require(adapter!=config.interfaces.end());require(adapter->physical.size()==6,50);
                // 訊息組成與解析（選項為 2 位元組代碼＋2 位元組長度，大端序）。
                const auto be=[](std::span<const std::uint8_t> b,std::size_t at,unsigned width){std::uint32_t v=0;for(unsigned i=0;i<width;++i)v=(v<<8)|b[at+i];return v;};
                const auto put_be=[](std::vector<std::uint8_t>& b,std::uint32_t v,unsigned width){for(unsigned i=width;i-->0;)b.push_back(static_cast<std::uint8_t>(v>>(i*8)));};
                const auto option=[&](std::vector<std::uint8_t>& b,std::uint16_t code,std::span<const std::uint8_t> data){require(data.size()<=65535);put_be(b,code,2);put_be(b,static_cast<std::uint32_t>(data.size()),2);b.insert(b.end(),data.begin(),data.end());};
                const auto parse=[&](std::span<const std::uint8_t> data){std::vector<std::pair<std::uint16_t,std::span<const std::uint8_t>>> list;
                    for(std::size_t at=0;at+4<=data.size();){const auto code=static_cast<std::uint16_t>(be(data,at,2));const auto size=be(data,at+2,2);require(at+4+size<=data.size(),13);
                        list.emplace_back(code,data.subspan(at+4,size));at+=4+size;}return list;};
                const auto find=[](const auto& list,std::uint16_t code)->std::optional<std::span<const std::uint8_t>>{for(const auto& [c,d]:list)if(c==code)return d;return std::nullopt;};
                const std::vector<std::uint8_t> duid{0,3,0,1,adapter->physical[0],adapter->physical[1],adapter->physical[2],adapter->physical[3],adapter->physical[4],adapter->physical[5]};
                const auto start=[&](std::uint8_t type){std::vector<std::uint8_t> m{type,0,0,0};std::random_device device;const auto transaction=device();for(unsigned i=1;i<4;++i)m[i]=static_cast<std::uint8_t>(transaction>>(i*8));option(m,1,duid);const std::array<std::uint8_t,2> elapsed{};option(m,8,elapsed);return m;};
                // Option Request（RFC 8415 第 21.7 節）：Solicit／Request／Renew／Rebind 至少要求 SOL_MAX_RT（82）；Information-request 至少要求 INF_MAX_RT（83）與 Information Refresh Time（32）。
                const auto request_options=[&](std::vector<std::uint8_t>& m,std::vector<std::uint16_t> codes){std::vector<std::uint8_t> list;for(const auto code:codes)put_be(list,code,2);option(m,6,list);};
                // 回覆檢查（RFC 8415 第 16 節）：Client Identifier 必須等於本機 DUID、必須有長度合法的 Server Identifier；
                // Advertise 必須至少提供一個 IA Prefix 且沒有 NoPrefixAvail（6），否則丟棄並繼續等待其他伺服器。
                const auto acceptable=[&](std::span<const std::uint8_t> reply,bool advertise){
                    try{
                        const auto list=parse(reply.subspan(4));
                        const auto client=find(list,1);if(!client || !std::equal(client->begin(),client->end(),duid.begin(),duid.end()))return false;
                        const auto server=find(list,2);if(!server || server->size()<3 || server->size()>130)return false;
                        if(!advertise)return true;
                        if(const auto s=find(list,13);s && s->size()>=2 && be(*s,0,2)==6)return false;
                        bool prefix=false;
                        for(const auto& [code,data]:list)if(code==25 && data.size()>=12)for(const auto& [sub,value]:parse(data.subspan(12))){
                            if(sub==13 && value.size()>=2 && be(value,0,2)==6)return false;
                            if(sub==26 && value.size()>=25)prefix=true;}
                        return prefix;
                    }catch(const Error&){return false;}
                };
                const auto exchange=[&](const std::vector<std::uint8_t>& m,std::initializer_list<std::uint8_t> accepted){std::vector<std::uint8_t> reply;const std::vector<std::uint8_t> types(accepted);
                    const bool advertise=m[0]==1;
                    const auto status=iphelper::dhcpv6_exchange(*adapter,m,types,reply,[&](std::span<const std::uint8_t> packet){return acceptable(packet,advertise);});require(!status,status);return reply;};
                if(params){
                    // DHCPV6CAPI_PARAMS_ARRAY 以值傳遞（x86 佔兩格：nParams、Params；x64 傳指標）；DHCPV6CAPI_PARAMS 為 x86 20／x64 32 位元組。
                    const auto buffer_size=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(6)},32));
                    const auto count=x86_?static_cast<std::uint32_t>(arg(4)):static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)},32));
                    const auto pointer=x86_?arg(4)>>32:memory.load(GuestAddress{arg(4)+8},64);require(count<=255 && (!count || pointer));const unsigned stride=x86_?20:32;
                    struct Wanted {std::uint64_t record;std::uint16_t code;bool vendor;};std::vector<Wanted> wanted;std::vector<std::uint16_t> oro;
                    for(std::uint32_t i=0;i<count;++i){const auto at=pointer+i*stride;const auto code=memory.load(GuestAddress{at+4},32);const bool vendor=memory.load(GuestAddress{at+8},32)!=0;
                        require(code<=65535);memory.check(GuestAddress{at+(x86_?12:16)},x86_?8:16,Access::Write);wanted.push_back({at,static_cast<std::uint16_t>(code),vendor});
                        const auto requested=vendor?std::uint16_t{17}:static_cast<std::uint16_t>(code);if(std::find(oro.begin(),oro.end(),requested)==oro.end())oro.push_back(requested);}
                    auto message=start(11); // INFORMATION-REQUEST
                    for(const std::uint16_t code:{std::uint16_t{83},std::uint16_t{32}})if(std::find(oro.begin(),oro.end(),code)==oro.end())oro.push_back(code);
                    request_options(message,oro);
                    if(!class_id.empty()){std::vector<std::uint8_t> user;put_be(user,static_cast<std::uint32_t>(class_id.size()),2);user.insert(user.end(),class_id.begin(),class_id.end());option(message,15,user);}
                    const auto reply=exchange(message,{7}); // REPLY
                    const auto options=parse(std::span(reply).subspan(4));
                    if(const auto status=find(options,13);status && status->size()>=2 && be(*status,0,2))throw Error{31};
                    // 廠商專屬選項：VENDOR_OPTS（17）中企業編號 311 的子選項。
                    std::vector<std::pair<std::uint16_t,std::span<const std::uint8_t>>> vendor;
                    for(const auto& [code,data]:options)if(code==17 && data.size()>=4 && be(data,0,4)==311){const auto sub=parse(data.subspan(4));vendor.insert(vendor.end(),sub.begin(),sub.end());}
                    std::size_t needed=0;for(const auto& item:wanted)if(const auto d=find(item.vendor?vendor:options,item.code))needed+=d->size();
                    require(needed<=UINT32_MAX,8);memory.store(GuestAddress{arg(6)},32,needed); // 成功時為使用的位元組數，不足時為需要的大小
                    if(needed>buffer_size)throw Error{234};
                    if(needed)memory.check(GuestAddress{arg(5)},needed,Access::Write);std::size_t offset=0;
                    for(const auto& item:wanted){const auto d=find(item.vendor?vendor:options,item.code);const auto size=d?d->size():0;
                        memory.store(GuestAddress{item.record+(x86_?12:16)},bits,size?arg(5)+offset:0);memory.store(GuestAddress{item.record+(x86_?16:24)},32,size);
                        if(size){memory.write(GuestAddress{arg(5)+offset},std::vector<std::uint8_t>(d->begin(),d->end()));offset+=size;}}
                }else{
                    // 呼叫端的前置碼（RequestPrefix 為提示，Renew／Release 為既有租約）：DHCPV6Prefix｛prefix[16], prefixLength, preferredLifeTime, validLifeTime, status｝。
                    struct Prefix {std::array<std::uint8_t,16> address{};std::uint32_t length{},preferred{},valid{},status{};};std::vector<Prefix> given;
                    const auto le=[](const std::vector<std::uint8_t>& b,std::size_t at){return std::uint32_t{b[at]}|(std::uint32_t{b[at+1]}<<8)|(std::uint32_t{b[at+2]}<<16)|(std::uint32_t{b[at+3]}<<24);};
                    for(std::uint32_t i=0;i<capacity;++i){Prefix p;std::vector<std::uint8_t> raw(32);memory.read(GuestAddress{prefix_array+i*32U},raw);std::copy_n(raw.begin(),16,p.address.begin());
                        p.length=le(raw,16);p.preferred=le(raw,20);p.valid=le(raw,24);if(p.length && p.length<=128)given.push_back(p);}
                    std::vector<std::uint8_t> server_id(server_capacity);if(server_capacity)memory.read(GuestAddress{server_buffer},server_id);
                    const auto ia_pd=[&](bool lifetimes){std::vector<std::uint8_t> ia;put_be(ia,iaid,4);put_be(ia,0,4);put_be(ia,0,4);
                        for(const auto& p:given){std::vector<std::uint8_t> prefix;put_be(prefix,lifetimes?p.preferred:0,4);put_be(prefix,lifetimes?p.valid:0,4);prefix.push_back(static_cast<std::uint8_t>(p.length));
                            prefix.insert(prefix.end(),p.address.begin(),p.address.end());option(ia,26,prefix);}return ia;};
                    if(symbol=="Dhcpv6ReleasePrefix"){
                        require(!server_id.empty() && !given.empty());auto message=start(8);option(message,2,server_id);option(message,25,ia_pd(true));(void)exchange(message,{7});
                    }else{
                        std::vector<std::uint8_t> reply;
                        if(symbol=="Dhcpv6RequestPrefix"){
                            auto solicit=start(1);request_options(solicit,{82});option(solicit,25,ia_pd(false));const auto advertise=exchange(solicit,{2});
                            const auto offered=parse(std::span(advertise).subspan(4));const auto server=find(offered,2);require(server && !server->empty(),13);
                            server_id.assign(server->begin(),server->end());
                            if(const auto ia=find(offered,25)){given.clear();
                                if(ia->size()>=12)for(const auto& [code,data]:parse(ia->subspan(12)))if(code==26 && data.size()>=25){Prefix p;p.length=data[8];std::copy_n(data.begin()+9,16,p.address.begin());given.push_back(p);}}
                            auto request=start(3);option(request,2,server_id);request_options(request,{82});option(request,25,ia_pd(false));reply=exchange(request,{7});
                        }else{
                            // bValidatePrefix 為 TRUE 時送 REBIND（不指定伺服器），否則送 RENEW（必須有原伺服器的 DUID）。
                            const bool rebind=static_cast<std::uint32_t>(arg(4))!=0;require(!given.empty() && (rebind || !server_id.empty()));
                            auto message=start(static_cast<std::uint8_t>(rebind?6:5));if(!rebind)option(message,2,server_id);request_options(message,{82});option(message,25,ia_pd(true));reply=exchange(message,{7});
                        }
                        const auto options=parse(std::span(reply).subspan(4));
                        if(const auto server=find(options,2))server_id.assign(server->begin(),server->end());
                        std::uint32_t status=0;if(const auto s=find(options,13);s && s->size()>=2)status=be(*s,0,2);
                        std::uint32_t t1=0,t2=0;std::vector<Prefix> leased;
                        for(const auto& [code,data]:options){if(code!=25 || data.size()<12 || be(data,0,4)!=iaid)continue;t1=be(data,4,4);t2=be(data,8,4);
                            for(const auto& [sub,value]:parse(data.subspan(12))){
                                if(sub==13 && value.size()>=2)status=be(value,0,2);
                                if(sub!=26 || value.size()<25)continue;Prefix p;p.preferred=be(value,0,4);p.valid=be(value,4,4);p.length=value[8];std::copy_n(value.begin()+9,16,p.address.begin());
                                for(const auto& [inner,code_data]:parse(value.subspan(25)))if(inner==13 && code_data.size()>=2)p.status=be(code_data,0,2);
                                leased.push_back(p);}
                        }
                        // 呼叫端配置的陣列或伺服器識別碼緩衝區不足：回 ERROR_MORE_DATA，並把需要的數量寫回 nPrefixes／ServerIdLen
                        // （需要量都在輸入上限內：Server Identifier 已檢查不超過 130 位元組；超過 64 筆前置碼的回覆無法交給呼叫端，回 ERROR_INVALID_DATA）。
                        require(leased.size()<=64 && server_id.size()<=130,13);
                        if(leased.size()>capacity || server_id.size()>server_capacity){
                            memory.check(GuestAddress{lease},x86_?64U:80U,Access::Write);memory.store(GuestAddress{lease},32,leased.size());memory.store(GuestAddress{lease+o_server_length},32,server_id.size());throw Error{234};}
                        memory.check(GuestAddress{lease},x86_?64U:80U,Access::Write);memory.check(GuestAddress{arg(3)},4,Access::Write);
                        const auto now=static_cast<std::int64_t>(std::time(nullptr));std::uint32_t shortest=0xffffffffU,longest=0;
                        for(std::size_t i=0;i<leased.size();++i){const auto& p=leased[i];std::vector<std::uint8_t> raw(p.address.begin(),p.address.end());
                            for(const auto value:{p.length,p.preferred,p.valid,p.status})for(unsigned b=0;b<4;++b)raw.push_back(static_cast<std::uint8_t>(value>>(b*8)));
                            memory.write(GuestAddress{prefix_array+i*32U},raw);shortest=std::min(shortest,p.preferred);longest=std::max(longest,p.valid);}
                        // T1／T2 為 0 時由用戶端決定（RFC 8415：最短偏好壽命的 0.5／0.8 倍）；結構保存絕對時間，pdwTimeToWait 為距下次 Renew 的秒數。
                        // 最短偏好壽命為無限時 T1／T2 也是無限（RFC 8415 第 21.21 節）。
                        if(!t1 && !leased.empty())t1=shortest==0xffffffffU?0xffffffffU:shortest/2;
                        if(!t2 && !leased.empty())t2=shortest==0xffffffffU?0xffffffffU:static_cast<std::uint32_t>(std::uint64_t{shortest}*4/5);
                        const auto absolute=[&](std::uint32_t seconds){return seconds==0xffffffffU?std::int64_t{INT64_MAX}:now+seconds;};
                        memory.store(GuestAddress{lease},32,leased.size());memory.store(GuestAddress{lease+o_t1},64,static_cast<std::uint64_t>(absolute(t1)));
                        memory.store(GuestAddress{lease+o_t1+8},64,static_cast<std::uint64_t>(absolute(t2)));memory.store(GuestAddress{lease+o_t1+16},64,static_cast<std::uint64_t>(absolute(longest)));
                        memory.store(GuestAddress{lease+o_t1+24},64,static_cast<std::uint64_t>(now));memory.store(GuestAddress{lease+o_status},32,status);
                        if(!server_id.empty())memory.write(GuestAddress{server_buffer},server_id);memory.store(GuestAddress{lease+o_server_length},32,server_id.size());
                        memory.store(GuestAddress{arg(3)},32,leased.empty() || t1==0xffffffffU?0xffffffffU:t1);
                    }
                }
            }
        }catch(const Error& error){result=error.code;}catch(const MemoryFault&){result=87;}catch(const std::invalid_argument&){result=87;}catch(const std::bad_alloc&){result=8;}
        arg.return_to(state,result);return std::nullopt;
    }
#include "winhttp_proxy_settings.inc"
    if(service.symbol=="WinHttpGetIEProxyConfigForCurrentUser"){
        if(!arg(0))last_error_=87;
        else {
            const auto size=x86_?16U:32U,stride=x86_?4U:8U;
            memory.check(GuestAddress{arg(0)},size,Access::Write);
            if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error)last_error_=transaction.error;
            else {
                const auto key=runtime_.registry.keys.find(std::u16string(1,u'\1')+u"\\software\\microsoft\\windows\\currentversion\\internet settings");
                const auto value=[&](const char16_t* name)->const RegistryValue*{if(key==runtime_.registry.keys.end())return nullptr;const auto entry=key->second.find(name);return entry==key->second.end()?nullptr:&entry->second;};
                const auto enabled=[&](const char16_t* name){const auto v=value(name);return v && v->type==4 && v->bytes.size()==4 && std::any_of(v->bytes.begin(),v->bytes.end(),[](auto byte){return byte!=0;});};
                std::array<std::uint64_t,3> pointers{};std::vector<std::uint64_t> allocated;allocated.reserve(3);bool valid=true;
                try {
                    const std::array names{u"autoconfigurl",u"proxyserver",u"proxyoverride"};
                    for(unsigned i=0;i<3;++i){if(i && !enabled(u"proxyenable"))continue;const auto v=value(names[i]);if(!v)continue;
                        if(v->type!=1 || v->bytes.size()%2){last_error_=13;valid=false;break;}
                        if(v->bytes.empty() || (v->bytes.size()>=2 && !v->bytes[0] && !v->bytes[1]))continue;
                        auto data=v->bytes;if(data.size()<2 || data[data.size()-1] || data[data.size()-2]){data.push_back(0);data.push_back(0);}
                        const auto pointer=allocate_heap(memory,data.size());if(!pointer){last_error_=8;valid=false;break;}allocated.push_back(pointer);memory.write(GuestAddress{pointer},data);gui_.global_memory.emplace(pointer,GuiGlobalMemory{pointer,data.size(),0,0,false});pointers[i]=pointer;
                    }
                    if(valid){memory.write(GuestAddress{arg(0)},std::vector<std::uint8_t>(size));memory.store(GuestAddress{arg(0)},32,enabled(u"autodetect"));for(unsigned i=0;i<3;++i)memory.store(GuestAddress{arg(0)+stride*(i+1)},x86_?32:64,pointers[i]);result=1;}
                }catch(...){for(const auto p:allocated){gui_.global_memory.erase(p);(void)free_heap(memory,p,state);}throw;}
                if(!valid)for(const auto p:allocated){gui_.global_memory.erase(p);(void)free_heap(memory,p,state);}
            }
        }
        arg.return_to(state,result);return std::nullopt;
    }
    if(service.symbol=="GetOverlappedResult" || service.symbol=="GetOverlappedResultEx")return invoke_overlapped_result(state,memory,service);
    if(service.symbol=="NotifyAddrChange" || service.symbol=="NotifyRouteChange" || service.symbol=="CancelIPChangeNotify"){
        const auto bits=static_cast<std::uint8_t>(x86_?32:64);const auto unit=x86_?4U:8U;
        if(!runtime_.network.external_io)throw HostCallFault("compare 不支援原生網路變更監聽");
        try {
            // NotifyRouteChange 與 NotifyAddrChange 同一套非同步通知（OVERLAPPED、事件、CancelIPChangeNotify），比較的是 IPv4 路由表快照。
            const bool routes=service.symbol=="NotifyRouteChange";
            if(service.symbol!="CancelIPChangeNotify"){
                if(!arg(0) && !arg(1))result=50; // 同步 API 尚未提供；非同步通知使用共用客體排程器。
                else if(!arg(0) || !arg(1))result=87;
                else {
                    memory.check(GuestAddress{arg(0)},unit,Access::Write);memory.check(GuestAddress{arg(1)},x86_?20:32,Access::Write);
                    auto old=std::find_if(address_notifications_.begin(),address_notifications_.end(),[&](const auto& p){return p.second.overlapped==arg(1);});
                    const auto event=memory.load(GuestAddress{arg(1)+(x86_?16:24)},bits)&~UINT64_C(1);
                    const auto e=runtime_.wait_objects.find(event);
                    if(old!=address_notifications_.end() && old->second.pending)result=87;
                    else if(event && (e==runtime_.wait_objects.end() || e->second.kind!=WaitObject::Kind::Event))result=87;
                    else if(address_notifications_.size()>=1024 && old==address_notifications_.end())result=8;
                    else if(const auto snapshot=routes?ipv4_route_snapshot():ipv4_unicast_snapshot()){
                        const auto handle=old==address_notifications_.end()?next_address_notification_++:old->first;
                        address_notifications_[handle]={arg(1),event,*snapshot,true,routes};
                        memory.store(GuestAddress{arg(1)},bits,0x103);memory.store(GuestAddress{arg(1)+unit},bits,0);memory.store(GuestAddress{arg(0)},bits,handle);
                        if(e!=runtime_.wait_objects.end())e->second.set_signal(false);result=997;
                    }else result=232;
                }
                last_error_=static_cast<std::uint32_t>(result);
            }else if(service.symbol=="CancelIPChangeNotify"){
                const auto found=std::find_if(address_notifications_.begin(),address_notifications_.end(),[&](const auto& p){return p.second.overlapped==arg(0) && p.second.pending && !p.second.persistent;});
                if(found==address_notifications_.end())last_error_=1168;
                else {auto& watch=found->second;memory.store(GuestAddress{watch.overlapped},bits,0xc0000120U);watch.pending=false;
                    if(const auto e=runtime_.wait_objects.find(watch.event);e!=runtime_.wait_objects.end())e->second.set_signal(true);result=1;}
            }
        }catch(const MemoryFault&){if(service.symbol!="CancelIPChangeNotify")result=87;else result=0;last_error_=87;}
        arg.return_to(state,result);return std::nullopt;
    }
    const auto symbol=service.symbol;
    if(symbol=="IpReleaseAddress" || symbol=="IpRenewAddress"){
        if(!runtime_.network.external_io)throw HostCallFault("compare 不執行 DHCP 租約修改");
        result=87;
        try{
            if(arg(0)){
                memory.check(GuestAddress{arg(0)},260,Access::Read);
                std::u16string name;bool terminated=false;
                for(unsigned i=0;i<128;++i){const auto ch=static_cast<char16_t>(memory.load(GuestAddress{arg(0)+4+2*i},16));if(!ch){terminated=true;break;}name.push_back(ch);}
                if(terminated && !name.empty()){
                    if(!dhcp_backend_)dhcp_backend_=dhcp::native_backend();
                    // 即使宿主已部分修改後遇到配置失敗，也不可沿用舊路由快照。
                    runtime_.network.configuration->captured=false;runtime_.network.configuration->routes.clear();
                    const auto changed=dhcp_backend_->change(utf16_to_utf8(name),symbol=="IpRenewAddress");result=changed.error;
                }
            }
        }catch(const MemoryFault&){result=87;}catch(const std::bad_alloc&){result=8;}
        arg.return_to(state,result);return std::nullopt;
    }
    if(symbol.starts_with("CreateIpForwardEntry") || symbol.starts_with("SetIpForwardEntry") || symbol.starts_with("DeleteIpForwardEntry")){
        try{
            const bool legacy=!symbol.ends_with('2'),erase=symbol.starts_with("Delete"),create=symbol.starts_with("Create");
            if(!arg(0)){arg.return_to(state,mib_status(service,87));return {};}
            ForwardRow row{};
            if(legacy){
                OldForwardRow old;memory.read(GuestAddress{arg(0)},old);
                const auto mask=route_field<unsigned>(old,4),prefix=x64arm_ipv4_length(mask);
                if(prefix==UINT32_MAX || (!erase && route_field<unsigned>(old,24)!=3)){
                    arg.return_to(state,87);return {};
                }
                netio_initialize_forward(row.data());row[12]=row[44]=2;row[40]=static_cast<std::uint8_t>(prefix);
                route_put(row,8,route_field<unsigned>(old,16));route_put(row,16,route_field<unsigned>(old,0));
                route_put(row,48,route_field<unsigned>(old,12));route_put(row,84,route_field<unsigned>(old,36));
                row[92]=row[93]=row[94]=0;
            }else memory.read(GuestAddress{arg(0)},row);
            if(service.family=="iphlpapi.dll"){
                initialize_tokens();
                if(!elevated_administrator(runtime_.token_objects.at(effective_token_id()))){arg.return_to(state,5);return {};}
            }
            auto& config=*runtime_.network.configuration;
            if(!runtime_.network.external_io)throw HostCallFault("compare 不支援沙箱路由異動");
            result=refresh_configuration(config,true,false)?change_ip_route(config,row,create,erase,legacy):31;
            if(!result){mib_poll_time_=0;address_poll_time_=0;}
        }catch(const MemoryFault&){result=87;}catch(const std::bad_alloc&){result=8;}
        arg.return_to(state,mib_status(service,result));return {};
    }
    if(symbol=="GetIpForwardTable"){
        try{
            if(!arg(1)){arg.return_to(state,87);return {};}
            const auto capacity=memory.load(GuestAddress{arg(1)},32);memory.check(GuestAddress{arg(1)},4,Access::Write);
            auto& config=*runtime_.network.configuration;std::vector<ForwardRow> rows;
            result=refresh_configuration(config,runtime_.network.external_io,false)?route_table_rows(config,2,rows):232;
            if(!result){
                IpInterfaceSettings settings;
                if(runtime_.network.external_io)if(auto e=settings.snapshot(open_network_state_directory("ip-interfaces"))){arg.return_to(state,e);return {};}
                std::vector<OldForwardRow> old;
                for(const auto& row:rows)if(const auto* iface=neighbor_interface(config,0,route_field<unsigned>(row,8)))old.push_back(old_forward(row,*iface,settings.metric(*iface,2)));
                if(arg(2))std::stable_sort(old.begin(),old.end(),[](const auto& a,const auto& b){
                    return std::lexicographical_compare(a.begin(),a.begin()+20,b.begin(),b.begin()+20);
                });
                const auto size=4+old.size()*sizeof(OldForwardRow);memory.store(GuestAddress{arg(1)},32,size);
                if(old.empty())result=232;
                else if(!arg(0) || capacity<size)result=122;
                else{memory.check(GuestAddress{arg(0)},size,Access::Write);memory.store(GuestAddress{arg(0)},32,old.size());
                    memory.write(GuestAddress{arg(0)+4},{reinterpret_cast<const std::uint8_t*>(old.data()),size-4});}
            }
        }catch(const MemoryFault&){result=87;}catch(const std::bad_alloc&){result=8;}
        arg.return_to(state,result);return {};
    }
    if(symbol=="GetIpAddrTable"){
        try{
            if(!arg(1)){arg.return_to(state,87);return {};}
            const auto capacity=memory.load(GuestAddress{arg(1)},32);memory.check(GuestAddress{arg(1)},4,Access::Write);
            auto& config=*runtime_.network.configuration;
            if(!refresh_configuration(config,runtime_.network.external_io,false,false))result=232;
            else{
                UnicastStore unicast;
                {
                    StackDirectory dir{runtime_.network.external_io?open_network_state_directory("ip-unicast"):-1};
                    if(auto e=unicast.load(dir.fd,config,runtime_.network.external_io)){arg.return_to(state,e);return {};}
                }
                auto effective=config;unicast.apply(effective);
                std::vector<std::array<std::uint8_t,24>> rows;
                for(const auto& item:effective.interfaces){bool primary=true;
                    for(const auto& address:item.addresses){
                        if(address.bytes.size()<8 || address.bytes[0]!=2 || address.prefix>32)continue;
                        std::array<std::uint8_t,24> row{};std::copy_n(address.bytes.begin()+4,4,row.begin());
                        for(unsigned i=0;i<4;++i){row[4+i]=static_cast<std::uint8_t>(item.index>>(i*8));const auto bits=std::min(8U,address.prefix>i*8?address.prefix-i*8:0U);row[8+i]=static_cast<std::uint8_t>(bits?0xffU<<(8-bits):0);}
                        row[12]=1;row[16]=row[17]=0xff;row[22]=static_cast<std::uint8_t>((primary?1U:0U)|(item.dhcp_enabled?4U:0U)|(item.status==1?0U:8U));primary=false;rows.push_back(row);
                    }
                }
                if(arg(2))std::stable_sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){return std::lexicographical_compare(a.begin(),a.begin()+4,b.begin(),b.begin()+4);});
                const auto size=4+rows.size()*24;memory.store(GuestAddress{arg(1)},32,size);
                if(!arg(0) || capacity<size)result=122;
                else {memory.check(GuestAddress{arg(0)},size,Access::Write);memory.store(GuestAddress{arg(0)},32,rows.size());for(std::size_t i=0;i<rows.size();++i)memory.write(GuestAddress{arg(0)+4+i*24},rows[i]);}
            }
        }catch(const MemoryFault&){result=87;}catch(const std::bad_alloc&){result=8;}
        arg.return_to(state,result);return {};
    }
    if(symbol=="GetAdapterOrderMap"){
        try{
            auto& config=*runtime_.network.configuration;
            if(refresh_configuration(config,runtime_.network.external_io,false)){
                // IP_ADAPTER_ORDER_MAP 在空清單時仍保留一個 ULONG 欄位。與 GetAdaptersInfo 共用介面順序。
                std::vector<std::uint32_t> words(1);
                for(const auto& item:config.interfaces)if(item.type!=24)words.push_back(item.index);
                words[0]=static_cast<std::uint32_t>(words.size()-1);
                if(!words[0])words.push_back(0);
                const auto bytes=std::as_bytes(std::span{words});
                result=nested_service(state,memory,"kernel32.dll","LocalAlloc",{0,bytes.size()});
                if(result)memory.write(GuestAddress{result},{reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()});
            }
        }catch(const std::bad_alloc&){last_error_=8;}
        arg.return_to(state,result);return {};
    }
    if(symbol=="GetAdaptersInfo" || symbol=="GetNetworkParams" || symbol=="GetIfEntry" || symbol=="GetIfTable"){
        try{
            auto& config=*runtime_.network.configuration;
            // GetAdaptersInfo／GetIfEntry／GetIfTable 的輸出含介面描述字串；GetNetworkParams 不含。
            if(!refresh_configuration(config,runtime_.network.external_io,symbol=="GetIfEntry" || symbol=="GetIfTable",symbol!="GetNetworkParams"))result=232;
            else if(symbol=="GetIfEntry"){
                if(!arg(0))result=87;
                else {
                    const auto index=memory.load(GuestAddress{arg(0)+512},32);
                    const auto item=std::find_if(config.interfaces.begin(),config.interfaces.end(),[&](const auto& value){return value.index==index;});
                    if(!index)result=87;else if(item==config.interfaces.end())result=2;
                    else if(!item->statistics_available)result=50;
                    else memory.write(GuestAddress{arg(0)},iphelper::interface_row(*item));
                }
            }else if(!arg(1))result=87;
            else {
                const auto capacity=memory.load(GuestAddress{arg(1)},32);
                memory.check(GuestAddress{arg(1)},4,Access::Write);
                if(symbol!="GetIfTable" && !config.metadata_available)result=232;
                else if(symbol=="GetIfTable" && std::any_of(config.interfaces.begin(),config.interfaces.end(),[](const auto& item){return !item.statistics_available;}))result=50;
                else{
                    NetworkConfiguration effective;
                    if(symbol=="GetAdaptersInfo"){
                        StackDirectory dir{runtime_.network.external_io?open_network_state_directory("ip-unicast"):-1};UnicastStore view;
                        if(auto e=view.load(dir.fd,config,runtime_.network.external_io)){arg.return_to(state,e);return {};}
                        effective=config;view.apply(effective);
                    }
                    if(symbol=="GetNetworkParams"){
                        effective=config;
                        if(runtime_.network.external_io){
                            GlobalIpSettings settings;
                            if(auto e=global_ip_settings(open_network_state_directory("ip-global"),2,settings)){arg.return_to(state,e);return {};}
                            if(settings.forwarding)effective.routing_enabled=settings.forwarding==1;
                        }
                    }
                    auto blob=symbol=="GetAdaptersInfo"?iphelper::adapters(effective,x86_):symbol=="GetNetworkParams"?iphelper::fixed_info(effective,x86_):iphelper::interface_table(config,arg(2)!=0);
                    if(blob.bytes.empty()){memory.store(GuestAddress{arg(1)},32,0);result=232;}
                    else if(!arg(0) || capacity<blob.bytes.size()){memory.store(GuestAddress{arg(1)},32,blob.bytes.size());result=symbol=="GetIfTable"?122:111;}
                    else {
                        memory.check(GuestAddress{arg(0)},blob.bytes.size(),Access::Write);
                        blob.relocate(arg(0),x86_?4:8);memory.write(GuestAddress{arg(0)},blob.bytes);
                        memory.store(GuestAddress{arg(1)},32,blob.bytes.size());
                    }
                }
            }
        }catch(const MemoryFault&){result=87;}catch(const std::invalid_argument&){result=87;}
        catch(const std::length_error&){result=8;}catch(const std::bad_alloc&){result=8;}
        arg.return_to(state,result);return std::nullopt;
    }
    if(symbol=="GetIfStackTable" || symbol=="GetInvertedIfStackTable" ||
       symbol=="NdisIfAddIfStackEntry" || symbol=="NdisIfDeleteIfStackEntry"){
        const bool driver=service.family=="ndis.sys";
        const bool inverted=symbol=="GetInvertedIfStackTable";
        try{
            const auto output=arg(0);
            if(!driver){
                if(!output){arg.return_to(state,mib_status(service,87));return std::nullopt;}
                memory.store(GuestAddress{output},x86_?32:64,0);
            }
            auto& config=*runtime_.network.configuration;
            StackDirectory directory{open_network_state_directory("interface-stack")};
            if(directory.fd<0)result=8;
            else{
                iphelper::InterfaceStack edges;
                if(!refresh_configuration(config,runtime_.network.external_io,false))result=31;
                else result=iphelper::interface_stack(config,edges);
                if(!result && driver){
                    const auto lookup=[&](std::uint32_t index){
                        return std::find_if(config.interfaces.begin(),config.interfaces.end(),[&](const auto& i){return i.index==index;});
                    };
                    const auto upper=lookup(static_cast<std::uint32_t>(arg(0))),lower=lookup(static_cast<std::uint32_t>(arg(1)));
                    if(upper==config.interfaces.end() || lower==config.interfaces.end())result=1168;
                    else if(upper==lower)result=87;
                    else{
                        SharedEventLock lock(directory.fd);
                        result=change_stack(directory.fd,*upper,*lower,edges.contains({upper->index,lower->index}),symbol=="NdisIfAddIfStackEntry");
                    }
                }else if(!result){
                    {
                        SharedEventLock lock(directory.fd);
                        result=stack_rows(directory.fd,config,edges);
                    }
                    if(!result && edges.empty())result=1168;
                    if(!result){
                        std::vector<std::array<std::uint32_t,2>> rows;
                        rows.reserve(edges.size());
                        for(const auto& [upper,lower]:edges)rows.push_back(inverted?std::array{lower,upper}:std::array{upper,lower});
                        if(inverted)std::sort(rows.begin(),rows.end());
                        const auto* bytes=reinterpret_cast<const std::uint8_t*>(rows.data());
                        result=publish_mib_table(state,memory,output,rows.size(),{bytes,rows.size()*sizeof(rows[0])},4);
                    }
                }
            }
        }catch(const MemoryFault&){result=87;}catch(const std::bad_alloc&){result=8;}
        if(driver){
            const auto status=result==1168?0xc023002bu:result==87?0xc000000du:result?0xc000009au:0u;
            arg.return_to(state,symbol=="NdisIfAddIfStackEntry"?status:0);
        }else arg.return_to(state,mib_status(service,result));
        return std::nullopt;
    }
    if(symbol=="FreeMibTable"){if(arg(0) && runtime_.network.addresses.erase(arg(0)))(void)free_heap(memory,arg(0),state);arg.return_to(state,0);return std::nullopt;}
    if(symbol=="InitializeUnicastIpAddressEntry"){
        std::array<std::uint8_t,unicast_row_size> row{};
        netio_initialize_unicast(row.data());
        memory.write(GuestAddress{arg(0)},row);arg.return_to(state,0);return std::nullopt;
    }
    if(symbol=="InitializeIpForwardEntry"){
        std::array<std::uint8_t,netio_forward_size> row;
        netio_initialize_forward(row.data());
        memory.write(GuestAddress{arg(0)},row);arg.return_to(state,0);return std::nullopt;
    }
    if(symbol=="InitializeIpInterfaceEntry"){
        std::array<std::uint8_t,netio_ip_interface_size> row;
        netio_initialize_ip_interface(row.data());
        memory.write(GuestAddress{arg(0)},row);arg.return_to(state,0);return std::nullopt;
    }
    if(symbol=="if_indextoname" || symbol=="if_nametoindex"){
        std::uint64_t value=0;
        try{
            auto& config=*runtime_.network.configuration;
            if(arg(0) && (symbol=="if_nametoindex" || arg(1)) && refresh_configuration(config,runtime_.network.external_io,false)){
                const bool from_name=symbol=="if_nametoindex";
                const auto key=from_name?read_interface_name(memory,arg(0),false):static_cast<std::uint32_t>(arg(0));
                const auto item=std::find_if(config.interfaces.begin(),config.interfaces.end(),[&](const auto& p){
                    return (from_name?interface_luid(p):p.index)==key;
                });
                if(item!=config.interfaces.end()){
                    if(from_name)value=item->index;
                    else if(!write_interface_name(memory,arg(1),257,false,interface_luid(*item)))value=arg(1);
                }
            }
        }catch(const MemoryFault&){}catch(const std::invalid_argument&){}catch(const std::bad_alloc&){}
        arg.return_to(state,value);return std::nullopt;
    }
    if(symbol=="GetIpPathEntry" || symbol=="GetIpPathTable" || symbol=="FlushIpPathTable")return invoke_ip_path(state,memory,service);
    if(symbol.find("MulticastIpAddress")!=std::string_view::npos)return invoke_multicast(state,memory,service);
    if(symbol.find("AnycastIpAddress")!=std::string_view::npos)return invoke_anycast(state,memory,service);
    if(symbol.find("UnicastIpAddress")!=std::string_view::npos || symbol=="AddIPAddress" || symbol=="DeleteIPAddress")
        return invoke_unicast(state,memory,service);
    if(symbol.starts_with("ConvertInterface")){
        const bool to_name=symbol.starts_with("ConvertInterfaceLuidToName");
        const bool from_name=symbol.starts_with("ConvertInterfaceNameToLuid");
        const bool wide=symbol.ends_with('W');
        try{
            const auto input=arg(0),output=arg(1);
            if(!output)result=87;
            else if(from_name){
                const auto luid=read_interface_name(memory,input,wide);
                memory.store(GuestAddress{output},64,luid);
                result=luid?0:123;
            }else if(to_name){
                result=input?write_interface_name(memory,output,arg(2),wide,memory.load(GuestAddress{input},64)):87;
            }else{
                const bool from_alias=symbol=="ConvertInterfaceAliasToLuid";
                const bool from_guid=symbol=="ConvertInterfaceGuidToLuid";
                const bool from_index=symbol=="ConvertInterfaceIndexToLuid";
                const bool to_guid=symbol=="ConvertInterfaceLuidToGuid";
                const bool to_index=symbol=="ConvertInterfaceLuidToIndex";
                auto& config=*runtime_.network.configuration;
                const NetworkInterface* found=nullptr;
                if(input && refresh_configuration(config,runtime_.network.external_io,false)){
                    std::array<std::uint8_t,16> guid{};
                    std::u16string alias;
                    std::uint64_t luid=0;
                    if(from_guid)memory.read(GuestAddress{input},guid);
                    else if(from_alias)alias=read_utf16(memory,GuestAddress{input},257);
                    else if(!from_index)luid=memory.load(GuestAddress{input},64);
                    for(const auto& item:config.interfaces){
                        if(from_alias){
                            const auto name=utf8_to_utf16(item.name);
                            if(!std::equal(alias.begin(),alias.end(),name.begin(),name.end(),
                                [](char16_t a,char16_t b){return unicode_case_unit(a,true)==unicode_case_unit(b,true);}))continue;
                        }else if(from_guid){if(interface_guid(item)!=guid)continue;}
                        else if(from_index){if(item.index!=static_cast<std::uint32_t>(input))continue;}
                        else if(interface_luid(item)!=luid)continue;
                        found=&item;
                        break;
                    }
                }
                result=found?0:87;
                if(!found && from_index && static_cast<std::uint32_t>(input) && service.family=="iphlpapi.dll")result=2;
                if(from_alias || from_guid || from_index)memory.store(GuestAddress{output},64,found?interface_luid(*found):0);
                else if(to_guid)memory.write(GuestAddress{output},found?interface_guid(*found):std::array<std::uint8_t,16>{});
                else if(to_index)memory.store(GuestAddress{output},32,found?found->index:0);
                else if(found){
                    const auto bytes=utf16_bytes(utf8_to_utf16(found->name));
                    if(arg(2)<bytes.size()/2)result=8;
                    else memory.write(GuestAddress{output},bytes);
                }
            }
        }catch(const MemoryFault&){result=87;}catch(const std::invalid_argument&){result=87;}catch(const std::bad_alloc&){result=8;}
        arg.return_to(state,netio_identity_status(service.family=="netio.sys",static_cast<unsigned>(result)));return std::nullopt;
    }
    if(symbol=="GetIfTable2" || symbol=="GetIfTable2Ex" || symbol=="GetIfEntry2" || symbol=="GetIfEntry2Ex"){
        try{
            const bool table=symbol.starts_with("GetIfTable");
            const bool ex=symbol.ends_with("Ex");
            const auto level=ex?static_cast<std::uint32_t>(arg(0)):0;
            const auto output=arg(ex?1:0);
            const bool statistics=level!=2;
            auto& config=*runtime_.network.configuration;
            if(!output || level>2 || (!table && level==1))result=87;
            else{
                memory.check(GuestAddress{output},table?(x86_?4u:8u):1352u,Access::Write);
                if(table)memory.store(GuestAddress{output},x86_?32:64,0);
                if(!refresh_configuration(config,runtime_.network.external_io,statistics))result=232;
                else if(table){
                    std::vector<std::uint8_t> rows;
                    rows.reserve(config.interfaces.size()*1352);
                    for(const auto& item:config.interfaces){
                        if(statistics && !item.statistics_available){result=50;break;}
                        const auto row=interface_row(item,statistics);
                        rows.insert(rows.end(),row.begin(),row.end());
                    }
                    if(!result)result=publish_mib_table(state,memory,output,config.interfaces.size(),rows);
                }else{
                    const auto luid=memory.load(GuestAddress{output},64),index=memory.load(GuestAddress{output+8},32);
                    const auto item=std::find_if(config.interfaces.begin(),config.interfaces.end(),[&](const auto& p){
                        return luid?interface_luid(p)==luid:p.index==index;
                    });
                    if(!luid && !index)result=87;
                    else if(item==config.interfaces.end())result=2;
                    else if(statistics && !item->statistics_available)result=50;
                    else memory.write(GuestAddress{output},interface_row(*item,statistics));
                }
            }
        }catch(const MemoryFault&){result=symbol=="GetIfEntry2Ex"?998:87;}
        catch(const std::invalid_argument&){result=87;}catch(const std::bad_alloc&){result=8;}
        arg.return_to(state,mib_status(service,result));return std::nullopt;
    }
    if(symbol=="GetInterfaceInfo"){
        try{
            auto& config=*runtime_.network.configuration;
            if(!refresh_configuration(config,runtime_.network.external_io,false))result=232;
            else{
                if(!arg(1))result=87;else {std::vector<const NetworkInterface*> items;for(const auto& item:config.interfaces)if(item.type!=24 && std::any_of(item.addresses.begin(),item.addresses.end(),[](const auto& a){return a.bytes[0]==2;}))items.push_back(&item);
                    const auto capacity=memory.load(GuestAddress{arg(1)},32);const auto size=4+std::max<std::size_t>(1,items.size())*260;memory.store(GuestAddress{arg(1)},32,size);
                    if(items.empty())result=232;else if(!arg(0) || capacity<size)result=122;
                    else {memory.write(GuestAddress{arg(0)},std::vector<std::uint8_t>(size));memory.store(GuestAddress{arg(0)},32,items.size());for(std::size_t i=0;i<items.size();++i){const auto at=arg(0)+4+i*260;memory.store(GuestAddress{at},32,items[i]->index);memory.write(GuestAddress{at+4},utf16_bytes(utf8_to_utf16(items[i]->name).substr(0,127)));}}
                }
            }
        }catch(const MemoryFault&){result=87;}catch(const std::invalid_argument&){result=87;}
        arg.return_to(state,result);return std::nullopt;
    }
    if(service.symbol=="GetBestInterface" || service.symbol=="GetBestInterfaceEx") {
        try {
            if(!arg(1)){arg.return_to(state,mib_status(service,87));return std::nullopt;}
            memory.check(GuestAddress{arg(1)},4,Access::Write);
            std::array<std::uint8_t,28> destination{};
            if(service.symbol=="GetBestInterface"){
                destination[0]=2;const auto address=static_cast<std::uint32_t>(arg(0));
                for(unsigned i=0;i<4;++i)destination[4+i]=static_cast<std::uint8_t>(address>>(8*i));
            }else{
                if(!arg(0)){arg.return_to(state,mib_status(service,87));return std::nullopt;}
                const auto family=memory.load(GuestAddress{arg(0)},16);
                if(family!=2 && family!=23){arg.return_to(state,mib_status(service,87));return std::nullopt;}
                memory.read(GuestAddress{arg(0)},std::span(destination).first(family==2?16:28));
                // 選路 API 不以 socket port／IPv6 flow label 決定介面。
                std::fill(destination.begin()+2,destination.begin()+4,0);
                if(family==23)std::fill(destination.begin()+4,destination.begin()+8,0);
            }
            auto& config=*runtime_.network.configuration;
            if(!runtime_.network.external_io)throw HostCallFault("compare 不允許原生路由查詢");
            if(!refresh_configuration(config,true,false))result=232;
            else{
                const auto route=best_ip_route(config,0,0,{},destination);result=route.status;
                std::uint32_t traced_index=0;
                if(!result){std::uint32_t index=0;for(unsigned i=0;i<4;++i)index|=std::uint32_t(route.row[8+i])<<(8*i);memory.store(GuestAddress{arg(1)},32,index);traced_index=index;}
                static const bool trace_config=std::getenv("X64ARM_TRACE_NETWORK_CONFIG")!=nullptr;
                if(trace_config){static std::atomic<std::uint64_t> count{};const auto n=count.fetch_add(1);if(n<60 || n%500==0)
                    std::fprintf(stderr,"[netcfg] pid=%d GetBestInterface#%llu destination=%u.%u.%u.%u status=%u index=%u\n",static_cast<int>(::getpid()),static_cast<unsigned long long>(n),destination[4],destination[5],destination[6],destination[7],static_cast<unsigned>(result),traced_index);}
            }
        }catch(const MemoryFault&){result=87;}catch(const std::invalid_argument&){result=87;}catch(const std::bad_alloc&){result=8;}
        arg.return_to(state,mib_status(service,result));return std::nullopt;
    }
    if(service.symbol=="GetBestRoute2") {
        if(!arg(3) || !arg(5) || !arg(6)) {arg.return_to(state,mib_status(service,87));return std::nullopt;}
        const auto luid=arg(0)?memory.load(GuestAddress{arg(0)},64):0;
        const auto index=static_cast<std::uint32_t>(arg(1));
        if(service.family=="netio.sys" && !luid && !index){arg.return_to(state,mib_status(service,87));return std::nullopt;}
        std::vector<std::uint8_t> source(arg(2)?28:0),destination(28);
        if(arg(2))memory.read(GuestAddress{arg(2)},source);memory.read(GuestAddress{arg(3)},destination);
        memory.check(GuestAddress{arg(5)},104,Access::Write);memory.check(GuestAddress{arg(6)},28,Access::Write);
        auto& config=*runtime_.network.configuration;
        if(!refresh_configuration(config,runtime_.network.external_io,false))result=232;
        else {
            const auto route=best_ip_route(config,luid,index,source,destination);result=route.status;
            if(!result){memory.write(GuestAddress{arg(5)},route.row);memory.write(GuestAddress{arg(6)},route.source);}
        }
        arg.return_to(state,mib_status(service,result));return std::nullopt;
    }
    const auto family=static_cast<std::uint32_t>(arg(0)),flags_value=static_cast<std::uint32_t>(arg(1));
    if ((family!=0 && family!=2 && family!=23) || arg(2) || !arg(4)) result=87;
    // 0x40 WINS、0x80 閘道；0x200 所有 compartment 與 0x400 tunnel 綁定順序在單一 compartment、
    // 依介面索引排序的宿主上與預設結果相同。
    else if (flags_value&~0x7ffU) result=50;
    else {
        auto& config=*runtime_.network.configuration;
        if (!refresh_configuration(config,runtime_.network.external_io,false)) result=232;
        else {
            UnicastStore unicast;
                {
                    StackDirectory dir{runtime_.network.external_io?open_network_state_directory("ip-unicast"):-1};
                    if(auto e=unicast.load(dir.fd,config,runtime_.network.external_io)){arg.return_to(state,e);return {};}
                }
            IpInterfaceSettings settings;
            if(runtime_.network.external_io)if(auto e=settings.snapshot(open_network_state_directory("ip-interfaces"))){arg.return_to(state,e);return {};}
            MulticastTable multicast;
            if(runtime_.network.external_io)if(auto e=multicast_memberships(config,settings,multicast)){arg.return_to(state,e);return {};}
            AnycastTable anycast;
            {
                StackDirectory dir{runtime_.network.external_io?open_network_state_directory("ip-anycast"):-1};
                if(auto error=anycast.load(dir.fd,config,runtime_.network.external_io,false)){arg.return_to(state,error);return {};}
            }
            std::vector<std::uint8_t> bytes;std::vector<std::size_t> pointers;
            const unsigned unit=x86_?4:8,adapter_size=x86_?376:448,physical=8+9*unit;
            const unsigned node_socket=8+unit,node_fields=8+3*unit;
            const auto allocate=[&](std::size_t size) {const auto offset=(bytes.size()+7)&~std::size_t{7};bytes.resize(offset+size);return offset;};
            const auto put=[&](std::size_t at,std::uint64_t value,unsigned count) {for(unsigned i=0;i<count;++i)bytes.at(at+i)=static_cast<std::uint8_t>(value>>(i*8));};
            const auto pointer=[&](std::size_t at,std::size_t offset) {put(at,offset,unit);pointers.push_back(at);};
            const auto append=[&](std::span<const std::uint8_t> content) {const auto offset=allocate(content.size());std::copy(content.begin(),content.end(),bytes.begin()+static_cast<std::ptrdiff_t>(offset));return offset;};
            std::optional<std::size_t> previous;
            // 只展開該介面的有效單播位址，不複製整份設定、DHCP 選項與路由表。
            for (const auto& item:config.interfaces) {
                const auto addresses=unicast.addresses_for(item);
                std::vector<std::vector<std::uint8_t>> anycast_list;
                unsigned enabled=0;
                for(const auto& address:addresses)enabled|=address.bytes[0]==2?128u:256u;
                for(auto it=anycast.visible.lower_bound({item.index,{}});it!=anycast.visible.end() && it->first.first==item.index;++it){
                    const auto& addr=it->first.second;enabled|=addr[0]==2?128u:256u;
                    if(!(flags_value&2) && (!family || addr[0]==family))anycast_list.emplace_back(addr.begin(),addr.begin()+(addr[0]==2?16:28));
                }
                std::vector<std::vector<std::uint8_t>> multicast_list;
                for(auto it=multicast.lower_bound({item.index,{}});it!=multicast.end() && it->first.first==item.index;++it){
                    const auto& addr=it->first.second;enabled|=addr[0]==2?128u:256u;
                    if(!(flags_value&4) && (!family || addr[0]==family))multicast_list.emplace_back(addr.begin(),addr.begin()+(addr[0]==2?16:28));
                }
                const unsigned requested=family==2?128u:family==23?256u:384u;
                if(!(flags_value&0x100) && !(enabled&requested))continue;
                const auto at=allocate(adapter_size);if(previous)pointer(*previous+8,at);previous=at;
                put(at,adapter_size,4);put(at+4,item.index,4);
                std::vector<std::uint8_t> name(item.name.begin(),item.name.end());name.push_back(0);const auto name_at=append(name);pointer(at+8+unit,name_at);
                const auto dns=config.interface_dns.find(item.index);
                const auto suffix=dns!=config.interface_dns.end()?utf8_to_utf16_lossy(dns->second.suffix):std::u16string{};
                const auto wide_name=utf16_bytes(utf8_to_utf16(item.name));const auto wide_at=append(wide_name),suffix_at=append(utf16_bytes(suffix));
                const auto description=utf16_bytes(utf8_to_utf16(item.description.empty()?item.name:item.description));const auto description_at=append(description);
                pointer(at+8+6*unit,suffix_at);pointer(at+8+7*unit,description_at);if (!(flags_value&32))pointer(at+8+8*unit,wide_at);
                std::copy(item.physical.begin(),item.physical.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at+physical));put(at+physical+8,item.physical.size(),4);
                put(at+physical+12,enabled|(item.multicast?0U:16U)|(item.dhcp_enabled?4U:0U),4);put(at+physical+16,settings.value(item,(family==23 || !(enabled&128u))?23:2,152,item.mtu),4);put(at+physical+20,item.type,4);put(at+physical+24,item.status,4);
                // 有 IPv6 位址才有 IPv6 介面索引；ZoneIndices 依 SCOPE_LEVEL：介面／鏈路／子網為該介面，
                // 管理至組織層級使用預設區域 1，全域層級為 0。
                const bool ipv6=(enabled&256u)!=0;
                put(at+physical+28,ipv6?item.index:0,4);
                if(ipv6){
                    const auto* record=settings.find(item,23);
                    for(unsigned level=0;level<16;++level)
                        put(at+physical+32+level*4,IpInterfaceSettings::value(record,80+4*level,level && level<14?(level<=3?item.index:1u):0u),4);
                }
                if(enabled&128u)put(at+(x86_?168:216),settings.metric(item,2),4);
                if(ipv6)put(at+(x86_?172:220),settings.metric(item,23),4);
                put(at+(x86_?176:224),interface_luid(item),8);put(at+(x86_?192:248),1,4);
                const auto guid=network_guid(item);
                std::copy(guid.begin(),guid.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at+(x86_?196:252)));
                if(family!=23 && item.dhcp_enabled && item.dhcp_server!=std::array<std::uint8_t,4>{}){
                    const auto field=at+(x86_?184:232),server=allocate(16);
                    put(server,2,2);pointer(field,server);put(field+unit,16,4);
                    std::copy(item.dhcp_server.begin(),item.dhcp_server.end(),bytes.begin()+static_cast<std::ptrdiff_t>(server+4));
                }
                put(at+(x86_?144:184),item.speed,8);put(at+(x86_?152:192),item.speed,8);put(at+(x86_?212:268),1,4);put(at+(x86_?216:272),item.type==131?1:0,4);
                std::optional<std::size_t> last_unicast,last_prefix;
                for(const auto& address:addresses) {
                    if(family && address.bytes[0]!=family)continue;
                    if (!(flags_value&1)) {
                        const auto node=allocate(x86_?48:64);pointer(last_unicast?*last_unicast+8:at+8+2*unit,node);last_unicast=node;
                        put(node,x86_?48:64,4);put(node+4,1,4);const auto socket_at=append(address.bytes);pointer(node+node_socket,socket_at);put(node+node_socket+unit,address.bytes.size(),4);
                        const auto& row=unicast.visible.at(local_address_key(unicast_row(item,address)));
                        put(node+node_fields,route_field<unsigned>(row,44),4);put(node+node_fields+4,route_field<unsigned>(row,48),4);
                        put(node+node_fields+8,row[64],4);put(node+node_fields+12,route_field<unsigned>(row,52),4);put(node+node_fields+16,route_field<unsigned>(row,56),4);put(node+node_fields+20,UINT32_MAX,4);put(node+node_fields+24,address.prefix,1);
                    }
                    if (flags_value&16) {
                        const auto node=allocate(x86_?24:40);pointer(last_prefix?*last_prefix+8:at+physical+96,node);last_prefix=node;put(node,x86_?24:40,4);
                        auto network_address=address.bytes;const auto start=network_address[0]==2?4U:8U,total=network_address[0]==2?32U:128U;
                        for(unsigned bit=address.prefix;bit<total;++bit)network_address[start+bit/8]&=static_cast<std::uint8_t>(~(0x80U>>(bit%8)));
                        const auto socket_at=append(network_address);pointer(node+node_socket,socket_at);put(node+node_socket+unit,network_address.size(),4);put(node+node_fields,address.prefix,4);
                    }
                }
                // WINS 與閘道節點和 DNS 節點同形：Length／Reserved、Next、SOCKET_ADDRESS。
                const auto address_list=[&](std::size_t head,std::span<const std::vector<std::uint8_t>> values){
                    std::optional<std::size_t> last;
                    for(const auto& address:values){
                        if(family && address[0]!=family)continue;
                        const auto node=allocate(x86_?24:32);pointer(last?*last+8:head,node);last=node;put(node,x86_?24:32,4);
                        const auto socket_at=append(address);pointer(node+node_socket,socket_at);put(node+node_socket+unit,address.size(),4);
                    }
                };
                const auto ipv4_list=[](const std::vector<std::array<std::uint8_t,4>>& values){
                    std::vector<std::vector<std::uint8_t>> result;
                    for(const auto& ip:values){std::vector<std::uint8_t> bytes(16);bytes[0]=2;std::copy(ip.begin(),ip.end(),bytes.begin()+4);result.push_back(std::move(bytes));}
                    return result;
                };
                if(!(flags_value&8))address_list(at+8+5*unit,adapter_dns_servers(config,item));
                address_list(at+8+3*unit,anycast_list);
                address_list(at+8+4*unit,multicast_list);
                if (flags_value&0x40) address_list(at+(x86_?160:200),ipv4_list(item.wins));
                if (flags_value&0x80) {
                    auto gateways=ipv4_list(item.gateways);gateways.insert(gateways.end(),item.ipv6_gateways.begin(),item.ipv6_gateways.end());
                    address_list(at+(x86_?164:208),gateways);
                }
            }
            const auto capacity=memory.load(GuestAddress{arg(4)},32);memory.check(GuestAddress{arg(4)},4,Access::Write);
            // 診斷：X64ARM_TRACE_NETWORK_CONFIG=1 印出介面清單與最佳介面查詢的參數與結果（前 60 次與之後每 500 次）。
            static const bool trace_config=std::getenv("X64ARM_TRACE_NETWORK_CONFIG")!=nullptr;
            if(trace_config){static std::atomic<std::uint64_t> count{};const auto n=count.fetch_add(1);if(n<60 || n%500==0)
                std::fprintf(stderr,"[netcfg] pid=%d GetAdaptersAddresses#%llu family=%u flags=%x buffer=%d capacity=%llu required=%zu\n",static_cast<int>(::getpid()),static_cast<unsigned long long>(n),family,flags_value,arg(3)?1:0,static_cast<unsigned long long>(capacity),bytes.size());}
            if(bytes.empty())result=232;
            else if(!arg(3) || capacity<bytes.size()) {memory.store(GuestAddress{arg(4)},32,bytes.size());result=111;}
            else {
                for(const auto at:pointers) {std::uint64_t offset=0;for(unsigned i=0;i<unit;++i)offset|=std::uint64_t{bytes[at+i]}<<(i*8);put(at,arg(3)+offset,unit);}
                memory.write(GuestAddress{arg(3)},bytes);memory.store(GuestAddress{arg(4)},32,bytes.size());
            }
        }
    }
    arg.return_to(state,result);return std::nullopt;
}
#include "iphelper_extras.inc"
#include "iphelper_notifications.inc"
}
