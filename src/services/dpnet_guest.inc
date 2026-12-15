// windows_dpnet.cpp 的客體結構版面、宿主操作與結構讀寫（在匿名命名空間內 include，DpnetState 已定義）。
constexpr std::size_t text_limit=1U<<16;          // 名稱、密碼、程式路徑（字元）
constexpr std::uint32_t data_limit=1U<<24;        // 玩家／群組資料、保留資料、訊息（位元組）
constexpr std::uint32_t infinite=0xFFFFFFFFU;

// 結構版面：d＝DWORD、p＝指標、g＝GUID，依 x86／x64 自然對齊。
struct Layout {std::array<std::uint32_t,24> at{};std::uint32_t size{};};
constexpr Layout layout(std::string_view kinds,bool x86){
    Layout l;std::uint32_t off=0,align=4;std::size_t i=0;
    for(const char c:kinds){
        const std::uint32_t size=c=='p'?(x86?4U:8U):c=='g'?16U:4U,a=c=='p'?size:4U;
        off=(off+a-1)/a*a;l.at[i++]=off;off+=size;align=std::max(align,a);
    }
    l.size=(off+align-1)/align*align;
    return l;
}
namespace shape {
constexpr std::string_view app_desc="ddggddpppdpd",player_info="ddppdd",sp_info="dgppd",buffer="dp",caps="ddddd",caps_ex="dddddddddddd",
    sp_caps="ddddddddd",connection_info="ddddddddddddddddddddddd",
    // DPNMSG_*
    add_to_group="ddpdp",async_complete="ddpd",info="ddp",connect_complete="ddpdpdd",create_group="dddpp",destroy="ddpd",
    enum_query="dpppddpdp",enum_response="dppppdpd",indicate_connect="dpdpdpppp",connect_aborted="dp",receive="ddppddd",
    return_buffer="ddpp",send_complete="ddpdddddpd",terminate="ddpd",create_thread="dddp",destroy_thread="ddp";
}
static_assert(layout(shape::app_desc,false).size==96 && layout(shape::app_desc,true).size==72);
static_assert(layout(shape::player_info,false).size==32 && layout(shape::player_info,true).size==24);
static_assert(layout(shape::sp_info,false).size==48 && layout(shape::sp_info,true).size==32);
static_assert(layout(shape::connection_info,false).size==92 && layout(shape::caps_ex,false).size==48 && layout(shape::sp_caps,false).size==36);
static_assert(layout(shape::send_complete,false).size==56 && layout(shape::send_complete,true).size==40 && layout(shape::receive,false).size==40 && layout(shape::indicate_connect,false).size==72 && layout(shape::indicate_connect,true).size==36);

