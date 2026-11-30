// 路由列使用 Windows ABI 位元組。每次交易在沙箱內同時發布路由差異及最近的通知，跨程序不會只見到其中一半。
namespace {
using ForwardRow=std::array<std::uint8_t,104>;
using OldForwardRow=std::array<std::uint8_t,56>;
struct ForwardKey{
    std::uint8_t family{};
    std::array<std::uint8_t,16> prefix{};
    std::uint8_t length{};
    std::uint32_t index{};
    std::array<std::uint8_t,16> hop{};
    auto operator<=>(const ForwardKey&) const=default;
};
ForwardKey forward_key(const ForwardRow& row){
    ForwardKey key;key.family=row[12];key.length=row[40];key.index=route_field<unsigned>(row,8);
    const auto start=key.family==2?4u:8u,size=key.family==2?4u:16u;
    std::copy_n(row.begin()+12+start,size,key.prefix.begin());
    std::copy_n(row.begin()+44+start,size,key.hop.begin());return key;
}
bool prefix_matches(const std::uint8_t* address,const std::uint8_t* network,unsigned length){
    const auto bytes=length/8,bits=length%8;
    return std::equal(network,network+bytes,address) && (!bits || ((network[bytes]^address[bytes])>>(8-bits))==0);
}
std::uint64_t route_seconds(){
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
struct ForwardRecord{
    std::uint64_t created{},updated{},serial{};
    ForwardRow row{};
    std::array<std::uint8_t,16> guid{};
    std::uint8_t type{}; // 0 覆寫、1 隱藏、2 參數通知、3 新增通知、4 刪除通知
    std::array<std::uint8_t,7> padding{};
};
static_assert(sizeof(ForwardRecord)==152);
struct ForwardStore{
    std::map<ForwardKey,ForwardRecord> changes;
    std::vector<ForwardRecord> events;
    std::map<ForwardKey,ForwardRow> native,visible;
    std::uint64_t now=route_seconds();
    unsigned read(int fd,const NetworkConfiguration& config,bool exclusive){
        if(fd<0)return 8;
        while(::flock(fd,exclusive?LOCK_EX:LOCK_SH)<0)if(errno!=EINTR)return 31;
        std::vector<ForwardRecord> records;
        if(const auto err=read_netio_records(fd,records,65536+256))return err;
        for(const auto& r:records){
            const auto key=forward_key(r.row);
            if((key.family!=2 && key.family!=23) || key.length>(key.family==2?32:128) || r.type>4)return 13;
            if(r.type>=2){events.push_back(r);continue;}
            const auto* iface=neighbor_interface(config,0,key.index);
            if(iface && r.guid==interface_guid(*iface))changes[key]=r;
        }
        return 0;
    }
    unsigned merge(const NetworkConfiguration& config,std::uint16_t family){
        std::vector<ForwardRow> rows;
        if(auto e=host_route_rows(config,family,rows))return e;
        for(const auto& row:rows)native[forward_key(row)]=row;
        visible=native;
        for(const auto& [key,r]:changes){
            if(family && key.family!=family)continue;
            if(r.type==1){visible.erase(key);continue;}
            auto row=r.row;
            if(!row[95]){
                for(auto offset:{76u,80u}){
                    const auto life=route_field<unsigned>(row,offset);
                    const auto elapsed=now-std::min(now,r.updated);
                    if(life!=UINT32_MAX)route_put(row,offset,elapsed>=life?0u:life-static_cast<unsigned>(elapsed));
                }
                if(!route_field<unsigned>(row,76)){visible.erase(key);continue;}
            }
            route_put(row,96,static_cast<unsigned>(std::min<std::uint64_t>(UINT32_MAX,now-std::min(now,r.created))));
            visible[key]=row;
        }
        return 0;
    }
    unsigned save(int fd,ForwardRecord event){
        if(changes.size()>65536)return 8;
        event.serial=events.empty()?1:events.back().serial+1;
        if(events.size()>=256)events.erase(events.begin(),events.end()-255);
        events.push_back(event);
        std::vector<ForwardRecord> rows;rows.reserve(changes.size()+events.size());
        for(const auto& [key,record]:changes)rows.push_back(record);
        rows.insert(rows.end(),events.begin(),events.end());
        return write_netio_records(fd,rows,65536+256);
    }
};
unsigned normalize_forward(ForwardRow& row,const NetworkInterface& iface){
    const auto f=route_field<std::uint16_t>(row,12);
    if((f!=2 && f!=23) || route_field<std::uint16_t>(row,44)!=f || row[40]>(f==2?32:128))return 87;
    const auto a=f==2?4u:8u,bits=f==2?32u:128u;
    for(unsigned bit=row[40];bit<bits;bit++)if(row[12+a+bit/8]&(0x80u>>(bit%8)))return 87;
    for(unsigned at:{12u,44u}){
        std::fill(row.begin()+at+2,row.begin()+at+a,0);
        if(f==2)std::fill(row.begin()+at+8,row.begin()+at+28,0);
        else{
            const bool scoped=(row[at+8]==0xfe && (row[at+9]&0xc0)==0x80) || (row[at+8]==0xff && (row[at+9]&15)<=2);
            const auto scope=route_field<unsigned>(row,at+24);
            if(scoped && scope && scope!=iface.index)return 87;
            route_put(row,at+24,scoped?iface.index:0u);
        }
    }
    std::fill(row.begin()+41,row.begin()+44,0);std::fill(row.begin()+73,row.begin()+76,0);
    route_put(row,0,interface_luid(iface));route_put(row,8,iface.index);return 0;
}
OldForwardRow old_forward(const ForwardRow& row,const NetworkInterface& iface,unsigned interface_metric){
    OldForwardRow old{};
    std::copy_n(row.begin()+16,4,old.begin());std::copy_n(row.begin()+48,4,old.begin()+12);
    for(unsigned i=0;i<row[40];i++)old[4+i/8]|=static_cast<std::uint8_t>(0x80u>>(i%8));
    const bool direct=route_field<unsigned>(old,12)==0;
    if(direct){
        const auto addr=std::find_if(iface.addresses.begin(),iface.addresses.end(),[](const auto& a){return a.bytes.size()>=8 && a.bytes[0]==2;});
        if(addr!=iface.addresses.end())std::copy_n(addr->bytes.begin()+4,4,old.begin()+12);
    }
    route_put(old,16,iface.index);route_put(old,20,direct?3u:4u);route_put(old,24,route_field<unsigned>(row,88));
    route_put(old,28,route_field<unsigned>(row,96));
    const auto total=std::uint64_t{interface_metric}+route_field<unsigned>(row,84);
    route_put(old,36,static_cast<unsigned>(std::min<std::uint64_t>(total,UINT32_MAX)));
    std::fill(old.begin()+40,old.end(),0xff);
    return old;
}
}
unsigned WindowsServices::route_table_rows(const NetworkConfiguration& config,std::uint16_t family,std::vector<ForwardRow>& rows){
    if(!runtime_.network.external_io)return host_route_rows(config,family,rows);
    StackDirectory dir{open_network_state_directory("ip-routes")};ForwardStore store;
    if(auto e=store.read(dir.fd,config,false))return e;
    if(auto e=store.merge(config,family))return e;
    for(const auto& [key,r]:store.visible)rows.push_back(r);
    return 0;
}
unsigned WindowsServices::change_ip_route(const NetworkConfiguration& config,ForwardRow row,bool create,bool erase,bool legacy){
    const auto luid=route_field<std::uint64_t>(row,0);const auto index=route_field<unsigned>(row,8);
    if(!index && !luid)return 87;
    const auto* iface=neighbor_interface(config,luid,index);
    if(!iface)return legacy?2:1168;
    if(legacy){
        const auto hop=route_field<unsigned>(row,48);
        for(const auto& a:iface->addresses)if(a.bytes.size()>=8 && a.bytes[0]==2 && route_field<unsigned>(a.bytes,4)==hop){route_put(row,48,0u);break;}
        if(!erase){
            IpInterfaceSettings settings;
            if(auto e=settings.snapshot(open_network_state_directory("ip-interfaces")))return e;
            const auto metric=route_field<unsigned>(row,84),base=settings.metric(*iface,2);
            if(metric<base)return 87;
            route_put(row,84,metric-base);
        }
    }
    if(auto e=normalize_forward(row,*iface))return e;
    if(!erase && (route_field<unsigned>(row,80)>route_field<unsigned>(row,76) || (row[72]!=255 && row[72]>row[40])))return 87;
    StackDirectory dir{open_network_state_directory("ip-routes")};ForwardStore store;
    if(auto e=store.read(dir.fd,config,true))return e;
    if(auto e=store.merge(config,row[12]))return e;
    const auto key=forward_key(row);const auto found=store.visible.find(key);
    if(create && found!=store.visible.end())return 5010;
    if(!create && found==store.visible.end())return 1168;
    ForwardRecord record{};record.guid=interface_guid(*iface);record.created=record.updated=store.now;
    if(erase){
        record.row=found->second;record.type=1;
        if(store.native.contains(key))store.changes[key]=record;else store.changes.erase(key);
        record.type=4;
    }else{
        if(!create){
            const auto age=route_field<unsigned>(found->second,96);
            record.created=store.now-std::min<std::uint64_t>(store.now,age);
        }
        if(row[72]==255)row[72]=create?row[40]:found->second[72];
        for(const auto [at,initial]:{std::pair{84u,0u},{88u,3u}})
            if(route_field<unsigned>(row,at)==UINT32_MAX)route_put(row,at,create?initial:route_field<unsigned>(found->second,at));
        for(unsigned i=92;i<96;i++)row[i]=row[i]!=0;
        route_put(row,96,static_cast<unsigned>(store.now-record.created));
        route_put(row,100,create?0u:route_field<unsigned>(found->second,100));
        record.row=row;store.changes[key]=record;record.type=create?3:2;
    }
    return store.save(dir.fd,record);
}
std::optional<std::vector<std::uint8_t>> WindowsServices::ipv4_route_snapshot(){
    auto& c=*runtime_.network.configuration;
    if(!refresh_configuration(c,true,false))return {};
    StackDirectory dir{open_network_state_directory("ip-routes")};ForwardStore store;
    if(store.read(dir.fd,c,false) || store.merge(c,2))return {};
    std::vector<std::uint8_t> bytes;
    for(auto it=store.events.rbegin();it!=store.events.rend();++it)if(it->row[12]==2){
        const auto* serial=reinterpret_cast<const std::uint8_t*>(&it->serial);bytes.insert(bytes.end(),serial,serial+8);break;
    }
    for(const auto& [key,r]:store.visible){
        auto stable=mib_stable(1,{r.begin(),r.end()});bytes.insert(bytes.end(),stable.begin(),stable.end());
    }
    return bytes;
}
NetworkRoute WindowsServices::select_ip_route(NetworkConfiguration& config,std::uint64_t luid,std::uint32_t index,
                                            std::span<const std::uint8_t> source,std::span<const std::uint8_t> dest,std::array<std::uint64_t,2>& revision){
    NetworkRoute result{};
    const auto family=route_field<std::uint16_t>(dest,0);
    if((family!=2 && family!=23) || (!source.empty() && route_field<std::uint16_t>(source,0)!=family)){result.status=87;return result;}
    const auto off=family==2?4u:8u,len=family==2?4u:16u;
    if(luid){
        const auto* iface=neighbor_interface(config,luid,index);
        if(!iface){result.status=2;return result;}index=iface->index;
    }
    if(family==23 && route_field<unsigned>(dest,24)){
        const auto scope=route_field<unsigned>(dest,24);
        if(index && index!=scope){result.status=87;return result;}index=scope;
    }
    if(runtime_.network.external_io){
        IpInterfaceSettings settings;
        if((result.status=settings.snapshot(open_network_state_directory("ip-interfaces"))))return result;
        StackDirectory dir{open_network_state_directory("ip-routes")};ForwardStore store;
        if((result.status=store.read(dir.fd,config,false)))return result;
        revision={store.events.empty()?0:store.events.back().serial,settings.events.empty()?0:settings.events.back().serial};
        const auto matches=[&](const ForwardKey& key){
            return key.family==family && (!index || index==key.index) && prefix_matches(dest.data()+off,key.prefix.data(),key.length);
        };
        if(settings.affects_routes(family) || std::any_of(store.changes.begin(),store.changes.end(),[&](const auto& item){return matches(item.first);})){
            if((result.status=store.merge(config,family)))return result;
            result.status=1231;
            unsigned best_length=0;std::uint64_t best_metric=UINT64_MAX;
            const bool fixed=!source.empty() && std::any_of(source.begin()+off,source.begin()+off+len,[](auto b){return b!=0;});
            for(const auto& [key,row]:store.visible){
                if(!matches(key))continue;
                const auto* iface=neighbor_interface(config,0,key.index);
                if(!iface || iface->status!=1 || (!key.length && settings.default_disabled(*iface,family)))continue;
                const auto metric=std::uint64_t{route_field<unsigned>(row,84)}+settings.metric(*iface,family);
                if(!result.status && (key.length<best_length || (key.length==best_length && metric>=best_metric)))continue;
                const InterfaceAddress* selected=nullptr;int best_score=-1;
                for(const auto& addr:iface->addresses){
                    if(addr.bytes.size()<off+len || addr.bytes[0]!=family)continue;
                    if(fixed && !std::equal(source.begin()+off,source.begin()+off+len,addr.bytes.begin()+off))continue;
                    if(fixed && family==23 && route_field<unsigned>(source,24) && route_field<unsigned>(source,24)!=key.index)continue;
                    int score=0;
                    for(unsigned bit=0;bit<len*8;bit++){
                        if((dest[off+bit/8]^addr.bytes[off+bit/8])&(0x80u>>(bit%8)))break;
                        ++score;
                    }
                    if(family==23){
                        const auto local=[](const auto& a){return a[8]==0xfe && (a[9]&0xc0)==0x80;};
                        if(local(dest)==local(addr.bytes))score+=129;
                    }
                    if(score>best_score){best_score=score;selected=&addr;}
                }
                if(!selected)continue;
                result.row=row;result.source.fill(0);std::copy(selected->bytes.begin(),selected->bytes.end(),result.source.begin());
                result.status=0;best_length=key.length;best_metric=metric;
            }
            return result;
        }
    }
    // 快取只保存宿主結果。沙箱快照先於快取判斷，跨程序更新與有限存活時間均立即生效。
    std::vector<std::uint8_t> key;
    for(unsigned i=0;i<8;i++)key.push_back(static_cast<std::uint8_t>(luid>>(8*i)));
    for(unsigned i=0;i<4;i++)key.push_back(static_cast<std::uint8_t>(index>>(8*i)));
    key.insert(key.end(),source.begin(),source.end());key.insert(key.end(),dest.begin(),dest.end());
    auto it=config.routes.find(key);
    if(it==config.routes.end()){
        if(config.routes.size()>=4096)config.routes.erase(config.routes.begin());
        it=config.routes.emplace(std::move(key),query_route(config,luid,index,source,dest)).first;
    }
    return it->second;
}
