// windows_dpnet.cpp 的大廳：IDirectPlay8LobbiedApplication 與 IDirectPlay8LobbyClient（在匿名命名空間內 include）。
//
// - 跨程序紀錄：同一沙箱工作階段的共用目錄下 dp8lobby-<應用程式 PID>，每次存取以 flock 互斥並整份讀寫（上限 16 MiB）。
//   紀錄有應用程式的身分、執行檔名稱、可用狀態（SetAppAvailable）與連線表；連線以「用戶端 PID<<32｜程序內序號」為鍵，
//   各有連線設定、大廳連線資料與兩個方向的訊息佇列（各 1024 則）。一個程序只支援一個已初始化的 LobbiedApplication。
// - ConnectApplication：先找可用（SetAppAvailable）且仍存活、執行檔名稱與登錄相同的程式；沒有或指定 DPLCONNECT_LAUNCHNEW 時，
//   把連線寫進待認領紀錄 dp8lobby-p<連線鍵>，依登錄的啟動器（沒有時用執行檔）以 CreateProcessW 啟動，命令列附加
//   「DPLID=<連線鍵>」；應用程式（可以是啟動器的子程序）的 Initialize 從命令列認領連線並搬到自己的紀錄。等應用程式接受連線
//   直到 dwTimeOut（0 為 60 秒），逾時回 DPNERR_TIMEDOUT。
// - 應用程式讀到新連線時送 DPL_MSGID_CONNECT（Initialize 期間由 Initialize 自己遞送，pdpnhConnection 為第一個連線）；另一端的
//   訊息以 RECEIVE／CONNECTION_SETTINGS／SESSION_STATUS 交付；連線被釋放、應用程式關閉或另一端程序結束時，先交付已排隊的訊息
//   再送 DISCONNECT。應用程式 Close 把紀錄標成已關閉（用戶端取完訊息後移除連線，最後一個移除時刪檔）；用戶端
//   ReleaseApplication／Close 把連線標成已釋放，由應用程式取完訊息後移除。
// - 已向 DirectPlay 8 物件 RegisterLobby 的應用程式，連線完成、主機移轉、工作階段結束與關閉時自動送 SESSION_STATUS。
// - 程式登錄：HKLM\Software\Microsoft\DirectPlay8\Applications\<應用程式 GUID>（值：GUID、ApplicationName、CommandLine、
//   CurrentDirectory、Description、ExecutableFilename、ExecutablePath、LauncherFilename、LauncherPath），版面依公開結構自訂。
constexpr std::uint32_t dpl_receive=0x8001,dpl_connect=0x8002,dpl_disconnect=0x8003,dpl_status=0x8004,dpl_settings=0x8005;
constexpr std::uint32_t all_connections=0xFFFFFFFFU;
constexpr std::uint32_t available_multiple=1,launch_new=1,launch_not_found=2,settings_host=1;
constexpr std::uint32_t record_available=1,record_multiple=2,record_closed=4,record_claimed=8;
constexpr std::size_t lobby_message_limit=1U<<20,lobby_queue_limit=1024,lobby_record_limit=std::size_t{16}<<20,lobby_device_limit=64;
constexpr std::array<std::uint8_t,8> record_magic{'X','6','4','D','P','8','L','2'};
constexpr std::uint32_t default_connect_wait=60000;

struct LobbySettings {
    std::uint32_t flags{};dp::AppDesc desc;
    std::optional<std::string> host;std::vector<std::string> devices;std::optional<std::u16string> player;
};
enum : std::uint32_t {item_receive=1,item_settings=2,item_status=3};
struct LobbyItem {std::uint32_t type{},value{};Bytes data;std::optional<LobbySettings> settings;};
struct Dp8Link {
    ProcessIdentity client;
    std::optional<LobbySettings> settings;Bytes connect_data;
    std::deque<LobbyItem> to_app,to_client;
    bool accepted{},released{};
};
struct Dp8Record {
    std::uint32_t state{},owner{};        // owner：認領待認領紀錄的應用程式 PID
    ProcessIdentity app;std::u16string image;
    std::map<std::uint64_t,Dp8Link> links;
};

