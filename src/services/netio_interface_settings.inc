// 儲存沙箱覆寫的 IP 介面欄位；宿主的連線狀態、卸載能力與自動計量仍由同一份介面快照取得。
namespace {
using IpInterfaceRow=std::array<std::uint8_t,netio_ip_interface_size>;
using IpInterfaceKey=std::pair<std::array<std::uint8_t,16>,std::uint16_t>;
struct IpInterfaceRecord {
    IpInterfaceRow row{},mask{};
    std::array<std::uint8_t,16> guid{};
    std::uint64_t serial{};
    std::uint32_t type{},reserved{};
};
static_assert(sizeof(IpInterfaceRecord)==368);
struct IpInterfaceSettings {
    std::map<IpInterfaceKey,IpInterfaceRecord> changes;
    std::vector<IpInterfaceRecord> events;

    unsigned load(int directory,bool exclusive=false){
        if(directory<0)return 8;
        while(::flock(directory,exclusive?LOCK_EX:LOCK_SH)<0)if(errno!=EINTR)return 31;
        std::vector<IpInterfaceRecord> records;
        if(auto error=read_netio_records(directory,records,65536+256))return error;
        for(const auto& r:records){
            const auto family=route_field<std::uint16_t>(r.row,0);
            if((family!=2 && family!=23) || (r.type!=0 && r.type!=2))return 13;
            if(r.type==2)events.push_back(r);
            else changes[{r.guid,family}]=r;
        }
        return 0;
    }
    // 查詢呼叫只在讀取時持鎖；Set 從讀取到 rename 完成皆持有同一把寫鎖。
    unsigned snapshot(int directory){
        StackDirectory fd{directory};
        return load(fd.fd);
    }
    const IpInterfaceRecord* find(const NetworkInterface& iface,std::uint16_t family) const{
        // 快照已在共享鎖內讀完。沒有覆寫時毋須為每一欄建立介面 GUID。
        if(changes.empty())return nullptr;
        const auto it=changes.find({interface_guid(iface),family});
        return it==changes.end()?nullptr:&it->second;
    }
    void apply(const NetworkInterface& iface,IpInterfaceRow& row) const{
        if(auto r=find(iface,row[0]))
            for(std::size_t i=0;i<row.size();++i)if(r->mask[i])row[i]=r->row[i];
        if(row[44])route_put(row,148,ip_interface_metric(iface));
    }
    static unsigned value(const IpInterfaceRecord* r,unsigned at,unsigned fallback){
        return r && r->mask[at]?route_field<unsigned>(r->row,at):fallback;
    }
    unsigned value(const NetworkInterface& iface,std::uint16_t family,unsigned at,unsigned fallback) const{
        return value(find(iface,family),at,fallback);
    }
    unsigned metric(const NetworkInterface& iface,std::uint16_t family) const{
        const auto* r=find(iface,family);
        return r && r->mask[44] && !r->row[44]?route_field<unsigned>(r->row,148):ip_interface_metric(iface);
    }
    bool default_disabled(const NetworkInterface& iface,std::uint16_t family) const{
        const auto* r=find(iface,family);
        return r && r->mask[166] && r->row[166];
    }
    bool affects_routes(std::uint16_t family) const{
        return std::any_of(changes.begin(),changes.end(),[family](const auto& p){
            return p.first.second==family && (p.second.mask[44] || p.second.mask[166]);
        });
    }
    unsigned update(int directory,const NetworkInterface& iface,const IpInterfaceRow& native,IpInterfaceRow input){
        const auto family=route_field<std::uint16_t>(native,0);
        const unsigned prefix=route_field<unsigned>(input,144);
        if(prefix>(family==2?0u:128u))return 87;
        auto previous=native;apply(iface,previous);
        for(unsigned at:{52u,72u}){
            auto mode=route_field<unsigned>(input,at);
            if(mode==UINT32_MAX)route_put(input,at,route_field<unsigned>(previous,at));
            else if(mode>2)return 87;
        }
        const auto mtu=route_field<unsigned>(input,152);
        if(mtu && mtu!=route_field<unsigned>(native,152) && (mtu<(family==2?576u:1280u) || mtu>iface.mtu))return 87;
        if(!mtu)route_put(input,152,route_field<unsigned>(previous,152));
        for(unsigned at=40;at<=48;++at)input[at]=input[at]!=0;
        input[166]=input[166]!=0;
        if(input[44])route_put(input,148,ip_interface_metric(iface));

        IpInterfaceRecord record{};record.row=native;record.guid=interface_guid(iface);
        const auto field=[&](unsigned at,unsigned width){
            std::copy_n(input.data()+at,width,record.row.data()+at);
            if(!std::equal(input.data()+at,input.data()+at+width,native.data()+at))
                std::fill_n(record.mask.data()+at,width,1);
        };
        field(24,8);
        for(unsigned at=40;at<=48;++at)field(at,1);
        for(unsigned at=52;at<=152;at+=4)field(at,4);
        field(166,1);
        // 手動設定與當前自動計量相同時也須固定該值，保留後續連線速度變更的語義。
        if(!input[44])std::fill_n(record.mask.data()+148,4,1);
        if(record.row==previous)return 0;
        const IpInterfaceKey key{record.guid,family};
        if(std::any_of(record.mask.begin(),record.mask.end(),[](auto b){return b!=0;}))changes[key]=record;
        else changes.erase(key);
        record.type=2;record.serial=events.empty()?1:events.back().serial+1;
        if(events.size()>=256)events.erase(events.begin(),events.end()-255);
        events.push_back(record);
        std::vector<IpInterfaceRecord> saved;saved.reserve(changes.size()+events.size());
        for(const auto& [k,r]:changes)saved.push_back(r);
        saved.insert(saved.end(),events.begin(),events.end());
        return write_netio_records(directory,saved,65536+256);
    }
};
}
