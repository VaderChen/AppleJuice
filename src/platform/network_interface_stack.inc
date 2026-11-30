// 從宿主查詢實際的直接上下層關係。Windows 的 IfIndex 由同一份介面快照提供。
std::uint32_t interface_stack(const NetworkConfiguration& config,InterfaceStack& result){
    std::map<std::string,std::uint32_t,std::less<>> indices;
    for(const auto& item:config.interfaces)indices.emplace(item.name,item.index);
    const auto add=[&](std::uint32_t higher,std::string_view lower){
        const auto it=indices.find(lower);
        if(it!=indices.end() && higher!=it->second)result.emplace(higher,it->second);
    };
#if defined(__APPLE__)
    struct Socket {int fd;~Socket(){if(fd>=0)::close(fd);}} socket{::socket(AF_INET,SOCK_DGRAM,0)};
    if(socket.fd<0)return 31;
    // Darwin 的橋接、VLAN、鏈路聚合皆為具數字單元編號的複製介面；
    // 部分版本在 AF_LINK 與 if_data 中將其一律列為 Ethernet。
    const auto clone=[](std::string_view name,std::string_view family){
        return name.starts_with(family) && name.size()>family.size() &&
               name.find_first_not_of("0123456789",family.size())==name.npos;
    };
#pragma pack(push,4)
    struct BridgeMember {char name[IFNAMSIZ];std::uint8_t attributes[64];};
    struct BridgeList {std::uint32_t bytes;BridgeMember* members;};
    struct Vlan {char parent[IFNAMSIZ];std::uint16_t tag;};
    struct BondMember {char name[IFNAMSIZ];std::uint8_t lacp[20];std::uint32_t reserved[8];};
    struct BondStatus {
        std::uint32_t operation;
        int version,total,capacity;
        std::uint64_t buffer;
        std::uint16_t key;
        std::uint8_t mode,padding;
        std::uint32_t reserved[3];
    };
#pragma pack(pop)
    static_assert(sizeof(BridgeMember)==80 && sizeof(BridgeList)==12 && sizeof(BondMember)==68 && sizeof(BondStatus)==40);
    for(const auto& item:config.interfaces){
        if(item.name.size()>=IFNAMSIZ)continue;
        if(item.type==IFT_BRIDGE || clone(item.name,"bridge")){
            std::vector<BridgeMember> members(8);
            for(;;){
                const auto size=members.size()*sizeof(BridgeMember);
                if(size>UINT32_MAX)return 8;
                BridgeList list{static_cast<std::uint32_t>(size),members.data()};
                ifdrv req{};
                item.name.copy(req.ifd_name,IFNAMSIZ-1);
                req.ifd_cmd=6; // BRDGGIFS
                req.ifd_len=sizeof list;req.ifd_data=&list;
                if(::ioctl(socket.fd,SIOCGDRVSPEC,&req)<0){if(errno==ENXIO || errno==ENODEV)break;return 31;}
                if(list.bytes%sizeof(BridgeMember))return 13;
                if(list.bytes<size){
                    for(std::size_t i=0;i<list.bytes/sizeof(BridgeMember);++i)
                        add(item.index,{members[i].name,strnlen(members[i].name,IFNAMSIZ)});
                    break;
                }
                members.resize(std::max(members.size()*2,list.bytes/sizeof(BridgeMember)+1));
            }
        }else if(item.type==IFT_L2VLAN || clone(item.name,"vlan")){
            Vlan vlan{};ifreq req{};item.name.copy(req.ifr_name,IFNAMSIZ-1);
            req.ifr_data=reinterpret_cast<caddr_t>(&vlan);
            if(::ioctl(socket.fd,SIOCGETVLAN,&req)<0){if(errno==ENXIO || errno==ENODEV)continue;return 31;}
            add(item.index,{vlan.parent,strnlen(vlan.parent,IFNAMSIZ)});
        }else if(item.type==IFT_IEEE8023ADLAG || clone(item.name,"bond")){
            std::vector<BondMember> members;
            for(;;){
                BondStatus status{};status.operation=3;status.version=1; // IF_BOND_OP_GET_STATUS
                status.capacity=static_cast<int>(members.size());
                status.buffer=reinterpret_cast<std::uintptr_t>(members.data());
                ifreq req{};item.name.copy(req.ifr_name,IFNAMSIZ-1);
                req.ifr_data=reinterpret_cast<caddr_t>(&status);
                if(::ioctl(socket.fd,SIOCGIFBOND,&req)<0){if(errno==ENXIO || errno==ENODEV)break;return 31;}
                if(status.total<0)return 13;
                if(static_cast<std::size_t>(status.total)>members.size()){
                    members.resize(static_cast<std::size_t>(status.total));continue;
                }
                for(int i=0;i<status.total;++i){
                    const auto& member=members[static_cast<std::size_t>(i)];
                    add(item.index,{member.name,strnlen(member.name,IFNAMSIZ)});
                }
                break;
            }
        }
    }
    // 撥接等服務的分層由 SystemConfiguration 提供，只有快照中的兩個 BSD 介面才能構成一列。
    Owned preferences(SCPreferencesCreate(nullptr,CFSTR("AppleJuice IP Helper"),nullptr));
    if(preferences.value){
        Owned services(SCNetworkServiceCopyAll(static_cast<SCPreferencesRef>(const_cast<void*>(preferences.value))));
        if(services.value){
            const auto list=static_cast<CFArrayRef>(services.value);
            for(CFIndex i=0;i<CFArrayGetCount(list);++i){
                const auto service=static_cast<SCNetworkServiceRef>(CFArrayGetValueAtIndex(list,i));
                for(auto upper=SCNetworkServiceGetInterface(service);upper;){
                    const auto lower=SCNetworkInterfaceGetInterface(upper);
                    if(!lower || lower==upper)break;
                    const auto pos=indices.find(string(SCNetworkInterfaceGetBSDName(upper)));
                    if(pos!=indices.end())add(pos->second,string(SCNetworkInterfaceGetBSDName(lower)));
                    upper=lower;
                }
            }
        }
    }
#elif defined(__linux__)
    for(const auto& item:config.interfaces){
        std::error_code error;
        std::filesystem::directory_iterator entries(std::filesystem::path("/sys/class/net")/item.name,error),end;
        if(error==std::errc::no_such_file_or_directory)continue;
        for(;!error && entries!=end;entries.increment(error)){
            const auto name=entries->path().filename().string();
            if(name.starts_with("lower_"))add(item.index,std::string_view(name).substr(6));
        }
        if(error)return 31;
    }
#else
    return 50;
#endif
    return 0;
}