// 宿主服務提供給協程的操作（WindowsServices 的私有成員以閉包取得）。
struct Ops {
    DpnetState& st;GuestMemory& m;bool x86;bool external_io;
    std::function<std::uint64_t(std::string_view,std::string_view)> entry;   // DLL 匯出
    std::function<std::uint64_t(std::string_view,std::string_view)> method;  // 內部家族的入口
    std::function<std::uint64_t(std::uint64_t)> heap;
    std::function<void(std::uint64_t)> release_heap;
    std::function<std::uint64_t(std::string_view)> vtable;
    std::function<std::uint64_t(const std::string&)> make_address;           // URL → IDirectPlay8Address（0：失敗）
    std::function<std::optional<std::u16string>(std::uint64_t)> address_url; // 不是位址物件時為 nullopt
    std::function<void(std::uint64_t)> release_address;
    LobbyHost lobby;                                                         // 大廳的登錄與跨程序紀錄（dpnet_lobby.inc）
    unsigned u() const{return x86?4U:8U;}
    std::uint64_t mask() const{return x86?0xFFFFFFFFULL:~0ULL;}
    std::uint8_t bits() const{return static_cast<std::uint8_t>(u()*8);}
    std::uint64_t ptr(std::uint64_t a) const{return m.load(GuestAddress{a},bits());}
    std::uint32_t u32(std::uint64_t a) const{return static_cast<std::uint32_t>(m.load(GuestAddress{a},32));}
    void put(std::uint64_t a,std::uint64_t v){m.store(GuestAddress{a},bits(),v&mask());}
    void put32(std::uint64_t a,std::uint64_t v){m.store(GuestAddress{a},32,v&0xFFFFFFFFU);}
    Bytes read(std::uint64_t a,std::size_t n) const{Bytes b(n);if(n)m.read(GuestAddress{a},b);return b;}
    void write(std::uint64_t a,std::span<const std::uint8_t> b){if(!b.empty())m.write(GuestAddress{a},b);}
    Guid guid(std::uint64_t a) const{Guid g{};m.read(GuestAddress{a},g);return g;}
    void put_guid(std::uint64_t a,const Guid& g){m.write(GuestAddress{a},g);}
    // 客體字串：NULL 為 nullopt，超過上限為 DPNERR_INVALIDPARAM
    std::optional<std::u16string> text(std::uint64_t a,std::size_t limit=text_limit) const{
        if(!a)return std::nullopt;
        auto t=read_utf16_truncated(m,GuestAddress{a},limit+1);if(t.size()>limit)fail(hr::invalid_param);return t;
    }
    // 客體資料區塊：大小非零時指標不可為 NULL
    Bytes data(std::uint64_t a,std::uint32_t size) const{
        if(!size)return {};
        if(!a || size>data_limit)fail(hr::invalid_param);
        return read(a,size);
    }
    std::uint64_t method_of(std::uint64_t object,unsigned slot) const{return ptr(ptr(object)+slot*u());}
    // 呼叫端擁有的客體堆積區塊（失敗時 DPNERR_OUTOFMEMORY）
    std::uint64_t copy(std::span<const std::uint8_t> b){
        const auto a=heap(std::max<std::uint64_t>(b.size(),1));if(!a)fail(hr::out_of_memory);
        write(a,b);return a;
    }
};
struct Scratch {
    Ops& o;std::uint64_t at;
    Scratch(Ops& ops,std::uint64_t size):o(ops),at(ops.heap(std::max<std::uint64_t>(size,1))){
        if(!at)fail(hr::out_of_memory);o.write(at,Bytes(static_cast<std::size_t>(std::max<std::uint64_t>(size,1)),0));
    }
    Scratch(const Scratch&)=delete;Scratch& operator=(const Scratch&)=delete;
    ~Scratch(){o.release_heap(at);}
};
// 回呼訊息附帶的位址物件（回呼結束後釋放；程式要保留須自行 AddRef）
struct HeldAddress {
    Ops& o;std::uint64_t at{};
    HeldAddress(Ops& ops,const std::optional<dp::Addr>& a,const std::optional<Guid>& device={}):o(ops){if(a)at=o.make_address(dp::tcpip_url(*a,device));}
    HeldAddress(const HeldAddress&)=delete;HeldAddress& operator=(const HeldAddress&)=delete;
    ~HeldAddress(){if(at)o.release_address(at);}
};
Task<std::uint64_t> api(Ops& o,std::string_view dll,std::string_view symbol,std::vector<std::uint64_t> args){
    co_return (co_await service_callback::call_value(o.entry(dll,symbol),std::move(args)))&o.mask();
}
Task<std::uint32_t> current_thread(Ops& o){co_return static_cast<std::uint32_t>(co_await api(o,"kernel32.dll","GetCurrentThreadId",{}));}
Task<std::uint32_t> handler_call(Ops& o,std::uint64_t handler,std::uint64_t user,std::uint32_t type,std::uint64_t message){
    co_return co_await service_callback::call(handler,{user&o.mask(),type,message});
}

// ── 位址物件 ──
std::string ascii(std::u16string_view t){
    std::string out;out.reserve(t.size());
    for(const auto c:t){if(c>0x7F)return utf16_to_utf8_lossy(t);out.push_back(static_cast<char>(c));}
    return out;
}
// 位址物件的 TCP/IP 元件；NULL 為 nullopt，不是位址物件為 invalid，服務提供者不是 TCP/IP 為 bad_sp
std::optional<dp::UrlParts> address_parts(Ops& o,std::uint64_t address,std::uint32_t invalid,std::uint32_t bad_sp){
    if(!address)return std::nullopt;
    const auto url=o.address_url(address);if(!url)fail(invalid);
    auto parts=dp::parse_url(ascii(*url));if(!parts)fail(invalid);
    if(parts->provider && *parts->provider!=dp::sp_tcpip)fail(bad_sp);
    if(parts->bad_port)fail(invalid);
    return parts;
}

