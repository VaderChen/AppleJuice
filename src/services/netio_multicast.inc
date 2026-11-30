// 多播成員資格由核心持有，Winsock 加入、離開及最後一個 socket 關閉後均重新讀取。
namespace {
using MulticastRow=std::array<std::uint8_t,48>;
using MulticastTable=std::map<LocalAddressKey,MulticastRow>;

bool multicast_address(std::span<const std::uint8_t> ip){
    const auto family=route_field<std::uint16_t>(ip,0);
    return (family==2 && (ip[4]&0xf0)==0xe0) || (family==23 && ip[8]==0xff);
}
LocalAddressKey multicast_key(const NetworkInterface& iface,std::span<const std::uint8_t> ip,const IpInterfaceSettings& settings){
    LocalAddressKey key{iface.index,{}};
    auto& address=key.second;address[0]=ip[0];
    if(ip[0]==2){std::copy_n(ip.begin()+4,4,address.begin()+4);return key;}
    std::copy_n(ip.begin()+8,16,address.begin()+8);
    const unsigned level=ip[9]&15u;
    const unsigned zone=level && level<14?settings.value(iface,23,80+4*level,level<=3?iface.index:1u):0u;
    route_put(address,24,zone);
    return key;
}
unsigned multicast_memberships(const NetworkConfiguration& config,const IpInterfaceSettings& settings,MulticastTable& rows){
#if defined(__APPLE__)
    ifmaddrs* first=nullptr;
    if(::getifmaddrs(&first))return errno==ENOMEM || errno==ENOBUFS?8:31;
    struct List{ifmaddrs* p;~List(){if(p)::freeifmaddrs(p);}} list{first};
    std::map<unsigned,const NetworkInterface*> interfaces;
    for(const auto& iface:config.interfaces)interfaces.emplace(iface.index,&iface);
    for(auto* entry=first;entry;entry=entry->ifma_next){
        const auto* ip=entry->ifma_addr;
        const auto* link=reinterpret_cast<const sockaddr_dl*>(entry->ifma_name);
        if(!ip || !link || link->sdl_family!=AF_LINK || link->sdl_len<offsetof(sockaddr_dl,sdl_data))continue;
        if(!((ip->sa_family==AF_INET && ip->sa_len>=sizeof(sockaddr_in)) ||
             (ip->sa_family==AF_INET6 && ip->sa_len>=sizeof(sockaddr_in6))))continue;
        const auto iface=interfaces.find(link->sdl_index);if(iface==interfaces.end())continue;
        auto address=socket_bytes(ip);clear_embedded_scope(address);
        if(!multicast_address(address))continue;
        auto key=multicast_key(*iface->second,address,settings);
        auto& row=rows[key];std::copy(key.second.begin(),key.second.end(),row.begin());
        route_put(row,28,key.first);route_put(row,32,interface_luid(*iface->second));
        if(row[0]==23)route_put(row,40,route_field<unsigned>(row,24));
    }
    return 0;
#else
    (void)config;(void)settings;(void)rows;return 50;
#endif
}
}
std::optional<std::uint32_t> WindowsServices::invoke_multicast(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    const auto finish=[&](unsigned e){arg.return_to(state,mib_status(service,e));return std::optional<std::uint32_t>{};};
    const bool table=service.symbol=="GetMulticastIpAddressTable";
    const auto output=arg(table?1:0);
    if(!output)return finish(87);
    try{
        MulticastRow input{};
        if(table)memory.store(GuestAddress{output},x86_?32:64,0);
        else{memory.read(GuestAddress{output},input);memory.check(GuestAddress{output},input.size(),Access::Write);}
        const auto family=table?static_cast<std::uint16_t>(arg(0)):route_field<std::uint16_t>(input,0);
        if(family!=2 && family!=23 && !(table && !family))return finish(87);
        const auto luid=route_field<std::uint64_t>(input,32);const auto index=route_field<unsigned>(input,28);
        if(!table && ((!luid && !index) || !multicast_address(input)))return finish(87);
        if(!runtime_.network.external_io)throw HostCallFault("compare 不支援原生多播成員查詢");
        auto& config=*runtime_.network.configuration;
        if(!refresh_configuration(config,true,false))return finish(31);
        const auto* iface=table?nullptr:neighbor_interface(config,luid,index);
        if(!table && !iface)return finish(2);
        IpInterfaceSettings settings;
        if(auto e=settings.snapshot(open_network_state_directory("ip-interfaces")))return finish(e);
        MulticastTable members;
        if(auto e=multicast_memberships(config,settings,members))return finish(e);
        if(table){
            std::vector<std::uint8_t> bytes;
            for(const auto& [key,row]:members)if(!family || row[0]==family)bytes.insert(bytes.end(),row.begin(),row.end());
            if(bytes.empty())return finish(1168);
            return finish(publish_mib_table(state,memory,output,bytes.size()/sizeof(MulticastRow),bytes));
        }
        const auto key=multicast_key(*iface,input,settings);
        if(family==23 && route_field<unsigned>(input,24) && route_field<unsigned>(input,24)!=route_field<unsigned>(key.second,24))return finish(87);
        auto found=members.find(key);if(found==members.end())return finish(1168);
        memory.write(GuestAddress{output},found->second);return finish(0);
    }catch(const MemoryFault&){return finish(87);}catch(const std::bad_alloc&){return finish(8);}
}