// ── 紀錄的序列化 ──
class RecordWriter {
public:
    void u32(std::uint32_t v){for(int i=0;i<4;++i)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
    void u64(std::uint64_t v){u32(static_cast<std::uint32_t>(v));u32(static_cast<std::uint32_t>(v>>32));}
    void guid(const Guid& g){b.insert(b.end(),g.begin(),g.end());}
    void bytes(std::span<const std::uint8_t> d){u32(static_cast<std::uint32_t>(d.size()));b.insert(b.end(),d.begin(),d.end());}
    void text(const std::optional<std::u16string>& s){
        if(!s){u32(0);return;}
        u32(static_cast<std::uint32_t>(s->size()+1));
        for(const auto c:*s){b.push_back(static_cast<std::uint8_t>(c));b.push_back(static_cast<std::uint8_t>(c>>8));}
    }
    void string(const std::optional<std::string>& s){
        if(!s){u32(0);return;}
        u32(static_cast<std::uint32_t>(s->size()+1));b.insert(b.end(),s->begin(),s->end());
    }
    Bytes b;
};
class RecordReader {
public:
    explicit RecordReader(std::span<const std::uint8_t> d):d_(d){}
    std::uint32_t u32(){need(4);std::uint32_t v=0;for(int i=3;i>=0;--i)v=v<<8|d_[at_+static_cast<std::size_t>(i)];at_+=4;return v;}
    std::uint64_t u64(){const std::uint64_t lo=u32();return lo|static_cast<std::uint64_t>(u32())<<32;}
    Guid guid(){need(16);Guid g{};std::copy_n(d_.begin()+static_cast<std::ptrdiff_t>(at_),16,g.begin());at_+=16;return g;}
    Bytes bytes(){const auto n=u32();need(n);Bytes out(d_.begin()+static_cast<std::ptrdiff_t>(at_),d_.begin()+static_cast<std::ptrdiff_t>(at_+n));at_+=n;return out;}
    std::optional<std::u16string> text(){
        const auto n=u32();if(!n)return std::nullopt;
        need(std::size_t{n-1}*2);std::u16string s;s.reserve(n-1);
        for(std::uint32_t i=0;i+1<n;++i){s.push_back(static_cast<char16_t>(d_[at_]|(d_[at_+1]<<8)));at_+=2;}
        return s;
    }
    std::optional<std::string> string(){
        const auto n=u32();if(!n)return std::nullopt;
        need(n-1);std::string s(d_.begin()+static_cast<std::ptrdiff_t>(at_),d_.begin()+static_cast<std::ptrdiff_t>(at_+n-1));at_+=n-1;
        return s;
    }
private:
    void need(std::size_t n) const {if(n>d_.size()-at_)throw std::length_error("dp8lobby");}
    std::span<const std::uint8_t> d_;std::size_t at_{};
};
void put_settings(RecordWriter& w,const std::optional<LobbySettings>& s){
    w.u32(s?1U:0U);if(!s)return;
    w.u32(s->flags);
    const auto& d=s->desc;
    w.u32(d.flags);w.guid(d.instance);w.guid(d.application);w.u32(d.max_players);w.u32(d.current_players);
    w.text(d.name);w.text(d.password);w.bytes(d.reserved);w.bytes(d.app_reserved);
    w.string(s->host);w.u32(static_cast<std::uint32_t>(s->devices.size()));for(const auto& x:s->devices)w.string(x);
    w.text(s->player);
}
std::optional<LobbySettings> get_settings(RecordReader& r){
    if(!r.u32())return std::nullopt;
    LobbySettings s;s.flags=r.u32();
    auto& d=s.desc;
    d.flags=r.u32();d.instance=r.guid();d.application=r.guid();d.max_players=r.u32();d.current_players=r.u32();
    d.name=r.text();d.password=r.text();d.reserved=r.bytes();d.app_reserved=r.bytes();
    s.host=r.string();
    const auto n=r.u32();if(n>lobby_device_limit)throw std::length_error("dp8lobby");
    for(std::uint32_t i=0;i<n;++i)s.devices.push_back(r.string().value_or(""));
    s.player=r.text();
    return s;
}
void put_identity(RecordWriter& w,const ProcessIdentity& id){w.u32(id.pid);w.u64(id.birth);}
ProcessIdentity get_identity(RecordReader& r){ProcessIdentity id;id.pid=r.u32();id.birth=r.u64();return id;}
Bytes encode(const Dp8Record& rec){
    RecordWriter w;w.b.insert(w.b.end(),record_magic.begin(),record_magic.end());
    w.u32(rec.state);w.u32(rec.owner);put_identity(w,rec.app);w.text(rec.image);
    w.u32(static_cast<std::uint32_t>(rec.links.size()));
    for(const auto& [key,l]:rec.links){
        w.u64(key);put_identity(w,l.client);put_settings(w,l.settings);w.bytes(l.connect_data);w.u32((l.accepted?1U:0U)|(l.released?2U:0U));
        for(const auto* q:{&l.to_app,&l.to_client}){
            w.u32(static_cast<std::uint32_t>(q->size()));
            for(const auto& item:*q){w.u32(item.type);w.u32(item.value);w.bytes(item.data);put_settings(w,item.settings);}
        }
    }
    return std::move(w.b);
}
std::optional<Dp8Record> decode(std::span<const std::uint8_t> raw){
    if(raw.size()<record_magic.size() || !std::equal(record_magic.begin(),record_magic.end(),raw.begin()))return std::nullopt;
    try{
        RecordReader r(raw.subspan(record_magic.size()));Dp8Record rec;
        rec.state=r.u32();rec.owner=r.u32();rec.app=get_identity(r);rec.image=r.text().value_or(u"");
        const auto links=r.u32();if(links>lobby_queue_limit)return std::nullopt;
        for(std::uint32_t i=0;i<links;++i){
            const auto key=r.u64();Dp8Link l;
            l.client=get_identity(r);l.settings=get_settings(r);l.connect_data=r.bytes();
            const auto bits=r.u32();l.accepted=(bits&1U)!=0;l.released=(bits&2U)!=0;
            for(auto* q:{&l.to_app,&l.to_client}){
                const auto n=r.u32();if(n>lobby_queue_limit)return std::nullopt;
                for(std::uint32_t j=0;j<n;++j){LobbyItem item;item.type=r.u32();item.value=r.u32();item.data=r.bytes();item.settings=get_settings(r);q->push_back(std::move(item));}
            }
            rec.links.emplace(key,std::move(l));
        }
        return rec;
    }catch(const std::length_error&){return std::nullopt;}
}
class Dp8Store {
public:
    explicit Dp8Store(std::string directory):directory_(std::move(directory)){}
    std::string path(std::uint32_t pid) const {return directory_+"/dp8lobby-"+std::to_string(pid);}
    std::string pending_path(std::uint64_t key) const {
        char text[17]{};
        for(int i=0;i<16;++i)text[i]="0123456789abcdef"[(key>>(60-4*i))&15U];
        return directory_+"/dp8lobby-p"+text;
    }
    // change 回傳 true 時寫回；回傳值為紀錄存在且（要寫回時）寫入成功；紀錄不存在且 create=false 時不呼叫 change
    bool update(std::uint32_t pid,bool create,const std::function<bool(Dp8Record&)>& change) const {return update_path(path(pid),create,change);}
    bool update_path(const std::string& file,bool create,const std::function<bool(Dp8Record&)>& change) const {
        const int fd=::open(file.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW|(create?O_CREAT:0),0600);
        if(fd<0)return false;
        struct Close {int fd;~Close(){::close(fd);}} guard{fd};
        if(::flock(fd,LOCK_EX)!=0)return false;
        struct stat info{};
        if(::fstat(fd,&info)!=0 || !S_ISREG(info.st_mode) || info.st_uid!=::geteuid() || static_cast<std::uint64_t>(info.st_size)>lobby_record_limit)return false;
        Bytes raw(static_cast<std::size_t>(info.st_size));
        if(!raw.empty() && ::pread(fd,raw.data(),raw.size(),0)!=static_cast<ssize_t>(raw.size()))return false;
        Dp8Record rec;
        if(!raw.empty()){auto decoded=decode(raw);if(!decoded)return false;rec=std::move(*decoded);}
        else if(!create)return false;
        if(!change(rec))return true;
        const auto out=encode(rec);
        if(out.size()>lobby_record_limit)return false;
        if(::ftruncate(fd,0)!=0)return false;
        return ::pwrite(fd,out.data(),out.size(),0)==static_cast<ssize_t>(out.size());
    }
    std::optional<Dp8Record> read(std::uint32_t pid) const {return read_path(path(pid));}
    std::optional<Dp8Record> read_path(const std::string& file) const {
        std::optional<Dp8Record> out;
        (void)update_path(file,false,[&](Dp8Record& r){out=r;return false;});
        return out;
    }
    bool exists(std::uint32_t pid) const {struct stat info{};return ::lstat(path(pid).c_str(),&info)==0;}
    void remove(std::uint32_t pid) const {(void)::unlink(path(pid).c_str());}
    void remove_path(const std::string& file) const {(void)::unlink(file.c_str());}
    std::vector<std::uint32_t> list() const {
        std::vector<std::uint32_t> out;
        DIR* dir=::opendir(directory_.c_str());if(!dir)return out;
        while(const auto* e=::readdir(dir)){
            const std::string_view name=e->d_name;
            if(!name.starts_with("dp8lobby-"))continue;
            std::uint32_t pid=0;const auto digits=name.substr(9);
            const auto parsed=std::from_chars(digits.data(),digits.data()+digits.size(),pid);
            if(parsed.ec!=std::errc{} || parsed.ptr!=digits.data()+digits.size() || !pid)continue;
            out.push_back(pid);
            if(out.size()>=4096)break;
        }
        ::closedir(dir);
        return out;
    }
private:
    std::string directory_;
};
ProcessIdentity self_identity(){
    const auto status=process_identity::query(static_cast<std::uint32_t>(::getpid()));
    return status.error?ProcessIdentity{}:status.identity;
}
bool gone(const ProcessIdentity& id){return id && process_identity::query(id.pid).gone(id);}
std::u16string lower(std::u16string_view s){std::u16string out(s);for(auto& c:out)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return out;}

// ── 本程序的狀態 ──
struct LocalLink {
    std::uint32_t app_pid{};std::uint64_t key{};
    std::uint64_t context{};
    std::optional<LobbySettings> settings;
    bool closed{};
};
struct LobbyEvent {std::uint32_t type{},handle{},value{};Bytes data;std::optional<LobbySettings> settings;};
struct LobbyPart {
    bool app{},initializing{};
    std::uint64_t generation{};          // 每次 Close 遞增（進行中的 ConnectApplication 據此得知物件已關閉）
    std::map<std::uint32_t,LocalLink> links;std::uint32_t next_handle{1};
    std::deque<LobbyEvent> inbox;
    std::chrono::steady_clock::time_point last_fetch{};
    std::u16string image;
};
std::uint32_t new_link_handle(LobbyPart& part){
    for(;;){
        const auto h=part.next_handle++;
        if(!part.next_handle || part.next_handle==all_connections)part.next_handle=1;
        if(h && h!=all_connections && !part.links.contains(h))return h;
    }
}
std::optional<std::uint32_t> handle_of(const LobbyPart& part,std::uint32_t app_pid,std::uint64_t key){
    for(const auto& [h,l]:part.links)if(l.app_pid==app_pid && l.key==key)return h;
    return std::nullopt;
}
void queue_disconnect(LobbyPart& part,std::uint32_t handle,std::uint32_t reason){
    auto& l=part.links[handle];if(l.closed)return;
    l.closed=true;
    LobbyEvent e;e.type=dpl_disconnect;e.handle=handle;e.value=reason;part.inbox.push_back(std::move(e));
}
// 讀取紀錄中給本物件的新連線與訊息（宿主端；最多每 50 毫秒一次）
LobbyEvent event_of(LobbyItem&& item,std::uint32_t handle){
    LobbyEvent e;e.type=item.type==item_receive?dpl_receive:item.type==item_settings?dpl_settings:dpl_status;
    e.handle=handle;e.value=item.value;e.data=std::move(item.data);e.settings=std::move(item.settings);
    return e;
}
void fetch(NetObject& n,const std::string& directory,std::uint32_t pid,bool force){
    if(!n.lobby || !n.initialized || directory.empty())return;
    auto& part=*n.lobby;
    const auto now=std::chrono::steady_clock::now();
    if(!force && now-part.last_fetch<std::chrono::milliseconds(50))return;
    part.last_fetch=now;
    const Dp8Store store(directory);
    if(part.app){
        std::set<std::uint64_t> present;
        const bool found=store.update(pid,false,[&](Dp8Record& rec){
            if(rec.state&record_closed)return false;
            bool changed=false;
            for(auto it=rec.links.begin();it!=rec.links.end();){
                auto& [key,l]=*it;
                // 用戶端已釋放或已結束：先交付排隊的訊息再送 DISCONNECT
                const bool ending=l.released || gone(l.client);
                auto handle=handle_of(part,pid,key);
                if(!handle){
                    if(ending){it=rec.links.erase(it);changed=true;continue;}
                    const auto h=new_link_handle(part);handle=h;
                    LocalLink local;local.app_pid=pid;local.key=key;local.settings=l.settings;part.links.emplace(h,std::move(local));
                    LobbyEvent e;e.type=dpl_connect;e.handle=h;e.data=l.connect_data;e.settings=l.settings;part.inbox.push_back(std::move(e));
                    l.accepted=true;changed=true;
                }
                present.insert(key);
                while(!l.to_app.empty()){part.inbox.push_back(event_of(std::move(l.to_app.front()),*handle));l.to_app.pop_front();changed=true;}
                if(ending){queue_disconnect(part,*handle,hr::ok);it=rec.links.erase(it);changed=true;continue;}
                ++it;
            }
            return changed;
        });
        for(const auto& [h,l]:part.links)if(!l.closed && (!found || !present.contains(l.key)))queue_disconnect(part,h,hr::ok);
        return;
    }
    for(auto& [h,local]:part.links){
        if(local.closed)continue;
        bool ended=false,drop_file=false;
        const bool found=store.update(local.app_pid,false,[&](Dp8Record& rec){
            const auto it=rec.links.find(local.key);
            if(it==rec.links.end()){ended=true;return false;}
            auto& l=it->second;bool changed=false;
            while(!l.to_client.empty()){part.inbox.push_back(event_of(std::move(l.to_client.front()),h));l.to_client.pop_front();changed=true;}
            // 應用程式已關閉或已結束：交付完排隊的訊息後移除連線，最後一個連線移除時刪除紀錄
            if((rec.state&record_closed) || gone(rec.app)){
                rec.links.erase(it);changed=true;ended=true;
                drop_file=rec.links.empty();
            }
            return changed;
        });
        if(drop_file)store.remove(local.app_pid);
        if(!found || ended){
            local.closed=true;
            LobbyEvent e;e.type=dpl_disconnect;e.handle=h;e.value=hr::ok;part.inbox.push_back(std::move(e));
        }
    }
}
bool lobby_pending(const NetObject& obj){return obj.lobby && !obj.lobby->initializing && !obj.lobby->inbox.empty();}
bool lobby_poll(DpnetState& st,const std::string& directory,std::uint32_t pid){
    bool pending=false;
    for(const auto& [block,obj]:st.objects){
        if(!obj->lobby || !obj->initialized || !obj->handler || obj->lobby->initializing)continue;
        fetch(*obj,directory,pid,false);
        if(!obj->lobby->inbox.empty())pending=true;
    }
    return pending;
}
// 訊息佇列加入一則；handle 為 DPLHANDLE_ALLCONNECTIONS 時加入本物件的所有連線
std::uint32_t post_item(Ops& o,LobbyPart& part,std::uint32_t handle,const LobbyItem& item){
    const auto directory=o.lobby.directory();if(directory.empty())return hr::generic;
    const Dp8Store store(directory);
    std::vector<std::uint32_t> targets;
    if(handle==all_connections){for(const auto& [h,l]:part.links)if(!l.closed)targets.push_back(h);}
    else{
        const auto it=part.links.find(handle);
        if(it==part.links.end() || it->second.closed)return hr::invalid_handle;
        targets.push_back(handle);
    }
    std::uint32_t result=hr::ok;
    for(const auto h:targets){
        const auto& local=part.links[h];
        bool queued=false,full=false;
        (void)store.update(local.app_pid,false,[&](Dp8Record& rec){
            const auto it=rec.links.find(local.key);if(it==rec.links.end())return false;
            auto& q=part.app?it->second.to_client:it->second.to_app;
            if(q.size()>=lobby_queue_limit){full=true;return false;}
            q.push_back(item);queued=true;return true;
        });
        if(full)result=hr::out_of_memory;
        else if(!queued && handle!=all_connections)result=hr::invalid_handle;
    }
    return result;
}
void lobby_status(Ops& o,const NetObject& net,std::uint32_t status){
    if(!net.lobby_app)return;
    const auto it=o.st.objects.find(net.lobby_app);
    if(it==o.st.objects.end() || !it->second->lobby || !it->second->initialized)return;
    LobbyItem item;item.type=item_status;item.value=status;
    (void)post_item(o,*it->second->lobby,net.lobby_handle,item);
}

// ── DPL_CONNECTION_SETTINGS ──
struct SettingsLayout {std::uint32_t host{},devices{},count{},name{},size{};};
constexpr SettingsLayout settings_layout(bool x86){
    const std::uint32_t u=x86?4U:8U;SettingsLayout l;
    l.host=8+layout(shape::app_desc,x86).size;l.devices=l.host+u;l.count=l.devices+u;l.name=(l.count+4+u-1)/u*u;l.size=l.name+u;
    return l;
}
static_assert(settings_layout(false).size==136 && settings_layout(true).size==96);
std::uint32_t settings_size(const LobbySettings& s,bool x86){
    const auto l=settings_layout(x86);
    return l.size+app_desc_size(s.desc,x86)-layout(shape::app_desc,x86).size+static_cast<std::uint32_t>(s.devices.size())*(x86?4U:8U)+text_size(s.player);
}
// 結構寫在 p、其餘接在後面；建立的位址物件加入 made（呼叫端決定交給程式或釋放）
void write_settings(Ops& o,std::uint64_t p,const LobbySettings& s,std::vector<std::uint64_t>& made){
    const auto l=settings_layout(o.x86);
    o.put32(p,l.size);o.put32(p+4,s.flags);
    auto tail=write_app_desc(o,p+8,s.desc,p+l.size);
    std::uint64_t host=0;
    if(s.host)if((host=o.make_address(*s.host)))made.push_back(host);
    o.put(p+l.host,host);
    if(!s.devices.empty()){
        const auto array=tail;tail+=s.devices.size()*o.u();
        for(std::size_t i=0;i<s.devices.size();++i){
            const auto a=o.make_address(s.devices[i]);if(a)made.push_back(a);
            o.put(array+i*o.u(),a);
        }
        o.put(p+l.devices,array);
    }else o.put(p+l.devices,0);
    o.put32(p+l.count,s.devices.size());
    if(s.player){const auto b=utf16_bytes(*s.player);o.write(tail,b);o.put(p+l.name,tail);}else o.put(p+l.name,0);
}
LobbySettings read_settings(Ops& o,std::uint64_t p,bool validate){
    const auto l=settings_layout(o.x86);
    if(validate && o.u32(p)!=l.size)fail(hr::invalid_param);
    LobbySettings s;s.flags=o.u32(p+4);
    if(s.flags&~settings_host)fail(hr::invalid_flags);
    s.desc=read_app_desc(o,p+8,validate);
    if(const auto host=o.ptr(p+l.host)){const auto url=o.address_url(host);if(!url)fail(hr::invalid_param);s.host=ascii(*url);}
    const auto devices=o.ptr(p+l.devices);const auto count=o.u32(p+l.count);
    if(count>lobby_device_limit || (count && !devices))fail(hr::invalid_param);
    for(std::uint32_t i=0;i<count;++i){
        const auto device=o.ptr(devices+std::uint64_t{i}*o.u());
        const auto url=device?o.address_url(device):std::nullopt;if(!url)fail(hr::invalid_param);
        s.devices.push_back(ascii(*url));
    }
    s.player=o.text(o.ptr(p+l.name));
    return s;
}

// ── 遞送 ──
Task<bool> lobby_deliver_one(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t self,bool from_initialize){
    if(!obj->lobby || !obj->initialized || !obj->handler)co_return false;
    if(obj->lobby->initializing && !from_initialize)co_return false;
    auto part=obj->lobby;
    if(part->inbox.empty())fetch(*obj,o.lobby.directory(),o.lobby.pid,false);
    if(part->inbox.empty())co_return false;
    auto e=std::move(part->inbox.front());part->inbox.pop_front();
    Busy busy(*obj,self);
    const auto handler=obj->handler,user=obj->user;
    const auto context=[&]{const auto it=part->links.find(e.handle);return it==part->links.end()?std::uint64_t{0}:it->second.context;};
    switch(e.type){
    case dpl_connect:case dpl_settings:{
        const auto settings_bytes=e.settings?settings_size(*e.settings,o.x86):0U;
        const auto l=layout(e.type==dpl_connect?std::string_view{"ddppdp"}:std::string_view{"ddpp"},o.x86);
        Scratch s(o,l.size+settings_bytes+e.data.size());
        std::vector<std::uint64_t> made;
        const auto settings=e.settings?s.at+l.size:0;
        if(e.settings)write_settings(o,settings,*e.settings,made);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.handle);o.put(s.at+l.at[2],settings);
        if(e.type==dpl_connect){
            if(!e.data.empty()){const auto data=s.at+l.size+settings_bytes;o.write(data,e.data);o.put(s.at+l.at[3],data);}
            o.put32(s.at+l.at[4],e.data.size());
        }else{
            o.put(s.at+l.at[3],context());
            if(const auto it=part->links.find(e.handle);it!=part->links.end())it->second.settings=e.settings;
        }
        (void)co_await handler_call(o,handler,user,e.type,s.at);
        for(const auto a:made)o.release_address(a);
        if(e.type==dpl_connect)if(const auto it=part->links.find(e.handle);it!=part->links.end())it->second.context=o.ptr(s.at+l.at[5]);
        break;
    }
    case dpl_receive:{
        const auto l=layout("ddpdp",o.x86);Scratch s(o,l.size+e.data.size());
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.handle);
        if(!e.data.empty()){o.write(s.at+l.size,e.data);o.put(s.at+l.at[2],s.at+l.size);}
        o.put32(s.at+l.at[3],e.data.size());o.put(s.at+l.at[4],context());
        (void)co_await handler_call(o,handler,user,e.type,s.at);
        break;
    }
    case dpl_status:case dpl_disconnect:{
        const auto l=layout("dddp",o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.handle);o.put32(s.at+l.at[2],e.value);o.put(s.at+l.at[3],context());
        (void)co_await handler_call(o,handler,user,e.type,s.at);
        if(e.type==dpl_disconnect)part->links.erase(e.handle);
        break;
    }
    default:break;
    }
    co_return true;
}
Task<bool> lobby_deliver(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t self){co_return co_await lobby_deliver_one(o,obj,self,false);}

