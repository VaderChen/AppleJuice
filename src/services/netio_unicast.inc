// 單播位址以介面及標準化 sockaddr 為鍵；位址與通知在同一筆沙箱交易中發布。
namespace {
using UnicastRow=std::array<std::uint8_t,netio_unicast_size>;
struct UnicastRecord{
    UnicastRow row{};
    std::array<std::uint8_t,16> guid{};
    std::uint64_t updated{},probe_end{},serial{};
    std::uint32_t context{},type{};
};
struct UnicastStore{
    std::map<LocalAddressKey,UnicastRow> visible;
    std::set<LocalAddressKey> native;
    std::map<LocalAddressKey,UnicastRecord> changes;
    std::vector<UnicastRecord> events;
    const std::uint64_t now=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    unsigned load(int fd,const NetworkConfiguration& config,bool external,bool write=false){
        if(external){
            if(fd<0)return 8;
            while(::flock(fd,write?LOCK_EX:LOCK_SH)<0)if(errno!=EINTR)return 31;
        }
        for(const auto& iface:config.interfaces)for(const auto& address:iface.addresses){
            if(address.bytes.size()!=16 && address.bytes.size()!=28)continue;
            auto row=unicast_row(iface,address);
            if(external && row[0]==23){
                const auto flags=native_dad_states.find({iface.name,address.bytes});
                if(flags!=native_dad_states.end())route_put(row,64,flags->second);
            }
            AnycastRow identity{};
            if(!decode_local_address(iface,row,identity))continue;
            std::copy_n(identity.begin(),28,row.begin());
            const auto key=local_address_key(row);native.insert(key);visible[key]=row;
        }
        if(!external)return 0;
        std::vector<UnicastRecord> records;
        if(auto e=read_netio_records(fd,records,65536+256))return e;
        for(const auto& record:records){
            if(record.type>4 || (record.row[0]!=2 && record.row[0]!=23))return 13;
            if(record.type>=2){events.push_back(record);continue;}
            auto key=local_address_key(record.row);
            const auto* iface=neighbor_interface(config,0,key.first);
            if(!iface || interface_guid(*iface)!=record.guid)continue;
            changes[key]=record;
            if(record.type==1){visible.erase(key);continue;}
            auto row=record.row;
            const auto elapsed=(now-std::min(record.updated,now))/1000;
            for(unsigned field:{52u,56u}){
                const auto life=route_field<unsigned>(row,field);
                if(life!=UINT32_MAX)route_put(row,field,life-static_cast<unsigned>(std::min<std::uint64_t>(life,elapsed)));
            }
            if(!route_field<unsigned>(row,52)){visible.erase(key);continue;}
            if(record.probe_end && now>=record.probe_end && row[64]==1)route_put(row,64,4u);
            if(!route_field<unsigned>(row,56) && row[64]==4)route_put(row,64,3u);
            visible[key]=row;
        }
        return 0;
    }
    unsigned save(int fd,const LocalAddressKey& key,UnicastRecord record,unsigned event_type){
        if(!changes.contains(key) && changes.size()>=65536)return 8;
        if(record.type==1 && !native.contains(key))changes.erase(key);
        else changes[key]=record;
        record.type=event_type;
        record.serial=events.empty()?1:events.back().serial+1;
        if(events.size()==256)events.erase(events.begin());
        events.push_back(record);
        std::vector<UnicastRecord> saved;saved.reserve(changes.size()+events.size());
        for(const auto& [k,item]:changes)saved.push_back(item);
        saved.insert(saved.end(),events.begin(),events.end());
        return write_netio_records(fd,saved,65536+256);
    }
    std::vector<InterfaceAddress> addresses_for(const NetworkInterface& iface) const{
        std::set<LocalAddressKey> present;
        std::vector<InterfaceAddress> addresses;
        const auto append=[&](const LocalAddressKey& key,const UnicastRow& row){
            const auto size=row[0]==2?16u:28u;
            addresses.push_back({{row.begin(),row.begin()+size},row[60]});present.insert(key);
        };
        for(const auto& address:iface.addresses){
            auto raw=unicast_row(iface,address);AnycastRow identity{};
            if(!decode_local_address(iface,raw,identity))continue;
            auto it=visible.find(local_address_key(identity));
            if(it!=visible.end() && !present.contains(it->first))append(it->first,it->second);
        }
        for(auto it=visible.lower_bound({iface.index,{}});it!=visible.end() && it->first.first==iface.index;++it)
            if(!present.contains(it->first))append(it->first,it->second);
        return addresses;
    }
    void apply(NetworkConfiguration& config) const{
        for(auto& iface:config.interfaces)iface.addresses=addresses_for(iface);
    }
};
}
std::optional<std::vector<std::uint8_t>> WindowsServices::ipv4_unicast_snapshot(){
    auto snapshot=ipv4_snapshot();if(!snapshot)return {};
    auto& config=*runtime_.network.configuration;
    if(!refresh_configuration(config,true,false))return {};
    StackDirectory dir{open_network_state_directory("ip-unicast")};UnicastStore store;
    if(store.load(dir.fd,config,true))return {};
    for(const auto& [key,row]:store.visible)if(row[0]==2)
        snapshot->insert(snapshot->end(),row.begin(),row.begin()+44);
    for(auto i=store.events.rbegin();i!=store.events.rend();++i)if(i->row[0]==2){
        const auto at=snapshot->size();snapshot->resize(at+8);std::memcpy(snapshot->data()+at,&i->serial,8);break;
    }
    return snapshot;
}

