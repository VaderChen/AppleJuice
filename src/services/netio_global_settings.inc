// 沙箱內的 Windows IP 全域設定。零代表沿用宿主，兩個位址家族各有自己的設定。
namespace {
struct GlobalIpSettings {
    std::uint32_t forwarding{},hops{};
};
unsigned global_ip_settings(int fd,unsigned family,GlobalIpSettings& values,const GlobalIpSettings* change=nullptr){
    StackDirectory directory{fd};
    if(family!=2 && family!=23)return 87;
    if(fd<0)return 8;
    while(::flock(fd,change?LOCK_EX:LOCK_SH)<0)if(errno!=EINTR)return 31;
    std::vector<std::array<GlobalIpSettings,2>> records;
    if(auto error=read_netio_records(fd,records,1))return error;
    if(records.empty())records.resize(1);
    auto& entry=records.front()[family==23];
    if(entry.forwarding>2 || entry.hops>255)return 13;
    if(change){
        if(change->forwarding!=UINT32_MAX)entry.forwarding=change->forwarding;
        if(change->hops!=UINT32_MAX)entry.hops=change->hops;
        if(auto error=write_netio_records(fd,records,1))return error;
    }
    values=entry;
    return 0;
}
}

unsigned WindowsServices::default_ip_socket_hops(int family,int& hops){
    hops=0;
    if(family!=AF_INET && family!=AF_INET6)return 0;
    GlobalIpSettings settings;
    if(auto error=global_ip_settings(open_network_state_directory("ip-global"),family==AF_INET?2:23,settings))
        return error==8?10055:10107;
    hops=static_cast<int>(settings.hops);
    return 0;
}