// ── 方法 ──
std::optional<Dp8App> registered(Ops& o,const Guid& application){
    for(auto& app:o.lobby.apps())if(app.guid==application)return std::move(app);
    return std::nullopt;
}
std::u16string file_part(std::u16string_view path){
    const auto at=path.find_last_of(u"\\/");
    return std::u16string(at==std::u16string_view::npos?path:path.substr(at+1));
}
Task<std::u16string> own_image(Ops& o){
    Scratch s(o,1040);
    const auto n=static_cast<std::uint32_t>(co_await api(o,"kernel32.dll","GetModuleFileNameW",{0,s.at,520}));
    if(!n || n>=520)co_return std::u16string{};
    const auto path=read_utf16_truncated(o.m,GuestAddress{s.at},520);
    co_return lower(file_part(path));
}
std::uint32_t write_settings_out(Ops& o,const std::optional<LobbySettings>& settings,std::uint64_t buffer,std::uint64_t size_ptr){
    if(!size_ptr)return hr::invalid_pointer;
    if(!settings)return hr::does_not_exist;
    const auto need_size=settings_size(*settings,o.x86);
    if(!buffer || o.u32(size_ptr)<need_size){o.put32(size_ptr,need_size);return hr::buffer_too_small;}
    std::vector<std::uint64_t> made;
    write_settings(o,buffer,*settings,made);   // 位址物件交給呼叫端釋放
    o.put32(size_ptr,need_size);
    return hr::ok;
}
// 啟動程式：連線先寫進待認領紀錄，命令列附加 DPLID=<連線鍵>；應用程式（可以是啟動器啟動的子程序）在 Initialize 認領。
// 回傳是否已啟動（失敗時刪除待認領紀錄）
std::u16string key_text(std::uint64_t key){
    std::u16string text(16,u'0');
    for(int i=0;i<16;++i)text[static_cast<std::size_t>(i)]=static_cast<char16_t>(u"0123456789abcdef"[(key>>(60-4*i))&15U]);
    return text;
}
Task<bool> launch(Ops& o,const Dp8App& app,std::uint64_t key,const Dp8Link& link){
    const bool use_launcher=app.launcher_file && !app.launcher_file->empty() && app.launcher_path && !app.launcher_path->empty();
    auto directory=use_launcher?*app.launcher_path:app.path.value_or(u"");
    while(!directory.empty() && (directory.back()==u'\\' || directory.back()==u'/'))directory.pop_back();
    const auto image=directory+u"\\"+(use_launcher?*app.launcher_file:app.file.value_or(u""));
    auto command=u"\""+image+u"\"";
    if(app.command && !app.command->empty())command+=u" "+*app.command;
    command+=u" DPLID="+key_text(key);
    const auto current=app.directory && !app.directory->empty()?*app.directory:directory;
    const auto image_bytes=utf16_bytes(image),command_bytes=utf16_bytes(command),current_bytes=utf16_bytes(current);
    const std::uint32_t startup_size=o.x86?68U:104U,info_size=o.x86?16U:24U;
    Scratch s(o,image_bytes.size()+command_bytes.size()+current_bytes.size()+startup_size+info_size+32);
    const auto image_ptr=s.at,command_ptr=image_ptr+image_bytes.size(),current_ptr=command_ptr+command_bytes.size();
    const auto startup=(current_ptr+current_bytes.size()+15)/16*16,info=startup+startup_size;
    o.write(image_ptr,image_bytes);o.write(command_ptr,command_bytes);o.write(current_ptr,current_bytes);
    o.put32(startup,startup_size);
    const auto directory_path=o.lobby.directory();
    if(directory_path.empty())co_return false;
    const Dp8Store store(directory_path);
    const auto pending=store.pending_path(key);
    if(!store.update_path(pending,true,[&](Dp8Record& rec){rec=Dp8Record{};rec.links.emplace(key,link);return true;}))co_return false;
    if(!co_await api(o,"kernel32.dll","CreateProcessW",{image_ptr,command_ptr,0,0,0,0,0,current_ptr,startup,info})){
        store.remove_path(pending);
        co_return false;
    }
    (void)co_await api(o,"kernel32.dll","CloseHandle",{o.ptr(info+o.u())});
    (void)co_await api(o,"kernel32.dll","CloseHandle",{o.ptr(info)});
    co_return true;
}
// 用戶端放開一條連線：應用程式仍在時標成已釋放（應用程式取完訊息後移除），已關閉或已結束時直接移除
void release_link(const Dp8Store& store,std::uint32_t app_pid,std::uint64_t key){
    bool drop_file=false;
    (void)store.update(app_pid,false,[&](Dp8Record& rec){
        const auto it=rec.links.find(key);if(it==rec.links.end())return false;
        if((rec.state&record_closed) || gone(rec.app)){rec.links.erase(it);drop_file=(rec.state&record_closed) && rec.links.empty();}
        else{it->second.released=true;it->second.to_client.clear();}
        return true;
    });
    if(drop_file)store.remove(app_pid);
}
// 命令列的 DPLID=<16 位十六進位>
Task<std::optional<std::uint64_t>> command_line_key(Ops& o){
    const auto line=co_await api(o,"kernel32.dll","GetCommandLineW",{});
    const auto text=line?o.text(line&o.mask()):std::nullopt;
    if(!text)co_return std::nullopt;
    const std::u16string_view view=*text;
    for(std::size_t at=view.find(u"DPLID=");at!=std::u16string_view::npos;at=view.find(u"DPLID=",at+1)){
        if(at && view[at-1]!=u' ' && view[at-1]!=u'\t' && view[at-1]!=u'"')continue;
        std::uint64_t key=0;std::size_t n=0;
        for(auto i=at+6;i<view.size() && n<16;++i,++n){
            const auto c=view[i];unsigned v=0;
            if(c>=u'0' && c<=u'9')v=static_cast<unsigned>(c-u'0');
            else if(c>=u'a' && c<=u'f')v=static_cast<unsigned>(c-u'a'+10);
            else if(c>=u'A' && c<=u'F')v=static_cast<unsigned>(c-u'A'+10);
            else break;
            key=key<<4|v;
        }
        if(n==16)co_return key;
    }
    co_return std::nullopt;
}
Task<std::uint32_t> lobby_shutdown(Ops& o,std::shared_ptr<NetObject> obj){
    auto part=obj->lobby;
    const auto directory=o.lobby.directory();
    if(!directory.empty()){
        const Dp8Store store(directory);
        if(part->app){
            // 紀錄標成已關閉：用戶端取完排隊的訊息後移除連線；沒有連線時直接刪除
            bool drop_file=false;
            (void)store.update(o.lobby.pid,false,[&](Dp8Record& rec){
                rec.state=record_closed;
                std::erase_if(rec.links,[](const auto& e){return e.second.released || gone(e.second.client) || !e.second.accepted;});
                drop_file=rec.links.empty();
                return true;
            });
            if(drop_file)store.remove(o.lobby.pid);
        }else for(const auto& entry:part->links)release_link(store,entry.second.app_pid,entry.second.key);
    }
    part->links.clear();part->inbox.clear();++part->generation;
    obj->initialized=false;obj->handler=obj->user=0;obj->init_flags=0;
    co_return hr::ok;
}
Task<int> lobby_close(Ops& o,std::shared_ptr<NetObject> obj){
    if(obj->lobby && obj->initialized)(void)co_await lobby_shutdown(o,obj);
    co_return 0;
}
Task<std::uint32_t> lobby_call(Ops& o,std::shared_ptr<NetObject> obj,std::string_view name,std::vector<std::uint64_t> a){
    const auto p=[&](std::size_t i)->std::uint64_t{return i<a.size()?a[i]&o.mask():0;};
    const auto d=[&](std::size_t i)->std::uint32_t{return i<a.size()?static_cast<std::uint32_t>(a[i]):0U;};
    const bool app=obj->kind==Kind::lobbied;
    if(!obj->lobby){obj->lobby=std::make_shared<LobbyPart>();obj->lobby->app=app;}
    auto part=obj->lobby;
    if(name=="Initialize"){
        const auto flags=d(app?4:3);
        if(obj->initialized)co_return hr::already_initialized;
        if(!p(2))co_return hr::invalid_param;
        if(flags&~init_disable_param)co_return hr::invalid_flags;
        if(app && p(3))o.put32(p(3),0);
        if(app){
            // 跨程序紀錄以 PID 為鍵：一個程序同時只能有一個已初始化的 LobbiedApplication
            for(const auto& [block,other]:o.st.objects)
                if(other!=obj && other->kind==Kind::lobbied && other->initialized)co_return hr::not_allowed;
            // 可能擲出例外的準備工作在標成已初始化之前完成
            part->image=co_await own_image(o);
            const auto claim=co_await command_line_key(o);
            const auto directory=o.lobby.directory();
            part->initializing=true;
            obj->handler=p(2);obj->user=p(1);obj->init_flags=flags;obj->initialized=true;
            if(!directory.empty()){
                const Dp8Store store(directory);
                const auto me=self_identity();const auto image=part->image;const auto pid=o.lobby.pid;
                if(store.exists(pid)){
                    (void)store.update(pid,false,[&](Dp8Record& rec){
                        rec.app=me;rec.image=image;
                        // 同一程序先前的 LobbiedApplication 已關閉：它接受過的連線不屬於新物件
                        if(rec.state&record_closed){std::erase_if(rec.links,[](const auto& e){return e.second.accepted;});rec.state=0;}
                        return true;
                    });
                }
                // 被大廳啟動：認領命令列 DPLID 指定的待認領連線（先寫進自己的紀錄，再標成已認領）
                if(claim){
                    const auto pending=store.pending_path(*claim);
                    std::optional<Dp8Link> link;
                    if(const auto rec=store.read_path(pending);rec && !(rec->state&record_claimed))
                        if(const auto it=rec->links.find(*claim);it!=rec->links.end())link=it->second;
                    if(link){
                        // update／update_path 在 change 回傳 false 時也回傳 true：以旗標記錄是否真的寫入／標記
                        bool inserted=false;
                        const bool wrote=store.update(pid,true,[&](Dp8Record& rec){
                            rec.app=me;rec.image=image;rec.state&=~record_closed;
                            inserted=rec.links.emplace(*claim,*link).second;return inserted;
                        });
                        const bool added=wrote && inserted;
                        bool marked=false;
                        const bool marked_ok=added && store.update_path(pending,false,[&](Dp8Record& rec){
                            if(rec.state&record_claimed)return false;   // 已被別人認領或用戶端已放棄
                            rec.state|=record_claimed;rec.owner=pid;rec.links.clear();marked=true;return true;
                        });
                        if(added && !(marked_ok && marked))(void)store.update(pid,false,[&](Dp8Record& rec){return rec.links.erase(*claim)!=0;});
                    }
                }
                fetch(*obj,directory,pid,true);
                if(p(3) && !part->links.empty())o.put32(p(3),part->links.begin()->first);
                // 被大廳啟動時在 Initialize 返回前遞送 CONNECT（遞送失敗只放棄該則通知）
                const auto self=co_await current_thread(o);
                while(!part->inbox.empty() && part->inbox.front().type==dpl_connect){
                    bool did=false;
                    try{did=co_await lobby_deliver_one(o,obj,self,true);}
                    catch(const Failure&){did=true;}
                    catch(const MemoryFault&){did=true;}
                    catch(const std::bad_alloc&){did=true;}
                    catch(const std::length_error&){did=true;}
                    if(!did)break;
                }
            }
            part->initializing=false;
        }else{
            obj->handler=p(2);obj->user=p(1);obj->init_flags=flags;obj->initialized=true;
        }
        (void)co_await ensure_threads(o);
        co_return hr::ok;
    }
    if(!obj->initialized)co_return hr::uninitialized;
    const bool check=obj->validate();
    if(name=="Close"){
        if(d(1))co_return hr::invalid_flags;
        const auto self=co_await current_thread(o);
        if(obj->depth && obj->busy_thread==self)co_return hr::not_allowed;
        while(busy_elsewhere(*obj,self))(void)co_await api(o,"kernel32.dll","Sleep",{1});
        co_return co_await lobby_shutdown(o,obj);
    }
    if(name=="Send"){
        if(d(4))co_return hr::invalid_flags;
        if(!p(2) || !d(3))co_return hr::invalid_param;
        if(d(3)>lobby_message_limit)co_return hr::send_too_large;
        LobbyItem item;item.type=item_receive;item.data=o.read(p(2),d(3));
        co_return post_item(o,*part,d(1),item);
    }
    if(name=="GetConnectionSettings"){
        if(d(4))co_return hr::invalid_flags;
        const auto it=part->links.find(d(1));
        if(it==part->links.end() || it->second.closed)co_return hr::invalid_handle;
        if(!p(3))co_return hr::invalid_pointer;
        const auto& settings=it->second.settings;
        if(!settings)co_return hr::does_not_exist;
        co_return write_settings_out(o,settings,p(2),p(3));
    }
    if(name=="SetConnectionSettings"){
        if(d(3))co_return hr::invalid_flags;
        if(!p(2))co_return hr::invalid_pointer;
        LobbyItem item;item.type=item_settings;item.settings=read_settings(o,p(2),check);
        const auto rc=post_item(o,*part,d(1),item);
        if(!rc){
            if(d(1)==all_connections){for(auto& [h,l]:part->links)l.settings=item.settings;}
            else part->links[d(1)].settings=item.settings;
        }
        co_return rc;
    }
    if(app){
        if(name=="RegisterProgram"){
            if(d(2))co_return hr::invalid_flags;
            if(!p(1))co_return hr::invalid_pointer;
            const auto desc=p(1);const auto u=o.u();
            if(o.u32(desc)!=24+8*u)co_return hr::invalid_param;
            if(o.u32(desc+4))co_return hr::invalid_flags;
            Dp8App entry;entry.guid=o.guid(desc+8);
            const auto field=[&](unsigned i){return o.text(o.ptr(desc+24+i*u));};
            const auto app_name=field(0);
            entry.command=field(1);entry.directory=field(2);entry.description=field(3);entry.file=field(4);entry.path=field(5);
            entry.launcher_file=field(6);entry.launcher_path=field(7);
            if(!app_name || app_name->empty() || !entry.file || entry.file->empty() || !entry.path || entry.path->empty())co_return hr::invalid_param;
            entry.name=*app_name;
            co_return o.lobby.update(entry,false);
        }
        if(name=="UnRegisterProgram"){
            if(d(2))co_return hr::invalid_flags;
            if(!p(1))co_return hr::invalid_pointer;
            Dp8App entry;entry.guid=o.guid(p(1));
            co_return o.lobby.update(entry,true);
        }
        if(name=="SetAppAvailable"){
            const auto flags=d(2);
            if(flags&~available_multiple)co_return hr::invalid_flags;
            if(!d(1) && flags)co_return hr::invalid_flags;
            const auto directory=o.lobby.directory();if(directory.empty())co_return hr::generic;
            const auto me=self_identity();const auto image=part->image;const bool on=d(1)!=0;
            const bool ok=Dp8Store(directory).update(o.lobby.pid,on,[&](Dp8Record& rec){
                rec.app=me;rec.image=image;
                rec.state=on?(record_available|((flags&available_multiple)?record_multiple:0U)):0U;
                return true;
            });
            co_return ok || !on?hr::ok:hr::generic;
        }
        if(name=="UpdateStatus"){
            if(d(3))co_return hr::invalid_flags;
            if(d(2)<session_connected || d(2)>session_host_migrated_here)co_return hr::invalid_param;
            LobbyItem item;item.type=item_status;item.value=d(2);
            co_return post_item(o,*part,d(1),item);
        }
        co_return hr::unsupported;
    }
    // ── 用戶端 ──
    if(name=="EnumLocalPrograms"){
        if(d(5))co_return hr::invalid_flags;
        if(!p(3) || !p(4))co_return hr::invalid_pointer;
        auto apps=o.lobby.apps();
        if(p(1)){const auto wanted=o.guid(p(1));std::erase_if(apps,[&](const Dp8App& x){return x.guid!=wanted;});
            if(apps.empty())co_return hr::does_not_exist;}
        // 執行中與等待連線的程式數
        std::vector<std::pair<std::uint32_t,std::uint32_t>> counts(apps.size());
        if(const auto directory=o.lobby.directory();!directory.empty()){
            const Dp8Store store(directory);
            for(const auto pid:store.list()){
                const auto rec=store.read(pid);if(!rec || !rec->app || gone(rec->app))continue;
                for(std::size_t i=0;i<apps.size();++i){
                    const bool same_image=apps[i].file && lower(file_part(*apps[i].file))==rec->image;
                    const bool linked=std::any_of(rec->links.begin(),rec->links.end(),[&](const auto& e){
                        return e.second.settings && e.second.settings->desc.application==apps[i].guid;});
                    if(same_image || linked)++counts[i].first;
                    if(same_image && (rec->state&record_available))++counts[i].second;
                }
            }
        }
        const auto l=layout("gpddd",o.x86);
        std::uint32_t need_size=static_cast<std::uint32_t>(apps.size())*l.size;
        for(const auto& x:apps)need_size+=text_size(x.name);
        if(!p(2) || o.u32(p(3))<need_size){o.put32(p(3),need_size);o.put32(p(4),apps.size());co_return hr::buffer_too_small;}
        std::uint64_t tail=p(2)+apps.size()*l.size;
        for(std::size_t i=0;i<apps.size();++i){
            const auto at=p(2)+i*l.size;const auto bytes=utf16_bytes(apps[i].name);
            o.put_guid(at,apps[i].guid);o.write(tail,bytes);o.put(at+l.at[1],tail);
            o.put32(at+l.at[2],counts[i].first);o.put32(at+l.at[3],counts[i].second);o.put32(at+l.at[4],0);
            tail+=bytes.size();
        }
        o.put32(p(3),need_size);o.put32(p(4),apps.size());
        co_return hr::ok;
    }
    if(name=="ConnectApplication"){
        const auto flags=d(5);
        if(flags&~(launch_new|launch_not_found))co_return hr::invalid_flags;
        if(!p(1) || !p(3))co_return hr::invalid_pointer;
        o.put32(p(3),0);
        const auto info=p(1);const auto l=layout("ddgppd",o.x86);
        if(check && o.u32(info)!=l.size)co_return hr::invalid_param;
        if(o.u32(info+4)&~(launch_new|launch_not_found))co_return hr::invalid_flags;
        const auto connect_flags=o.u32(info+4)|flags;
        const auto application=o.guid(info+8);
        std::optional<LobbySettings> settings;
        if(const auto sp=o.ptr(info+l.at[3]))settings=read_settings(o,sp,check);
        const auto connect_data=o.data(o.ptr(info+l.at[4]),o.u32(info+l.at[5]));
        const auto entry=registered(o,application);if(!entry)co_return hr::does_not_exist;
        const auto directory=o.lobby.directory();if(directory.empty())co_return hr::generic;
        const Dp8Store store(directory);
        // 連線鍵：本程序 PID 與程序內序號（同一程序的多個 LobbyClient 不會相撞）
        const std::uint64_t key=std::uint64_t{o.lobby.pid}<<32|o.st.next_lobby_key++;
        if(!o.st.next_lobby_key)o.st.next_lobby_key=1;
        Dp8Link link;link.client=self_identity();link.settings=settings;link.connect_data=connect_data;
        std::uint32_t target=0;
        if(!(connect_flags&launch_new)){
            const auto image=entry->file?lower(file_part(*entry->file)):std::u16string{};
            for(const auto pid:store.list()){
                bool attached=false;
                const bool written=store.update(pid,false,[&](Dp8Record& rec){
                    if(!(rec.state&record_available) || (rec.state&record_closed) || !rec.app || gone(rec.app) || rec.image!=image)return false;
                    if(rec.links.size()>=lobby_queue_limit)return false;
                    if(!rec.links.emplace(key,link).second)return false;
                    if(!(rec.state&record_multiple))rec.state&=~record_available;
                    attached=true;return true;
                });
                if(written && attached){target=pid;break;}
            }
        }
        std::optional<std::string> pending;
        // 放棄連線：待認領紀錄刪除（剛好被認領時改從應用程式的紀錄移除），或從應用程式的紀錄移除
        const auto abandon=[&]{
            if(pending){
                std::uint32_t owner=0;
                (void)store.update_path(*pending,false,[&](Dp8Record& rec){
                    if(rec.state&record_claimed){owner=rec.owner;return false;}
                    rec.state|=record_claimed;rec.links.clear();return true;
                });
                store.remove_path(*pending);
                pending.reset();
                target=owner;
            }
            if(target)release_link(store,target,key);
        };
        const auto generation=part->generation;
        const auto closed=[&]{return !obj->initialized || obj->lobby!=part || part->generation!=generation;};
        if(!target){
            if(!(connect_flags&(launch_new|launch_not_found)))co_return hr::no_connection;
            if(!co_await launch(o,*entry,key,link))co_return hr::cant_launch_application;
            pending=store.pending_path(key);
            if(closed()){abandon();co_return hr::uninitialized;}
        }
        // 等應用程式接受連線（啟動時先等應用程式認領待認領紀錄）
        const auto wait=d(4)==0 || d(4)==0xFFFFFFFFU?default_connect_wait:std::min<std::uint32_t>(d(4),600000);
        const auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(wait);
        bool accepted=false;
        for(;;){
            if(pending){
                const auto rec=store.read_path(*pending);
                if(!rec)break;
                if((rec->state&record_claimed) && rec->owner){target=rec->owner;store.remove_path(*pending);pending.reset();}
            }
            if(target){
                const auto rec=store.read(target);
                if(!rec || (rec->state&record_closed))break;   // 應用程式已關閉
                const auto it=rec->links.find(key);
                if(it==rec->links.end())break;                 // 應用程式拒絕（移除了連線）
                if(it->second.accepted){accepted=true;break;}
            }
            if(std::chrono::steady_clock::now()>=until || closed())break;
            (void)co_await api(o,"kernel32.dll","Sleep",{10});
        }
        // 等待期間另一條執行緒 Close 了這個物件：放棄連線
        if(closed()){abandon();co_return hr::uninitialized;}
        if(!accepted){abandon();co_return hr::timed_out;}
        const auto handle=new_link_handle(*part);
        LocalLink local;local.app_pid=target;local.key=key;local.context=p(2);local.settings=settings;
        part->links.emplace(handle,std::move(local));
        o.put32(p(3),handle);
        co_return hr::ok;
    }
    if(name=="ReleaseApplication"){
        if(d(2))co_return hr::invalid_flags;
        std::vector<std::uint32_t> handles;
        if(d(1)==all_connections){for(const auto& [h,l]:part->links)handles.push_back(h);}
        else{if(!part->links.contains(d(1)))co_return hr::invalid_handle;handles.push_back(d(1));}
        const auto directory=o.lobby.directory();
        for(const auto h:handles){
            const auto local=part->links[h];
            if(!directory.empty() && !local.closed)release_link(Dp8Store(directory),local.app_pid,local.key);
            part->links.erase(h);
            std::erase_if(part->inbox,[&](const LobbyEvent& e){return e.handle==h;});
        }
        co_return hr::ok;
    }
    co_return hr::unsupported;
}