// ── DPN_APPLICATION_DESC ──
dp::AppDesc read_app_desc(Ops& o,std::uint64_t p,bool validate){
    const auto l=layout(shape::app_desc,o.x86);
    if(validate && o.u32(p)!=l.size)fail(hr::invalid_param);
    dp::AppDesc d;d.flags=o.u32(p+l.at[1]);d.instance=o.guid(p+l.at[2]);d.application=o.guid(p+l.at[3]);
    d.max_players=o.u32(p+l.at[4]);d.current_players=o.u32(p+l.at[5]);
    d.name=o.text(o.ptr(p+l.at[6]));d.password=o.text(o.ptr(p+l.at[7]));
    d.reserved=o.data(o.ptr(p+l.at[8]),o.u32(p+l.at[9]));d.app_reserved=o.data(o.ptr(p+l.at[10]),o.u32(p+l.at[11]));
    return d;
}
std::uint32_t text_size(const std::optional<std::u16string>& t){return t?static_cast<std::uint32_t>((t->size()+1)*2):0U;}
std::uint32_t app_desc_size(const dp::AppDesc& d,bool x86){
    return layout(shape::app_desc,x86).size+text_size(d.name)+text_size(d.password)+static_cast<std::uint32_t>(d.reserved.size()+d.app_reserved.size());
}
// 結構寫在 p，字串與資料從 tail 開始依序放置；回傳放置後的結尾
std::uint64_t write_app_desc(Ops& o,std::uint64_t p,const dp::AppDesc& d,std::uint64_t tail){
    const auto l=layout(shape::app_desc,o.x86);
    const auto place=[&](std::span<const std::uint8_t> b)->std::uint64_t{if(b.empty())return 0;const auto at=tail;o.write(at,b);tail+=b.size();return at;};
    o.put32(p,l.size);o.put32(p+l.at[1],d.flags);o.put_guid(p+l.at[2],d.instance);o.put_guid(p+l.at[3],d.application);
    o.put32(p+l.at[4],d.max_players);o.put32(p+l.at[5],d.current_players);
    o.put(p+l.at[6],d.name?place(utf16_bytes(*d.name)):0);o.put(p+l.at[7],d.password?place(utf16_bytes(*d.password)):0);
    o.put(p+l.at[8],place(d.reserved));o.put32(p+l.at[9],d.reserved.size());
    o.put(p+l.at[10],place(d.app_reserved));o.put32(p+l.at[11],d.app_reserved.size());
    return tail;
}

// ── DPN_PLAYER_INFO／DPN_GROUP_INFO ──
struct Info {std::uint32_t flags{};std::optional<std::u16string> name;Bytes data;std::uint32_t object_flags{};};
Info read_info(Ops& o,std::uint64_t p,bool validate){
    const auto l=layout(shape::player_info,o.x86);
    if(validate && o.u32(p)!=l.size)fail(hr::invalid_param);
    Info i;i.flags=o.u32(p+l.at[1]);
    if(i.flags&~(dp::info_name|dp::info_data))fail(hr::invalid_flags);
    if(i.flags&dp::info_name)i.name=o.text(o.ptr(p+l.at[2]));
    if(i.flags&dp::info_data)i.data=o.data(o.ptr(p+l.at[3]),o.u32(p+l.at[4]));
    i.object_flags=o.u32(p+l.at[5]);
    return i;
}
// GetPeerInfo 等：*size 不足或沒有緩衝區時填入所需大小並回 DPNERR_BUFFERTOOSMALL
std::uint32_t write_info(Ops& o,std::uint64_t p,std::uint64_t size_ptr,const dp::Player& who,std::uint32_t object_flags,bool validate){
    if(!size_ptr)return hr::invalid_pointer;
    const auto l=layout(shape::player_info,o.x86);
    const auto need_size=l.size+text_size(who.name)+static_cast<std::uint32_t>(who.data.size());
    if(!p || o.u32(size_ptr)<need_size){o.put32(size_ptr,need_size);return hr::buffer_too_small;}
    if(validate && o.u32(p)!=l.size)return hr::invalid_param;
    std::uint64_t tail=p+l.size;
    o.put32(p,l.size);o.put32(p+l.at[1],dp::info_name|dp::info_data);
    if(who.name){const auto b=utf16_bytes(*who.name);o.write(tail,b);o.put(p+l.at[2],tail);tail+=b.size();}else o.put(p+l.at[2],0);
    if(!who.data.empty()){o.write(tail,who.data);o.put(p+l.at[3],tail);}else o.put(p+l.at[3],0);
    o.put32(p+l.at[4],who.data.size());o.put32(p+l.at[5],object_flags);
    o.put32(size_ptr,need_size);
    return hr::ok;
}

