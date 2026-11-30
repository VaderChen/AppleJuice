// 宿主鄰居快取加上每個沙箱的異動。目錄鎖、暫存檔及 renameat 讓父子程序看到一致的一次異動。
namespace {
using NeighborRow=std::array<std::uint8_t,88>;
using NeighborKey=std::pair<std::uint32_t,std::array<std::uint8_t,17>>;

template<class T> T neighbor_value(const NeighborRow& row,std::size_t offset){
    T value;std::memcpy(&value,row.data()+offset,sizeof(value));return value;
}
template<class T> void neighbor_put(NeighborRow& row,std::size_t offset,T value){
    std::memcpy(row.data()+offset,&value,sizeof(value));
}
NeighborKey neighbor_key(const NeighborRow& row){
    NeighborKey key{};
    key.first=neighbor_value<std::uint32_t>(row,28);key.second[0]=row[0];
    std::copy_n(row.begin()+(row[0]==2?4:8),row[0]==2?4:16,key.second.begin()+1);
    return key;
}
const NetworkInterface* neighbor_interface(const NetworkConfiguration& config,std::uint64_t luid,std::uint32_t index){
    const auto it=std::find_if(config.interfaces.begin(),config.interfaces.end(),[&](const auto& i){
        return luid?interface_luid(i)==luid:i.index==index;
    });
    return it==config.interfaces.end()?nullptr:&*it;
}
bool neighbor_address_equal(const NeighborRow& row,std::span<const std::uint8_t> ip){
    const auto offset=row[0]==2?4u:8u,length=row[0]==2?4u:16u;
    return ip.size()>=offset+length && ip[0]==row[0] && !ip[1] &&
           std::equal(row.begin()+offset,row.begin()+offset+length,ip.begin()+offset);
}
bool neighbor_scoped(const NeighborRow& row){
    return row[0]==23 && ((row[8]==0xfe && (row[9]&0xc0)==0x80) || (row[8]==0xff && (row[9]&15)<=2));
}
unsigned normalize_neighbor(NeighborRow& row,const NetworkInterface& iface){
    const auto family=neighbor_value<std::uint16_t>(row,0);
    if(family!=2 && family!=23)return 87;
    const unsigned offset=family==2?4:8,length=family==2?4:16;
    if(std::none_of(row.begin()+offset,row.begin()+offset+length,[](auto b){return b!=0;}))return 87;
    if(neighbor_scoped(row)){
        const auto scope=neighbor_value<std::uint32_t>(row,24);
        if(scope && scope!=iface.index)return 87;
        neighbor_put(row,24,iface.index);
    }else std::fill(row.begin()+24,row.begin()+28,0);
    std::fill(row.begin()+2,row.begin()+offset,0);
    if(family==2)std::fill(row.begin()+8,row.begin()+28,0);
    neighbor_put(row,28,iface.index);neighbor_put(row,32,interface_luid(iface));
    return 0;
}
struct NeighborChange {
    std::array<std::uint8_t,16> guid{};
    NeighborRow row{};
    std::uint8_t hidden{};
};
static_assert(sizeof(NeighborChange)==105);
struct NeighborCache {
    int directory;
    std::map<NeighborKey,NeighborRow> native,visible;
    std::map<NeighborKey,NeighborChange> changes;