std::optional<std::uint32_t> WindowsServices::invoke_unicast(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;
    const auto finish=[&](unsigned error){arg.return_to(state,mib_status(service,error));return std::optional<std::uint32_t>{};};
    const bool add=name=="AddIPAddress",remove=name=="DeleteIPAddress",legacy=add || remove;
    const bool table=name=="GetUnicastIpAddressTable",get=name=="GetUnicastIpAddressEntry";
    const bool mutation=!table && !get,create=add || name=="CreateUnicastIpAddressEntry",erase=remove || name=="DeleteUnicastIpAddressEntry";
    try{
        UnicastRow input{};
        if(table){
            if(!arg(1))return finish(87);
            memory.store(GuestAddress{arg(1)},x86_?32:64,0);
        }else if(add){
            if(!arg(3) || !arg(4))return finish(87);
            memory.check(GuestAddress{arg(3)},4,Access::Write);memory.check(GuestAddress{arg(4)},4,Access::Write);
            netio_initialize_unicast(input.data());input[0]=2;
            route_put(input,4,static_cast<unsigned>(arg(0)));route_put(input,40,static_cast<unsigned>(arg(2)));
            const auto mask=ntohl(static_cast<unsigned>(arg(1)));
            if((~mask)&(~mask+1U))return finish(87);
            input[60]=static_cast<std::uint8_t>(std::popcount(mask));
        }else if(!remove){
            if(!arg(0))return finish(87);
            memory.read(GuestAddress{arg(0)},input);
            if(get)memory.check(GuestAddress{arg(0)},input.size(),Access::Write);
        }
        const auto family=table?static_cast<std::uint16_t>(arg(0)):route_field<std::uint16_t>(input,0);
        if(!remove && family!=2 && family!=23 && !(table && !family))return finish(87);
        if(!remove && !table && !route_field<std::uint64_t>(input,32) && !route_field<unsigned>(input,40))return finish(87);
        if(mutation && service.family=="iphlpapi.dll"){
            initialize_tokens();if(!elevated_administrator(runtime_.token_objects.at(effective_token_id())))return finish(legacy?6:5);
        }
        const bool external=runtime_.network.external_io;
        if(mutation && !external)throw HostCallFault("compare 不支援沙箱單播位址異動");
        auto& config=*runtime_.network.configuration;
        if(!refresh_configuration(config,external,false))return finish(232);
        StackDirectory dir{external?open_network_state_directory("ip-unicast"):-1};UnicastStore store;
        if(auto e=store.load(dir.fd,config,external,mutation))return finish(e);
        if(table){
            std::vector<std::uint8_t> bytes;
            for(const auto& [key,row]:store.visible)if(!family || family==row[0])bytes.insert(bytes.end(),row.begin(),row.end());
            if(bytes.empty())return finish(1168);
            return finish(publish_mib_table(state,memory,arg(1),bytes.size()/sizeof(UnicastRow),bytes));
        }
        if(remove){
            const auto context=static_cast<unsigned>(arg(0));
            auto found=std::find_if(store.changes.begin(),store.changes.end(),[&](const auto& p){return context && p.second.context==context && !p.second.type;});
            if(found==store.changes.end())return finish(87);
            input=found->second.row;
        }
        const auto* iface=neighbor_interface(config,route_field<std::uint64_t>(input,32),route_field<unsigned>(input,40));
        if(!iface)return finish(add?55:get?2:1168);
        AnycastRow identity{};
        if(!decode_local_address(*iface,input,identity))return finish(add && input[4]>=224?31:87);
        const auto key=local_address_key(identity);auto found=store.visible.find(key);
        if(create && found!=store.visible.end())return finish(add?1221:5010);
        if(!create && found==store.visible.end())return finish(remove?87:1168);
        if(get){memory.write(GuestAddress{arg(0)},found->second);return finish(0);}
        UnicastRecord record=store.changes.contains(key)?store.changes.at(key):UnicastRecord{};
        record.guid=interface_guid(*iface);record.updated=store.now;
        if(!create)record.row=found->second;
        if(erase){record.type=1;record.context=0;}
        else{
            const auto max_prefix=family==2?32:128;
            const auto prefix=input[60]==255?max_prefix:input[60];
            const auto porigin=route_field<unsigned>(input,44),sorigin=route_field<unsigned>(input,48);
            if((porigin==16)!=(sorigin==16) || (porigin>4 && porigin!=16) || (sorigin>5 && sorigin!=16) || prefix>max_prefix ||
               route_field<unsigned>(input,56)>route_field<unsigned>(input,52))return finish(87);
            if(create){
                NeighborRow address{};std::copy_n(identity.begin(),28,address.begin());
                if(neighbor_loopback(address) && iface->type!=24)return finish(87);
                record={};record.guid=interface_guid(*iface);record.updated=store.now;
                auto& row=record.row;std::copy_n(identity.begin(),44,row.begin());
                route_put(row,68,route_field<unsigned>(identity,44));
                const auto stamp=std::chrono::duration_cast<std::chrono::duration<std::int64_t,std::ratio<1,10000000>>>(std::chrono::system_clock::now().time_since_epoch()).count();
                route_put(row,72,UINT64_C(116444736000000000)+static_cast<std::uint64_t>(stamp));
                IpInterfaceSettings settings;
                if(auto e=settings.snapshot(open_network_state_directory("ip-interfaces")))return finish(e);
                const auto native=ip_interface_row(*iface,family,IpInterfaceHost::read());
                const auto probes=settings.value(*iface,family,56,route_field<unsigned>(native,56));
                const auto interval=settings.value(*iface,family,64,route_field<unsigned>(native,64));
                record.probe_end=store.now+std::uint64_t{probes}*interval;
                unsigned dad=!probes || route_field<unsigned>(input,64)==4?4:1;
                if(probes && iface->type!=24){
                    std::vector<NeighborRow> neighbors;
                    if(auto e=neighbor_table_rows(config,family,neighbors))return finish(e);
                    for(const auto& n:neighbors)if(neighbor_value<unsigned>(n,28)==iface->index && neighbor_value<unsigned>(n,72) &&
                       neighbor_address_equal(n,row)){dad=2;break;}
                }
                route_put(row,64,dad);
                if(add){
                    record.context=static_cast<unsigned>(store.events.empty()?1:store.events.back().serial+1);
                    while(!record.context || std::any_of(store.changes.begin(),store.changes.end(),[&](const auto& p){return p.second.context==record.context;}))++record.context;
                }
            }
            auto& row=record.row;
            if(porigin!=16 || create){route_put(row,44,porigin==16?1u:porigin);route_put(row,48,sorigin==16?1u:sorigin);}
            std::copy_n(input.begin()+52,8,row.begin()+52);row[60]=static_cast<std::uint8_t>(prefix);row[61]=input[61]!=0;
            if(!create && row[64]==3 && route_field<unsigned>(row,56))route_put(row,64,4u);
            if(!route_field<unsigned>(row,56) && row[64]==4)route_put(row,64,3u);
        }
        if(auto e=store.save(dir.fd,key,record,erase?4:create?3:2))return finish(e);
        if(add){memory.store(GuestAddress{arg(3)},32,record.context);memory.store(GuestAddress{arg(4)},32,record.context);}
        mib_poll_time_=address_poll_time_=0;return finish(0);
    }catch(const MemoryFault&){return finish(87);}catch(const std::bad_alloc&){return finish(8);}
}
