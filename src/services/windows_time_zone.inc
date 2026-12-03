// 屬於 windows_time.cpp。機器狀態採 Win32 版面，登錄及 NT 入口的日期使用 TIME_FIELDS。
const std::u16string time_zone_display=u"\x02\\SYSTEM\\CurrentControlSet\\Control\\TimeZoneInformation";
const std::u16string time_zone_key=registry_direct::folded(time_zone_display);

constexpr std::int64_t filetime_epoch_ms=INT64_C(11644473600000);
std::int64_t filetime_to_milliseconds(std::uint64_t ticks){
    return static_cast<std::int64_t>(ticks/10000)-filetime_epoch_ms;
}
std::uint64_t milliseconds_to_filetime(std::int64_t ms){
    if(ms<=-filetime_epoch_ms)return 0;
    if(ms>=INT64_MAX/10000-filetime_epoch_ms)return INT64_MAX;
    return static_cast<std::uint64_t>(ms+filetime_epoch_ms)*10000;
}

MachineTimeZone utc_time_zone(){
    MachineTimeZone data{};
    for(const auto offset:{4U,88U,172U}){
        data[offset]='U';data[offset+2]='T';data[offset+4]='C';
    }
    return data;
}
std::uint32_t zone_dword(const MachineTimeZone& data,unsigned offset){
    std::uint32_t value=0;
    for(unsigned i=0;i<4;++i)value|=static_cast<std::uint32_t>(data[offset+i])<<(8*i);
    return value;
}
SystemTime zone_date(const MachineTimeZone& data,unsigned offset){
    SystemTime date{};
    for(unsigned i=0;i<8;++i)date[i]=data[offset+2*i]|(static_cast<unsigned>(data[offset+2*i+1])<<8);
    return date;
}
void reorder_zone_dates(MachineTimeZone& data,bool to_native){
    const std::array<unsigned,8> from=to_native?std::array<unsigned,8>{0,1,3,4,5,6,7,2}:
                                                std::array<unsigned,8>{0,1,7,2,3,4,5,6};
    for(auto offset:{68U,152U}){
        const auto date=zone_date(data,offset);
        for(unsigned i=0;i<8;++i){
            data[offset+2*i]=static_cast<std::uint8_t>(date[from[i]]);
            data[offset+2*i+1]=static_cast<std::uint8_t>(date[from[i]]>>8);
        }
    }
}
Zone decode_time_zone(const MachineTimeZone& data){
    const auto bias=[&](unsigned offset){return std::bit_cast<std::int32_t>(zone_dword(data,offset));};
    return {bias(0),bias(84),bias(168),zone_date(data,68),zone_date(data,152)};
}
bool valid_zone(const Zone& zone){
    if(!zone.standard[1] || !zone.daylight[1])return !zone.standard[1] && !zone.daylight[1];
    return transition(zone.standard,2000).has_value() && transition(zone.daylight,2000).has_value();
}
struct ZonePeriod {
    std::uint32_t id{};
    std::int64_t bias{},begin{INT64_MIN},end{INT64_MAX};
};
// 從 UTC 排序相鄰的換季時刻。固定年份只生效一次，循環日期按轉換前的當地年展開，
// 南半球跨年的夏令時間也取上一個已發生的轉換。所有邊界保留毫秒。
std::optional<ZonePeriod> zone_period(std::int64_t utc_ms,const Zone& zone){
    ZonePeriod result;
    result.bias=zone.bias;
    if(!zone.standard[1] || !zone.daylight[1]){
        if(zone.standard[1]!=zone.daylight[1])return {};
        return result;
    }
    bool next_daylight=false,last_daylight=false;
    const auto consider=[&](const SystemTime& rule,bool to_daylight)->bool{
        const auto previous_bias=zone.bias+(to_daylight?zone.standard_bias:zone.daylight_bias);
        const auto stamp=static_cast<std::time_t>(utc_ms/1000-previous_bias*60);
        std::tm local{};
        if(!::gmtime_r(&stamp,&local))return false;
        const auto first=rule[0]?static_cast<int>(rule[0]):std::max(1601,local.tm_year+1899);
        const auto last=rule[0]?first:std::min(30827,local.tm_year+1901);
        for(int year=first;year<=last;++year){
            const auto wall=transition(rule,static_cast<unsigned>(year));if(!wall)return false;
            const auto change=(*wall+previous_bias*60)*1000+rule[7];
            if(change<=utc_ms && change>result.begin){result.begin=change;last_daylight=to_daylight;}
            if(change>utc_ms && change<result.end){result.end=change;next_daylight=to_daylight;}
        }
        return true;
    };
    if(!consider(zone.daylight,true) || !consider(zone.standard,false))return {};
    const bool daylight=result.begin!=INT64_MIN?last_daylight:(result.end!=INT64_MAX && !next_daylight);
    result.id=daylight?2:1;result.bias+=daylight?zone.daylight_bias:zone.standard_bias;
    return result;
}
std::optional<std::int64_t> zone_local(std::int64_t utc,const Zone& zone,unsigned milliseconds){
    const auto phase=zone_period(utc*1000+milliseconds,zone);
    if(!phase)return {};
    return utc-phase->bias*60;
}
std::optional<std::int64_t> zone_utc(std::int64_t local,const Zone& zone,unsigned milliseconds){
    // 秋季重複的時間優先取標準時間。
    for(auto bias:{zone.bias+(zone.standard[1]?zone.standard_bias:0),zone.bias+zone.daylight_bias}){
        const auto candidate=local+bias*60;
        if(zone_local(candidate,zone,milliseconds)==local)return candidate;
    }
    return {};
}
struct ZoneValue {const char16_t* name;unsigned offset,size,type;};
constexpr ZoneValue zone_values[]{
    {u"Bias",0,4,4},{u"StandardName",4,64,1},{u"StandardStart",68,16,3},{u"StandardBias",84,4,4},
    {u"DaylightName",88,64,1},{u"DaylightStart",152,16,3},{u"DaylightBias",168,4,4},
    {u"TimeZoneKeyName",172,256,1}
};
std::optional<MachineTimeZone> registry_time_zone(const RegistryState& registry){
    if(!registry.keys.contains(time_zone_key))return {};
    MachineTimeZone data{};
    for(const auto& field:zone_values){
        const auto value=registry_direct::find_value(registry,time_zone_key,field.name);
        if(!value || value->type!=field.type)continue;
        if(field.type!=1 && value->bytes.size()!=field.size)continue;
        if(field.type==1 && value->bytes.size()%2)continue;
        const auto size=std::min<std::size_t>(field.size,value->bytes.size());
        std::copy_n(value->bytes.begin(),size,data.begin()+field.offset);
    }
    if(const auto flag=registry_direct::find_value(registry,time_zone_key,u"DynamicDaylightTimeDisabled");
        flag && flag->type==4 && flag->bytes.size()==4)data[428]=flag->bytes[0]!=0;
    reorder_zone_dates(data,false);
    if(!valid_zone(decode_time_zone(data)))return {};
    return data;
}
void save_time_zone(RegistryState& registry,MachineTimeZone data,std::int64_t active_bias,std::uint64_t now){
    reorder_zone_dates(data,true);
    for(const auto& field:zone_values){
        const auto begin=data.begin()+field.offset;
        std::vector<std::uint8_t> value;
        if(field.type==1){
            unsigned size=0;
            while(size<field.size && (begin[size] || begin[size+1]))size+=2;
            value.assign(begin,begin+size);value.resize(size+2);
        }else value.assign(begin,begin+field.size);
        registry_direct::put_value(registry,time_zone_display,field.name,field.type,std::move(value),now);
    }
    registry_direct::put_value(registry,time_zone_display,u"DynamicDaylightTimeDisabled",4,{data[428],0,0,0},now);
    const auto active=std::bit_cast<std::array<std::uint8_t,4>>(static_cast<std::uint32_t>(active_bias));
    registry_direct::put_value(registry,time_zone_display,u"ActiveTimeBias",4,{active.begin(),active.end()},now);
}
