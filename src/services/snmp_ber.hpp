// SNMPv1／SNMPv2c 訊息的 BER 編解碼（RFC 1157、RFC 3416、RFC 2578），以及 SNMPv1 Trap 與 SNMPv2 通知的互轉（RFC 3584 第 3 節）。
// WinSNMP（wsnmp32）與 SNMP 管理員 API（mgmtapi）共用。語法值與 BER 標籤相同（winsnmp.h 的 SNMP_SYNTAX_*、SNMP_PDU_*）；
// BITS 在線路上以 OCTET STRING 傳送（RFC 2578 第 7.1.4 節）。不支援 SNMPv3。
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace x64arm::snmp {
enum : std::uint32_t {Integer=0x02,Bits=0x03,Octets=0x04,Null=0x05,Oid=0x06,IpAddress=0x40,Counter32=0x41,Gauge32=0x42,TimeTicks=0x43,
    Opaque=0x44,NsapAddress=0x45,Counter64=0x46,Unsigned32=0x47,NoSuchObject=0x80,NoSuchInstance=0x81,EndOfMibView=0x82};
enum : std::uint32_t {GetRequest=0xa0,GetNextRequest=0xa1,Response=0xa2,SetRequest=0xa3,V1Trap=0xa4,GetBulkRequest=0xa5,InformRequest=0xa6,V2Trap=0xa7};
constexpr std::size_t max_oid_length=128; // MAXOBJIDSIZE
struct Value {
    std::uint32_t syntax{Null};
    std::uint64_t number{}; // INTEGER 存 32 位元二補數；無號 32 位元型別存值；Counter64 存完整 64 位元
    std::vector<std::uint8_t> octets;
    std::vector<std::uint32_t> oid;
    bool operator==(const Value&) const = default;
};
struct VarBind {std::vector<std::uint32_t> name;Value value;bool operator==(const VarBind&) const = default;};
struct Pdu {
    std::uint32_t type{GetRequest};
    std::int32_t request_id{},error_status{},error_index{}; // GetBulk 的 non-repeaters／max-repetitions 共用後兩欄
    std::vector<VarBind> bindings;
    // 只用於 SNMPv1 Trap-PDU。
    std::vector<std::uint32_t> enterprise;std::array<std::uint8_t,4> agent{};std::int32_t generic{},specific{};std::uint32_t timestamp{};
    bool operator==(const Pdu&) const = default;
};
struct Message {std::uint32_t version{};std::vector<std::uint8_t> community;Pdu pdu;bool operator==(const Message&) const = default;};
struct BerError : std::runtime_error {using std::runtime_error::runtime_error;};

namespace detail {
inline void put_length(std::vector<std::uint8_t>& out,std::size_t n){
    if(n<128){out.push_back(static_cast<std::uint8_t>(n));return;}
    std::uint8_t bytes[sizeof(std::size_t)]{};unsigned count=0;
    for(auto v=n;v;v>>=8)bytes[count++]=static_cast<std::uint8_t>(v);
    out.push_back(static_cast<std::uint8_t>(0x80U|count));
    while(count)out.push_back(bytes[--count]);
}
inline void tlv(std::vector<std::uint8_t>& out,std::uint32_t tag,std::span<const std::uint8_t> content){
    out.push_back(static_cast<std::uint8_t>(tag));put_length(out,content.size());out.insert(out.end(),content.begin(),content.end());
}
inline std::vector<std::uint8_t> trim(std::vector<std::uint8_t> b,bool sign){
    std::size_t first=0;
    while(first+1<b.size() && ((b[first]==0 && !(b[first+1]&0x80)) || (sign && b[first]==0xff && (b[first+1]&0x80))))++first;
    return {b.begin()+static_cast<std::ptrdiff_t>(first),b.end()};
}
// 最短二補數 INTEGER。
inline std::vector<std::uint8_t> signed_bytes(std::int32_t value){
    const auto v=static_cast<std::uint32_t>(value);std::vector<std::uint8_t> b;
    for(int shift=24;shift>=0;shift-=8)b.push_back(static_cast<std::uint8_t>(v>>shift));
    return trim(std::move(b),true);
}
// 無號值：最高位元為 1 時補一個 0 位元組。
inline std::vector<std::uint8_t> unsigned_bytes(std::uint64_t v){
    std::vector<std::uint8_t> b{0};
    for(int shift=56;shift>=0;shift-=8)b.push_back(static_cast<std::uint8_t>(v>>shift));
    return trim(std::move(b),false);
}
inline std::vector<std::uint8_t> oid_bytes(std::span<const std::uint32_t> oid){
    if(oid.empty() || oid.size()>max_oid_length)throw BerError("OID 長度無效");
    const std::uint64_t first=oid[0];
    if(first>2 || (oid.size()>1 && first<2 && oid[1]>=40))throw BerError("OID 前兩個子識別碼無效");
    std::vector<std::uint8_t> out;
    const auto put=[&](std::uint64_t v){
        std::uint8_t digits[10]{};unsigned n=0;
        do{digits[n++]=static_cast<std::uint8_t>(v&0x7f);v>>=7;}while(v);
        while(n){--n;out.push_back(static_cast<std::uint8_t>(digits[n]|(n?0x80U:0U)));}
    };
    put(first*40+(oid.size()>1?oid[1]:0));
    for(std::size_t i=2;i<oid.size();++i)put(oid[i]);
    return out;
}
inline void put_value(std::vector<std::uint8_t>& out,const Value& v,bool v1){
    switch(v.syntax){
        case Integer:tlv(out,Integer,signed_bytes(static_cast<std::int32_t>(static_cast<std::uint32_t>(v.number))));return;
        case Bits:case Octets:tlv(out,Octets,v.octets);return;
        case Null:tlv(out,Null,{});return;
        case Oid:tlv(out,Oid,oid_bytes(v.oid));return;
        case IpAddress:if(v.octets.size()!=4)throw BerError("IpAddress 必須為 4 位元組");tlv(out,IpAddress,v.octets);return;
        case Counter32:case Gauge32:case TimeTicks:case Unsigned32:
            if(v.number>UINT32_MAX)throw BerError("32 位元值溢位");tlv(out,v.syntax,unsigned_bytes(v.number));return;
        case Opaque:case NsapAddress:tlv(out,v.syntax,v.octets);return;
        case Counter64:if(v1)throw BerError("SNMPv1 沒有 Counter64");tlv(out,Counter64,unsigned_bytes(v.number));return;
        case NoSuchObject:case NoSuchInstance:case EndOfMibView:if(v1)throw BerError("SNMPv1 沒有例外值");tlv(out,v.syntax,{});return;
        default:throw BerError("語法無效");
    }
}
struct Reader {
    std::span<const std::uint8_t> data;std::size_t at{};
    std::pair<std::uint32_t,std::span<const std::uint8_t>> next(){
        if(data.size()-at<2)throw BerError("訊息截斷");
        const std::uint32_t tag=data[at++];
        if((tag&0x1f)==0x1f)throw BerError("不支援多位元組標籤");
        std::size_t n=data[at++];
        if(n&0x80){
            const unsigned count=n&0x7f;
            if(!count || count>4 || count>data.size()-at)throw BerError("長度無效");
            n=0;for(unsigned i=0;i<count;++i)n=(n<<8)|data[at++];
        }
        if(n>data.size()-at)throw BerError("訊息截斷");
        const auto content=data.subspan(at,n);at+=n;return {tag,content};
    }
    std::span<const std::uint8_t> expect(std::uint32_t tag){const auto [t,c]=next();if(t!=tag)throw BerError("標籤不符");return c;}
    bool done() const {return at==data.size();}
};
inline std::int64_t read_signed(std::span<const std::uint8_t> c){
    if(c.empty() || c.size()>8)throw BerError("INTEGER 長度無效");
    std::uint64_t v=(c[0]&0x80)?UINT64_MAX:0;
    for(const auto b:c)v=(v<<8)|b;
    return static_cast<std::int64_t>(v);
}
inline std::int32_t read_int32(std::span<const std::uint8_t> c){
    const auto v=read_signed(c);if(v<INT32_MIN || v>INT32_MAX)throw BerError("INTEGER 超出範圍");return static_cast<std::int32_t>(v);
}
inline std::uint64_t read_unsigned(std::span<const std::uint8_t> c,std::uint64_t limit){
    if(c.empty() || c.size()>9 || (c[0]&0x80) || (c.size()==9 && c[0]))throw BerError("無號整數無效");
    std::uint64_t v=0;for(const auto b:c)v=(v<<8)|b;
    if(v>limit)throw BerError("無號整數超出範圍");
    return v;
}
inline std::vector<std::uint32_t> read_oid(std::span<const std::uint8_t> c){
    if(c.empty() || (c.back()&0x80))throw BerError("OID 截斷");
    std::vector<std::uint32_t> out;std::uint64_t v=0;bool fresh=true,first=true;
    for(const auto b:c){
        if(fresh && b==0x80)throw BerError("OID 不是最短編碼");
        v=(v<<7)|(b&0x7fU);fresh=false;
        if(v>UINT64_C(0xffffffff)+80)throw BerError("OID 子識別碼溢位");
        if(b&0x80)continue;
        if(first){
            if(v<40){out.push_back(0);out.push_back(static_cast<std::uint32_t>(v));}
            else if(v<80){out.push_back(1);out.push_back(static_cast<std::uint32_t>(v-40));}
            else{out.push_back(2);out.push_back(static_cast<std::uint32_t>(v-80));}
            first=false;
        }else{
            if(v>UINT32_MAX)throw BerError("OID 子識別碼溢位");
            out.push_back(static_cast<std::uint32_t>(v));
        }
        if(out.size()>max_oid_length)throw BerError("OID 過長");
        v=0;fresh=true;
    }
    return out;
}
inline Value read_value(std::uint32_t tag,std::span<const std::uint8_t> c,bool v1){
    Value v;v.syntax=tag;
    switch(tag){
        case Integer:v.number=static_cast<std::uint32_t>(read_int32(c));break;
        case Octets:case Opaque:case NsapAddress:v.octets.assign(c.begin(),c.end());break;
        case Null:if(!c.empty())throw BerError("NULL 不得有內容");break;
        case Oid:v.oid=read_oid(c);break;
        case IpAddress:if(c.size()!=4)throw BerError("IpAddress 長度無效");v.octets.assign(c.begin(),c.end());break;
        case Counter32:case Gauge32:case TimeTicks:case Unsigned32:v.number=read_unsigned(c,UINT32_MAX);break;
        case Counter64:if(v1)throw BerError("SNMPv1 沒有 Counter64");v.number=read_unsigned(c,UINT64_MAX);break;
        case NoSuchObject:case NoSuchInstance:case EndOfMibView:if(v1 || !c.empty())throw BerError("例外值無效");break;
        default:throw BerError("未知的語法");
    }
    return v;
}
}

inline std::vector<std::uint8_t> encode(const Message& m){
    using namespace detail;
    const bool v1=m.version==0;
    if(m.version>1)throw BerError("不支援的版本");
    std::vector<std::uint8_t> bindings;
    for(const auto& b:m.pdu.bindings){
        std::vector<std::uint8_t> item;tlv(item,Oid,oid_bytes(b.name));put_value(item,b.value,v1);tlv(bindings,0x30,item);
    }
    std::vector<std::uint8_t> pdu;
    if(m.pdu.type==V1Trap){
        if(!v1)throw BerError("SNMPv2c 沒有 Trap-PDU");
        tlv(pdu,Oid,oid_bytes(m.pdu.enterprise));tlv(pdu,IpAddress,m.pdu.agent);
        tlv(pdu,Integer,signed_bytes(m.pdu.generic));tlv(pdu,Integer,signed_bytes(m.pdu.specific));tlv(pdu,TimeTicks,unsigned_bytes(m.pdu.timestamp));
    }else{
        if(m.pdu.type<GetRequest || m.pdu.type>V2Trap || (v1 && m.pdu.type>SetRequest))throw BerError("此版本不支援的 PDU");
        tlv(pdu,Integer,signed_bytes(m.pdu.request_id));tlv(pdu,Integer,signed_bytes(m.pdu.error_status));tlv(pdu,Integer,signed_bytes(m.pdu.error_index));
    }
    tlv(pdu,0x30,bindings);
    std::vector<std::uint8_t> body;
    tlv(body,Integer,signed_bytes(static_cast<std::int32_t>(m.version)));tlv(body,Octets,m.community);tlv(body,m.pdu.type,pdu);
    std::vector<std::uint8_t> out;tlv(out,0x30,body);return out;
}
inline Message decode(std::span<const std::uint8_t> data){
    using namespace detail;
    Reader outer{data};const auto body=outer.expect(0x30);
    if(!outer.done())throw BerError("訊息後有多餘資料");
    Reader r{body};Message m;
    const auto version=read_int32(r.expect(Integer));
    if(version!=0 && version!=1)throw BerError("不支援的版本");
    m.version=static_cast<std::uint32_t>(version);const bool v1=version==0;
    const auto community=r.expect(Octets);m.community.assign(community.begin(),community.end());
    const auto [tag,content]=r.next();
    if(!r.done())throw BerError("PDU 後有多餘資料");
    m.pdu.type=tag;Reader p{content};
    if(tag==V1Trap){
        if(!v1)throw BerError("SNMPv2c 沒有 Trap-PDU");
        m.pdu.enterprise=read_oid(p.expect(Oid));
        const auto agent=p.expect(IpAddress);if(agent.size()!=4)throw BerError("agent-addr 長度無效");
        std::copy(agent.begin(),agent.end(),m.pdu.agent.begin());
        m.pdu.generic=read_int32(p.expect(Integer));m.pdu.specific=read_int32(p.expect(Integer));
        m.pdu.timestamp=static_cast<std::uint32_t>(read_unsigned(p.expect(TimeTicks),UINT32_MAX));
    }else{
        if(tag<GetRequest || tag>V2Trap || (v1 && tag>SetRequest))throw BerError("此版本不支援的 PDU");
        m.pdu.request_id=read_int32(p.expect(Integer));m.pdu.error_status=read_int32(p.expect(Integer));m.pdu.error_index=read_int32(p.expect(Integer));
    }
    Reader list{p.expect(0x30)};
    if(!p.done())throw BerError("PDU 內有多餘資料");
    while(!list.done()){
        Reader item{list.expect(0x30)};VarBind b;b.name=read_oid(item.expect(Oid));
        const auto [vt,vc]=item.next();if(!item.done())throw BerError("變數繫結內有多餘資料");
        b.value=read_value(vt,vc,v1);
        if(m.pdu.bindings.size()>=4096)throw BerError("變數繫結過多");
        m.pdu.bindings.push_back(std::move(b));
    }
    return m;
}

// RFC 3584 第 3 節使用的物件識別碼。
inline const std::vector<std::uint32_t> sys_up_time{1,3,6,1,2,1,1,3,0},trap_oid{1,3,6,1,6,3,1,1,4,1,0},trap_enterprise{1,3,6,1,6,3,1,1,4,3,0},
    trap_address{1,3,6,1,6,3,18,1,3,0},trap_community{1,3,6,1,6,3,18,1,4,0},standard_traps{1,3,6,1,6,3,1,1,5};
// SNMPv1 Trap → SNMPv2 通知（RFC 3584 第 3.1 節）。
inline Pdu trap_from_v1(const Pdu& trap,std::span<const std::uint8_t> community){
    Pdu out;out.type=V2Trap;
    Value uptime;uptime.syntax=TimeTicks;uptime.number=trap.timestamp;
    Value id;id.syntax=Oid;
    if(trap.generic>=0 && trap.generic<6){id.oid=standard_traps;id.oid.push_back(static_cast<std::uint32_t>(trap.generic)+1);}
    else{id.oid=trap.enterprise;id.oid.push_back(0);id.oid.push_back(static_cast<std::uint32_t>(trap.specific));}
    if(id.oid.size()>max_oid_length)throw BerError("snmpTrapOID 過長");
    out.bindings.push_back({sys_up_time,uptime});out.bindings.push_back({trap_oid,id});
    out.bindings.insert(out.bindings.end(),trap.bindings.begin(),trap.bindings.end());
    const auto has=[&](const std::vector<std::uint32_t>& name){for(const auto& b:out.bindings)if(b.name==name)return true;return false;};
    if(!has(trap_address)){Value v;v.syntax=IpAddress;v.octets.assign(trap.agent.begin(),trap.agent.end());out.bindings.push_back({trap_address,v});}
    if(!has(trap_community)){Value v;v.syntax=Octets;v.octets.assign(community.begin(),community.end());out.bindings.push_back({trap_community,v});}
    if(!has(trap_enterprise)){Value v;v.syntax=Oid;v.oid=trap.enterprise;out.bindings.push_back({trap_enterprise,v});}
    return out;
}
// SNMPv2 通知 → SNMPv1 Trap（RFC 3584 第 3.2 節）；前兩個繫結須為 sysUpTime.0 與 snmpTrapOID.0。
inline Pdu trap_to_v1(const Pdu& notification,std::array<std::uint8_t,4> agent){
    const auto& b=notification.bindings;
    if(b.size()<2 || b[0].name!=sys_up_time || b[0].value.syntax!=TimeTicks || b[1].name!=trap_oid || b[1].value.syntax!=Oid || b[1].value.oid.empty())
        throw BerError("SNMPv2 通知缺少 sysUpTime.0／snmpTrapOID.0");
    Pdu out;out.type=V1Trap;out.timestamp=static_cast<std::uint32_t>(b[0].value.number);
    const auto& id=b[1].value.oid;
    std::vector<std::uint32_t> enterprise;
    for(const auto& item:b)if(item.name==trap_enterprise && item.value.syntax==Oid)enterprise=item.value.oid;
    for(const auto& item:b)if(item.name==trap_address && item.value.syntax==IpAddress && item.value.octets.size()==4)std::copy(item.value.octets.begin(),item.value.octets.end(),agent.begin());
    out.agent=agent;
    const bool standard=id.size()==standard_traps.size()+1 && std::equal(standard_traps.begin(),standard_traps.end(),id.begin()) && id.back()>=1 && id.back()<=6;
    if(standard){out.generic=static_cast<std::int32_t>(id.back()-1);out.specific=0;out.enterprise=enterprise.empty()?standard_traps:enterprise;}
    else{
        out.generic=6;out.specific=static_cast<std::int32_t>(id.back());
        const auto cut=id.size()>=2 && id[id.size()-2]==0?2U:1U;
        out.enterprise.assign(id.begin(),id.end()-static_cast<std::ptrdiff_t>(std::min<std::size_t>(cut,id.size())));
        if(out.enterprise.empty())out.enterprise={0,0};
    }
    // 含 Counter64 的通知無法轉換（RFC 3584 第 3.2 節 (6)），不得以 SNMPv1 送出；例外值不屬於通知。
    for(std::size_t i=2;i<b.size();++i){
        if(b[i].value.syntax==Counter64 || b[i].value.syntax>=NoSuchObject)throw BerError("通知含有 SNMPv1 無法表示的值");
        out.bindings.push_back(b[i]);
    }
    return out;
}
}