    unsigned load(const NetworkConfiguration& config,std::uint16_t family){
        if(directory<0)return 8;
        while(::flock(directory,LOCK_EX)<0)if(errno!=EINTR)return 31;
        std::vector<NeighborRow> rows;
        if(auto error=neighbor_table_rows(config,family,rows))return error;
        for(const auto& row:rows)native[neighbor_key(row)]=row;
        visible=native;
        std::vector<NeighborChange> saved;
        if(const auto error=read_netio_records(directory,saved))return error;
        for(const auto& record:saved){
            const auto key=neighbor_key(record.row);
            const auto* iface=neighbor_interface(config,0,key.first);
            if(!iface || interface_guid(*iface)!=record.guid)continue;
            if(record.hidden>1 || (key.second[0]!=2 && key.second[0]!=23) || neighbor_value<std::uint32_t>(record.row,72)>32)return 13;
            changes[key]=record;
            if(family && family!=key.second[0])continue;
            if(record.hidden)visible.erase(key);else visible[key]=record.row;
        }
        return 0;
    }
    void remove(const NeighborKey& key,const NetworkInterface& iface){
        if(auto i=native.find(key);i!=native.end())changes[key]={interface_guid(iface),i->second,1};
        else changes.erase(key);
    }
    unsigned save() const{
        std::vector<NeighborChange> records;records.reserve(changes.size());
        for(const auto& [key,record]:changes)records.push_back(record);
        return write_netio_records(directory,records);
    }
};
bool neighbor_loopback(const NeighborRow& row){
    return row[0]==2?row[4]==127:row[23]==1 && std::all_of(row.begin()+8,row.begin()+23,[](auto b){return !b;});
}
unsigned resolve_neighbor(const NetworkConfiguration& config,const NetworkInterface& iface,NeighborRow& row,
                          std::span<const std::uint8_t> source){
    const auto family=row[0];
    if(neighbor_loopback(row))return 87;
    if(!source.empty()){
        if(source[0]!=family || source[1])return 87;
        NeighborRow local{};std::copy_n(source.begin(),28,local.begin());
        const auto start=family==2?4:8,length=family==2?4:16;
        if(std::any_of(local.begin()+start,local.begin()+start+length,[](auto b){return b!=0;}) &&
           (normalize_neighbor(local,iface) || std::none_of(iface.addresses.begin(),iface.addresses.end(),
                [&](const auto& a){return neighbor_address_equal(local,a.bytes);})))return 1168;
    }
    const auto physical=[&](std::span<const std::uint8_t> mac)->unsigned{
        if(mac.empty() || mac.size()>32)return 67;
        std::fill(row.begin()+40,row.end(),0);std::copy(mac.begin(),mac.end(),row.begin()+40);
        neighbor_put(row,72,static_cast<std::uint32_t>(mac.size()));neighbor_put(row,76,6u);return 0;
    };
    if(std::any_of(iface.addresses.begin(),iface.addresses.end(),[&](const auto& a){return neighbor_address_equal(row,a.bytes);}))
        return physical(iface.physical);
    if(iface.physical.size()==6 && iface.multicast){
        if(family==2 && (row[4]&0xf0)==0xe0)
            return physical(std::array<std::uint8_t,6>{1,0,0x5e,static_cast<std::uint8_t>(row[5]&127),row[6],row[7]});
        if(family==23 && row[8]==0xff)
            return physical(std::array<std::uint8_t,6>{0x33,0x33,row[20],row[21],row[22],row[23]});
    }
#if defined(__APPLE__)
    // 只解析指定介面上的直接鄰居。使用宿主 ARP／NDP，避免將遠端 IP 誤配成閘道 MAC。
    const auto route=query_route(config,interface_luid(iface),iface.index,source,std::span(row).first(28));
    const auto offset=family==2?48:52,length=family==2?4:16;
    if(route.status || std::any_of(route.row.begin()+offset,route.row.begin()+offset+length,[](auto b){return b!=0;}))return 67;
    const int af=family==2?AF_INET:AF_INET6;
    StackDirectory probe{::socket(af,SOCK_DGRAM,0)};
    if(probe.fd<0 || ::setsockopt(probe.fd,family==2?IPPROTO_IP:IPPROTO_IPV6,
            family==2?IP_BOUND_IF:IPV6_BOUND_IF,&iface.index,sizeof(iface.index)))return 67;
    const auto address=[&](std::span<const std::uint8_t> ip,unsigned short port){
        sockaddr_storage storage{};
        if(family==2){
            auto& sa=reinterpret_cast<sockaddr_in&>(storage);sa.sin_family=AF_INET;sa.sin_len=sizeof(sa);
            sa.sin_port=htons(port);std::memcpy(&sa.sin_addr,ip.data()+4,4);
        }else{
            auto& sa=reinterpret_cast<sockaddr_in6&>(storage);sa.sin6_family=AF_INET6;sa.sin6_len=sizeof(sa);
            sa.sin6_port=htons(port);std::memcpy(&sa.sin6_addr,ip.data()+8,16);std::memcpy(&sa.sin6_scope_id,ip.data()+24,4);
        }
        return storage;
    };
    if(!source.empty()){
        auto local=address(source,0);
        if(::bind(probe.fd,reinterpret_cast<sockaddr*>(&local),local.ss_len))return 1168;
    }
    auto remote=address(row,9);
    if(::sendto(probe.fd,"",0,MSG_DONTWAIT,reinterpret_cast<sockaddr*>(&remote),remote.ss_len)<0)return 67;
    const auto key=neighbor_key(row);
    for(unsigned attempt=0;attempt<21;attempt++){
        if(attempt)std::this_thread::sleep_for(std::chrono::milliseconds(50));
        std::vector<NeighborRow> rows;
        if(auto error=neighbor_table_rows(config,family,rows))return error;
        for(const auto& item:rows)if(neighbor_key(item)==key && neighbor_value<std::uint32_t>(item,72) && item[76]>=2){
            row=item;return 0;
        }
    }
    return 67;
#else
    return 50;
#endif
}
}