// ── DPN_BUFFER_DESC 陣列 → 連續資料 ──
Bytes gather(Ops& o,std::uint64_t descs,std::uint32_t count){
    if(!descs || !count || count>256)fail(hr::invalid_param);
    const auto l=layout(shape::buffer,o.x86);
    Bytes out;
    for(std::uint32_t i=0;i<count;++i){
        const auto d=descs+static_cast<std::uint64_t>(i)*l.size;
        const auto size=o.u32(d);
        if(out.size()+size>data_limit)fail(hr::send_too_large);
        const auto part=o.data(o.ptr(d+l.at[1]),size);
        out.insert(out.end(),part.begin(),part.end());
    }
    return out;
}

// ── DPN_SERVICE_PROVIDER_INFO 陣列（EnumServiceProviders、NAT 解析器的 EnumDevices）──
struct SpEntry {Guid guid{};std::u16string name;};
std::uint32_t write_sp_list(Ops& o,const std::vector<SpEntry>& list,std::uint64_t buffer,std::uint64_t size_ptr,std::uint64_t count_ptr){
    if(!size_ptr || !count_ptr)return hr::invalid_pointer;
    const auto l=layout(shape::sp_info,o.x86);
    std::uint32_t need_size=static_cast<std::uint32_t>(list.size())*l.size;
    for(const auto& e:list)need_size+=text_size(e.name);
    if(!buffer || o.u32(size_ptr)<need_size){o.put32(size_ptr,need_size);o.put32(count_ptr,list.size());return hr::buffer_too_small;}
    std::uint64_t tail=buffer+static_cast<std::uint64_t>(list.size())*l.size;
    for(std::size_t i=0;i<list.size();++i){
        const auto p=buffer+i*l.size;
        const auto name=utf16_bytes(list[i].name);o.write(tail,name);
        o.put32(p,0);o.put_guid(p+l.at[1],list[i].guid);o.put(p+l.at[2],tail);o.put(p+l.at[3],0);o.put32(p+l.at[4],0);
        tail+=name.size();
    }
    o.put32(size_ptr,need_size);o.put32(count_ptr,list.size());
    return hr::ok;
}
std::vector<SpEntry> adapter_list(){
    std::vector<SpEntry> out;
    for(const auto& a:dp::adapters())out.push_back({a.guid,a.name});
    return out;
}
// 位址陣列輸出（GetLocalHostAddresses、NAT 解析器的 GetAddresses）
std::uint32_t write_addresses(Ops& o,const std::vector<std::string>& urls,std::uint64_t array,std::uint64_t count_ptr){
    if(!count_ptr)return hr::invalid_pointer;
    if(!array || o.u32(count_ptr)<urls.size()){o.put32(count_ptr,urls.size());return hr::buffer_too_small;}
    std::vector<std::uint64_t> made;
    for(const auto& url:urls){
        const auto a=o.make_address(url);
        if(!a){for(const auto x:made)o.release_address(x);return hr::out_of_memory;}
        made.push_back(a);
    }
    for(std::size_t i=0;i<made.size();++i)o.put(array+i*o.u(),made[i]);
    o.put32(count_ptr,made.size());
    return hr::ok;
}
