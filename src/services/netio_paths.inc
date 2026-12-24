// 路徑以來源、目的及介面識別。原生核心的逐目的地路徑與沙箱實際使用的路徑共用 Windows ABI。
namespace {
using PathAddress=std::array<std::uint8_t,28>;
using PathRow=std::array<std::uint8_t,136>;
struct PathKey {
    PathAddress source,destination;
    unsigned index;
    auto operator<=>(const PathKey&) const=default;
};
PathAddress path_address(std::span<const std::uint8_t> bytes,unsigned index=0){
    PathAddress result{};
    if(bytes.size()<2)return result;
    const auto family=route_field<std::uint16_t>(bytes,0);
    if(family==2 && bytes.size()>=8){result[0]=2;std::copy_n(bytes.begin()+4,4,result.begin()+4);}
    if(family==23 && bytes.size()>=28){
        result[0]=23;std::copy_n(bytes.begin()+8,16,result.begin()+8);
        const unsigned scope=route_field<unsigned>(bytes,24);
        if(result[8]==0xfe && (result[9]&0xc0)==0x80)route_put(result,24,scope?scope:index);
        else if(result[8]==0xff && (result[9]&15)<14)route_put(result,24,scope?scope:index);
    }
    return result;
}
bool path_unspecified(const PathAddress& ip){
    const auto first=ip[0]==2?4:8,length=ip[0]==2?4:16;
    return std::all_of(ip.begin()+first,ip.begin()+first+length,[](auto b){return !b;});
}
PathKey path_key(const PathRow& row){
    return {path_address(row),path_address(std::span(row).subspan(28)),route_field<unsigned>(row,64)};
}
struct PathRecord {
    PathRow row{};
    std::array<std::uint8_t,16> guid{};
    std::uint64_t use{},updated{};
    std::array<std::uint64_t,2> revision{};
    std::uint64_t expires{},confirmed_at{};
    unsigned hidden{},prefix{};
};
static_assert(sizeof(PathRecord)==208);
using PathMap=std::map<PathKey,PathRecord>;
PathRecord make_path(const NetworkInterface& iface,const PathKey& key,const PathAddress& next,unsigned mtu){
    PathRecord record{};record.guid=interface_guid(iface);auto& r=record.row;
    std::copy(key.source.begin(),key.source.end(),r.begin());
    std::copy(key.destination.begin(),key.destination.end(),r.begin()+28);
    route_put(r,56,interface_luid(iface));route_put(r,64,iface.index);
    const auto& hop=path_unspecified(next)?key.destination:next;
    std::copy(hop.begin(),hop.end(),r.begin()+68);route_put(r,96,mtu);
    route_put(r,120,iface.speed);route_put(r,128,iface.speed);
    return record;
}
// 路由傾印並非每筆均附 RTA_IFA；從同一介面的相同範圍位址選出最長相符前置。
PathAddress path_source(const NetworkInterface& iface,const PathAddress& dest){
    PathAddress selected{};int best=-1;
    const unsigned first=dest[0]==2?4u:8u,bits=dest[0]==2?32u:128u;
    for(const auto& a:iface.addresses){
        auto source=path_address(a.bytes,iface.index);
        if(source[0]!=dest[0] || path_unspecified(source))continue;
        int score=0;
        for(unsigned i=0;i<bits;++i){
            if((source[first+i/8]^dest[first+i/8])&(0x80u>>(i%8)))break;
            ++score;
        }
        if(source[0]==23 && (route_field<unsigned>(source,24)!=0)==(route_field<unsigned>(dest,24)!=0))score+=129;
        if(score>best){best=score;selected=source;}
    }
    return selected;
}
unsigned native_paths(const NetworkConfiguration& config,std::uint16_t family,const IpInterfaceSettings& settings,PathMap& result){
#if defined(__APPLE__)
    for(const auto [f,af]:std::array<std::pair<unsigned,int>,2>{{{2,AF_INET},{23,AF_INET6}}}){
        if(family && family!=f)continue;
        std::vector<RouteMessage> messages;if(auto e=route_messages(af,NET_RT_DUMP,0,messages))return e;
        for(const auto& m:messages){
            const auto& h=m.header;const auto& metrics=h.rtm_rmx;
            if(!(h.rtm_flags&RTF_HOST) || !(h.rtm_flags&(RTF_UP|RTF_REJECT)) || m.addresses[RTAX_DST].ss_family!=af)continue;
            if(!(h.rtm_flags&(RTF_LLINFO|RTF_WASCLONED)) && !metrics.rmx_pksent && !h.rtm_use)continue;
            const auto* iface=neighbor_interface(config,0,h.rtm_index);if(!iface)continue;
            const auto address=[&](unsigned at){
                auto ip=socket_bytes(reinterpret_cast<const sockaddr*>(&m.addresses[at]));
                clear_embedded_scope(ip);return path_address(ip,iface->index);
            };
            const auto dest=address(RTAX_DST);if(path_unspecified(dest))continue;
            auto source=address(RTAX_IFA);
            if(source[0]!=f || path_unspecified(source))source=path_source(*iface,dest);
            if(!source[0])continue;
            const PathKey key{source,dest,iface->index};
            auto next=address(RTAX_GATEWAY);if(next[0]!=f)next={};
            const auto link_mtu=settings.value(*iface,source[0],152,iface->mtu);
            auto record=make_path(*iface,key,next,metrics.rmx_mtu?std::min(metrics.rmx_mtu,link_mtu):link_mtu);
            route_put(record.row,100,metrics.rmx_rtt/1000u);route_put(record.row,104,metrics.rmx_rttvar/1000u);
            const auto* link=reinterpret_cast<const sockaddr_dl*>(&m.addresses[RTAX_GATEWAY]);
            record.row[112]=!(h.rtm_flags&(RTF_REJECT|RTF_BLACKHOLE)) && iface->status==1 &&
                (iface->type==24 || metrics.rmx_rtt || (link->sdl_family==AF_LINK && link->sdl_alen));
            if(record.row[112])route_put(record.row,108,settings.value(*iface,source[0],60,30000));
            record.use=(std::uint64_t{metrics.rmx_pksent}<<32)|static_cast<unsigned>(h.rtm_use);
            result[key]=record;
        }
    }
    return 0;
#else
    (void)config;(void)family;(void)settings;(void)result;return 50;
#endif
}
struct PathStore {
    PathMap saved;
    unsigned load(int directory,bool write){
        if(directory<0)return 8;
        while(::flock(directory,write?LOCK_EX:LOCK_SH)<0)if(errno!=EINTR)return 31;
        std::vector<PathRecord> records;
        if(auto e=read_netio_records(directory,records,135168))return e;
        for(const auto& r:records){
            const auto key=path_key(r.row);
            if(!key.index || !key.source[0] || key.source[0]!=key.destination[0] || r.hidden>1)return 13;
            saved[key]=r;
        }
        return 0;
    }
    unsigned save(int directory) const{
        std::vector<PathRecord> records;records.reserve(saved.size());
        for(const auto& [key,r]:saved)records.push_back(r);
        return write_netio_records(directory,records,135168);
    }
    void flush(PathMap& native,std::uint16_t family){
        std::erase_if(saved,[&](const auto& p){return !family || p.first.source[0]==family;});
        for(auto& [key,r]:native){r.hidden=1;saved[key]=r;}
    }
    template<class Valid> void merge(PathMap& rows,const NetworkConfiguration& config,std::uint16_t family,const IpInterfaceSettings& settings,Valid valid) const{
        for(const auto& [key,r]:saved){
            if(family && key.source[0]!=family)continue;
            const auto* iface=neighbor_interface(config,0,key.index);
            if(!iface || interface_guid(*iface)!=r.guid)continue;
            auto native=rows.find(key);
            if(r.hidden){
                if(native!=rows.end() && native->second.use==r.use && native->second.guid==r.guid)rows.erase(native);
                continue;
            }
            if((r.expires && route_seconds()>=r.expires) || !valid(key,r))continue;
            auto observed=r;
            if(observed.row[112] && iface->type!=24 && route_seconds()-r.confirmed_at>route_field<unsigned>(r.row,108)/1000){
                observed.row[112]=0;route_put(observed.row,108,0u);
            }
            const auto link_mtu=settings.value(*iface,key.source[0],152,iface->mtu);
            unsigned mtu=link_mtu;
            if(native!=rows.end() && std::equal(r.row.begin()+68,r.row.begin()+96,native->second.row.begin()+68)){
                const auto& n=native->second.row;mtu=std::min(mtu,route_field<unsigned>(n,96));
                if(!route_field<unsigned>(observed.row,100))std::copy_n(n.begin()+100,8,observed.row.begin()+100);
                if(n[112] && !observed.row[112])std::copy_n(n.begin()+108,5,observed.row.begin()+108);
            }
            route_put(observed.row,96,mtu);route_put(observed.row,120,iface->speed);route_put(observed.row,128,iface->speed);
            rows[key]=observed;
        }
    }
};
}

