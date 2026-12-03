#include "x64arm/windows_services.hpp"
#include "x64arm/startup_profile.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/registry_store.hpp"
#include "x64arm/security_descriptor.hpp"
#include "iphelper_legacy.hpp"
#include "netio_interface_name.h"
#include "netio_mib.h"
#include "token_elevation.hpp"
#include <bit>
#include <sys/file.h>
#include <sys/stat.h>
#include "ipv4_prefix.h"
#include "http_proxy_configuration.hpp"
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
    put(1192,item.speed,8);put(1200,item.speed,8);if(statistics)for(unsigned i=0;i<item.statistics.size();++i)put(1208+i*8,item.statistics[i],8);return bytes;
}
std::vector<std::uint8_t> socket_bytes(const sockaddr* value) {
    if (!value) return {};
    std::vector<std::uint8_t> result;
    if (value->sa_family==AF_INET) {result.resize(16);result[0]=2;std::memcpy(result.data()+4,&reinterpret_cast<const sockaddr_in*>(value)->sin_addr,4);}
    else if (value->sa_family==AF_INET6) {
        result.resize(28);result[0]=23;const auto* address=reinterpret_cast<const sockaddr_in6*>(value);
        std::memcpy(result.data()+8,&address->sin6_addr,16);std::memcpy(result.data()+24,&address->sin6_scope_id,4);
    }
    return result;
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
        if(!snapshot || watch.snapshot==*snapshot)continue;watch.pending=false;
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
        }catch(const Error& error){result=error.code;}catch(const MemoryFault&){result=87;}catch(const std::bad_alloc&){result=8;}
        arg.return_to(state,result);return std::nullopt;
    }
    if(service.symbol=="WinHttpGetDefaultProxyConfiguration" || service.symbol=="WinHttpSetDefaultProxyConfiguration"){
        const bool setting=service.symbol=="WinHttpSetDefaultProxyConfiguration";
        const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
        using http_proxy::Error;
        try {
            if(!arg(0))throw Error{87};memory.check(GuestAddress{arg(0)},unit*3,setting?Access::Read:Access::Write);
            http_proxy::Configuration config;bool named=false;
            if(setting){
                const auto access=memory.load(GuestAddress{arg(0)},32);if(access!=1 && access!=3)throw Error{87};named=access==3;
                if(named)for(unsigned i=0;i<2;++i){const auto p=memory.load(GuestAddress{arg(0)+unit*(i+1)},bits);if(!p && !i)throw Error{87};
                    const auto value=p?read_utf16(memory,GuestAddress{p},65536):std::u16string{};auto& text=i?config.bypass:config.proxy;
                    for(auto c:value){if(c>127)throw Error{87};text.push_back(static_cast<char>(c));}}
            }
            if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
            auto& registry=runtime_.registry;RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,!setting);
            if(transaction.error)throw Error{transaction.error};
            if(setting){
                auto before=registry;bool accepted=false;
                struct Rollback {RegistryState& target;RegistryState& before;bool& accepted;~Rollback(){if(!accepted)target=std::move(before);}} rollback{registry,before,accepted};
                std::vector<std::u16string> created;const auto path=http_proxy::key(x86_);
                for(std::size_t cursor=0;;){
                    const auto slash=path.find(u'\\',cursor+1),end=slash==path.npos?path.size():slash;const auto part=path.substr(0,end);
                    if(!registry.keys.contains(part)){
                        if(registry.keys.size()>=4096)throw Error{8};const auto parent=part.substr(0,part.find_last_of(u'\\'));
                        if(part.size()>1){(void)registry_security_access(parent,4);registry.security_descriptors[part]=registry_creation_descriptor(registry_security_descriptor(parent),{});}
                        registry.keys.try_emplace(part);registry.display_names.try_emplace(part,part.substr(part.find_last_of(u'\\')+1));
                        registry.modified_times[part]=runtime_.system_filetime();registry.modified_times[parent]=runtime_.system_filetime();created.push_back(parent);
                    }
                    if(end==path.size())break;cursor=end;
                }
                (void)registry_security_access(path,2);auto data=http_proxy::encode(config,named);auto& values=registry.keys.at(path);
                const auto old=values.find(std::u16string(http_proxy::value_name));const auto previous=old==values.end()?0:old->second.bytes.size();
                if(registry.bytes-previous+data.size()>output_limit || (old==values.end() && registry.values>=4096))throw Error{8};
                registry.bytes=registry.bytes-previous+data.size();if(old==values.end())++registry.values;
                values[std::u16string(http_proxy::value_name)]={3,std::move(data),u"WinHttpSettings"};registry.modified_times[path]=runtime_.system_filetime();
                if(const auto error=transaction.commit())throw Error{error};accepted=true;
                for(const auto& parent:created)poll_registry_notifications(false,parent,1);poll_registry_notifications(false,path,4);
            }else{
                const auto path=http_proxy::key(x86_);if(registry.keys.contains(path))(void)registry_security_access(path,1);
                config=http_proxy::read(registry,x86_);std::array<std::uint64_t,2> pointers{};
                try {
                    for(unsigned i=0;i<2;++i){const auto& text=i?config.bypass:config.proxy;if(text.empty())continue;std::u16string wide(text.begin(),text.end());const auto bytes=utf16_bytes(wide);
                        const auto p=allocate_heap(memory,bytes.size());if(!p)throw Error{8};pointers[i]=p;memory.write(GuestAddress{p},bytes);gui_.global_memory.emplace(p,GuiGlobalMemory{p,bytes.size(),0,0,false});}
                    memory.write(GuestAddress{arg(0)},std::vector<std::uint8_t>(unit*3));memory.store(GuestAddress{arg(0)},32,config.proxy.empty()?1:3);
                    for(unsigned i=0;i<2;++i)memory.store(GuestAddress{arg(0)+unit*(i+1)},bits,pointers[i]);
                }catch(...){for(auto p:pointers)if(p){gui_.global_memory.erase(p);(void)free_heap(memory,p,state);}throw;}
            }
            result=1;
        }catch(const Error& error){last_error_=error.code;}catch(const SecurityDescriptorError& error){last_error_=error.code;}catch(const MemoryFault&){last_error_=998;}catch(const std::bad_alloc&){last_error_=8;}
        arg.return_to(state,result);return std::nullopt;
    }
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
                const auto found=std::find_if(address_notifications_.begin(),address_notifications_.end(),[&](const auto& p){return p.second.overlapped==arg(0) && p.second.pending;});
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
                if(!result){std::uint32_t index=0;for(unsigned i=0;i<4;++i)index|=std::uint32_t(route.row[8+i])<<(8*i);memory.store(GuestAddress{arg(1)},32,index);}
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
                auto effective=config;unicast.apply(effective);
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
            for (const auto& item:effective.interfaces) {

                std::vector<std::vector<std::uint8_t>> anycast_list;
                unsigned enabled=0;
                for(const auto& address:item.addresses)enabled|=address.bytes[0]==2?128u:256u;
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
                const auto wide_name=utf16_bytes(utf8_to_utf16(item.name)),empty=utf16_bytes(u"");const auto wide_at=append(wide_name),empty_at=append(empty);
                const auto description=utf16_bytes(utf8_to_utf16(item.description.empty()?item.name:item.description));const auto description_at=append(description);
                pointer(at+8+6*unit,empty_at);pointer(at+8+7*unit,description_at);if (!(flags_value&32))pointer(at+8+8*unit,wide_at);
                std::copy(item.physical.begin(),item.physical.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at+physical));put(at+physical+8,item.physical.size(),4);
                put(at+physical+12,enabled|(item.multicast?0U:16U)|(item.dhcp_enabled?4U:0U),4);put(at+physical+16,settings.value(item,(family==23 || !(enabled&128u))?23:2,152,item.mtu),4);put(at+physical+20,item.type,4);put(at+physical+24,item.status,4);
                // 有 IPv6 位址才有 IPv6 介面索引；ZoneIndices 依 SCOPE_LEVEL：介面／鏈路／子網為該介面，
                // 管理至組織層級使用預設區域 1，全域層級為 0。
                const bool ipv6=(enabled&256u)!=0;
                put(at+physical+28,ipv6?item.index:0,4);
                if(ipv6)for(unsigned level=0;level<16;++level)
                    put(at+physical+32+level*4,settings.value(item,23,80+4*level,level && level<14?(level<=3?item.index:1u):0u),4);
                if(enabled&128u)put(at+(x86_?168:216),settings.metric(item,2),4);
                if(ipv6)put(at+(x86_?172:220),settings.metric(item,23),4);
                put(at+(x86_?176:224),interface_luid(item),8);put(at+(x86_?192:248),1,4);
                put(at+(x86_?144:184),item.speed,8);put(at+(x86_?152:192),item.speed,8);put(at+(x86_?212:268),1,4);put(at+(x86_?216:272),item.type==131?1:0,4);
                std::optional<std::size_t> last_unicast,last_prefix,last_dns;
                for(const auto& address:item.addresses) {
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
                if (!(flags_value&8) && item.type!=24 && item.status==1) for(const auto& address:config.dns) {
                    if(family && address[0]!=family)continue;
                    const auto node=allocate(x86_?24:32);pointer(last_dns?*last_dns+8:at+8+5*unit,node);last_dns=node;put(node,x86_?24:32,4);
                    const auto socket_at=append(address);pointer(node+node_socket,socket_at);put(node+node_socket+unit,address.size(),4);
                }
                // WINS 與閘道節點和 DNS 節點同形：Length／Reserved、Next、SOCKET_ADDRESS。
                const auto address_list=[&](std::size_t head,const std::vector<std::vector<std::uint8_t>>& values){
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
                address_list(at+8+3*unit,anycast_list);
                address_list(at+8+4*unit,multicast_list);
                if (flags_value&0x40) address_list(at+(x86_?160:200),ipv4_list(item.wins));
                if (flags_value&0x80) {
                    auto gateways=ipv4_list(item.gateways);gateways.insert(gateways.end(),item.ipv6_gateways.begin(),item.ipv6_gateways.end());
                    address_list(at+(x86_?164:208),gateways);
                }
            }
            const auto capacity=memory.load(GuestAddress{arg(4)},32);memory.check(GuestAddress{arg(4)},4,Access::Write);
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
