// DirectPlay 8 線上格式的編碼與解析（說明見 dpnet_wire.hpp）。
#include "dpnet_wire.hpp"
#include <algorithm>
#include <charconv>

namespace x64arm::dpnet {

std::string dotted(const Addr& a){
    return std::to_string(a.ip[0])+"."+std::to_string(a.ip[1])+"."+std::to_string(a.ip[2])+"."+std::to_string(a.ip[3]);
}
std::optional<std::array<std::uint8_t,4>> parse_ipv4(std::string_view text){
    std::array<std::uint8_t,4> out{};
    for(std::size_t part=0;part<4;++part){
        const auto end=part<3?text.find('.'):text.size();
        if(end==std::string_view::npos || end==0 || end>3)return std::nullopt;
        unsigned value=0;
        const auto token=text.substr(0,end);
        if(std::from_chars(token.data(),token.data()+token.size(),value).ptr!=token.data()+token.size() || value>255)return std::nullopt;
        out[part]=static_cast<std::uint8_t>(value);
        text=part<3?text.substr(end+1):std::string_view{};
    }
    return out;
}

void put8(Bytes& b,std::uint8_t v){b.push_back(v);}
void put16(Bytes& b,std::uint16_t v){b.push_back(static_cast<std::uint8_t>(v));b.push_back(static_cast<std::uint8_t>(v>>8));}
void put32(Bytes& b,std::uint32_t v){for(int i=0;i<4;++i)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
void put64(Bytes& b,std::uint64_t v){for(int i=0;i<8;++i)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
void put_guid(Bytes& b,const Guid& g){b.insert(b.end(),g.begin(),g.end());}
void patch32(Bytes& b,std::size_t at,std::uint32_t v){for(std::size_t i=0;i<4;++i)b[at+i]=static_cast<std::uint8_t>(v>>(8*i));}
std::uint32_t get32(View d,std::size_t at){
    return static_cast<std::uint32_t>(d[at])|(static_cast<std::uint32_t>(d[at+1])<<8)|(static_cast<std::uint32_t>(d[at+2])<<16)|
        (static_cast<std::uint32_t>(d[at+3])<<24);
}

bool Reader::take(std::size_t n){
    if(bad_ || n>d_.size()-at_){bad_=true;return false;}
    return true;
}
std::uint8_t Reader::u8(){if(!take(1))return 0;return d_[at_++];}
std::uint16_t Reader::u16(){if(!take(2))return 0;const auto v=static_cast<std::uint16_t>(d_[at_]|(d_[at_+1]<<8));at_+=2;return v;}
std::uint32_t Reader::u32(){if(!take(4))return 0;const auto v=get32(d_,at_);at_+=4;return v;}
std::uint64_t Reader::u64(){const std::uint64_t lo=u32();const std::uint64_t hi=u32();return lo|(hi<<32);}
Guid Reader::guid(){Guid g{};if(!take(16))return g;std::copy_n(d_.begin()+static_cast<std::ptrdiff_t>(at_),16,g.begin());at_+=16;return g;}
View Reader::bytes(std::size_t n){if(!take(n))return {};const auto out=d_.subspan(at_,n);at_+=n;return out;}

Bytes wide_bytes(std::u16string_view s){
    Bytes b;b.reserve((s.size()+1)*2);
    for(const auto c:s)put16(b,static_cast<std::uint16_t>(c));
    put16(b,0);return b;
}
std::optional<Bytes> blob(View packet,std::uint32_t offset,std::uint32_t size,std::size_t base){
    if(!offset)return size?std::nullopt:std::optional<Bytes>(Bytes{});
    const auto start=base+offset;
    if(start<base || start>packet.size() || size>packet.size()-start)return std::nullopt;
    return Bytes(packet.begin()+static_cast<std::ptrdiff_t>(start),packet.begin()+static_cast<std::ptrdiff_t>(start+size));
}
std::optional<std::optional<std::u16string>> wide(View packet,std::uint32_t offset,std::uint32_t size,std::size_t base){
    if(!offset || !size)return std::optional<std::u16string>{};
    const auto raw=blob(packet,offset,size,base);
    if(!raw || raw->size()%2 || raw->size()<2)return std::nullopt;
    std::u16string s;
    for(std::size_t i=0;i+1<raw->size();i+=2)s.push_back(static_cast<char16_t>((*raw)[i]|((*raw)[i+1]<<8)));
    if(s.back()!=0)return std::nullopt;
    s.resize(s.find(u'\0'));
    return std::optional<std::u16string>(std::move(s));
}

std::string guid_url_text(const Guid& g){
    static constexpr char hex[]="0123456789ABCDEF";
    static constexpr std::array<unsigned,16> order{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    std::string s="%7B";std::size_t n=0;
    for(const auto i:order){
        if(n==4 || n==6 || n==8 || n==10)s+='-';
        s+=hex[g[i]>>4];s+=hex[g[i]&15];++n;
    }
    return s+"%7D";
}
std::string tcpip_url(const Addr& a,const std::optional<Guid>& device){
    std::string s="x-directplay:/provider="+guid_url_text(sp_tcpip)+";";
    if(device)s+="device="+guid_url_text(*device)+";";
    return s+"hostname="+dotted(a)+";port="+std::to_string(a.port);
}
std::optional<Guid> parse_guid_text(std::string_view t){
    if(t.size()!=38 || t.front()!='{' || t.back()!='}')return std::nullopt;
    t=t.substr(1,36);
    static constexpr std::array<unsigned,16> order{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    const auto hex=[](char c)->int{
        if(c>='0' && c<='9')return c-'0';
        if(c>='A' && c<='F')return c-'A'+10;
        if(c>='a' && c<='f')return c-'a'+10;
        return -1;
    };
    Guid g{};std::size_t at=0;
    for(const auto i:order){
        if(at==8 || at==13 || at==18 || at==23){if(t[at]!='-')return std::nullopt;++at;}
        const auto h=hex(t[at]),l=hex(t[at+1]);
        if(h<0 || l<0)return std::nullopt;
        g[i]=static_cast<std::uint8_t>(h*16+l);at+=2;
    }
    return g;
}
std::optional<UrlParts> parse_url(std::string_view url){
    constexpr std::string_view scheme="x-directplay:/";
    if(url.size()<scheme.size())return std::nullopt;
    for(std::size_t i=0;i<scheme.size();++i){
        const char c=url[i]>='A' && url[i]<='Z'?static_cast<char>(url[i]|0x20):url[i];
        if(c!=scheme[i])return std::nullopt;
    }
    url.remove_prefix(scheme.size());
    if(const auto hash=url.find('#');hash!=std::string_view::npos)url=url.substr(0,hash);
    const auto unescape=[](std::string_view v){
        std::string out;
        for(std::size_t i=0;i<v.size();++i){
            if(v[i]=='%' && i+2<v.size()){
                unsigned value=0;
                if(std::from_chars(v.data()+i+1,v.data()+i+3,value,16).ptr==v.data()+i+3){out+=static_cast<char>(value);i+=2;continue;}
            }
            out+=v[i];
        }
        return out;
    };
    UrlParts parts;
    while(!url.empty()){
        const auto end=std::min(url.find(';'),url.size());
        const auto part=url.substr(0,end);url=end<url.size()?url.substr(end+1):std::string_view{};
        const auto eq=part.find('=');if(eq==std::string_view::npos)continue;
        std::string key(part.substr(0,eq));for(auto& c:key)if(c>='A' && c<='Z')c=static_cast<char>(c|0x20);
        const auto value=unescape(part.substr(eq+1));
        if(key=="hostname")parts.hostname=value;
        else if(key=="provider")parts.provider=parse_guid_text(value);
        else if(key=="device")parts.device=parse_guid_text(value);
        else if(key=="port"){
            unsigned p=0;
            const auto r=std::from_chars(value.data(),value.data()+value.size(),p);
            if(value.empty() || r.ptr!=value.data()+value.size() || p>0xFFFF)parts.bad_port=true;
            else parts.port=static_cast<std::uint16_t>(p);
        }
    }
    return parts;
}

// ── [MC-DPL8R] ──
std::optional<CFrame> parse_cframe(View d){
    if(d.size()<12 || (d[0]!=cmd::cframe && d[0]!=(cmd::cframe|cmd::poll)))return std::nullopt;
    CFrame f;Reader r(d);
    f.command=r.u8();f.opcode=r.u8();
    if(f.opcode==op::sack){
        f.flags=r.u8();f.retry=r.u8();f.nseq=r.u8();f.nrcv=r.u8();(void)r.u16();f.timestamp=r.u32();
        if(f.flags&sackf::sack1)f.sack_mask|=r.u32();
        if(f.flags&sackf::sack2)f.sack_mask|=static_cast<std::uint64_t>(r.u32())<<32;
        if(f.flags&sackf::send1)f.send_mask|=r.u32();
        if(f.flags&sackf::send2)f.send_mask|=static_cast<std::uint64_t>(r.u32())<<32;
        if(!r.ok())return std::nullopt;
        return f;
    }
    if(f.opcode!=op::connect && f.opcode!=op::connected && f.opcode!=op::connected_signed && f.opcode!=op::hard_disconnect)return std::nullopt;
    f.msg_id=r.u8();f.rsp_id=r.u8();f.version=r.u32();f.session=r.u32();f.timestamp=r.u32();
    if(!r.ok() || (f.version>>16)!=1)return std::nullopt;
    return f;
}
Bytes cframe(std::uint8_t command,std::uint8_t opcode,std::uint8_t msg_id,std::uint8_t rsp_id,std::uint32_t session,std::uint32_t timestamp){
    Bytes b;put8(b,command);put8(b,opcode);put8(b,msg_id);put8(b,rsp_id);put32(b,protocol_version);put32(b,session);put32(b,timestamp);
    return b;
}
Bytes sack_frame(bool response,bool retry,std::uint8_t nseq,std::uint8_t nrcv,std::uint64_t sack_mask,std::uint64_t send_mask,std::uint32_t timestamp){
    std::uint8_t flags=response?sackf::response:0;
    const auto lo=[](std::uint64_t v){return static_cast<std::uint32_t>(v);};
    const auto hi=[](std::uint64_t v){return static_cast<std::uint32_t>(v>>32);};
    if(lo(sack_mask))flags|=sackf::sack1;
    if(hi(sack_mask))flags|=sackf::sack2;
    if(lo(send_mask))flags|=sackf::send1;
    if(hi(send_mask))flags|=sackf::send2;
    Bytes b;put8(b,cmd::cframe);put8(b,op::sack);put8(b,flags);put8(b,retry?1:0);put8(b,nseq);put8(b,nrcv);put16(b,0);put32(b,timestamp);
    if(flags&sackf::sack1)put32(b,lo(sack_mask));
    if(flags&sackf::sack2)put32(b,hi(sack_mask));
    if(flags&sackf::send1)put32(b,lo(send_mask));
    if(flags&sackf::send2)put32(b,hi(send_mask));
    return b;
}
std::optional<DFrame> parse_dframe(View d,bool keepalive_session){
    if(d.size()<4 || !(d[0]&cmd::data))return std::nullopt;
    DFrame f;Reader r(d);
    f.command=r.u8();f.control=r.u8();f.seq=r.u8();f.nrcv=r.u8();
    if(f.control&ctl::sack1)f.sack_mask|=r.u32();
    if(f.control&ctl::sack2)f.sack_mask|=static_cast<std::uint64_t>(r.u32())<<32;
    if(f.control&ctl::send1)f.send_mask|=r.u32();
    if(f.control&ctl::send2)f.send_mask|=static_cast<std::uint64_t>(r.u32())<<32;
    if((f.control&ctl::keepalive) && keepalive_session)f.session=r.u32();
    if(!r.ok())return std::nullopt;
    f.payload=d.subspan(r.at());
    return f;
}
Bytes dframe(std::uint8_t command,std::uint8_t control,std::uint8_t seq,std::uint8_t nrcv,std::uint64_t sack_mask,std::uint64_t send_mask,
             std::optional<std::uint32_t> session,View payload){
    const auto lo=[](std::uint64_t v){return static_cast<std::uint32_t>(v);};
    const auto hi=[](std::uint64_t v){return static_cast<std::uint32_t>(v>>32);};
    control&=static_cast<std::uint8_t>(~(ctl::sack1|ctl::sack2|ctl::send1|ctl::send2));
    if(lo(sack_mask))control|=ctl::sack1;
    if(hi(sack_mask))control|=ctl::sack2;
    if(lo(send_mask))control|=ctl::send1;
    if(hi(send_mask))control|=ctl::send2;
    Bytes b;put8(b,command);put8(b,control);put8(b,seq);put8(b,nrcv);
    if(control&ctl::sack1)put32(b,lo(sack_mask));
    if(control&ctl::sack2)put32(b,hi(sack_mask));
    if(control&ctl::send1)put32(b,lo(send_mask));
    if(control&ctl::send2)put32(b,hi(send_mask));
    if(session)put32(b,*session);
    b.insert(b.end(),payload.begin(),payload.end());
    return b;
}
std::optional<std::vector<Piece>> split_coalesced(View payload){
    std::vector<std::pair<std::size_t,std::uint8_t>> headers;
    std::size_t at=0;
    for(;;){
        if(headers.size()>=32 || at+2>payload.size())return std::nullopt;
        const auto size=static_cast<std::size_t>(payload[at])|(static_cast<std::size_t>(payload[at+1]&0x38)<<5);
        const auto command=payload[at+1];
        headers.emplace_back(size,command);at+=2;
        if(command&0x01)break;
    }
    if(headers.size()%2)at+=2;
    std::vector<Piece> out;
    for(std::size_t i=0;i<headers.size();++i){
        const auto [size,command]=headers[i];
        if(at>payload.size() || size>payload.size()-at)return std::nullopt;
        out.push_back({static_cast<std::uint8_t>(command&(cmd::reliable|cmd::sequential|cmd::user1|cmd::user2)),payload.subspan(at,size)});
        at+=size;
        if(i+1<headers.size())at=(at+3)&~std::size_t{3};
    }
    return out;
}

// ── [MC-DPLHP] ──
std::optional<EnumQuery> parse_enum_query(View d){
    if(d.size()<5 || d[0]!=0 || d[1]!=2)return std::nullopt;
    EnumQuery q;Reader r(d,2);q.id=r.u16();
    const auto type=r.u8();
    if(type==1)q.application=r.guid();
    else if(type!=2)return std::nullopt;
    if(!r.ok())return std::nullopt;
    const auto rest=d.subspan(r.at());q.data.assign(rest.begin(),rest.end());
    return q;
}
Bytes enum_query(std::uint16_t id,const std::optional<Guid>& application,View data){
    Bytes b;put8(b,0);put8(b,2);put16(b,id);put8(b,application?1:2);
    if(application)put_guid(b,*application);
    b.insert(b.end(),data.begin(),data.end());
    return b;
}
std::optional<EnumResponse> parse_enum_response(View d){
    if(d.size()<92 || d[0]!=0 || d[1]!=3)return std::nullopt;
    EnumResponse e;Reader r(d,2);e.id=r.u16();
    const auto reply_offset=r.u32(),reply_size=r.u32();
    auto desc=get_app_desc(d,12,false);if(!desc)return std::nullopt;
    auto data=blob(d,reply_offset,reply_size);if(!data)return std::nullopt;
    e.desc=std::move(*desc);e.data=std::move(*data);
    return e;
}
Bytes enum_response(std::uint16_t id,const AppDesc& desc,View data){
    Packet p(0x0300U|(static_cast<std::uint32_t>(id)<<16));
    p.field(data);
    AppDesc shown=desc;shown.password.reset();shown.reserved.clear();
    put_app_desc(p,shown);
    return p.finish();
}

// ── [MC-DPL8CS] ──
Packet& Packet::field(View data){
    const auto at=b_.size();put32(b_,0);put32(b_,static_cast<std::uint32_t>(data.size()));
    if(!data.empty())tail_.emplace_back(at,Bytes(data.begin(),data.end()));
    return *this;
}
Packet& Packet::text(const std::optional<std::u16string>& s){
    if(!s){put32(b_,0);put32(b_,0);return *this;}
    return field(wide_bytes(*s));
}
Bytes Packet::finish(){
    for(auto& [at,data]:tail_){
        patch32(b_,at,static_cast<std::uint32_t>(b_.size()-4));
        b_.insert(b_.end(),data.begin(),data.end());
    }
    tail_.clear();
    return std::move(b_);
}
void put_entry(Packet& p,const Entry& e){
    p.u32(e.dpnid).u32(e.owner).u32(e.flags).u32(e.version).u32(0).u32(e.dnet_version).text(e.name).field(e.data);
    if(e.url.empty())p.field({});
    else{Bytes url(e.url.begin(),e.url.end());url.push_back(0);p.field(url);}
}
std::optional<Entry> get_entry(View packet,std::size_t at){
    Reader r(packet,at);Entry e;
    e.dpnid=r.u32();e.owner=r.u32();e.flags=r.u32();e.version=r.u32();(void)r.u32();e.dnet_version=r.u32();
    const auto name_off=r.u32(),name_size=r.u32(),data_off=r.u32(),data_size=r.u32(),url_off=r.u32(),url_size=r.u32();
    if(!r.ok())return std::nullopt;
    auto name=wide(packet,name_off,name_size);auto data=blob(packet,data_off,data_size);auto url=blob(packet,url_off,url_size);
    if(!name || !data || !url)return std::nullopt;
    e.name=std::move(*name);e.data=std::move(*data);
    e.url.assign(url->begin(),std::find(url->begin(),url->end(),std::uint8_t{0}));
    return e;
}
void put_app_desc(Packet& p,const AppDesc& d){
    p.u32(app_desc_size).u32(d.flags).u32(d.max_players).u32(d.current_players).text(d.name).text(d.password).field(d.reserved).field(d.app_reserved)
        .guid(d.instance).guid(d.application);
}
std::optional<AppDesc> get_app_desc(View packet,std::size_t at,bool with_password){
    Reader r(packet,at);AppDesc d;
    if(r.u32()!=app_desc_size)return std::nullopt;
    d.flags=r.u32();d.max_players=r.u32();d.current_players=r.u32();
    const auto name_off=r.u32(),name_size=r.u32(),pwd_off=r.u32(),pwd_size=r.u32(),res_off=r.u32(),res_size=r.u32(),app_off=r.u32(),app_size=r.u32();
    d.instance=r.guid();d.application=r.guid();
    if(!r.ok())return std::nullopt;
    auto name=wide(packet,name_off,name_size);auto reserved=blob(packet,res_off,res_size);auto app=blob(packet,app_off,app_size);
    if(!name || !reserved || !app)return std::nullopt;
    d.name=std::move(*name);d.reserved=std::move(*reserved);d.app_reserved=std::move(*app);
    if(with_password){auto pwd=wide(packet,pwd_off,pwd_size);if(!pwd)return std::nullopt;d.password=std::move(*pwd);}
    return d;
}

Bytes connect_info(const ConnectInfo& c){
    Packet p(msg::connect_info);
    p.u32(c.flags).u32(c.version).text(c.name).field(c.data).text(c.password).field(c.connect_data);
    if(c.url.empty())p.field({});
    else{Bytes url(c.url.begin(),c.url.end());url.push_back(0);p.field(url);}
    p.guid(c.instance).guid(c.application);
    if(c.version>=7)p.field({});
    return p.finish();
}
std::optional<ConnectInfo> parse_connect_info(View d){
    Reader r(d);
    if(r.u32()!=msg::connect_info)return std::nullopt;
    ConnectInfo c;c.flags=r.u32();c.version=r.u32();
    std::array<std::uint32_t,10> f{};for(auto& v:f)v=r.u32();
    c.instance=r.guid();c.application=r.guid();
    if(!r.ok())return std::nullopt;
    auto name=wide(d,f[0],f[1]);auto data=blob(d,f[2],f[3]);auto pwd=wide(d,f[4],f[5]);auto cdata=blob(d,f[6],f[7]);auto url=blob(d,f[8],f[9]);
    if(!name || !data || !pwd || !cdata || !url)return std::nullopt;
    c.name=std::move(*name);c.data=std::move(*data);c.password=std::move(*pwd);c.connect_data=std::move(*cdata);
    c.url.assign(url->begin(),std::find(url->begin(),url->end(),std::uint8_t{0}));
    return c;
}
Bytes send_connect_info(const ConnectReply& c){
    Packet p(msg::send_connect_info);
    p.field(c.reply);
    put_app_desc(p,c.desc);
    p.u32(c.dpnid).u32(c.version).u32(0).u32(static_cast<std::uint32_t>(c.entries.size())).u32(static_cast<std::uint32_t>(c.memberships.size()));
    for(const auto& e:c.entries)put_entry(p,e);
    for(const auto& m:c.memberships)p.u32(m.player).u32(m.group).u32(m.version).u32(0);
    return p.finish();
}
std::optional<ConnectReply> parse_send_connect_info(View d){
    Reader r(d);
    if(r.u32()!=msg::send_connect_info)return std::nullopt;
    ConnectReply c;
    const auto reply_off=r.u32(),reply_size=r.u32();
    auto desc=get_app_desc(d,r.at(),true);if(!desc)return std::nullopt;
    (void)r.bytes(app_desc_size);
    c.dpnid=r.u32();c.version=r.u32();(void)r.u32();
    const auto entries=r.u32(),memberships=r.u32();
    if(!r.ok() || entries>65536 || memberships>1U<<20)return std::nullopt;
    if(std::size_t{entries}*entry_size+std::size_t{memberships}*16>r.left())return std::nullopt;
    for(std::uint32_t i=0;i<entries;++i){
        auto e=get_entry(d,r.at());if(!e)return std::nullopt;
        c.entries.push_back(std::move(*e));(void)r.bytes(entry_size);
    }
    for(std::uint32_t i=0;i<memberships;++i){Membership m;m.player=r.u32();m.group=r.u32();m.version=r.u32();(void)r.u32();c.memberships.push_back(m);}
    auto reply=blob(d,reply_off,reply_size);
    if(!r.ok() || !reply)return std::nullopt;
    c.desc=std::move(*desc);c.reply=std::move(*reply);
    return c;
}
}