void WindowsServices::remember_ip_path(const NetworkConfiguration& config,const NetworkRoute& route,std::span<const std::uint8_t> dest,int socket_fd,bool confirmed,const std::array<std::uint64_t,2>& revision){
    const auto index=route_field<unsigned>(route.row,8);const auto* iface=neighbor_interface(config,0,index);
    if(route.status || !iface)return;
    const PathKey key{path_address(route.source,index),path_address(dest,index),index};
    if(path_unspecified(key.source) || path_unspecified(key.destination))return;
    IpInterfaceSettings settings;if(settings.snapshot(open_network_state_directory("ip-interfaces")))return;
    const auto next=path_address(std::span(route.row).subspan(44),index);
    auto record=make_path(*iface,key,next,settings.value(*iface,key.source[0],152,iface->mtu));
    record.updated=route_seconds();record.revision=revision;record.prefix=route.row[40];
    const auto lifetime=route_field<unsigned>(route.row,76);
    if(!route.row[95] && lifetime!=UINT32_MAX)record.expires=record.updated+lifetime;
    record.row[112]=confirmed || (iface->type==24 && std::any_of(iface->addresses.begin(),iface->addresses.end(),
        [&](const auto& a){return path_address(a.bytes,index)==key.destination;}));
#if defined(__APPLE__)
    tcp_connection_info info{};socklen_t size=sizeof(info);
    if(socket_fd>=0 && !::getsockopt(socket_fd,IPPROTO_TCP,TCP_CONNECTION_INFO,&info,&size)){
        route_put(record.row,100,info.tcpi_srtt);route_put(record.row,104,info.tcpi_rttvar);
        if(info.tcpi_state==TCPS_ESTABLISHED)record.row[112]=1;
    }
#endif
    if(record.row[112]){record.confirmed_at=record.updated;route_put(record.row,108,settings.value(*iface,key.source[0],60,30000));}
    StackDirectory dir{open_network_state_directory("ip-paths")};PathStore store;
    if(store.load(dir.fd,true))return;
    auto it=store.saved.find(key);
    if(it!=store.saved.end() && !it->second.hidden && it->second.guid==record.guid){
        const auto& before=it->second.row;
        if(std::equal(before.begin()+68,before.begin()+96,record.row.begin()+68)){
            if(!record.row[112]){std::copy_n(before.begin()+108,5,record.row.begin()+108);record.confirmed_at=it->second.confirmed_at;}
            if(!route_field<unsigned>(record.row,100))std::copy_n(before.begin()+100,8,record.row.begin()+100);
        }
        if(before==record.row && it->second.revision==revision && it->second.expires==record.expires &&
           it->second.prefix==record.prefix && record.confirmed_at-it->second.confirmed_at<1 && record.updated-it->second.updated<60)return;
    }
    if(it==store.saved.end() && store.saved.size()>=4096){
        auto oldest=store.saved.end();
        for(auto i=store.saved.begin();i!=store.saved.end();++i)if(!i->second.hidden && (oldest==store.saved.end() || i->second.updated<oldest->second.updated))oldest=i;
        if(oldest!=store.saved.end())store.saved.erase(oldest);
    }
    store.saved[key]=record;(void)store.save(dir.fd);
}

