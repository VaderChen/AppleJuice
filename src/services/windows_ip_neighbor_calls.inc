// 新舊版表格、單筆及變更作業共用同一份沙箱快取與位址鍵。狀態值在服務邊界轉為 Win32 或 NTSTATUS。
std::optional<std::uint32_t> WindowsServices::invoke_ip_neighbor(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    const auto name=service.symbol;
    const auto finish=[&](unsigned error){arg.return_to(state,mib_status(service,error));return std::optional<std::uint32_t>{};};
    const bool arp=name=="SendARP",modern=name.ends_with('2');
    const bool table=name.starts_with("GetIpNetTable"),flush=name.starts_with("Flush");
    const bool create=name.starts_with("Create"),set=name.starts_with("Set"),del=name.starts_with("Delete");
    const bool resolve=name=="ResolveIpNetEntry2";
    const bool mutation=create || set || del || flush;
    const auto ptr=arg(0);
    const auto capacity=arp?static_cast<unsigned>(memory.load(GuestAddress{arg(3)},32)):0;
    if(arp){
        memory.check(GuestAddress{arg(2)},std::min(std::max(1u,capacity),8u),Access::Write);
        memory.store(GuestAddress{arg(3)},32,0);
        if(capacity<6)return finish(111);
    }
    try{
        NeighborRow row{};std::array<std::uint8_t,28> source{};
        std::uint16_t family=2;std::uint32_t index=0,capacity_table=0;
        if(table || flush){
            family=modern?static_cast<std::uint16_t>(ptr):2;
            if(family!=0 && family!=2 && family!=23)return finish(87);
            if(table){
                if(!arg(1))return finish(87);
                memory.check(GuestAddress{arg(1)},modern?(x86_?4:8):4,Access::Write);
                if(modern)memory.store(GuestAddress{arg(1)},x86_?32:64,0);
                else capacity_table=static_cast<unsigned>(memory.load(GuestAddress{arg(1)},32));
            }else{
                index=static_cast<unsigned>(modern?arg(1):ptr);
                if(!modern && !index)return finish(87);
            }
        }else if(arp){
            row[0]=source[0]=2;neighbor_put(row,4,static_cast<std::uint32_t>(ptr));
            const auto src=static_cast<std::uint32_t>(arg(1));std::memcpy(source.data()+4,&src,4);
        }else{
            if(!ptr)return finish(87);
            if(modern){
                memory.read(GuestAddress{ptr},row);family=neighbor_value<std::uint16_t>(row,0);
                if(!mutation)memory.check(GuestAddress{ptr},row.size(),Access::Write);
                if(resolve && arg(1))memory.read(GuestAddress{arg(1)},source);
            }else{
                std::array<std::uint8_t,24> old{};memory.read(GuestAddress{ptr},old);
                row[0]=2;std::copy_n(old.begin()+16,4,row.begin()+4);std::copy_n(old.begin(),4,row.begin()+28);
                if(!del){
                    const auto type=old[20];if(old[21] || old[22] || old[23] || (type!=3 && type!=4))return finish(87);
                    std::copy_n(old.begin()+4,4,row.begin()+72);
                    if(neighbor_value<std::uint32_t>(row,72)>8)return finish(87);
                    std::copy_n(old.begin()+8,8,row.begin()+40);row[76]=type==4?6:5;
                }
            }
            if(family!=2 && family!=23)return finish(87);
            index=neighbor_value<std::uint32_t>(row,28);
            if(!index && !neighbor_value<std::uint64_t>(row,32))return finish(87);
            if(create || set){
                const auto length=neighbor_value<std::uint32_t>(row,72);
                if(!length || length>32 || neighbor_value<std::uint32_t>(row,76)>6)return finish(87);
                std::fill(row.begin()+40+length,row.begin()+72,0);
                std::fill(row.begin()+81,row.end(),0);row[80]&=3;
            }
        }
        if(mutation && service.family=="iphlpapi.dll"){
            initialize_tokens();
            if(!elevated_administrator(runtime_.token_objects.at(effective_token_id())))return finish(5);
        }
        if(!runtime_.network.external_io)throw HostCallFault("compare 不允許原生鄰居快取查詢");
        auto& config=*runtime_.network.configuration;
        if(!refresh_configuration(config,true,false))return finish(31);
        const NetworkInterface* iface=nullptr;
        if(arp){
            const auto belongs=[&](const NetworkInterface& item,unsigned address){
                return std::any_of(item.addresses.begin(),item.addresses.end(),[&](const auto& a){
                    return a.bytes.size()>=8 && a.bytes[0]==2 && std::memcmp(a.bytes.data()+4,&address,4)==0;
                });
            };
            const auto src=static_cast<unsigned>(arg(1)),dst=static_cast<unsigned>(ptr);
            for(const auto& item:config.interfaces)if(belongs(item,src?src:dst)){iface=&item;break;}
            if(src && !iface)return finish(1168);
            if(!dst || dst==UINT32_MAX || (row[4]&0xf0)==0xe0 || row[4]==127)return finish(67);
            if(!iface){
                const auto route=query_route(config,0,0,{},std::span(row).first(28));
                if(route.status)return finish(67);
                std::uint32_t selected{};std::memcpy(&selected,route.row.data()+8,4);iface=neighbor_interface(config,0,selected);
            }
        }else if(!table && (!flush || index))iface=neighbor_interface(config,neighbor_value<std::uint64_t>(row,32),index);
        if(!table && !flush){
            if(!iface)return finish(name=="GetIpNetEntry2"?2u:1168u);
            if(auto error=normalize_neighbor(row,*iface))return finish(error);
            if(resolve && neighbor_loopback(row))return finish(87);
        }
        if(flush && index && !iface)return finish(modern?1168:87);
        StackDirectory directory{open_network_state_directory("ip-neighbors")};
        NeighborCache cache{directory.fd,{}, {}, {}};
        if(auto error=cache.load(config,family))return finish(error);
        if(table && modern){
            std::vector<std::uint8_t> rows;rows.reserve(cache.visible.size()*row.size());
            for(const auto& [key,item]:cache.visible)rows.insert(rows.end(),item.begin(),item.end());
            if(rows.empty())return finish(1168);
            return finish(publish_mib_table(state,memory,arg(1),cache.visible.size(),rows));
        }
        if(table){
            const auto required=4+cache.visible.size()*24;memory.store(GuestAddress{arg(1)},32,required);
            if(cache.visible.empty())return finish(232);
            if(!ptr || capacity_table<required)return finish(122);
            std::vector<std::array<std::uint8_t,24>> old;
            for(const auto& [key,item]:cache.visible){
                std::array<std::uint8_t,24> entry{};const auto len=std::min(neighbor_value<unsigned>(item,72),8u);
                std::copy_n(item.begin()+28,4,entry.begin());std::memcpy(entry.data()+4,&len,4);
                std::copy_n(item.begin()+40,len,entry.begin()+8);std::copy_n(item.begin()+4,4,entry.begin()+16);
                entry[20]=!len?2:item[76]==6?4:3;old.push_back(entry);
            }
            if(arg(2))std::stable_sort(old.begin(),old.end(),[](const auto& a,const auto& b){
                return std::lexicographical_compare(a.begin()+16,a.begin()+20,b.begin()+16,b.begin()+20);
            });
            memory.check(GuestAddress{ptr},required,Access::Write);memory.store(GuestAddress{ptr},32,old.size());
            memory.write(GuestAddress{ptr+4},{reinterpret_cast<const std::uint8_t*>(old.data()),old.size()*sizeof(old.front())});return finish(0);
        }
        if(flush){
            for(const auto& [key,item]:cache.visible)if(!index || key.first==index){
                if(const auto* owner=neighbor_interface(config,0,key.first))cache.remove(key,*owner);
            }
            return finish(cache.save());
        }
        const auto key=neighbor_key(row);const auto found=cache.visible.find(key);
        if(arp || resolve){
            if(arp && found!=cache.visible.end() && neighbor_value<unsigned>(found->second,72))row=found->second;
            else{
                const bool supplied=arp?static_cast<unsigned>(arg(1))!=0:arg(1)!=0;
                const auto error=resolve_neighbor(config,*iface,row,supplied?std::span<const std::uint8_t>(source):std::span<const std::uint8_t>{});
                if(error){
                    if(resolve && found!=cache.visible.end()){cache.remove(key,*iface);if(auto e=cache.save())return finish(e);}
                    return finish(error);
                }
                // 宿主的動態鄰居依原生快取過期；只保留宿主沒有的當地／多播映射。
                std::vector<NeighborRow> fresh;
                if(auto e=neighbor_table_rows(config,family,fresh))return finish(e);
                if(std::any_of(fresh.begin(),fresh.end(),[&](const auto& item){return neighbor_key(item)==key;}))cache.changes.erase(key);
                else cache.changes[key]={interface_guid(*iface),row,0};
                if(auto e=cache.save())return finish(e);
            }
            if(arp){
                const auto len=neighbor_value<unsigned>(row,72);if(capacity<len)return finish(111);
                memory.write(GuestAddress{arg(2)},std::span(row).subspan(40,len));memory.store(GuestAddress{arg(3)},32,len);
            }else memory.write(GuestAddress{ptr},row);
            return finish(0);
        }
        if(create && found!=cache.visible.end())return finish(5010);
        if(!create && found==cache.visible.end())return finish(1168);
        if(del)cache.remove(key,*iface);
        else if(create || set)cache.changes[key]={interface_guid(*iface),row,0};
        else{memory.write(GuestAddress{ptr},found->second);return finish(0);}
        return finish(cache.save());
    }catch(const MemoryFault&){return finish(87);}catch(const std::bad_alloc&){return finish(8);}
}
