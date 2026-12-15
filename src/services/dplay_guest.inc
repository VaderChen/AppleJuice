// windows_dplay.cpp 的客體結構、DirectPlay 位址與大廳紀錄輔助；只在該檔的匿名命名空間內 include。
// 結構版面已以 mingw-w64 dplay.h／dplobby.h 在 x86 與 x64 上以靜態斷言核對。

constexpr Guid make_guid(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){
    return {static_cast<std::uint8_t>(a),static_cast<std::uint8_t>(a>>8),static_cast<std::uint8_t>(a>>16),static_cast<std::uint8_t>(a>>24),
            static_cast<std::uint8_t>(b),static_cast<std::uint8_t>(b>>8),static_cast<std::uint8_t>(c),static_cast<std::uint8_t>(c>>8),
            d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7]};
}
constexpr Guid iid_unknown=make_guid(0,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Guid iid_class_factory=make_guid(1,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Guid clsid_directplay=make_guid(0xd1eb6d20,0x8923,0x11d0,{0x9d,0x97,0x00,0xa0,0xc9,0x0a,0x43,0xcb});
constexpr Guid clsid_lobby=make_guid(0x2fe8f810,0xb2a5,0x11d0,{0xa7,0x87,0x00,0x00,0xf8,0x03,0xab,0xfc});
constexpr Guid iid_dp1=make_guid(0x5454e9a0,0xdb65,0x11ce,{0x92,0x1c,0x00,0xaa,0x00,0x6c,0x49,0x72});
constexpr Guid iid_dp2=make_guid(0x2b74f7c0,0x9154,0x11cf,{0xa9,0xcd,0x00,0xaa,0x00,0x68,0x86,0xe3});
constexpr Guid iid_dp2a=make_guid(0x9d460580,0xa822,0x11cf,{0x96,0x0c,0x00,0x80,0xc7,0x53,0x4e,0x82});
constexpr Guid iid_dp3=make_guid(0x133efe40,0x32dc,0x11d0,{0x9c,0xfb,0x00,0xa0,0xc9,0x0a,0x43,0xcb});
constexpr Guid iid_dp3a=make_guid(0x133efe41,0x32dc,0x11d0,{0x9c,0xfb,0x00,0xa0,0xc9,0x0a,0x43,0xcb});
constexpr Guid iid_dp4=make_guid(0x0ab1c530,0x4745,0x11d1,{0xa7,0xa1,0x00,0x00,0xf8,0x03,0xab,0xfc});
constexpr Guid iid_dp4a=make_guid(0x0ab1c531,0x4745,0x11d1,{0xa7,0xa1,0x00,0x00,0xf8,0x03,0xab,0xfc});
constexpr Guid iid_lobby=make_guid(0xaf465c71,0x9588,0x11cf,{0xa0,0x20,0x00,0xaa,0x00,0x61,0x57,0xac});
constexpr Guid iid_lobbya=make_guid(0x26c66a70,0xb367,0x11cf,{0xa0,0x24,0x00,0xaa,0x00,0x61,0x57,0xac});
constexpr Guid iid_lobby2=make_guid(0x0194c220,0xa303,0x11d0,{0x9c,0x4f,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid iid_lobby2a=make_guid(0x1bb4af80,0xa303,0x11d0,{0x9c,0x4f,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid iid_lobby3=make_guid(0x2db72490,0x652c,0x11d1,{0xa7,0xa8,0x00,0x00,0xf8,0x03,0xab,0xfc});
constexpr Guid iid_lobby3a=make_guid(0x2db72491,0x652c,0x11d1,{0xa7,0xa8,0x00,0x00,0xf8,0x03,0xab,0xfc});
constexpr Guid sp_tcpip=make_guid(0x36e95ee0,0x8577,0x11cf,{0x96,0x0c,0x00,0x80,0xc7,0x53,0x4e,0x82});
constexpr Guid sp_ipx=make_guid(0x685bc400,0x9d2c,0x11cf,{0xa9,0xcd,0x00,0xaa,0x00,0x68,0x86,0xe3});
constexpr Guid sp_serial=make_guid(0x0f1d6860,0x88d9,0x11cf,{0x9c,0x4e,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid sp_modem=make_guid(0x44eaa760,0xcb68,0x11cf,{0x9c,0x4e,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid aid_total_size=make_guid(0x1318f560,0x912c,0x11d0,{0x9d,0xaa,0x00,0xa0,0xc9,0x0a,0x43,0xcb});
constexpr Guid aid_service_provider=make_guid(0x07d916c0,0xe0af,0x11cf,{0x9c,0x4e,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid aid_lobby_provider=make_guid(0x59b95640,0x9667,0x11d0,{0xa7,0x7d,0x00,0x00,0xf8,0x03,0xab,0xfc});
constexpr Guid aid_inet=make_guid(0xc4a54da0,0xe0af,0x11cf,{0x9c,0x4e,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid aid_inetw=make_guid(0xe63232a0,0x9dbf,0x11d0,{0x9c,0xc1,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid aid_inet_port=make_guid(0xe4524541,0x8ea5,0x11d1,{0x8a,0x96,0x00,0x60,0x97,0xb0,0x14,0x11});
constexpr std::u16string_view tcpip_name=u"Internet TCP/IP Connection For DirectPlay";

// ── 客體記憶體存取 ──
struct Guest {
    GuestMemory& m;unsigned unit;
    std::uint8_t bits() const {return static_cast<std::uint8_t>(unit*8);}
    std::uint32_t u32(std::uint64_t at) const {return static_cast<std::uint32_t>(m.load(GuestAddress{at},32));}
    std::uint64_t ptr(std::uint64_t at) const {return m.load(GuestAddress{at},bits());}
    void put32(std::uint64_t at,std::uint32_t v) const {m.store(GuestAddress{at},32,v);}
    void put_ptr(std::uint64_t at,std::uint64_t v) const {m.store(GuestAddress{at},bits(),v);}
    Guid guid(std::uint64_t at) const {Guid g{};m.read(GuestAddress{at},g);return g;}
    Bytes bytes(std::uint64_t at,std::size_t n) const {Bytes b(n);if(n)m.read(GuestAddress{at},b);return b;}
    void write(std::uint64_t at,std::span<const std::uint8_t> b) const {if(!b.empty())m.write(GuestAddress{at},b);}
    // 指標為 0 時 std::nullopt；W 版為 UTF-16，A 版依程序 ANSI 碼頁
    std::optional<std::u16string> text(std::uint64_t p,bool wide,std::size_t limit=4096) const {
        if(!p)return std::nullopt;
        if(wide)return read_utf16(m,GuestAddress{p},limit);
        return ansi_to_utf16_lossy(read_ansi(m,p,limit));
    }
};
// 文字的客體位元組（含結尾 NUL）
Bytes encode_text(std::u16string text,bool wide){
    if(wide)return utf16_bytes(text);
    replace_lone_surrogates(text);
    const auto ansi=utf16_to_ansi(text);
    Bytes out(ansi.begin(),ansi.end());out.push_back(0);return out;
}
// 固定長度 ANSI 欄位（截斷時不切斷多位元組字元，保留 NUL）
void put_fixed_ansi(Bytes& out,std::size_t at,std::size_t size,const std::optional<std::u16string>& text){
    if(!text || !size)return;
    auto copy=*text;replace_lone_surrogates(copy);
    const auto ansi=utf16_to_ansi(copy);
    const auto n=ansi_prefix_length(ansi,size-1);
    std::copy_n(ansi.begin(),n,out.begin()+static_cast<std::ptrdiff_t>(at));
}
std::optional<std::u16string> fixed_ansi(std::span<const std::uint8_t> raw){
    const auto end=std::find(raw.begin(),raw.end(),std::uint8_t{0});
    if(end==raw.begin())return std::nullopt;
    return ansi_to_utf16_lossy(std::string_view(reinterpret_cast<const char*>(raw.data()),static_cast<std::size_t>(end-raw.begin())));
}
void le32(Bytes& b,std::size_t at,std::uint32_t v){for(int i=0;i<4;++i)b[at+static_cast<std::size_t>(i)]=static_cast<std::uint8_t>(v>>(8*i));}
std::uint32_t le32(std::span<const std::uint8_t> b,std::size_t at){
    return static_cast<std::uint32_t>(b[at])|static_cast<std::uint32_t>(b[at+1])<<8|static_cast<std::uint32_t>(b[at+2])<<16|static_cast<std::uint32_t>(b[at+3])<<24;
}

// 把結構與其指向的字串／資料打包到同一塊客體緩衝區；指標以 base 為起點。大小與 base 無關（先以 base=0 求大小）。
class Packer {
public:
    Packer(std::uint64_t base,unsigned unit,std::size_t fixed):base_(base),unit_(unit),b_(fixed,0){}
    std::size_t reserve(std::size_t n){align();const auto at=b_.size();b_.resize(at+n,0);return at;}
    std::uint64_t append(std::span<const std::uint8_t> data){align();const auto at=b_.size();b_.insert(b_.end(),data.begin(),data.end());return base_+at;}
    std::uint64_t address(std::size_t at) const {return base_+at;}
    void u32(std::size_t at,std::uint32_t v){le32(b_,at,v);}
    void ptr(std::size_t at,std::uint64_t v){for(unsigned i=0;i<unit_;++i)b_[at+i]=static_cast<std::uint8_t>(v>>(8*i));}
    void guid(std::size_t at,const Guid& g){std::copy(g.begin(),g.end(),b_.begin()+static_cast<std::ptrdiff_t>(at));}
    // 文字（沒有時 0）
    std::uint64_t text(const std::optional<std::u16string>& s,bool wide){return s?append(encode_text(*s,wide)):0;}
    unsigned unit() const {return unit_;}
    const Bytes& bytes() const {return b_;}
private:
    void align(){while(b_.size()%unit_)b_.push_back(0);}
    std::uint64_t base_;unsigned unit_;Bytes b_;
};
constexpr std::uint32_t name_size(unsigned unit){return unit==4?16U:24U;}
constexpr std::uint32_t session_size(unsigned unit){return 72U+2U*unit;}
constexpr std::uint32_t connection_size(unsigned unit){return unit==4?40U:56U;}
constexpr std::uint32_t chat_size(unsigned unit){return 8U+unit;}
constexpr std::uint32_t caps_size=40,session1_size=124;

void put_name(Packer& p,std::size_t at,const Name& n,bool wide){
    p.u32(at,name_size(p.unit()));p.u32(at+4,0);
    p.ptr(at+8,p.text(n.short_name,wide));p.ptr(at+8+p.unit(),p.text(n.long_name,wide));
}
void put_session(Packer& p,std::size_t at,const SessionDesc& d,bool wide){
    const auto u=p.unit();
    p.u32(at,session_size(u));p.u32(at+4,d.flags);p.guid(at+8,d.instance);p.guid(at+24,d.application);
    p.u32(at+40,d.max_players);p.u32(at+44,d.current_players);
    p.ptr(at+48,p.text(d.name,wide));p.ptr(at+48+u,p.text(d.password,wide));
    p.u32(at+48+2*u,d.reserved1);p.u32(at+52+2*u,d.reserved2);
    for(std::size_t i=0;i<4;++i)p.u32(at+56+2*u+4*i,d.user[i]);
}
Name read_name(const Guest& g,std::uint64_t p,bool wide){
    Name n;if(!p)return n;
    n.short_name=g.text(g.ptr(p+8),wide);n.long_name=g.text(g.ptr(p+8+g.unit),wide);
    return n;
}
// DPSESSIONDESC2；dwSize 必須正確
std::optional<SessionDesc> read_session(const Guest& g,std::uint64_t p,bool wide){
    if(!p || g.u32(p)!=session_size(g.unit))return std::nullopt;
    SessionDesc d;const auto u=g.unit;
    d.flags=g.u32(p+4);d.instance=g.guid(p+8);d.application=g.guid(p+24);d.max_players=g.u32(p+40);d.current_players=g.u32(p+44);
    d.name=g.text(g.ptr(p+48),wide);d.password=g.text(g.ptr(p+48+u),wide);
    d.reserved1=g.u32(p+48+2*u);d.reserved2=g.u32(p+52+2*u);
    for(std::size_t i=0;i<4;++i)d.user[i]=g.u32(p+56+2*u+4*i);
    return d;
}
// IDirectPlay（DirectX 3）的 DPSESSIONDESC：guidSession 是應用程式 GUID，dwSession 識別列舉到的工作階段
std::optional<SessionDesc> read_session1(const Guest& g,std::uint64_t p,std::uint32_t& session_id){
    if(!p || g.u32(p)!=session1_size)return std::nullopt;
    const auto raw=g.bytes(p,session1_size);
    SessionDesc d;std::copy_n(raw.begin()+4,16,d.application.begin());
    session_id=le32(raw,20);d.max_players=le32(raw,24);d.current_players=le32(raw,28);d.flags=le32(raw,32);
    d.name=fixed_ansi(std::span(raw).subspan(36,32));d.reserved1=le32(raw,84);
    d.password=fixed_ansi(std::span(raw).subspan(88,16));d.reserved2=le32(raw,104);
    for(std::size_t i=0;i<4;++i)d.user[i]=le32(raw,108+4*i);
    return d;
}
Bytes session1_bytes(const SessionDesc& d,std::uint32_t session_id){
    Bytes b(session1_size,0);le32(b,0,session1_size);std::copy(d.application.begin(),d.application.end(),b.begin()+4);
    le32(b,20,session_id);le32(b,24,d.max_players);le32(b,28,d.current_players);le32(b,32,d.flags&0xFFFFU);
    put_fixed_ansi(b,36,32,d.name);le32(b,84,d.reserved1);le32(b,104,d.reserved2);
    for(std::size_t i=0;i<4;++i)le32(b,108+4*i,d.user[i]);
    return b;
}

// ── DirectPlay 位址（DPADDRESS 串列） ──
struct AddressPart {Guid type{};Bytes data;};
std::optional<std::vector<AddressPart>> parse_address(std::span<const std::uint8_t> b){
    std::vector<AddressPart> out;std::size_t at=0;
    while(at<b.size()){
        if(b.size()-at<20 || out.size()>=4096)return std::nullopt;
        AddressPart part;std::copy_n(b.begin()+static_cast<std::ptrdiff_t>(at),16,part.type.begin());
        const auto size=le32(b,at+16);at+=20;
        if(size>b.size()-at)return std::nullopt;
        part.data.assign(b.begin()+static_cast<std::ptrdiff_t>(at),b.begin()+static_cast<std::ptrdiff_t>(at+size));at+=size;
        out.push_back(std::move(part));
    }
    return out;
}
// 第一個元素一律是 DPAID_TotalSize（內容為整個位址的位元組數）；呼叫者提供的 TotalSize 會被取代
Bytes build_address(const std::vector<AddressPart>& parts){
    std::size_t total=24;
    for(const auto& p:parts)if(p.type!=aid_total_size)total+=20+p.data.size();
    Bytes out;out.reserve(total);
    const auto element=[&](const Guid& type,std::span<const std::uint8_t> data){
        out.insert(out.end(),type.begin(),type.end());
        const auto size=static_cast<std::uint32_t>(data.size());
        for(int i=0;i<4;++i)out.push_back(static_cast<std::uint8_t>(size>>(8*i)));
        out.insert(out.end(),data.begin(),data.end());
    };
    std::array<std::uint8_t,4> size{};const auto value=static_cast<std::uint32_t>(total);
    for(std::size_t i=0;i<4;++i)size[i]=static_cast<std::uint8_t>(value>>(8*i));
    element(aid_total_size,size);
    for(const auto& p:parts)if(p.type!=aid_total_size)element(p.type,p.data);
    return out;
}
Bytes guid_bytes(const Guid& g){return Bytes(g.begin(),g.end());}
// TCP/IP 服務提供者的位址：DPAID_INet（ANSI）／DPAID_INetW 與 DPAID_INetPort（WORD）
struct InetTarget {std::optional<std::string> host;std::uint16_t port{};bool lobby_provider{};std::optional<Guid> sp;};
InetTarget inet_target(const std::vector<AddressPart>& parts){
    InetTarget t;
    for(const auto& p:parts){
        if(p.type==aid_service_provider && p.data.size()==16){Guid g{};std::copy_n(p.data.begin(),16,g.begin());t.sp=g;}
        else if(p.type==aid_lobby_provider)t.lobby_provider=true;
        else if(p.type==aid_inet){
            const auto end=std::find(p.data.begin(),p.data.end(),std::uint8_t{0});
            t.host=std::string(p.data.begin(),end);
        }else if(p.type==aid_inetw){
            std::u16string w;
            for(std::size_t i=0;i+1<p.data.size();i+=2){const auto c=static_cast<char16_t>(p.data[i]|(p.data[i+1]<<8));if(!c)break;w.push_back(c);}
            replace_lone_surrogates(w);t.host=utf16_to_utf8(w);
        }else if(p.type==aid_inet_port && p.data.size()>=2)t.port=static_cast<std::uint16_t>(p.data[0]|(p.data[1]<<8));
    }
    if(t.host && t.host->empty())t.host.reset();
    return t;
}

// ── 系統訊息（DPMSG_*）；版面依 dplay.h，x86／x64 各自計算 ──
Bytes system_message(const dplay::SystemMessage& s,std::uint64_t base,unsigned unit,bool wide){
    const bool x86=unit==4;
    const auto data_field=[&](Packer& p,std::size_t at_ptr,std::size_t at_size,const Bytes& data){
        p.ptr(at_ptr,data.empty()?0:p.append(data));p.u32(at_size,static_cast<std::uint32_t>(data.size()));
    };
    switch(s.type){
    case dplay::sys::create:{
        Packer p(base,unit,x86?48:64);
        p.u32(0,s.type);p.u32(4,s.player_type);p.u32(8,s.id);p.u32(12,s.current_players);
        data_field(p,16,16+unit,s.data);
        const std::size_t name_at=x86?24:32;put_name(p,name_at,s.name,wide);
        p.u32(name_at+name_size(unit),s.parent);p.u32(name_at+name_size(unit)+4,s.flags);
        return p.bytes();
    }
    case dplay::sys::destroy:{
        Packer p(base,unit,x86?52:80);
        p.u32(0,s.type);p.u32(4,s.player_type);p.u32(8,s.id);
        data_field(p,x86?12:16,x86?16:24,s.local_data);data_field(p,x86?20:32,x86?24:40,s.data);
        const std::size_t name_at=x86?28:48;put_name(p,name_at,s.name,wide);
        p.u32(name_at+name_size(unit),s.parent);p.u32(name_at+name_size(unit)+4,s.flags);
        return p.bytes();
    }
    case dplay::sys::add_player_to_group:
    case dplay::sys::delete_player_from_group:
    case dplay::sys::add_group_to_group:
    case dplay::sys::delete_group_from_group:{
        Packer p(base,unit,12);p.u32(0,s.type);p.u32(4,s.group);p.u32(8,s.player);return p.bytes();
    }
    case dplay::sys::set_data:{
        Packer p(base,unit,x86?20:32);p.u32(0,s.type);p.u32(4,s.player_type);p.u32(8,s.id);
        data_field(p,x86?12:16,x86?16:24,s.data);return p.bytes();
    }
    case dplay::sys::set_name:{
        Packer p(base,unit,x86?28:40);p.u32(0,s.type);p.u32(4,s.player_type);p.u32(8,s.id);put_name(p,x86?12:16,s.name,wide);return p.bytes();
    }
    case dplay::sys::set_session_desc:{
        Packer p(base,unit,x86?84:96);p.u32(0,s.type);put_session(p,x86?4:8,s.desc,wide);return p.bytes();
    }
    case dplay::sys::chat:{
        Packer p(base,unit,x86?24:32);p.u32(0,s.type);p.u32(4,s.chat_flags);p.u32(8,s.player);p.u32(12,s.id);p.u32(16,s.to_group);
        const auto chat=p.reserve(chat_size(unit));p.u32(chat,chat_size(unit));p.u32(chat+4,0);
        p.ptr(chat+8,p.text(s.text,wide));p.ptr(x86?20:24,p.address(chat));
        return p.bytes();
    }
    case dplay::sys::send_complete:{
        Packer p(base,unit,x86?40:48);p.u32(0,s.type);p.u32(4,s.player);p.u32(8,s.id);p.u32(12,s.send_flags);p.u32(16,s.priority);
        p.u32(20,s.timeout);p.ptr(24,s.context);p.u32(24+unit,s.msg_id);p.u32(28+unit,s.result);p.u32(32+unit,s.send_time);
        return p.bytes();
    }
    default:{Packer p(base,unit,4);p.u32(0,s.type);return p.bytes();} // DPSYS_HOST、DPSYS_SESSIONLOST
    }
}
// IDirectPlay（DirectX 3）的系統訊息：新增玩家（名稱為固定長度 ANSI）、刪除玩家／群組、群組成員與工作階段中斷；其餘沒有對應格式
std::optional<Bytes> system_message1(const dplay::SystemMessage& s){
    switch(s.type){
    case dplay::sys::create:{
        Bytes b(88,0);le32(b,0,3);le32(b,4,s.player_type);le32(b,8,s.id);
        put_fixed_ansi(b,12,52,s.name.long_name);put_fixed_ansi(b,64,20,s.name.short_name);le32(b,84,s.current_players);
        return b;
    }
    case dplay::sys::destroy:{Bytes b(8,0);le32(b,0,s.player_type?5U:0x20U);le32(b,4,s.id);return b;}
    case dplay::sys::add_player_to_group:
    case dplay::sys::delete_player_from_group:{Bytes b(12,0);le32(b,0,s.type);le32(b,4,s.group);le32(b,8,s.player);return b;}
    case dplay::sys::session_lost:{Bytes b(4,0);le32(b,0,s.type);return b;}
    default:return std::nullopt;
    }
}

// ── 大廳：連線設定與跨程序紀錄 ──
struct LobbyConnection {std::uint32_t flags{};SessionDesc session;std::optional<Name> player;Guid sp{};Bytes address;};
struct LobbyMessage {std::uint32_t flags{};Bytes data;};
struct LobbyRecord {
    std::uint32_t state{};             // lobby_settings_read 等
    ProcessIdentity lobby,app;          // 啟動的大廳程式、被啟動的程式（第一次開啟大廳物件時寫入）
    Guid application{};                 // 等待連線設定時的應用程式 GUID（WaitForConnectionSettings）
    std::optional<LobbyConnection> connection;
    std::deque<LobbyMessage> to_app,to_lobby;
    std::uint64_t sent_to_app{},sent_to_lobby{}; // 累計送出數（輪詢以此判斷有無新訊息）
};
constexpr std::uint32_t lobby_settings_read=1,lobby_waiting=2;
constexpr std::size_t lobby_queue_limit=1024,lobby_record_limit=std::size_t{16}<<20;
constexpr std::array<std::uint8_t,8> lobby_magic{'X','6','4','D','P','L','B','1'};

class Writer {
public:
    void u32(std::uint32_t v){for(int i=0;i<4;++i)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
    void u64(std::uint64_t v){for(int i=0;i<8;++i)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
    void guid(const Guid& g){b.insert(b.end(),g.begin(),g.end());}
    void bytes(std::span<const std::uint8_t> d){u32(static_cast<std::uint32_t>(d.size()));b.insert(b.end(),d.begin(),d.end());}
    void text(const std::optional<std::u16string>& s){
        if(!s){u32(0);return;}
        u32(static_cast<std::uint32_t>(s->size()+1));for(const auto c:*s){b.push_back(static_cast<std::uint8_t>(c));b.push_back(static_cast<std::uint8_t>(c>>8));}
    }
    Bytes b;
};
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> d):d_(d){}
    std::uint32_t u32(){need(4);const auto v=le32(d_,at_);at_+=4;return v;}
    std::uint64_t u64(){const std::uint64_t lo=u32();return lo|static_cast<std::uint64_t>(u32())<<32;}
    Guid guid(){need(16);Guid g{};std::copy_n(d_.begin()+static_cast<std::ptrdiff_t>(at_),16,g.begin());at_+=16;return g;}
    Bytes bytes(){const auto n=u32();need(n);Bytes out(d_.begin()+static_cast<std::ptrdiff_t>(at_),d_.begin()+static_cast<std::ptrdiff_t>(at_+n));at_+=n;return out;}
    std::optional<std::u16string> text(){
        const auto n=u32();if(!n)return std::nullopt;
        need(std::size_t{n-1}*2);std::u16string s;s.reserve(n-1);
        for(std::uint32_t i=0;i+1<n;++i){s.push_back(static_cast<char16_t>(d_[at_]|(d_[at_+1]<<8)));at_+=2;}
        return s;
    }
private:
    void need(std::size_t n) const {if(n>d_.size()-at_)throw std::length_error("dplobby");}
    std::span<const std::uint8_t> d_;std::size_t at_{};
};
void put_session_record(Writer& w,const SessionDesc& d){
    w.u32(d.flags);w.guid(d.instance);w.guid(d.application);w.u32(d.max_players);w.u32(d.current_players);w.u32(d.reserved1);w.u32(d.reserved2);
    for(const auto v:d.user)w.u32(v);
    w.text(d.name);w.text(d.password);
}
SessionDesc get_session_record(Reader& r){
    SessionDesc d;d.flags=r.u32();d.instance=r.guid();d.application=r.guid();d.max_players=r.u32();d.current_players=r.u32();
    d.reserved1=r.u32();d.reserved2=r.u32();for(auto& v:d.user)v=r.u32();
    d.name=r.text();d.password=r.text();return d;
}
Bytes encode_record(const LobbyRecord& rec){
    Writer w;w.b.insert(w.b.end(),lobby_magic.begin(),lobby_magic.end());
    w.u32(rec.state);w.u32(rec.lobby.pid);w.u64(rec.lobby.birth);w.u32(rec.app.pid);w.u64(rec.app.birth);w.guid(rec.application);
    w.u64(rec.sent_to_app);w.u64(rec.sent_to_lobby);
    w.u32(rec.connection?1U:0U);
    if(rec.connection){
        const auto& c=*rec.connection;w.u32(c.flags);put_session_record(w,c.session);
        w.u32(c.player?1U:0U);if(c.player){w.text(c.player->short_name);w.text(c.player->long_name);}
        w.guid(c.sp);w.bytes(c.address);
    }
    for(const auto* q:{&rec.to_app,&rec.to_lobby}){w.u32(static_cast<std::uint32_t>(q->size()));for(const auto& m:*q){w.u32(m.flags);w.bytes(m.data);}}
    return std::move(w.b);
}
std::optional<LobbyRecord> decode_record(std::span<const std::uint8_t> raw){
    if(raw.size()<lobby_magic.size() || !std::equal(lobby_magic.begin(),lobby_magic.end(),raw.begin()))return std::nullopt;
    try{
        Reader r(raw.subspan(lobby_magic.size()));LobbyRecord rec;
        rec.state=r.u32();rec.lobby.pid=r.u32();rec.lobby.birth=r.u64();rec.app.pid=r.u32();rec.app.birth=r.u64();rec.application=r.guid();
        rec.sent_to_app=r.u64();rec.sent_to_lobby=r.u64();
        if(r.u32()){
            LobbyConnection c;c.flags=r.u32();c.session=get_session_record(r);
            if(r.u32()){Name n;n.short_name=r.text();n.long_name=r.text();c.player=std::move(n);}
            c.sp=r.guid();c.address=r.bytes();rec.connection=std::move(c);
        }
        for(auto* q:{&rec.to_app,&rec.to_lobby}){
            const auto n=r.u32();if(n>lobby_queue_limit)return std::nullopt;
            for(std::uint32_t i=0;i<n;++i){LobbyMessage m;m.flags=r.u32();m.data=r.bytes();q->push_back(std::move(m));}
        }
        return rec;
    }catch(const std::length_error&){return std::nullopt;}
}
// 紀錄檔：mapping_session 目錄（同一沙箱工作階段的所有程序共用、只有擁有者可存取）下的 dplobby-<被啟動程式的 PID>。
// 每次存取以 flock 互斥並整份讀出／寫回；檔案不大（上限 16 MiB，訊息佇列各 1024 則）。
class LobbyStore {
public:
    explicit LobbyStore(std::string directory):directory_(std::move(directory)){}
    std::string path(std::uint32_t pid) const {return directory_+"/dplobby-"+std::to_string(pid);}
    // change 回傳 true 時寫回；紀錄不存在且 create=false 時回傳 false（不呼叫 change）
    bool update(std::uint32_t pid,bool create,const std::function<bool(LobbyRecord&)>& change) const {
        const int fd=::open(path(pid).c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW|(create?O_CREAT:0),0600);
        if(fd<0)return false;
        struct Close {int fd;~Close(){::close(fd);}} guard{fd};
        if(::flock(fd,LOCK_EX)!=0)return false;
        struct stat info{};
        if(::fstat(fd,&info)!=0 || !S_ISREG(info.st_mode) || info.st_uid!=::geteuid() || static_cast<std::uint64_t>(info.st_size)>lobby_record_limit)return false;
        Bytes raw(static_cast<std::size_t>(info.st_size));
        if(!raw.empty() && ::pread(fd,raw.data(),raw.size(),0)!=static_cast<ssize_t>(raw.size()))return false;
        LobbyRecord rec;
        if(!raw.empty()){auto decoded=decode_record(raw);if(!decoded)return false;rec=std::move(*decoded);}
        else if(!create)return false;
        if(!change(rec))return true;
        const auto out=encode_record(rec);
        if(out.size()>lobby_record_limit)return false;
        if(::ftruncate(fd,0)!=0)return false;
        return ::pwrite(fd,out.data(),out.size(),0)==static_cast<ssize_t>(out.size());
    }
    std::optional<LobbyRecord> read(std::uint32_t pid) const {
        std::optional<LobbyRecord> out;
        (void)update(pid,false,[&](LobbyRecord& r){out=r;return false;});
        return out;
    }
    void remove(std::uint32_t pid) const {(void)::unlink(path(pid).c_str());}
    // 等待連線設定（WaitForConnectionSettings）且仍存活的程式
    std::vector<std::uint32_t> waiting() const {
        std::vector<std::uint32_t> out;
        DIR* dir=::opendir(directory_.c_str());if(!dir)return out;
        while(const auto* e=::readdir(dir)){
            const std::string_view name=e->d_name;
            if(!name.starts_with("dplobby-"))continue;
            std::uint32_t pid=0;const auto digits=name.substr(8);
            if(std::from_chars(digits.data(),digits.data()+digits.size(),pid).ec!=std::errc{} || !pid)continue;
            out.push_back(pid);
            if(out.size()>=4096)break;
        }
        ::closedir(dir);
        return out;
    }
private:
    std::string directory_;
};

// ── 已登錄的大廳應用程式（HKLM\Software\Microsoft\DirectPlay\Applications\<名稱>） ──
struct RegisteredApp {std::u16string key,name;Guid guid{};std::optional<std::u16string> file,command,path,directory;};
std::optional<std::u16string> registry_text(const RegistryValue* value){
    if(!value || (value->type!=1 && value->type!=2))return std::nullopt;
    std::u16string text;
    for(std::size_t i=0;i+1<value->bytes.size();i+=2){const auto c=static_cast<char16_t>(value->bytes[i]|(value->bytes[i+1]<<8));if(!c)break;text.push_back(c);}
    return text;
}
// canonical：已摺疊大小寫、已套用 WOW64 檢視的 Applications 機碼
std::vector<RegisteredApp> registered_apps(const RegistryState& registry,const std::u16string& canonical){
    std::vector<RegisteredApp> out;const auto prefix=canonical+u"\\";
    for(auto it=registry.keys.lower_bound(prefix);it!=registry.keys.end() && it->first.starts_with(prefix) && out.size()<4096;++it){
        if(it->first.find(u'\\',prefix.size())!=std::u16string::npos)continue;
        const auto text=[&](std::u16string_view value){return registry_text(registry_direct::find_value(registry,it->first,value));};
        const auto id=text(u"Guid");if(!id)continue;
        const auto parsed=parse_windows_guid(*id,true);if(!parsed)continue;
        RegisteredApp app;app.key=it->first;app.guid=*parsed;
        const auto display=registry.display_names.find(it->first);
        const std::u16string_view full=display!=registry.display_names.end()?std::u16string_view(display->second):std::u16string_view(it->first);
        app.name=std::u16string(full.substr(full.rfind(u'\\')+1));
        app.file=text(u"File");app.command=text(u"CommandLine");app.path=text(u"Path");app.directory=text(u"CurrentDirectory");
        out.push_back(std::move(app));
    }
    return out;
}
std::u16string applications_key(RegistryView view){
    return registry_direct::folded(registry_view_path(u"\x02\\SOFTWARE\\Microsoft\\DirectPlay\\Applications",view));
}