NetworkRoute WindowsServices::best_ip_route(NetworkConfiguration& config,std::uint64_t luid,std::uint32_t index,
                                            std::span<const std::uint8_t> source,std::span<const std::uint8_t> dest){
    std::array<std::uint64_t,2> revision{};auto route=select_ip_route(config,luid,index,source,dest,revision);
    if(runtime_.network.external_io && !route.status)remember_ip_path(config,route,dest,-1,false,revision);
    return route;
}

std::optional<std::uint32_t> WindowsServices::invoke_ip_path(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    const auto finish=[&](unsigned e){arg.return_to(state,mib_status(service,e));return std::optional<std::uint32_t>{};};
    const bool flush=service.symbol=="FlushIpPathTable",table=service.symbol=="GetIpPathTable",get=!flush && !table;
    try{
        PathRow input{};std::uint16_t family=static_cast<std::uint16_t>(arg(0));
        if(table){if(!arg(1))return finish(87);memory.store(GuestAddress{arg(1)},x86_?32:64,0);}
        if(get){
            if(!arg(0))return finish(87);
            memory.read(GuestAddress{arg(0)},input);memory.check(GuestAddress{arg(0)},input.size(),Access::Write);
            family=route_field<std::uint16_t>(input,28);auto sf=route_field<std::uint16_t>(input,0);
            if((!route_field<std::uint64_t>(input,56) && !route_field<unsigned>(input,64)) || (sf && sf!=family))return finish(87);
        }
        if(family!=2 && family!=23 && (get || family))return finish(87);
        if(flush && service.family=="iphlpapi.dll"){
            initialize_tokens();if(!elevated_administrator(runtime_.token_objects.at(effective_token_id())))return finish(5);
        }
        if(!runtime_.network.external_io)throw HostCallFault("compare 不支援原生路徑快取");
        auto& config=*runtime_.network.configuration;if(!refresh_configuration(config,true,false))return finish(31);
        const auto* iface=get?neighbor_interface(config,route_field<std::uint64_t>(input,56),route_field<unsigned>(input,64)):nullptr;
        if(get && !iface)return finish(2);
        IpInterfaceSettings settings;if(auto e=settings.snapshot(open_network_state_directory("ip-interfaces")))return finish(e);
        PathStore store;PathMap rows;
        {
            StackDirectory dir{open_network_state_directory("ip-paths")};
            if(auto e=store.load(dir.fd,flush))return finish(e);
            if(auto e=native_paths(config,family,settings,rows))return finish(e);
            if(flush){
                store.flush(rows,family);if(auto e=store.save(dir.fd))return finish(e);
                config.routes.clear();return finish(0);
            }
        }
        std::array<std::uint64_t,2> revision{};
        {
            StackDirectory dir{open_network_state_directory("ip-routes")};ForwardStore routes;
            if(auto e=routes.read(dir.fd,config,false))return finish(e);
            revision={routes.events.empty()?0:routes.events.back().serial,settings.events.empty()?0:settings.events.back().serial};
        }
        store.merge(rows,config,family,settings,[&](const PathKey& key,const PathRecord& r){
            if(r.revision==revision)return true;
            std::array<std::uint64_t,2> current{};
            const auto route=select_ip_route(config,0,key.index,key.source,key.destination,current);
            if(route.status || route.row[40]!=r.prefix || path_address(route.source,key.index)!=key.source)return false;
            auto hop=path_address(std::span(route.row).subspan(44),key.index);
            if(path_unspecified(hop))hop=key.destination;
            return hop==path_address(std::span(r.row).subspan(68),key.index);
        });
        if(table){
            if(rows.empty())return finish(1168);
            std::vector<std::uint8_t> bytes;bytes.reserve(rows.size()*sizeof(PathRow));
            for(const auto& [key,r]:rows)bytes.insert(bytes.end(),r.row.begin(),r.row.end());
            return finish(publish_mib_table(state,memory,arg(1),rows.size(),bytes));
        }
        const auto source=path_address(input,iface->index),dest=path_address(std::span(input).subspan(28),iface->index);
        for(const auto& [key,record]:rows)if(key.index==iface->index && key.destination==dest && (!source[0] || source==key.source)){
            memory.write(GuestAddress{arg(0)},record.row);return finish(0);
        }
        return finish(1168);
    }catch(const MemoryFault&){return finish(87);}catch(const std::bad_alloc&){return finish(8);}
}

