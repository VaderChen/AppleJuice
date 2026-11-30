// 每個沙箱的新增與隱藏記錄以穩定介面 GUID 與 IP 識別；同一地址可屬於多個介面。
namespace {
using AnycastRow=std::array<std::uint8_t,48>;
using LocalAddressKey=std::pair<std::uint32_t,std::array<std::uint8_t,28>>;
struct AnycastChange{
    std::array<std::uint8_t,16> guid;
    std::array<std::uint8_t,28> address;
    std::uint8_t hidden;
};
static_assert(sizeof(AnycastChange)==45);

bool decode_local_address(const NetworkInterface& iface,std::span<const std::uint8_t> raw,AnycastRow& row){
    const auto family=route_field<std::uint16_t>(raw,0);
    if(family!=2 && family!=23)return false;
    const unsigned first=family==2?4u:8u,size=family==2?4u:16u;
    if(std::all_of(raw.begin()+first,raw.begin()+first+size,[](auto b){return !b;}))return false;
    if(family==2?raw[4]>=224:raw[8]==0xff)return false;
    row={};row[0]=static_cast<std::uint8_t>(family);std::copy_n(raw.begin()+first,size,row.begin()+first);
    if(family==23){
        const bool link=raw[8]==0xfe && (raw[9]&0xc0)==0x80;
        const bool site=raw[8]==0xfe && (raw[9]&0xc0)==0xc0;
        const auto zone=link?iface.index:site?1u:0u;
        if(const auto supplied=route_field<unsigned>(raw,24);supplied && zone!=supplied)return false;
        route_put(row,24,zone);
        // SCOPE_ID 的 Zone 與 sockaddr 的 scope_id 使用相同介面區域。
        route_put(row,44,zone);
    }
    route_put(row,32,interface_luid(iface));route_put(row,40,iface.index);return true;
}
template<class Row> LocalAddressKey local_address_key(const Row& row){
    LocalAddressKey key{};key.first=route_field<unsigned>(row,40);std::copy_n(row.begin(),28,key.second.begin());return key;
}
struct AnycastTable{
    std::map<LocalAddressKey,AnycastRow> native,visible;
    std::map<LocalAddressKey,AnycastChange> changes;

    unsigned load(int directory,const NetworkConfiguration& config,bool external,bool write){
        if(external){
            if(directory<0)return 8;
            while(::flock(directory,write?LOCK_EX:LOCK_SH)<0)if(errno!=EINTR)return 31;
        }
        const auto* addresses=native_anycast(config.host_generation);
        if(!addresses)return 31;
        for(const auto& iface:config.interfaces){
            const auto found=addresses->find(iface.name);if(found==addresses->end())continue;
            for(const auto& address:found->second){
                AnycastRow row{};if(decode_local_address(iface,address,row))native.emplace(local_address_key(row),row);
            }
        }
        visible=native;
        if(!external)return 0;
        std::vector<AnycastChange> saved;
        if(auto error=read_netio_records(directory,saved))return error;
        if(saved.empty())return 0;
        std::map<std::array<std::uint8_t,16>,const NetworkInterface*> interfaces;
        for(const auto& iface:config.interfaces)interfaces.emplace(interface_guid(iface),&iface);
        for(const auto& change:saved){
            const auto it=interfaces.find(change.guid);if(it==interfaces.end())continue;
            AnycastRow row{};
            if(change.hidden>1 || !decode_local_address(*it->second,change.address,row))return 13;
            auto key=local_address_key(row);changes[key]=change;
            if(change.hidden)visible.erase(key);else visible[key]=row;
        }
        return 0;
    }
    unsigned update(int directory,const NetworkInterface& iface,const LocalAddressKey& key,bool create){
        if(create==visible.contains(key))return create?5010:1168;
        if(native.contains(key)==create)changes.erase(key);
        else changes[key]={interface_guid(iface),key.second,static_cast<std::uint8_t>(!create)};
        std::vector<AnycastChange> saved;saved.reserve(changes.size());
        for(const auto& [k,record]:changes)saved.push_back(record);
        return write_netio_records(directory,saved);
    }
};
}
std::optional<std::uint32_t> WindowsServices::invoke_anycast(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    const auto finish=[&](unsigned e){arg.return_to(state,mib_status(service,e));return std::optional<std::uint32_t>{};};
    const bool table=service.symbol=="GetAnycastIpAddressTable",get=service.symbol=="GetAnycastIpAddressEntry";
    const bool mutation=!table && !get,create=service.symbol=="CreateAnycastIpAddressEntry";
    const auto output=arg(table?1:0);
    if(!output)return finish(87);
    try{
        AnycastRow input{};
        if(table)memory.store(GuestAddress{output},x86_?32:64,0);
        else{memory.read(GuestAddress{output},input);if(get)memory.check(GuestAddress{output},input.size(),Access::Write);}
        const auto family=table?static_cast<std::uint16_t>(arg(0)):route_field<std::uint16_t>(input,0);
        if(family!=2 && family!=23 && !(table && !family))return finish(87);
        const auto luid=route_field<std::uint64_t>(input,32);const auto index=route_field<unsigned>(input,40);
        if(!table && !luid && !index)return finish(87);
        if(mutation && service.family=="iphlpapi.dll"){
            initialize_tokens();if(!elevated_administrator(runtime_.token_objects.at(effective_token_id())))return finish(5);
        }
        auto& config=*runtime_.network.configuration;
        const bool external=runtime_.network.external_io;
        if(mutation && !external)throw HostCallFault("compare 不支援沙箱任播位址異動");
        if(!refresh_configuration(config,external,false))return finish(31);
        const auto* iface=table?nullptr:neighbor_interface(config,luid,index);
        AnycastRow row{};
        if(!table){
            if(!iface)return finish(get?2:1168);
            if(!decode_local_address(*iface,input,row))return finish(87);
        }
        StackDirectory dir{external?open_network_state_directory("ip-anycast"):-1};
        AnycastTable view;if(auto e=view.load(dir.fd,config,external,mutation))return finish(e);
        if(table){
            std::vector<AnycastRow> rows;
            for(const auto& [key,item]:view.visible)if(!family || item[0]==family)rows.push_back(item);
            if(rows.empty())return finish(1168);
            return finish(publish_mib_table(state,memory,output,rows.size(),{reinterpret_cast<const std::uint8_t*>(rows.data()),rows.size()*sizeof(AnycastRow)}));
        }
        const auto key=local_address_key(row);
        if(mutation)return finish(view.update(dir.fd,*iface,key,create));
        const auto found=view.visible.find(key);if(found==view.visible.end())return finish(1168);
        memory.write(GuestAddress{output},found->second);return finish(0);
    }catch(const MemoryFault&){return finish(87);}catch(const std::bad_alloc&){return finish(8);}
}