// 由一般與重疊式 Winsock 路徑共用。重複使用相同路徑時，以沙箱檔案的身分檢查跨程序清除。
void WindowsServices::observe_socket_path(int fd,std::span<const std::uint8_t> peer,bool confirmed){
    if(fd<0 || !runtime_.network.external_io)return;
    struct RestoreErrno{int saved;~RestoreErrno(){errno=saved;}} restore{errno};
    try{
        sockaddr_storage local{};socklen_t length=sizeof(local);
        if(::getsockname(fd,reinterpret_cast<sockaddr*>(&local),&length) || (local.ss_family!=AF_INET && local.ss_family!=AF_INET6))return;
        auto source=path_address(socket_ip_bytes(reinterpret_cast<const sockaddr*>(&local)));
        auto dest=path_address(peer);
        if(!dest[0]){
            sockaddr_storage remote{};length=sizeof(remote);
            if(::getpeername(fd,reinterpret_cast<sockaddr*>(&remote),&length))return;
            dest=path_address(socket_ip_bytes(reinterpret_cast<const sockaddr*>(&remote)));
        }
        if(!dest[0] || path_unspecified(dest) || dest[0]!=source[0])return;
        auto& owner=runtime_.network.configuration;
        // 交錯多個端點時保留同一秒、同一份路徑表的最近觀測。
        // 清除或替換共用檔案後整批失效，不能以已送出代替已確認。
        constexpr std::size_t max_paths=8;
        struct Observation {PathAddress source{},dest{};bool confirmed{};};
        struct Recent {
            std::weak_ptr<NetworkConfiguration> owner;
            StackDirectory directory{-1};
            std::array<Observation,max_paths> entries{};
            std::size_t count{},next{};
            ino_t ino{};timespec modified{};std::uint64_t second{};
        };
        static const std::size_t capacity=[]{
            const auto* value=std::getenv("X64ARM_NETWORK_PATH_CACHE");
            return value && std::string_view(value)=="0"?1U:max_paths;
        }();
        static thread_local Recent recent;
        if(recent.owner.lock()!=owner || recent.directory.fd<0){
            if(recent.directory.fd>=0)::close(recent.directory.fd);
            recent.directory.fd=open_network_state_directory("ip-paths");recent.owner=owner;
            recent.count=recent.next=0;
        }
        struct stat before{};const auto now=route_seconds();
        const bool stamped=recent.directory.fd>=0 && !::fstatat(recent.directory.fd,"entries",&before,AT_SYMLINK_NOFOLLOW);
#if defined(__APPLE__)
        const auto modified=before.st_mtimespec;
#else
        const auto modified=before.st_mtim;
#endif
        if(!stamped || recent.ino!=before.st_ino || recent.modified.tv_sec!=modified.tv_sec ||
           recent.modified.tv_nsec!=modified.tv_nsec || recent.second!=now)recent.count=recent.next=0;
        auto slot=recent.next;
        bool upgrade=false;
        for(std::size_t i=0;i<recent.count;++i){
            const auto& item=recent.entries[i];
            if(item.source!=source || item.dest!=dest)continue;
            if(!confirmed || item.confirmed)return;
            slot=i;upgrade=true;break;
        }
        if(!refresh_configuration(*owner,true,false))return;
        std::array<std::uint64_t,2> revision{};
        auto route=select_ip_route(*owner,0,0,path_unspecified(source)?std::span<const std::uint8_t>{}:std::span<const std::uint8_t>{source},dest,revision);
        if(route.status)return;
        remember_ip_path(*owner,route,dest,fd,confirmed,revision);
        // 記錄寫入前的版本。若期間曾 flush 或替換檔案，下次一律重新核對。
        if(!stamped)return;
        recent.ino=before.st_ino;recent.modified=modified;recent.second=now;
        recent.entries[slot]={source,dest,confirmed};
        if(!upgrade){
            if(recent.count<capacity)++recent.count;
            recent.next=slot+1==capacity?0:slot+1;
        }
    }catch(const std::bad_alloc&){/* 路徑統計配置失敗不改變已完成的 socket I/O。 */}
}
