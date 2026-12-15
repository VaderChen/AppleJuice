// dpnet.dll／dpnlobby.dll（DirectPlay 8）：DirectPlay8Create、DirectPlay8LobbyCreate（dpnlobby 轉送到 dpnet）、COM 類別
// （DllGetClassObject／DllCanUnloadNow／DllRegisterServer／DllUnregisterServer）與七個介面：IDirectPlay8Peer、IDirectPlay8Client、
// IDirectPlay8Server、IDirectPlay8ThreadPool、IDirectPlay8NATResolver、IDirectPlay8LobbiedApplication、IDirectPlay8LobbyClient。
//
// 設計：
// - 協定引擎在宿主端（dpnet_session.cpp、dpnet_link.cpp、dpnet_wire.cpp）：TCP/IP 服務提供者（IPv4 UDP），一個物件一個引擎。
//   本檔負責客體結構、位址物件（dpnaddr 的 IDirectPlay8Address）與訊息處理常式的呼叫。
// - 訊息遞送：全程序共用一個執行緒集區（IDirectPlay8ThreadPool）。集區執行緒是客體執行緒（CreateThread，進入點
//   internal-dpnet-thread Run），迴圈中收送所有引擎並對每個物件遞送一則事件，沒有工作時等待喚醒事件（最多 50 毫秒）。
//   同一物件的訊息依序遞送（一次只有一條執行緒在呼叫該物件的處理常式；同一執行緒在處理常式中呼叫同步操作時可重入）。
//   沒有用 SetThreadCount 設定時預設 1 條執行緒（處理器 0）；設成 0 時由 DoWork 遞送。執行緒開始服務某物件前送
//   DPN_MSGID_CREATE_THREAD，結束或物件關閉時送 DESTROY_THREAD。處理器編號只是標籤，執行緒不綁定處理器。
// - 同步操作（DPNOP_SYNC）在呼叫端等待引擎完成；呼叫端是集區執行緒或集區沒有執行緒時，等待期間在本執行緒遞送該物件的訊息。
//   Host 在本機玩家的 CREATE_PLAYER 處理完（最多 5 秒）後才返回。
// - 回呼訊息的位址物件在處理常式返回後釋放（程式要保留須自行 AddRef）。RECEIVE 的緩衝區在處理常式回 DPNSUCCESS_PENDING 時
//   保留到 ReturnBuffer，否則立即釋放；ENUM_HOSTS_QUERY 的回應資料與 INDICATE_CONNECT 的回覆資料以 RETURN_BUFFER 交還。
//   SEND_COMPLETE 的 pBuffers 只在 DPNSEND_NOCOPY 時填入呼叫時的緩衝區描述；dwFirstFrameRTT 為 -1。
// - 不支援：安全性描述與認證（pdnSecurity／pdnCredentials 必須為 NULL）、簽章工作階段、IPX 與其他服務提供者；
//   GetLocalHostAddresses 的 DPNGETLOCALHOSTADDRESSES_COMBINED 只回傳第一個介面的位址；NAT 解析器開啟並接聽指定的
//   UDP 位址，但查詢協定沒有公開規格，不產生 DPN_MSGID_NAT_RESOLVER_QUERY。比較模式（沒有外部 I/O）下 NAT 解析器的 Start 失敗。
// - 大廳（dpnet_lobby.inc）：跨程序紀錄放在同一沙箱工作階段的共用目錄，程式登錄在 HKLM\Software\Microsoft\DirectPlay8\Applications。
#include "x64arm/windows_services.hpp"
#include "x64arm/memory.hpp"
#include "x64arm/process_identity.hpp"
#include "x64arm/registry.hpp"
#include "x64arm/registry_store.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_guid.hpp"
#include "x64arm/windows_runtime.hpp"
#include "builtin_com_registry.hpp"
#include "dpnet_classes.hpp"
#include "dpnet_session.hpp"
#include "registry_direct_write.hpp"
#include "service_callback_task.hpp"
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace x64arm {
namespace {
namespace dp=dpnet;
namespace hr=dpnet::hr;
using Bytes=dpnet::Bytes;
using Guid=dpnet::Guid;
template<class T> using Task=service_callback::Task<T>;
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
constexpr std::uint32_t s_false=1U,class_e_noaggregation=0x80040110U,class_e_classnotavailable=0x80040111U;
constexpr std::uint32_t op_sync=0x80000000U;
constexpr std::uint32_t init_disable_param=1,init_lan=2,init_no_tuning=4;
constexpr std::uint32_t cancel_connect=1,cancel_enum=2,cancel_send=4,cancel_all=0x8000,cancel_priorities=0x70000,cancel_player_sends=0x80000000U;
constexpr std::uint32_t close_immediate=1,enum_players=1,enum_groups=0x10,local_addresses_combined=1;
constexpr std::uint32_t lobby_register=1,lobby_unregister=2;
// DPLSESSION_*
constexpr std::uint32_t session_connected=1,session_could_not_connect=2,session_disconnected=3,session_terminated=4,session_host_migrated=5,
    session_host_migrated_here=6;
constexpr std::size_t object_limit=4096,send_record_limit=65536;
constexpr std::uint32_t thread_limit=64;

constexpr Guid make_guid(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){
    return {static_cast<std::uint8_t>(a),static_cast<std::uint8_t>(a>>8),static_cast<std::uint8_t>(a>>16),static_cast<std::uint8_t>(a>>24),
        static_cast<std::uint8_t>(b),static_cast<std::uint8_t>(b>>8),static_cast<std::uint8_t>(c),static_cast<std::uint8_t>(c>>8),
        d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7]};
}
constexpr Guid iid_unknown=make_guid(0,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Guid iid_class_factory=make_guid(1,0,0,{0xc0,0,0,0,0,0,0,0x46});

// 物件種類：順序與 dpnet_classes::classes 相同
enum class Kind {peer,client,server,pool,nat,lobbied,lobby_client};
struct ClassInfo {Kind kind;Guid iid;std::string_view family;};
constexpr std::array<ClassInfo,7> class_info{{
    {Kind::peer,make_guid(0x5102dacfU,0x241b,0x11d3,{0xae,0xa7,0x00,0x60,0x97,0xb0,0x14,0x11}),"internal-dpnet-peer"},
    {Kind::client,make_guid(0x5102dacdU,0x241b,0x11d3,{0xae,0xa7,0x00,0x60,0x97,0xb0,0x14,0x11}),"internal-dpnet-client"},
    {Kind::server,make_guid(0x5102daceU,0x241b,0x11d3,{0xae,0xa7,0x00,0x60,0x97,0xb0,0x14,0x11}),"internal-dpnet-server"},
    {Kind::pool,make_guid(0x0d22ee73U,0x4a46,0x4a0d,{0x89,0xb2,0x04,0x5b,0x4d,0x66,0x64,0x25}),"internal-dpnet-threadpool"},
    {Kind::nat,make_guid(0xa9e213f2U,0x9a60,0x486f,{0xbf,0x3b,0x53,0x40,0x8b,0x6d,0x1c,0xbb}),"internal-dpnet-nat"},
    {Kind::lobbied,make_guid(0x819074a3U,0x016c,0x11d3,{0xae,0x14,0x00,0x60,0x97,0xb0,0x14,0x11}),"internal-dpnet-lobbied"},
    {Kind::lobby_client,make_guid(0x819074a2U,0x016c,0x11d3,{0xae,0x14,0x00,0x60,0x97,0xb0,0x14,0x11}),"internal-dpnet-lobbyclient"},
}};
static_assert(std::size(dpnet_classes::classes)==class_info.size());
const ClassInfo& info_of(Kind k){return class_info[static_cast<std::size_t>(k)];}

struct LobbyPart;   // dpnet_lobby.inc
struct NatSocket {std::shared_ptr<dp::Socket> socket;dp::Addr bound;};
struct SendInfo {std::uint64_t buffers{};std::uint32_t count{};bool guaranteed{};};
struct NetObject {
    Kind kind{};std::uint32_t refs{1};
    bool initialized{},closing{};
    std::uint64_t handler{},user{};std::uint32_t init_flags{};
    std::shared_ptr<dp::Engine> engine;
    std::map<std::uint32_t,std::uint64_t> player_ctx,group_ctx;    // CREATE_PLAYER／CREATE_GROUP 處理常式設定的內容
    std::set<std::uint32_t> ready;                                  // CREATE_PLAYER 已返回
    std::map<std::uint32_t,std::uint64_t> buffers;std::uint32_t next_buffer{1}; // 程式保留的接收緩衝區
    std::map<std::uint64_t,SendInfo> sends;                         // 尚未完成的非同步傳送
    std::deque<dp::Event> extra;                                    // 服務層產生的 RETURN_BUFFER
    std::uint64_t popped{};                                         // 已從引擎佇列取出的事件數（序號；同步連線與列舉等待用）
    std::set<std::uint64_t> inflight;                               // 已取出、處理常式尚未返回的引擎事件序號
    std::uint32_t busy_thread{},depth{};                            // 正在呼叫處理常式的執行緒與巢狀深度
    std::map<std::uint32_t,std::uint64_t> thread_ctx;               // 集區執行緒 slot → CREATE_THREAD 設定的內容
    std::uint64_t lobby_app{};std::uint32_t lobby_handle{};         // RegisterLobby
    std::vector<NatSocket> nat;bool nat_started{};
    std::shared_ptr<LobbyPart> lobby;
    bool validate() const {return !(init_flags&init_disable_param);}
};
// 執行緒集區（全程序一個）。slot＝處理器編號<<16｜該處理器上的序號。
struct Pool {
    std::uint64_t wake{};                              // 自動重設的客體事件
    std::uint32_t cpus{};                              // 0：尚未查詢
    std::vector<std::uint32_t> per_cpu;                // SetThreadCount 設定的各處理器執行緒數
    bool user_set{};
    std::map<std::uint32_t,std::uint32_t> threads;     // slot → 客體執行緒 ID（啟動中為 0）
    std::uint64_t pool_object{};                       // 已 Initialize 的 IDirectPlay8ThreadPool
    std::uint32_t dowork_thread{};
};
// 大廳的宿主操作（WindowsServices 的私有成員以閉包取得）
struct Dp8App {
    Guid guid{};std::u16string name;
    std::optional<std::u16string> command,directory,description,file,path,launcher_file,launcher_path;
};
struct LobbyHost {
    std::function<std::string()> directory;                     // 同一沙箱工作階段的共用目錄（失敗為空字串）
    std::uint32_t pid{};
    std::function<std::vector<Dp8App>()> apps;                  // 已登錄的程式
    std::function<std::uint32_t(const Dp8App&,bool)> update;     // 登錄（false）／取消登錄（true），回傳 HRESULT
};
} // namespace

struct DpnetState {
    std::map<std::uint64_t,std::shared_ptr<NetObject>> objects;          // 介面指標 → 物件
    std::map<std::uint64_t,std::pair<std::size_t,std::uint32_t>> factories; // IClassFactory → （類別、參考數）
    std::map<std::string,std::uint64_t> vtables;
    std::vector<std::shared_ptr<dpnet::Engine>> retiring;                // 關閉後仍在結束連線的引擎
    Pool pool;
    std::uint32_t locks{};
    std::uint32_t next_lobby_key{1};    // 大廳連線鍵（程序內唯一）
};

namespace {
#include "dpnet_guest.inc"

bool connected(const dp::Engine& e){return e.state==dp::Engine::State::connected || e.state==dp::Engine::State::hosting;}
bool hosting(const dp::Engine& e){return e.state==dp::Engine::State::hosting;}
dp::Mode mode_of(Kind k){return k==Kind::peer?dp::Mode::peer:k==Kind::client?dp::Mode::client:dp::Mode::server;}
bool net_kind(Kind k){return k==Kind::peer || k==Kind::client || k==Kind::server;}
std::uint64_t context_of(const std::map<std::uint32_t,std::uint64_t>& table,std::uint32_t id){
    const auto it=table.find(id);return it==table.end()?0:it->second;
}
bool zero(const Guid& g){return std::all_of(g.begin(),g.end(),[](std::uint8_t b){return b==0;});}

// ── 大廳（dpnet_lobby.inc） ──
Task<bool> lobby_deliver(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t self);
bool lobby_pending(const NetObject& obj);
void lobby_status(Ops& o,const NetObject& net,std::uint32_t status);
Task<std::uint32_t> lobby_call(Ops& o,std::shared_ptr<NetObject> obj,std::string_view name,std::vector<std::uint64_t> a);
Task<int> lobby_close(Ops& o,std::shared_ptr<NetObject> obj);
bool lobby_poll(DpnetState& st,const std::string& directory,std::uint32_t pid);

// ── 執行緒集區 ──
std::uint32_t users(const DpnetState& st){
    std::uint32_t n=0;for(const auto& [block,obj]:st.objects)if(obj->initialized)++n;
    return n;
}
std::uint32_t thread_target(const Pool& p,std::uint32_t cpu){
    if(!p.user_set)return cpu==0?1U:0U;
    return cpu<p.per_cpu.size()?p.per_cpu[cpu]:0U;
}
std::uint32_t total_target(const Pool& p){
    if(!p.user_set)return 1;
    std::uint32_t n=0;for(const auto c:p.per_cpu)n+=c;
    return n;
}
bool wanted(const DpnetState& st,std::uint32_t slot){return users(st)>0 && (slot&0xFFFFU)<thread_target(st.pool,slot>>16);}
bool pool_thread(const Pool& p,std::uint32_t self){
    return std::any_of(p.threads.begin(),p.threads.end(),[&](const auto& e){return e.second==self;});
}
// 同步等待時是否在本執行緒遞送：集區沒有執行緒，或本身就是集區執行緒
bool inline_delivery(const Pool& p,std::uint32_t self){return p.threads.empty() || pool_thread(p,self);}
bool pending_events(const NetObject& n){
    if(!n.handler)return false;
    if(!n.extra.empty())return true;
    if(n.engine && !n.engine->events.empty())return true;
    return n.lobby && lobby_pending(n);
}
std::vector<std::shared_ptr<NetObject>> snapshot(const DpnetState& st){
    std::vector<std::shared_ptr<NetObject>> out;out.reserve(st.objects.size());
    for(const auto& [block,obj]:st.objects)out.push_back(obj);
    return out;
}
void pump_all(DpnetState& st){
    for(const auto& [block,obj]:st.objects)if(obj->engine && obj->engine->active())(void)obj->engine->pump();
}
Task<int> kick(Ops& o){
    if(o.st.pool.wake)(void)co_await api(o,"kernel32.dll","SetEvent",{o.st.pool.wake});
    co_return 0;
}
Task<int> ensure_cpus(Ops& o){
    auto& p=o.st.pool;
    if(p.cpus)co_return 0;
    const auto n=static_cast<std::uint32_t>(co_await api(o,"kernel32.dll","GetActiveProcessorCount",{0xFFFF}));
    if(!p.cpus){p.cpus=std::clamp<std::uint32_t>(n,1,64);p.per_cpu.assign(p.cpus,0);}
    co_return 0;
}
// 依目前設定補足集區執行緒（多出的執行緒在自己的迴圈中結束）
Task<int> ensure_threads(Ops& o){
    (void)co_await ensure_cpus(o);
    auto& p=o.st.pool;
    if(!users(o.st))co_return 0;
    if(!p.wake){
        const auto event=co_await api(o,"kernel32.dll","CreateEventW",{0,0,0,0});
        if(!p.wake)p.wake=event;
        else if(event)(void)co_await api(o,"kernel32.dll","CloseHandle",{event});
        if(!p.wake)co_return 0;
    }
    for(std::uint32_t cpu=0;cpu<p.cpus;++cpu){
        for(std::uint32_t index=0;index<thread_target(p,cpu);++index){
            const auto slot=cpu<<16|index;
            if(p.threads.contains(slot))continue;
            p.threads.emplace(slot,0);
            const auto thread=co_await api(o,"kernel32.dll","CreateThread",{0,0,o.method("internal-dpnet-thread","Run"),slot,0,0});
            if(!thread){p.threads.erase(slot);continue;}
            (void)co_await api(o,"kernel32.dll","CloseHandle",{thread});
        }
    }
    co_return 0;
}

// 處理常式呼叫期間標記物件忙碌
struct Busy {
    NetObject& n;
    Busy(NetObject& target,std::uint32_t self):n(target){++n.depth;n.busy_thread=self;}
    Busy(const Busy&)=delete;Busy& operator=(const Busy&)=delete;
    ~Busy(){if(--n.depth==0)n.busy_thread=0;}
};
bool busy_elsewhere(const NetObject& n,std::uint32_t self){return n.depth && n.busy_thread!=self;}

// CREATE_THREAD／DESTROY_THREAD
Task<bool> thread_message_body(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t slot,bool create,std::uint32_t self){
    if(busy_elsewhere(*obj,self) || !obj->handler)co_return false;
    Busy busy(*obj,self);
    const auto cpu=slot>>16;
    if(create){
        const auto l=layout(shape::create_thread,o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],0);o.put32(s.at+l.at[2],cpu);
        obj->thread_ctx[slot]=0;
        (void)co_await handler_call(o,obj->handler,obj->user,dp::mid::create_thread,s.at);
        if(const auto it=obj->thread_ctx.find(slot);it!=obj->thread_ctx.end())it->second=o.ptr(s.at+l.at[3]);
        co_return true;
    }
    const auto it=obj->thread_ctx.find(slot);if(it==obj->thread_ctx.end())co_return false;
    const auto ctx=it->second;obj->thread_ctx.erase(it);
    const auto l=layout(shape::destroy_thread,o.x86);Scratch s(o,l.size);
    o.put32(s.at,l.size);o.put32(s.at+l.at[1],cpu);o.put(s.at+l.at[2],ctx);
    (void)co_await handler_call(o,obj->handler,obj->user,dp::mid::destroy_thread,s.at);
    co_return true;
}
// 宿主例外（客體記憶體不足、無效指標）不逃出服務：放棄這則通知
// CREATE_THREAD 失敗時回 false（尚未登錄 thread_ctx）：集區執行緒照常等待後再試，不會在宿主端空轉；
// DESTROY_THREAD 在配置前已移除 thread_ctx，回 true 不會重送
Task<bool> thread_message(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t slot,bool create,std::uint32_t self){
    bool did=true,failed=false;
    try{did=co_await thread_message_body(o,obj,slot,create,self);}
    catch(const Failure&){failed=true;}
    catch(const MemoryFault&){failed=true;}
    catch(const std::bad_alloc&){failed=true;}
    catch(const std::length_error&){failed=true;}
    co_return failed?!create:did;
}
// 集區執行緒要先對物件送出自己的 CREATE_THREAD，才可把該物件的其他訊息交給處理常式（大廳物件沒有執行緒訊息）
Task<bool> ready_on_thread(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t self){
    if(obj->kind==Kind::lobbied || obj->kind==Kind::lobby_client)co_return true;
    std::optional<std::uint32_t> slot;
    for(const auto& [sl,thread]:o.st.pool.threads)if(thread==self){slot=sl;break;}
    if(!slot || obj->thread_ctx.contains(*slot))co_return true;
    if(!obj->initialized || !obj->handler)co_return false;
    (void)co_await thread_message(o,obj,*slot,true,self);
    co_return obj->thread_ctx.contains(*slot);
}
Task<bool> deliver_one(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t self);
Task<bool> deliver_inline(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t self){
    if(!co_await ready_on_thread(o,obj,self))co_return false;
    co_return co_await deliver_one(o,obj,self);
}
// 物件關閉：送出所有 DESTROY_THREAD（等其他執行緒的處理常式返回）
Task<int> destroy_threads(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t self){
    while(!obj->thread_ctx.empty()){
        if(busy_elsewhere(*obj,self)){(void)co_await api(o,"kernel32.dll","Sleep",{1});continue;}
        (void)co_await thread_message(o,obj,obj->thread_ctx.begin()->first,false,self);
    }
    co_return 0;
}

// ── 訊息遞送 ──
void return_buffer(NetObject& n,std::uint64_t buffer,std::uint64_t context,std::uint32_t result){
    if(!buffer)return;
    dp::Event e;e.type=dp::mid::return_buffer;e.handle=buffer;e.context=context;e.result=result;
    n.extra.push_back(std::move(e));
}
std::uint32_t new_buffer_handle(NetObject& n){
    for(;;){
        const auto h=n.next_buffer++;
        if(!n.next_buffer)n.next_buffer=1;
        if(h && !n.buffers.contains(h))return h;
    }
}
Task<int> dispatch(Ops& o,std::shared_ptr<NetObject> obj,dp::Event e){
    namespace mid=dp::mid;
    const auto handler=obj->handler,user=obj->user;
    const auto call=[&](std::uint64_t message){return handler_call(o,handler,user,e.type,message);};
    const auto pctx=[&](std::uint32_t id){return context_of(obj->player_ctx,id);};
    const auto gctx=[&](std::uint32_t id){return context_of(obj->group_ctx,id);};
    const auto status=[&](std::uint32_t value){if(obj->lobby_app)lobby_status(o,*obj,value);};
    switch(e.type){
    case mid::create_player:{
        const auto l=layout(shape::info,o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.player);o.put(s.at+l.at[2],e.context);
        (void)co_await call(s.at);
        obj->player_ctx[e.player]=o.ptr(s.at+l.at[2]);obj->ready.insert(e.player);
        break;
    }
    case mid::destroy_player:{
        const auto l=layout(shape::destroy,o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.player);o.put(s.at+l.at[2],pctx(e.player));o.put32(s.at+l.at[3],e.reason);
        (void)co_await call(s.at);
        obj->player_ctx.erase(e.player);obj->ready.erase(e.player);
        break;
    }
    case mid::create_group:{
        const auto l=layout(shape::create_group,o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.group);o.put32(s.at+l.at[2],e.player);o.put(s.at+l.at[3],e.context);
        o.put(s.at+l.at[4],pctx(e.player));
        (void)co_await call(s.at);
        obj->group_ctx[e.group]=o.ptr(s.at+l.at[3]);
        break;
    }
    case mid::destroy_group:{
        const auto l=layout(shape::destroy,o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.group);o.put(s.at+l.at[2],gctx(e.group));o.put32(s.at+l.at[3],e.reason);
        (void)co_await call(s.at);
        obj->group_ctx.erase(e.group);
        break;
    }
    case mid::add_player_to_group:case mid::remove_player_from_group:{
        const auto l=layout(shape::add_to_group,o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.group);o.put(s.at+l.at[2],gctx(e.group));o.put32(s.at+l.at[3],e.player);
        o.put(s.at+l.at[4],pctx(e.player));
        (void)co_await call(s.at);
        break;
    }
    case mid::client_info:case mid::peer_info:case mid::server_info:case mid::group_info:case mid::host_migrate:{
        const bool group=e.type==mid::group_info;
        const auto id=group?e.group:e.player;
        const auto l=layout(shape::info,o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],id);o.put(s.at+l.at[2],group?gctx(id):pctx(id));
        (void)co_await call(s.at);
        if(e.type==mid::host_migrate)status(obj->engine && id==obj->engine->local_id?session_host_migrated_here:session_host_migrated);
        break;
    }
    case mid::application_desc:(void)co_await call(0);break;
    case mid::async_op_complete:{
        const auto l=layout(shape::async_complete,o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.handle);o.put(s.at+l.at[2],e.context);o.put32(s.at+l.at[3],e.result);
        (void)co_await call(s.at);
        break;
    }
    case mid::connect_complete:{
        const auto l=layout(shape::connect_complete,o.x86);Scratch s(o,l.size+e.data.size());
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.handle);o.put(s.at+l.at[2],e.context);o.put32(s.at+l.at[3],e.result);
        if(!e.data.empty()){o.write(s.at+l.size,e.data);o.put(s.at+l.at[4],s.at+l.size);}
        o.put32(s.at+l.at[5],e.data.size());o.put32(s.at+l.at[6],e.result?0U:e.player);
        (void)co_await call(s.at);
        status(e.result?session_could_not_connect:session_connected);
        break;
    }
    case mid::send_complete:{
        SendInfo info;
        if(const auto it=obj->sends.find(e.handle);it!=obj->sends.end()){info=it->second;obj->sends.erase(it);}
        const auto l=layout(shape::send_complete,o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.handle);o.put(s.at+l.at[2],e.context);o.put32(s.at+l.at[3],e.result);
        o.put32(s.at+l.at[4],e.send_time);o.put32(s.at+l.at[5],0xFFFFFFFFU);o.put32(s.at+l.at[6],0);
        o.put32(s.at+l.at[7],info.guaranteed?1U:0U);o.put(s.at+l.at[8],info.buffers);o.put32(s.at+l.at[9],info.count);
        (void)co_await call(s.at);
        break;
    }
    case mid::enum_hosts_query:{
        const HeldAddress sender(o,e.sender),device(o,e.device,dp::adapter_guid(e.device.ip));
        const auto l=layout(shape::enum_query,o.x86);Scratch s(o,l.size+e.data.size());
        o.put32(s.at,l.size);o.put(s.at+l.at[1],sender.at);o.put(s.at+l.at[2],device.at);
        if(!e.data.empty()){o.write(s.at+l.size,e.data);o.put(s.at+l.at[3],s.at+l.size);}
        o.put32(s.at+l.at[4],e.data.size());o.put32(s.at+l.at[5],e.max_response);
        const auto rc=co_await call(s.at);
        const auto response=o.ptr(s.at+l.at[6]);const auto size=o.u32(s.at+l.at[7]);const auto response_ctx=o.ptr(s.at+l.at[8]);
        const bool respond=rc==hr::ok && size<=e.max_response && (size==0 || response);
        Bytes reply;
        if(respond && size)reply=o.read(response,size);
        if(obj->engine)obj->engine->answer_enum(e.token,respond,std::move(reply));
        return_buffer(*obj,response,response_ctx,respond || rc!=hr::ok?hr::ok:hr::enum_response_too_large);
        break;
    }
    case mid::enum_hosts_response:{
        const HeldAddress sender(o,e.sender),device(o,e.device,dp::adapter_guid(e.device.ip));
        const auto l=layout(shape::enum_response,o.x86);
        const auto desc_size=app_desc_size(e.desc,o.x86);
        Scratch s(o,l.size+desc_size+e.data.size());
        const auto desc=s.at+l.size,data=desc+desc_size;
        (void)write_app_desc(o,desc,e.desc,desc+layout(shape::app_desc,o.x86).size);
        if(!e.data.empty())o.write(data,e.data);
        o.put32(s.at,l.size);o.put(s.at+l.at[1],sender.at);o.put(s.at+l.at[2],device.at);o.put(s.at+l.at[3],desc);
        o.put(s.at+l.at[4],e.data.empty()?0:data);o.put32(s.at+l.at[5],e.data.size());o.put(s.at+l.at[6],e.context);
        o.put32(s.at+l.at[7],e.rtt);
        (void)co_await call(s.at);
        break;
    }
    case mid::indicate_connect:{
        const HeldAddress player(o,e.sender),device(o,e.device,dp::adapter_guid(e.device.ip));
        const auto l=layout(shape::indicate_connect,o.x86);Scratch s(o,l.size+e.data.size());
        o.put32(s.at,l.size);
        if(!e.data.empty()){o.write(s.at+l.size,e.data);o.put(s.at+l.at[1],s.at+l.size);}
        o.put32(s.at+l.at[2],e.data.size());o.put(s.at+l.at[7],player.at);o.put(s.at+l.at[8],device.at);
        const auto rc=co_await call(s.at);
        const auto reply_ptr=o.ptr(s.at+l.at[3]);const auto reply_size=o.u32(s.at+l.at[4]);
        const auto reply_ctx=o.ptr(s.at+l.at[5]);const auto player_ctx=o.ptr(s.at+l.at[6]);
        Bytes reply;
        if(reply_ptr && reply_size && reply_size<=data_limit)reply=o.read(reply_ptr,reply_size);
        if(obj->engine)obj->engine->answer_connect(e.token,rc==hr::ok,std::move(reply),player_ctx);
        return_buffer(*obj,reply_ptr,reply_ctx,hr::ok);
        break;
    }
    case mid::indicated_connect_aborted:{
        const auto l=layout(shape::connect_aborted,o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put(s.at+l.at[1],e.context);
        (void)co_await call(s.at);
        break;
    }
    case mid::receive:{
        std::uint32_t rc=hr::ok;
        std::uint64_t buffer=0;std::uint32_t handle=0;
        {
            const auto l=layout(shape::receive,o.x86);Scratch s(o,l.size);
            buffer=o.copy(e.data);handle=new_buffer_handle(*obj);
            o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.player);o.put(s.at+l.at[2],pctx(e.player));o.put(s.at+l.at[3],buffer);
            o.put32(s.at+l.at[4],e.data.size());o.put32(s.at+l.at[5],handle);o.put32(s.at+l.at[6],e.flags);
            obj->buffers.emplace(handle,buffer);
            rc=co_await call(s.at);
        }
        if(rc!=hr::pending)
            if(const auto it=obj->buffers.find(handle);it!=obj->buffers.end() && it->second==buffer){obj->buffers.erase(it);o.release_heap(buffer);}
        if(e.token && obj->engine)obj->engine->processed(e.token);
        break;
    }
    case mid::return_buffer:{
        const auto l=layout(shape::return_buffer,o.x86);Scratch s(o,l.size);
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.result);o.put(s.at+l.at[2],e.handle);o.put(s.at+l.at[3],e.context);
        (void)co_await call(s.at);
        break;
    }
    case mid::terminate_session:{
        const auto l=layout(shape::terminate,o.x86);Scratch s(o,l.size+e.data.size());
        o.put32(s.at,l.size);o.put32(s.at+l.at[1],e.result);
        if(!e.data.empty()){o.write(s.at+l.size,e.data);o.put(s.at+l.at[2],s.at+l.size);}
        o.put32(s.at+l.at[3],e.data.size());
        (void)co_await call(s.at);
        status(e.result==hr::host_terminated_session?session_terminated:session_disconnected);
        break;
    }
    default:break;
    }
    co_return 0;
}
// 遞送物件的一則事件（另一條執行緒正在呼叫該物件的處理常式時不遞送）；回傳是否遞送
Task<bool> deliver_one(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t self){
    if(busy_elsewhere(*obj,self) || !obj->handler)co_return false;
    if(obj->kind==Kind::lobbied || obj->kind==Kind::lobby_client){
        bool did=false;
        try{did=co_await lobby_deliver(o,obj,self);}
        catch(const Failure&){}
        catch(const MemoryFault&){}
        catch(const std::bad_alloc&){}
        catch(const std::length_error&){}
        co_return did;
    }
    dp::Event e;
    const auto engine=obj->engine;
    std::uint64_t seq=0;
    if(!obj->extra.empty()){e=std::move(obj->extra.front());obj->extra.pop_front();}
    else if(engine && !engine->events.empty()){e=std::move(engine->events.front());engine->events.pop_front();seq=++obj->popped;obj->inflight.insert(seq);}
    else co_return false;
    Busy busy(*obj,self);
    const auto type=e.type;const auto token=e.token;
    bool failed=false;
    try{(void)co_await dispatch(o,obj,std::move(e));}
    catch(const Failure&){failed=true;}
    catch(const MemoryFault&){failed=true;}
    catch(const std::bad_alloc&){failed=true;}
    catch(const std::length_error&){failed=true;}
    if(seq)obj->inflight.erase(seq);
    // 遞送失敗（客體記憶體不足等）：丟棄訊息，需要回覆的事件以拒絕／已處理回覆，引擎不會一直等
    if(failed && token && engine){
        if(type==dp::mid::enum_hosts_query)engine->answer_enum(token,false,{});
        else if(type==dp::mid::indicate_connect)engine->answer_connect(token,false,{},0);
        else engine->processed(token);
    }
    co_return true;
}

// ── 集區執行緒 ──
Task<int> run_thread_body(Ops& o,std::uint32_t slot,bool& claimed){
    const auto self=co_await current_thread(o);
    {
        const auto it=o.st.pool.threads.find(slot);
        if(it==o.st.pool.threads.end() || it->second)co_return 0;
        it->second=self;claimed=true;
    }
    while(wanted(o.st,slot)){
        bool did=false;
        for(const auto& obj:snapshot(o.st)){
            if(!obj->initialized || obj->closing || !obj->handler || obj->thread_ctx.contains(slot))continue;
            if(obj->kind==Kind::lobbied || obj->kind==Kind::lobby_client)continue;
            did=co_await thread_message(o,obj,slot,true,self) || did;
        }
        pump_all(o.st);
        for(const auto& obj:snapshot(o.st))did=co_await deliver_inline(o,obj,self) || did;
        if(!did)(void)co_await api(o,"kernel32.dll","WaitForSingleObject",{o.st.pool.wake,50});
    }
    // 結束：對服務過的物件送 DESTROY_THREAD（等其他執行緒的處理常式返回，最多 10 秒）
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    for(;;){
        bool left=false;
        for(const auto& obj:snapshot(o.st)){
            if(!obj->thread_ctx.contains(slot))continue;
            if(!co_await thread_message(o,obj,slot,false,self))left=true;
        }
        if(!left || std::chrono::steady_clock::now()>=until)break;
        (void)co_await api(o,"kernel32.dll","Sleep",{1});
    }
    o.st.pool.threads.erase(slot);
    co_return 0;
}
// 宿主例外不逃出服務；已認領的 slot 一定釋放，之後 ensure_threads 才能補建執行緒
Task<int> run_thread(Ops& o,std::uint32_t slot){
    bool claimed=false,failed=false;
    try{(void)co_await run_thread_body(o,slot,claimed);}
    catch(const Failure&){failed=true;}
    catch(const MemoryFault&){failed=true;}
    catch(const std::bad_alloc&){failed=true;}
    catch(const std::length_error&){failed=true;}
    if(failed && claimed)o.st.pool.threads.erase(slot);
    co_return 0;
}

// ── 同步等待 ──
// drain：同步 Connect／EnumHosts 返回前，完成當下已排入的事件（CONNECT_COMPLETE、CREATE_PLAYER、ENUM_HOSTS_RESPONSE）
// 要先交給處理常式；其他同步操作（Send、SetInfo、群組）完成即返回
Task<std::uint32_t> wait_op(Ops& o,std::shared_ptr<NetObject> obj,std::shared_ptr<dp::Engine> engine,std::uint64_t handle,bool drain){
    const auto self=co_await current_thread(o);
    (void)co_await kick(o);
    for(;;){
        const auto r=engine->op_result(handle);
        if(!r)co_return hr::generic;
        if(r->done){
            const auto result=r->result;
            engine->forget_op(handle);
            if(!drain)co_return result;
            // 遞送依物件序列化（同一時間只有一條執行緒在處理常式內）：目標內的事件都已取出，且沒有仍在其他執行緒處理常式內的
            // （呼叫端自己在處理常式內時，外層的事件不算）就返回；最多等 5 秒
            const auto target=obj->popped+engine->events.size();
            const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            const auto waiting=[&]{
                return obj->popped<target || (busy_elsewhere(*obj,self) && !obj->inflight.empty() && *obj->inflight.begin()<=target);
            };
            while(obj->engine==engine && waiting() && std::chrono::steady_clock::now()<until){
                bool delivered=false;
                if(inline_delivery(o.st.pool,self))delivered=co_await deliver_inline(o,obj,self);
                else (void)co_await kick(o);
                if(!delivered)(void)co_await api(o,"kernel32.dll","Sleep",{1});
            }
            co_return result;
        }
        if(engine->active())(void)engine->pump();
        bool did=false;
        if(inline_delivery(o.st.pool,self))did=co_await deliver_inline(o,obj,self);
        else if(!engine->events.empty())(void)co_await kick(o);
        if(!did)(void)co_await api(o,"kernel32.dll","Sleep",{1});
    }
}
// 操作的結果：pending 時依 sync 等待或寫回控制代碼
Task<std::uint32_t> finish(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t rc,std::uint64_t handle,bool sync,std::uint64_t phandle,bool drain=false){
    if(rc!=hr::pending)co_return rc;
    if(!sync){if(phandle)o.put32(phandle,handle);co_return hr::pending;}
    co_return co_await wait_op(o,obj,obj->engine,handle,drain);
}
// 非同步參數：sync 時控制代碼指標必須為 NULL；非同步時必須提供（allow_null：DPNSEND_NOCOMPLETE）
void async_args(Ops& o,std::uint64_t phandle,bool sync,bool allow_null){
    if(sync && phandle)fail(hr::invalid_param);
    if(!sync && !phandle && !allow_null)fail(hr::invalid_pointer);
    if(phandle)o.put32(phandle,0);
}

// ── 關閉與釋放 ──
Task<std::uint32_t> close_object(Ops& o,std::shared_ptr<NetObject> obj,std::uint32_t flags){
    if(!obj->initialized)co_return hr::uninitialized;
    if(obj->closing)co_return hr::already_closing;
    const auto self=co_await current_thread(o);
    if(obj->depth && obj->busy_thread==self)co_return hr::not_allowed;     // 不可在自己的處理常式中關閉
    obj->closing=true;
    const bool was_connected=obj->engine && connected(*obj->engine);
    const auto engine=obj->engine;
    if(engine)engine->close(flags&close_immediate);
    // 遞送關閉產生的事件，並等連線結束、socket 關閉（正常關閉最多 5 秒，IMMEDIATE 最多 1 秒；逾時的引擎移到 retiring）
    const auto until=std::chrono::steady_clock::now()+((flags&close_immediate)?std::chrono::seconds(1):std::chrono::seconds(5));
    for(;;){
        if(busy_elsewhere(*obj,self)){(void)co_await api(o,"kernel32.dll","Sleep",{1});continue;}
        if(co_await deliver_inline(o,obj,self))continue;
        if(!engine || obj->engine!=engine || !engine->active() || std::chrono::steady_clock::now()>=until)break;
        (void)engine->pump();
        if(engine->events.empty())(void)co_await api(o,"kernel32.dll","Sleep",{1});
    }
    (void)co_await destroy_threads(o,obj,self);
    if(was_connected)lobby_status(o,*obj,session_disconnected);
    if(obj->engine && obj->engine->active())o.st.retiring.push_back(obj->engine);
    obj->engine.reset();obj->extra.clear();obj->sends.clear();
    obj->player_ctx.clear();obj->group_ctx.clear();obj->ready.clear();
    obj->handler=obj->user=0;obj->init_flags=0;obj->initialized=false;obj->closing=false;
    co_return hr::ok;
}
void close_nat(NetObject& n){n.nat.clear();n.nat_started=false;}
Task<std::uint32_t> release(Ops& o,std::uint64_t block){
    const auto it=o.st.objects.find(block);if(it==o.st.objects.end())co_return 0;
    auto obj=it->second;
    if(!obj->refs)co_return 0;
    if(--obj->refs)co_return obj->refs;
    // 最後一個參考：依種類關閉
    if(net_kind(obj->kind)){if(obj->initialized && !obj->closing)(void)co_await close_object(o,obj,close_immediate);}
    else if(obj->kind==Kind::lobbied || obj->kind==Kind::lobby_client)(void)co_await lobby_close(o,obj);
    else if(obj->initialized){
        const auto self=co_await current_thread(o);
        obj->closing=true;
        (void)co_await destroy_threads(o,obj,self);
        if(obj->kind==Kind::nat)close_nat(*obj);
        if(o.st.pool.pool_object==block)o.st.pool.pool_object=0;
        obj->initialized=obj->closing=false;obj->handler=0;
    }
    for(const auto& [handle,buffer]:obj->buffers)o.release_heap(buffer);
    obj->buffers.clear();
    const auto app=std::exchange(obj->lobby_app,0);
    o.st.objects.erase(block);
    o.release_heap(block);
    if(app)(void)co_await release(o,app);
    co_return 0;
}

// ── 物件建立 ──
std::uint64_t create_object(Ops& o,Kind kind){
    if(o.st.objects.size()>=object_limit)fail(hr::out_of_memory);
    const auto table=o.vtable(info_of(kind).family);if(!table)fail(hr::out_of_memory);
    const auto block=o.heap(o.u());if(!block)fail(hr::out_of_memory);
    o.put(block,table);
    auto obj=std::make_shared<NetObject>();obj->kind=kind;
    o.st.objects.emplace(block,std::move(obj));
    return block;
}
std::optional<Kind> kind_of_iid(const Guid& iid){
    for(const auto& c:class_info)if(c.iid==iid)return c.kind;
    return std::nullopt;
}
std::uint32_t query(Ops& o,const NetObject& n,std::uint64_t self,std::uint64_t riid,std::uint64_t out,std::uint32_t& refs){
    if(!out)return hr::invalid_pointer;
    o.put(out,0);
    if(!riid)return hr::invalid_pointer;
    const auto iid=o.guid(riid);
    if(iid!=iid_unknown && iid!=info_of(n.kind).iid)return hr::no_interface;
    ++refs;o.put(out,self);return hr::ok;
}

// ── 共用的參數讀取 ──
std::uint16_t device_port(Ops& o,std::uint64_t address){
    const auto parts=address_parts(o,address,hr::invalid_device_address,hr::invalid_device_address);
    return parts && parts->port?*parts->port:0;
}
std::uint32_t write_caps(Ops& o,const dp::Engine& e,std::uint64_t p){
    const auto size=o.u32(p);
    const auto base=layout(shape::caps,o.x86),ex=layout(shape::caps_ex,o.x86);
    if(size!=base.size && size!=ex.size)return hr::invalid_param;
    o.put32(p+4,0);o.put32(p+8,e.caps.connect_timeout);o.put32(p+12,e.caps.connect_retries);o.put32(p+16,e.caps.keepalive);
    if(size==ex.size){
        o.put32(p+20,e.caps.max_recv_message);o.put32(p+24,e.caps.send_retries);o.put32(p+28,e.caps.max_send_retry_interval);
        o.put32(p+32,e.caps.drop_threshold);o.put32(p+36,e.caps.throttle);o.put32(p+40,e.caps.hard_disconnect_sends);
        o.put32(p+44,e.caps.max_hard_disconnect_period);
    }
    return hr::ok;
}
std::uint32_t read_caps(Ops& o,dp::Engine& e,std::uint64_t p){
    const auto size=o.u32(p);
    const auto base=layout(shape::caps,o.x86),ex=layout(shape::caps_ex,o.x86);
    if(size!=base.size && size!=ex.size)return hr::invalid_param;
    if(o.u32(p+4))return hr::invalid_flags;
    dp::Caps c=e.caps;
    c.connect_timeout=o.u32(p+8);c.connect_retries=o.u32(p+12);c.keepalive=o.u32(p+16);
    if(size==ex.size){
        c.max_recv_message=o.u32(p+20);c.send_retries=o.u32(p+24);c.max_send_retry_interval=o.u32(p+28);c.drop_threshold=o.u32(p+32);
        c.throttle=o.u32(p+36);c.hard_disconnect_sends=o.u32(p+40);c.max_hard_disconnect_period=o.u32(p+44);
        if(!c.max_recv_message || c.throttle>100 || c.drop_threshold>100)return hr::invalid_param;
    }
    if(!c.connect_timeout || !c.keepalive)return hr::invalid_param;
    e.caps=c;
    return hr::ok;
}
constexpr std::uint32_t sp_caps_flags=0xF; // SUPPORTSDPNSRV｜BROADCAST｜ALLADAPTERS｜THREADPOOL
std::uint32_t sp_caps(Ops& o,dp::Engine& e,std::uint64_t guid_ptr,std::uint64_t p,bool set,std::uint32_t threads){
    if(!guid_ptr || !p)return hr::invalid_pointer;
    if(o.guid(guid_ptr)!=dp::sp_tcpip)return hr::does_not_exist;
    if(o.u32(p)!=layout(shape::sp_caps,o.x86).size)return hr::invalid_param;
    if(set){
        // 只有每執行緒緩衝區數與系統緩衝區大小可設定（dwNumThreads 由執行緒集區決定）
        e.sp.buffers_per_thread=o.u32(p+28);e.sp.system_buffer=o.u32(p+32);
        return hr::ok;
    }
    o.put32(p+4,sp_caps_flags);o.put32(p+8,threads);o.put32(p+12,e.sp.enum_count);o.put32(p+16,e.sp.enum_retry);
    o.put32(p+20,e.sp.enum_timeout);o.put32(p+24,dp::max_enum_payload);o.put32(p+28,e.sp.buffers_per_thread);o.put32(p+32,e.sp.system_buffer);
    return hr::ok;
}
std::uint32_t write_connection_info(Ops& o,const dp::ConnectionInfo& c,std::uint64_t p,bool validate){
    const auto l=layout(shape::connection_info,o.x86);
    if(validate && o.u32(p)!=l.size)return hr::invalid_param;
    const std::array<std::uint32_t,22> v{c.rtt,c.throughput,c.peak_throughput,c.bytes_sent_g,c.packets_sent_g,c.bytes_sent_ng,c.packets_sent_ng,
        c.bytes_retried,c.packets_retried,c.bytes_dropped,c.packets_dropped,c.messages_high,c.messages_high_timeout,c.messages_normal,
        c.messages_normal_timeout,c.messages_low,c.messages_low_timeout,c.bytes_received_g,c.packets_received_g,c.bytes_received_ng,
        c.packets_received_ng,c.messages_received};
    o.put32(p,l.size);
    for(std::size_t i=0;i<v.size();++i)o.put32(p+4+i*4,v[i]);
    return hr::ok;
}
std::uint32_t id_list(Ops& o,const std::vector<std::uint32_t>& ids,std::uint64_t array,std::uint64_t count_ptr){
    if(!count_ptr)return hr::invalid_pointer;
    if(!array || o.u32(count_ptr)<ids.size()){o.put32(count_ptr,ids.size());return hr::buffer_too_small;}
    for(std::size_t i=0;i<ids.size();++i)o.put32(array+i*4,ids[i]);
    o.put32(count_ptr,ids.size());
    return hr::ok;
}

// ── IDirectPlay8Peer／Client／Server ──
Task<std::uint32_t> net_call(Ops& o,std::shared_ptr<NetObject> obj,std::string_view name,std::vector<std::uint64_t> a){
    const auto p=[&](std::size_t i)->std::uint64_t{return i<a.size()?a[i]&o.mask():0;};
    const auto d=[&](std::size_t i)->std::uint32_t{return i<a.size()?static_cast<std::uint32_t>(a[i]):0U;};
    const bool peer=obj->kind==Kind::peer,client=obj->kind==Kind::client,server=obj->kind==Kind::server;
    if(name=="Initialize"){
        if(obj->initialized)co_return hr::already_initialized;
        if(!p(2))co_return hr::invalid_param;
        if(d(3)&~(init_disable_param|init_lan|init_no_tuning))co_return hr::invalid_flags;
        obj->engine=std::make_shared<dp::Engine>(mode_of(obj->kind),o.external_io);
        obj->handler=p(2);obj->user=p(1);obj->init_flags=d(3);obj->initialized=true;obj->closing=false;
        (void)co_await ensure_threads(o);
        co_return hr::ok;
    }
    if(!obj->initialized || !obj->engine)co_return hr::uninitialized;
    if(obj->closing)co_return hr::already_closing;
    const auto engine=obj->engine;auto& eng=*engine;
    const bool check=obj->validate();
    if(name=="EnumServiceProviders"){
        if(d(6)&~1U)co_return hr::invalid_flags;
        std::vector<SpEntry> list;
        if(!p(1))list.push_back({dp::sp_tcpip,u"DirectPlay8 TCP/IP Service Provider"});
        else if(o.guid(p(1))==dp::sp_tcpip)list=adapter_list();
        else co_return hr::does_not_exist;
        co_return write_sp_list(o,list,p(3),p(4),p(5));
    }
    if(name=="CancelAsyncOperation"){
        const auto handle=d(1),flags=d(2);
        if(flags&cancel_player_sends){
            if(flags&~(cancel_player_sends|cancel_priorities))co_return hr::invalid_flags;
            if(client && handle)co_return hr::invalid_param;
            co_return eng.cancel_all(flags,client?eng.host_id:handle);
        }
        if(handle){if(flags)co_return hr::invalid_flags;co_return eng.cancel(handle);}
        if(!flags || (flags&~(cancel_connect|cancel_enum|cancel_send|cancel_all)))co_return hr::invalid_flags;
        co_return eng.cancel_all(flags,0);
    }
    if(name=="Close"){
        if(d(1)&~close_immediate)co_return hr::invalid_flags;
        co_return co_await close_object(o,obj,d(1));
    }
    if(name=="ReturnBuffer"){
        if(d(2))co_return hr::invalid_flags;
        const auto it=obj->buffers.find(d(1));if(it==obj->buffers.end())co_return hr::invalid_handle;
        o.release_heap(it->second);obj->buffers.erase(it);
        co_return hr::ok;
    }
    if(name=="GetCaps" || name=="SetCaps"){
        if(!p(1))co_return hr::invalid_pointer;
        if(d(2))co_return hr::invalid_flags;
        co_return name=="GetCaps"?write_caps(o,eng,p(1)):read_caps(o,eng,p(1));
    }
    if(name=="GetSPCaps" || name=="SetSPCaps"){
        if(d(3))co_return hr::invalid_flags;
        co_return sp_caps(o,eng,p(1),p(2),name=="SetSPCaps",total_target(o.st.pool));
    }
    if(name=="RegisterLobby"){
        const auto flags=d(3);
        if(flags==lobby_register){
            if(obj->lobby_app)co_return hr::already_registered;
            const auto it=o.st.objects.find(p(2));
            if(!p(2) || it==o.st.objects.end() || it->second->kind!=Kind::lobbied)co_return hr::invalid_object;
            ++it->second->refs;obj->lobby_app=p(2);obj->lobby_handle=d(1);
            co_return hr::ok;
        }
        if(flags==lobby_unregister){
            if(!obj->lobby_app)co_return hr::not_registered;
            const auto app=std::exchange(obj->lobby_app,0);obj->lobby_handle=0;
            (void)co_await release(o,app);
            co_return hr::ok;
        }
        co_return hr::invalid_flags;
    }
    if(name=="EnumHosts"){
        const auto flags=d(11);const bool sync=flags&op_sync;
        if(flags&~(op_sync|1U|2U))co_return hr::invalid_flags;  // OKTOQUERYFORADDRESSING、NOBROADCASTFALLBACK
        if(!p(1))co_return hr::invalid_pointer;
        const auto wanted_desc=read_app_desc(o,p(1),check);
        const auto host=address_parts(o,p(2),hr::invalid_host_address,hr::invalid_host_address);
        if(!p(3))co_return hr::invalid_device_address;
        const auto local_port=device_port(o,p(3));
        auto data=o.data(p(4),d(5));
        if(data.size()>dp::max_enum_payload)co_return hr::enum_query_too_large;
        async_args(o,p(10),sync,false);
        std::uint64_t handle=0;
        const auto rc=eng.enum_hosts(zero(wanted_desc.application)?std::nullopt:std::optional<Guid>(wanted_desc.application),
            host?host->hostname:std::nullopt,host && host->port?*host->port:0,local_port,std::move(data),d(6),d(7),d(8),p(9),sync,handle);
        co_return co_await finish(o,obj,rc,handle,sync,p(10),true);
    }
    if(name=="Connect"){
        const std::size_t k=peer?9:8;
        const auto flags=d(k+2);const bool sync=flags&op_sync;
        if(flags&~(op_sync|1U))co_return hr::invalid_flags;
        if(p(4) || p(5))co_return hr::invalid_param;
        if(!p(1))co_return hr::invalid_pointer;
        const auto wanted_desc=read_app_desc(o,p(1),check);
        if(!p(2))co_return hr::invalid_host_address;
        const auto host=address_parts(o,p(2),hr::invalid_host_address,hr::invalid_host_address);
        if(!host->hostname || host->hostname->empty())co_return hr::invalid_host_address;
        const auto local_port=p(3)?device_port(o,p(3)):std::uint16_t{0};
        auto data=o.data(p(6),d(7));
        async_args(o,p(k+1),sync,false);
        std::uint64_t handle=0;
        const auto rc=eng.connect(wanted_desc,*host->hostname,host->port.value_or(0),local_port,std::move(data),peer?p(8):0,p(k),sync,handle);
        co_return co_await finish(o,obj,rc,handle,sync,p(k+1),true);
    }
    if(name=="GetApplicationDesc"){
        if(!p(2))co_return hr::invalid_pointer;
        if(d(3))co_return hr::invalid_flags;
        if(!connected(eng))co_return hr::no_connection;
        auto desc=eng.desc;desc.current_players=eng.player_count();
        if(!hosting(eng))desc.password.reset();
        const auto l=layout(shape::app_desc,o.x86);
        const auto need_size=app_desc_size(desc,o.x86);
        if(!p(1) || o.u32(p(2))<need_size){o.put32(p(2),need_size);co_return hr::buffer_too_small;}
        if(check && o.u32(p(1))!=l.size)co_return hr::invalid_param;
        (void)write_app_desc(o,p(1),desc,p(1)+l.size);o.put32(p(2),need_size);
        co_return hr::ok;
    }
    if(name=="GetSendQueueInfo"){
        const std::size_t k=client?1:2;
        const auto flags=d(k+2);
        if(flags&~7U)co_return hr::invalid_flags;
        if(!p(k) && !p(k+1))co_return hr::invalid_param;
        if(!connected(eng))co_return hr::no_connection;
        std::uint32_t messages=0,bytes=0;
        const auto rc=eng.send_queue(client?0U:d(1),flags,messages,bytes);
        if(rc)co_return rc;
        if(p(k))o.put32(p(k),messages);
        if(p(k+1))o.put32(p(k+1),bytes);
        co_return hr::ok;
    }
    if(name=="SetPeerInfo" || name=="SetClientInfo" || name=="SetServerInfo"){
        const auto flags=d(4);const bool sync=flags&op_sync;
        if(flags&~op_sync)co_return hr::invalid_flags;
        if(!p(1))co_return hr::invalid_pointer;
        const auto info=read_info(o,p(1),check);
        async_args(o,p(3),sync,false);
        std::uint64_t handle=0;
        const auto rc=eng.set_info(0,info.name,info.data,info.flags,p(2),sync,handle);
        co_return co_await finish(o,obj,rc,handle,sync,p(3));
    }
    if(name=="GetPeerInfo" || name=="GetClientInfo" || name=="GetServerInfo" || name=="GetGroupInfo"){
        const bool server_info=name=="GetServerInfo",group=name=="GetGroupInfo";
        const std::size_t k=server_info?1:2;
        if(d(k+2))co_return hr::invalid_flags;
        if(!connected(eng))co_return hr::no_connection;
        const auto id=server_info?eng.host_id:d(1);
        const auto* who=eng.player(id);
        if(!who || who->group()!=group || (!who->indicated && !client))co_return group?hr::invalid_group:hr::invalid_player;
        const std::uint32_t object_flags=group?((who->flags&dp::entry_flag::autodestruct)?dp::group_autodestruct:0U):
            (who->local()?dp::player_local:0U)|(id==eng.host_id?dp::player_host:0U);
        co_return write_info(o,p(k),p(k+1),*who,object_flags,check);
    }
    if(name=="GetPeerAddress" || name=="GetClientAddress" || name=="GetServerAddress"){
        const bool server_address=name=="GetServerAddress";
        const std::size_t k=server_address?1:2;
        if(!p(k))co_return hr::invalid_pointer;
        o.put(p(k),0);
        if(d(k+1))co_return hr::invalid_flags;
        if(!connected(eng))co_return hr::no_connection;
        const auto url=eng.address_of(server_address?eng.host_id:d(1));
        if(!url)co_return hr::invalid_player;
        const auto address=o.make_address(*url);if(!address)co_return hr::out_of_memory;
        o.put(p(k),address);
        co_return hr::ok;
    }
    if(name=="GetConnectionInfo"){
        const std::size_t k=client?1:2;
        if(!p(k))co_return hr::invalid_pointer;
        if(d(k+1))co_return hr::invalid_flags;
        if(!connected(eng))co_return hr::no_connection;
        const auto info=eng.connection_info(client?eng.host_id:d(1));
        if(!info)co_return hr::invalid_player;
        co_return write_connection_info(o,*info,p(k),check);
    }
    if(name=="Send" || name=="SendTo"){
        namespace sf=dp::send_flag;
        const std::size_t k=client?1:2;
        const auto flags=d(k+5);const bool sync=flags&op_sync;
        constexpr std::uint32_t allowed=sf::no_copy|sf::no_complete|sf::complete_on_process|sf::guaranteed|sf::non_sequential|sf::no_loopback|
            sf::priority_low|sf::priority_high|sf::coalesce|sf::sync;
        if(flags&~allowed)co_return hr::invalid_flags;
        if((flags&sf::no_complete) && (flags&(sf::complete_on_process|sf::sync)))co_return hr::invalid_flags;
        auto data=gather(o,p(k),d(k+1));
        async_args(o,p(k+4),sync,(flags&sf::no_complete)!=0);
        std::uint64_t handle=0;
        const auto rc=eng.send(client?0U:d(1),std::move(data),d(k+2),p(k+3),flags,handle);
        if(rc==hr::pending && !sync && !(flags&sf::no_complete) && obj->sends.size()<send_record_limit)
            obj->sends[handle]=SendInfo{(flags&sf::no_copy)?p(k):0,(flags&sf::no_copy)?d(k+1):0U,(flags&sf::guaranteed)!=0};
        co_return co_await finish(o,obj,rc,handle,sync,p(k+4));
    }
    if(client)co_return hr::unsupported;
    // ── 同儕與伺服器 ──
    if(name=="Host"){
        if(d(7)&~1U)co_return hr::invalid_flags;
        if(p(4) || p(5))co_return hr::invalid_param;
        if(!p(1))co_return hr::invalid_pointer;
        const auto wanted_desc=read_app_desc(o,p(1),check);
        if(server!=((wanted_desc.flags&dp::session_flag::client_server)!=0))co_return hr::invalid_param;
        if(!d(3) || !p(2) || d(3)>64)co_return hr::invalid_param;
        std::uint16_t port=0;
        for(std::uint32_t i=0;i<d(3);++i){
            const auto device=o.ptr(p(2)+std::uint64_t{i}*o.u());
            if(!device)co_return hr::invalid_device_address;
            const auto device_port_value=device_port(o,device);
            if(i==0)port=device_port_value;
        }
        const auto rc=eng.host(wanted_desc,port,p(6));
        if(rc)co_return rc;
        // 等本機玩家的 CREATE_PLAYER 處理完
        const auto self=co_await current_thread(o);
        (void)co_await kick(o);
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(obj->engine==engine && !obj->ready.contains(eng.local_id) && std::chrono::steady_clock::now()<until){
            if(engine->active())(void)engine->pump();
            const bool did=inline_delivery(o.st.pool,self)?co_await deliver_inline(o,obj,self):false;
            if(!did)(void)co_await api(o,"kernel32.dll","Sleep",{1});
        }
        if(obj->lobby_app)lobby_status(o,*obj,session_connected);
        co_return hr::ok;
    }
    if(name=="GetLocalHostAddresses"){
        const auto flags=d(3);
        if(flags&~local_addresses_combined)co_return hr::invalid_flags;
        if(!connected(eng))co_return hr::no_connection;
        if(!hosting(eng))co_return hr::not_host;
        std::vector<std::string> urls;
        for(const auto& adapter:dp::adapters()){
            urls.push_back(dp::tcpip_url(dp::Addr{adapter.ip,eng.game_port()},adapter.guid));
            if(flags&local_addresses_combined)break;
        }
        co_return write_addresses(o,urls,p(1),p(2));
    }
    if(name=="SetApplicationDesc"){
        if(!p(1))co_return hr::invalid_pointer;
        if(d(2))co_return hr::invalid_flags;
        co_return eng.set_app_desc(read_app_desc(o,p(1),check));
    }
    if(name=="CreateGroup"){
        const auto flags=d(5);const bool sync=flags&op_sync;
        if(flags&~op_sync)co_return hr::invalid_flags;
        if(!p(1))co_return hr::invalid_pointer;
        const auto info=read_info(o,p(1),check);
        if(info.object_flags&~dp::group_autodestruct)co_return hr::invalid_flags;
        async_args(o,p(4),sync,false);
        std::uint64_t handle=0;
        const auto rc=eng.create_group(info.name,info.data,info.object_flags,p(2),p(3),sync,handle);
        co_return co_await finish(o,obj,rc,handle,sync,p(4));
    }
    if(name=="DestroyGroup"){
        const auto flags=d(4);const bool sync=flags&op_sync;
        if(flags&~op_sync)co_return hr::invalid_flags;
        async_args(o,p(3),sync,false);
        std::uint64_t handle=0;
        const auto rc=eng.destroy_group(d(1),p(2),sync,handle);
        co_return co_await finish(o,obj,rc,handle,sync,p(3));
    }
    if(name=="AddPlayerToGroup" || name=="RemovePlayerFromGroup"){
        const auto flags=d(5);const bool sync=flags&op_sync;
        if(flags&~op_sync)co_return hr::invalid_flags;
        async_args(o,p(4),sync,false);
        std::uint64_t handle=0;
        const auto rc=name=="AddPlayerToGroup"?eng.add_to_group(d(1),d(2),p(3),sync,handle):eng.remove_from_group(d(1),d(2),p(3),sync,handle);
        co_return co_await finish(o,obj,rc,handle,sync,p(4));
    }
    if(name=="SetGroupInfo"){
        const auto flags=d(5);const bool sync=flags&op_sync;
        if(flags&~op_sync)co_return hr::invalid_flags;
        if(!d(1))co_return hr::invalid_group;
        if(!p(2))co_return hr::invalid_pointer;
        const auto info=read_info(o,p(2),check);
        async_args(o,p(4),sync,false);
        std::uint64_t handle=0;
        const auto rc=eng.set_info(d(1),info.name,info.data,info.flags,p(3),sync,handle);
        co_return co_await finish(o,obj,rc,handle,sync,p(4));
    }
    if(name=="EnumPlayersAndGroups"){
        const auto flags=d(3);
        if(!flags || (flags&~(enum_players|enum_groups)))co_return hr::invalid_flags;
        if(!connected(eng))co_return hr::no_connection;
        std::vector<std::uint32_t> ids;
        for(const auto& [id,entry]:eng.table)
            if(entry.indicated && (entry.group()?(flags&enum_groups):(flags&enum_players)))ids.push_back(id);
        co_return id_list(o,ids,p(1),p(2));
    }
    if(name=="EnumGroupMembers"){
        if(d(4))co_return hr::invalid_flags;
        if(!connected(eng))co_return hr::no_connection;
        const auto* g=eng.player(d(1));
        if(!g || !g->group() || !g->indicated)co_return hr::invalid_group;
        std::vector<std::uint32_t> ids;
        for(const auto id:g->members)if(const auto* member=eng.player(id);member && member->indicated)ids.push_back(id);
        co_return id_list(o,ids,p(2),p(3));
    }
    if(name=="DestroyPeer" || name=="DestroyClient"){
        if(d(4))co_return hr::invalid_flags;
        co_return eng.destroy_player(d(1),o.data(p(2),d(3)));
    }
    if(name=="GetPlayerContext" || name=="GetGroupContext"){
        const bool group=name=="GetGroupContext";
        if(!p(2))co_return hr::invalid_pointer;
        o.put(p(2),0);
        if(d(3))co_return hr::invalid_flags;
        const auto* who=eng.player(d(1));
        if(!who || who->group()!=group)co_return group?hr::invalid_group:hr::invalid_player;
        if(group){
            const auto it=obj->group_ctx.find(d(1));if(it==obj->group_ctx.end())co_return hr::not_ready;
            o.put(p(2),it->second);
        }else{
            if(!obj->ready.contains(d(1)))co_return hr::not_ready;
            o.put(p(2),context_of(obj->player_ctx,d(1)));
        }
        co_return hr::ok;
    }
    if(name=="TerminateSession" && peer){
        if(d(3))co_return hr::invalid_flags;
        co_return eng.terminate_session(o.data(p(1),d(2)));
    }
    co_return hr::unsupported;
}

// ── IDirectPlay8ThreadPool ──
Task<std::uint32_t> pool_call(Ops& o,std::shared_ptr<NetObject> obj,std::uint64_t block,std::string_view name,std::vector<std::uint64_t> a){
    const auto p=[&](std::size_t i)->std::uint64_t{return i<a.size()?a[i]&o.mask():0;};
    const auto d=[&](std::size_t i)->std::uint32_t{return i<a.size()?static_cast<std::uint32_t>(a[i]):0U;};
    auto& pool=o.st.pool;
    if(name=="Initialize"){
        if(obj->initialized || pool.pool_object)co_return hr::already_initialized;
        if(!p(2))co_return hr::invalid_param;
        if(d(3)&~init_disable_param)co_return hr::invalid_flags;
        obj->handler=p(2);obj->user=p(1);obj->init_flags=d(3);obj->initialized=true;pool.pool_object=block;
        (void)co_await ensure_threads(o);
        co_return hr::ok;
    }
    if(!obj->initialized)co_return hr::uninitialized;
    const auto self=co_await current_thread(o);
    if(name=="Close"){
        if(d(1))co_return hr::invalid_flags;
        if(pool_thread(pool,self) || pool.dowork_thread)co_return hr::not_allowed;
        obj->closing=true;
        (void)co_await destroy_threads(o,obj,self);
        obj->initialized=obj->closing=false;obj->handler=0;
        if(pool.pool_object==block)pool.pool_object=0;
        co_return hr::ok;
    }
    (void)co_await ensure_cpus(o);
    if(name=="GetThreadCount"){
        if(!p(2))co_return hr::invalid_pointer;
        if(d(3))co_return hr::invalid_flags;
        const auto cpu=d(1);
        if(cpu==0xFFFFFFFFU)o.put32(p(2),total_target(pool));
        else if(cpu<pool.cpus)o.put32(p(2),thread_target(pool,cpu));
        else co_return hr::invalid_param;
        co_return hr::ok;
    }
    if(name=="SetThreadCount"){
        const auto cpu=d(1),count=d(2);
        if(d(3))co_return hr::invalid_flags;
        if(cpu!=0xFFFFFFFFU && cpu>=pool.cpus)co_return hr::invalid_param;
        if(pool_thread(pool,self) || pool.dowork_thread)co_return hr::not_allowed;
        std::vector<std::uint32_t> next(pool.cpus,0);
        for(std::uint32_t i=0;i<pool.cpus;++i)next[i]=thread_target(pool,i);
        if(cpu==0xFFFFFFFFU)for(std::uint32_t i=0;i<pool.cpus;++i)next[i]=count/pool.cpus+(i<count%pool.cpus?1U:0U);
        else next[cpu]=count;
        std::uint32_t total=0;for(const auto n:next)total+=n;
        if(total>thread_limit)co_return hr::invalid_param;
        pool.per_cpu=std::move(next);pool.user_set=true;
        (void)co_await kick(o);
        // 減少時等多出的執行緒結束（最多 10 秒）
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        for(;;){
            const bool excess=std::any_of(pool.threads.begin(),pool.threads.end(),[&](const auto& e){return !wanted(o.st,e.first);});
            if(!excess || std::chrono::steady_clock::now()>=until)break;
            (void)co_await kick(o);
            (void)co_await api(o,"kernel32.dll","Sleep",{1});
        }
        (void)co_await ensure_threads(o);
        co_return hr::ok;
    }
    if(name=="DoWork"){
        if(d(2))co_return hr::invalid_flags;
        if(total_target(pool) || !pool.threads.empty())co_return hr::not_ready;
        if(pool.dowork_thread)co_return hr::not_allowed;
        pool.dowork_thread=self;
        struct Reset {Pool& p;~Reset(){p.dowork_thread=0;}} reset{pool};
        const auto slice=d(1);
        const auto start=std::chrono::steady_clock::now();
        bool more=false;
        for(;;){
            pump_all(o.st);
            bool did=false;
            for(const auto& item:snapshot(o.st))did=co_await deliver_one(o,item,self) || did;
            more=std::any_of(o.st.objects.begin(),o.st.objects.end(),[](const auto& e){return pending_events(*e.second);});
            if(!did || !more || slice==0)break;
            if(slice!=0xFFFFFFFFU && std::chrono::steady_clock::now()-start>=std::chrono::milliseconds(slice))break;
        }
        co_return more?hr::pending:hr::ok;
    }
    co_return hr::unsupported;
}

// ── IDirectPlay8NATResolver ──
std::optional<NatSocket> open_udp(const std::array<std::uint8_t,4>& ip,std::uint16_t port){
    const int fd=::socket(AF_INET,SOCK_DGRAM,0);
    if(fd<0)return std::nullopt;
    auto socket=std::make_shared<dp::Socket>(fd);
    (void)::fcntl(fd,F_SETFD,FD_CLOEXEC);
    const int flags=::fcntl(fd,F_GETFL,0);
    if(flags<0 || ::fcntl(fd,F_SETFL,flags|O_NONBLOCK)!=0)return std::nullopt;
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(port);std::memcpy(&address.sin_addr,ip.data(),4);
    if(::bind(fd,reinterpret_cast<const sockaddr*>(&address),static_cast<socklen_t>(sizeof address))!=0)return std::nullopt;
    socklen_t length=static_cast<socklen_t>(sizeof address);
    if(::getsockname(fd,reinterpret_cast<sockaddr*>(&address),&length)!=0)return std::nullopt;
    NatSocket out;out.socket=std::move(socket);std::memcpy(out.bound.ip.data(),&address.sin_addr,4);out.bound.port=ntohs(address.sin_port);
    return out;
}
void drain_udp(int fd){
    std::array<std::uint8_t,2048> buffer{};
    for(int i=0;i<256;++i)if(::recv(fd,buffer.data(),buffer.size(),MSG_DONTWAIT)<0)break;
}
Task<std::uint32_t> nat_call(Ops& o,std::shared_ptr<NetObject> obj,std::string_view name,std::vector<std::uint64_t> a){
    const auto p=[&](std::size_t i)->std::uint64_t{return i<a.size()?a[i]&o.mask():0;};
    const auto d=[&](std::size_t i)->std::uint32_t{return i<a.size()?static_cast<std::uint32_t>(a[i]):0U;};
    if(name=="Initialize"){
        if(obj->initialized)co_return hr::already_initialized;
        if(!p(2))co_return hr::invalid_param;
        if(d(3)&~init_disable_param)co_return hr::invalid_flags;
        obj->handler=p(2);obj->user=p(1);obj->init_flags=d(3);obj->initialized=true;
        (void)co_await ensure_threads(o);
        co_return hr::ok;
    }
    if(!obj->initialized)co_return hr::uninitialized;
    if(name=="Start"){
        if(d(3))co_return hr::invalid_flags;
        if(obj->nat_started)co_return hr::already_initialized;
        if(!p(1) || !d(2) || d(2)>64)co_return hr::invalid_param;
        if(!o.external_io)co_return hr::generic;
        std::vector<NatSocket> sockets;
        for(std::uint32_t i=0;i<d(2);++i){
            const auto device=o.ptr(p(1)+std::uint64_t{i}*o.u());
            const auto parts=address_parts(o,device,hr::invalid_device_address,hr::invalid_device_address);
            if(!parts)co_return hr::invalid_device_address;
            std::array<std::uint8_t,4> ip{};
            if(parts->hostname && !parts->hostname->empty()){
                const auto parsed=dp::parse_ipv4(*parts->hostname);if(!parsed)co_return hr::invalid_device_address;
                ip=*parsed;
            }
            auto socket=open_udp(ip,parts->port.value_or(0));
            if(!socket)co_return hr::invalid_device_address;
            sockets.push_back(std::move(*socket));
        }
        obj->nat=std::move(sockets);obj->nat_started=true;
        co_return hr::ok;
    }
    if(name=="Close"){
        if(d(1))co_return hr::invalid_flags;
        const auto self=co_await current_thread(o);
        if(obj->depth && obj->busy_thread==self)co_return hr::not_allowed;
        obj->closing=true;
        (void)co_await destroy_threads(o,obj,self);
        close_nat(*obj);
        obj->initialized=obj->closing=false;obj->handler=0;
        co_return hr::ok;
    }
    if(name=="EnumDevices"){
        if(d(4))co_return hr::invalid_flags;
        co_return write_sp_list(o,adapter_list(),p(1),p(2),p(3));
    }
    if(name=="GetAddresses"){
        if(d(3)&~1U)co_return hr::invalid_flags;  // DPNNATRESOLVERGETADDRESSES_ALL? 不影響：一律回傳全部
        if(!obj->nat_started)co_return hr::not_ready;
        std::vector<std::string> urls;
        for(const auto& s:obj->nat){
            if(s.bound.ip!=std::array<std::uint8_t,4>{})urls.push_back(dp::tcpip_url(s.bound,dp::adapter_guid(s.bound.ip)));
            else for(const auto& adapter:dp::adapters())urls.push_back(dp::tcpip_url(dp::Addr{adapter.ip,s.bound.port},adapter.guid));
        }
        co_return write_addresses(o,urls,p(1),p(2));
    }
    co_return hr::unsupported;
}

// ── 匯出與類別工廠 ──
Task<std::uint32_t> export_call(Ops& o,std::string_view name,const std::vector<std::uint64_t>& a){
    const auto p=[&](std::size_t i)->std::uint64_t{return i<a.size()?a[i]&o.mask():0;};
    if(name=="DllCanUnloadNow")co_return o.st.locks || !o.st.objects.empty() || !o.st.factories.empty()?s_false:hr::ok;
    if(name=="DllGetClassObject"){
        if(!p(2))co_return hr::invalid_pointer;
        o.put(p(2),0);
        if(!p(0) || !p(1))co_return hr::invalid_pointer;
        const auto clsid=o.guid(p(0));
        std::optional<std::size_t> index;
        for(std::size_t i=0;i<class_info.size();++i)if(dpnet_classes::classes[i].id==clsid)index=i;
        if(!index)co_return class_e_classnotavailable;
        const auto iid=o.guid(p(1));
        if(iid!=iid_class_factory && iid!=iid_unknown)co_return hr::no_interface;
        if(o.st.factories.size()>=object_limit)co_return hr::out_of_memory;
        const auto table=o.vtable("internal-dpnet-factory");if(!table)co_return hr::out_of_memory;
        const auto block=o.heap(o.u());if(!block)co_return hr::out_of_memory;
        o.put(block,table);o.st.factories.emplace(block,std::pair{*index,1U});
        o.put(p(2),block);
        co_return hr::ok;
    }
    // DirectPlay8Create(pcIID, ppvInterface, pUnknown)／DirectPlay8LobbyCreate
    if(!p(1))co_return hr::invalid_pointer;
    o.put(p(1),0);
    if(p(2))co_return class_e_noaggregation;
    if(!p(0))co_return hr::invalid_param;
    const auto kind=kind_of_iid(o.guid(p(0)));
    if(!kind)co_return hr::no_interface;
    o.put(p(1),create_object(o,*kind));
    co_return hr::ok;
}
Task<std::uint32_t> factory_call(Ops& o,std::string_view name,const std::vector<std::uint64_t>& a){
    const auto p=[&](std::size_t i)->std::uint64_t{return i<a.size()?a[i]&o.mask():0;};
    const auto block=p(0);
    const auto it=o.st.factories.find(block);if(it==o.st.factories.end())co_return hr::invalid_object;
    auto& [index,refs]=it->second;
    if(name=="QueryInterface"){
        if(!p(2))co_return hr::invalid_pointer;
        o.put(p(2),0);
        if(!p(1))co_return hr::invalid_pointer;
        const auto iid=o.guid(p(1));
        if(iid!=iid_unknown && iid!=iid_class_factory)co_return hr::no_interface;
        ++refs;o.put(p(2),block);co_return hr::ok;
    }
    if(name=="AddRef")co_return ++refs;
    if(name=="Release"){
        if(--refs)co_return refs;
        o.st.factories.erase(it);o.release_heap(block);co_return 0;
    }
    if(name=="LockServer"){
        if(static_cast<std::uint32_t>(a.size()>1?a[1]:0))++o.st.locks;else if(o.st.locks)--o.st.locks;
        co_return hr::ok;
    }
    if(name=="CreateInstance"){
        if(!p(3))co_return hr::invalid_pointer;
        o.put(p(3),0);
        if(p(1))co_return class_e_noaggregation;
        if(!p(2))co_return hr::invalid_pointer;
        const auto kind=class_info[index].kind;
        const auto iid=o.guid(p(2));
        if(iid!=iid_unknown && iid!=info_of(kind).iid)co_return hr::no_interface;
        o.put(p(3),create_object(o,kind));
        co_return hr::ok;
    }
    co_return hr::unsupported;
}

Task<std::uint32_t> dpnet_call(Ops& o,std::string_view family,std::string_view name,std::vector<std::uint64_t> a){
    std::uint32_t result=0;std::optional<std::uint32_t> error;std::shared_ptr<NetObject> obj;
    try{
        if(family=="dpnet.dll" || family=="dpnlobby.dll")result=co_await export_call(o,name,a);
        else if(family=="internal-dpnet-factory")result=co_await factory_call(o,name,a);
        else{
            const auto block=a.empty()?0:a[0]&o.mask();
            const auto it=o.st.objects.find(block);if(it==o.st.objects.end())fail(hr::invalid_object);
            obj=it->second;
            if(name=="QueryInterface")result=query(o,*obj,block,a.size()>1?a[1]&o.mask():0,a.size()>2?a[2]&o.mask():0,obj->refs);
            else if(name=="AddRef")result=++obj->refs;
            else if(name=="Release")result=co_await release(o,block);
            else if(net_kind(obj->kind))result=co_await net_call(o,obj,name,std::move(a));
            else if(obj->kind==Kind::pool)result=co_await pool_call(o,obj,block,name,std::move(a));
            else if(obj->kind==Kind::nat)result=co_await nat_call(o,obj,name,std::move(a));
            else result=co_await lobby_call(o,obj,name,std::move(a));
        }
    }
    catch(const Failure& f){error=f.code;}
    catch(const MemoryFault&){error=hr::invalid_pointer;}
    catch(const std::bad_alloc&){error=hr::out_of_memory;}
    catch(const std::length_error&){error=hr::invalid_param;}
    if(obj && pending_events(*obj))(void)co_await kick(o);
    co_return error?*error:result;
}

template<class Objects> void signal_wait_event(Objects& objects,std::uint64_t handle){
    if(!handle)return;
    const auto w=objects.find(handle);
    if(w!=objects.end() && w->second.kind==WaitObject::Kind::Event)w->second.set_signal(true);
}
std::optional<std::u16string> registry_string(const RegistryValue* value){
    if(!value || (value->type!=1 && value->type!=2))return std::nullopt;
    std::u16string text;
    for(std::size_t i=0;i+1<value->bytes.size();i+=2){const auto c=static_cast<char16_t>(value->bytes[i]|(value->bytes[i+1]<<8));if(!c)break;text.push_back(c);}
    return text;
}
constexpr std::u16string_view applications_path=u"\x02\\SOFTWARE\\Microsoft\\DirectPlay8\\Applications";

#include "dpnet_lobby.inc"
} // namespace

std::span<const WindowsServiceDescriptor> dpnet_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"dpnet.dll","DirectPlay8Create",3},{"dpnet.dll","DllCanUnloadNow",0},{"dpnet.dll","DllGetClassObject",3},
        {"dpnet.dll","DllRegisterServer",0},{"dpnet.dll","DllUnregisterServer",0},
        {"dpnlobby.dll","DirectPlay8LobbyCreate",3},
        // IClassFactory
        {"internal-dpnet-factory","QueryInterface",3},{"internal-dpnet-factory","AddRef",1},{"internal-dpnet-factory","Release",1},
        {"internal-dpnet-factory","CreateInstance",4},{"internal-dpnet-factory","LockServer",2},
        // IDirectPlay8Peer
        {"internal-dpnet-peer","QueryInterface",3},{"internal-dpnet-peer","AddRef",1},{"internal-dpnet-peer","Release",1},
        {"internal-dpnet-peer","Initialize",4},{"internal-dpnet-peer","EnumServiceProviders",7},{"internal-dpnet-peer","CancelAsyncOperation",3},
        {"internal-dpnet-peer","Connect",12},{"internal-dpnet-peer","SendTo",8},{"internal-dpnet-peer","GetSendQueueInfo",5},
        {"internal-dpnet-peer","Host",8},{"internal-dpnet-peer","GetApplicationDesc",4},{"internal-dpnet-peer","SetApplicationDesc",3},
        {"internal-dpnet-peer","CreateGroup",6},{"internal-dpnet-peer","DestroyGroup",5},{"internal-dpnet-peer","AddPlayerToGroup",6},
        {"internal-dpnet-peer","RemovePlayerFromGroup",6},{"internal-dpnet-peer","SetGroupInfo",6},{"internal-dpnet-peer","GetGroupInfo",5},
        {"internal-dpnet-peer","EnumPlayersAndGroups",4},{"internal-dpnet-peer","EnumGroupMembers",5},{"internal-dpnet-peer","SetPeerInfo",5},
        {"internal-dpnet-peer","GetPeerInfo",5},{"internal-dpnet-peer","GetPeerAddress",4},{"internal-dpnet-peer","GetLocalHostAddresses",4},
        {"internal-dpnet-peer","Close",2},{"internal-dpnet-peer","EnumHosts",12},{"internal-dpnet-peer","DestroyPeer",5},
        {"internal-dpnet-peer","ReturnBuffer",3},{"internal-dpnet-peer","GetPlayerContext",4},{"internal-dpnet-peer","GetGroupContext",4},
        {"internal-dpnet-peer","GetCaps",3},{"internal-dpnet-peer","SetCaps",3},{"internal-dpnet-peer","SetSPCaps",4},
        {"internal-dpnet-peer","GetSPCaps",4},{"internal-dpnet-peer","GetConnectionInfo",4},{"internal-dpnet-peer","RegisterLobby",4},
        {"internal-dpnet-peer","TerminateSession",4},
        // IDirectPlay8Client
        {"internal-dpnet-client","QueryInterface",3},{"internal-dpnet-client","AddRef",1},{"internal-dpnet-client","Release",1},
        {"internal-dpnet-client","Initialize",4},{"internal-dpnet-client","EnumServiceProviders",7},{"internal-dpnet-client","EnumHosts",12},
        {"internal-dpnet-client","CancelAsyncOperation",3},{"internal-dpnet-client","Connect",11},{"internal-dpnet-client","Send",7},
        {"internal-dpnet-client","GetSendQueueInfo",4},{"internal-dpnet-client","GetApplicationDesc",4},{"internal-dpnet-client","SetClientInfo",5},
        {"internal-dpnet-client","GetServerInfo",4},{"internal-dpnet-client","GetServerAddress",3},{"internal-dpnet-client","Close",2},
        {"internal-dpnet-client","ReturnBuffer",3},{"internal-dpnet-client","GetCaps",3},{"internal-dpnet-client","SetCaps",3},
        {"internal-dpnet-client","SetSPCaps",4},{"internal-dpnet-client","GetSPCaps",4},{"internal-dpnet-client","GetConnectionInfo",3},
        {"internal-dpnet-client","RegisterLobby",4},
        // IDirectPlay8Server
        {"internal-dpnet-server","QueryInterface",3},{"internal-dpnet-server","AddRef",1},{"internal-dpnet-server","Release",1},
        {"internal-dpnet-server","Initialize",4},{"internal-dpnet-server","EnumServiceProviders",7},{"internal-dpnet-server","CancelAsyncOperation",3},
        {"internal-dpnet-server","GetSendQueueInfo",5},{"internal-dpnet-server","GetApplicationDesc",4},{"internal-dpnet-server","SetServerInfo",5},
        {"internal-dpnet-server","GetClientInfo",5},{"internal-dpnet-server","GetClientAddress",4},{"internal-dpnet-server","GetLocalHostAddresses",4},
        {"internal-dpnet-server","SetApplicationDesc",3},{"internal-dpnet-server","Host",8},{"internal-dpnet-server","SendTo",8},
        {"internal-dpnet-server","CreateGroup",6},{"internal-dpnet-server","DestroyGroup",5},{"internal-dpnet-server","AddPlayerToGroup",6},
        {"internal-dpnet-server","RemovePlayerFromGroup",6},{"internal-dpnet-server","SetGroupInfo",6},{"internal-dpnet-server","GetGroupInfo",5},
        {"internal-dpnet-server","EnumPlayersAndGroups",4},{"internal-dpnet-server","EnumGroupMembers",5},{"internal-dpnet-server","Close",2},
        {"internal-dpnet-server","DestroyClient",5},{"internal-dpnet-server","ReturnBuffer",3},{"internal-dpnet-server","GetPlayerContext",4},
        {"internal-dpnet-server","GetGroupContext",4},{"internal-dpnet-server","GetCaps",3},{"internal-dpnet-server","SetCaps",3},
        {"internal-dpnet-server","SetSPCaps",4},{"internal-dpnet-server","GetSPCaps",4},{"internal-dpnet-server","GetConnectionInfo",4},
        {"internal-dpnet-server","RegisterLobby",4},
        // IDirectPlay8ThreadPool
        {"internal-dpnet-threadpool","QueryInterface",3},{"internal-dpnet-threadpool","AddRef",1},{"internal-dpnet-threadpool","Release",1},
        {"internal-dpnet-threadpool","Initialize",4},{"internal-dpnet-threadpool","Close",2},{"internal-dpnet-threadpool","GetThreadCount",4},
        {"internal-dpnet-threadpool","SetThreadCount",4},{"internal-dpnet-threadpool","DoWork",3},
        // IDirectPlay8NATResolver
        {"internal-dpnet-nat","QueryInterface",3},{"internal-dpnet-nat","AddRef",1},{"internal-dpnet-nat","Release",1},
        {"internal-dpnet-nat","Initialize",4},{"internal-dpnet-nat","Start",4},{"internal-dpnet-nat","Close",2},
        {"internal-dpnet-nat","EnumDevices",5},{"internal-dpnet-nat","GetAddresses",4},
        // IDirectPlay8LobbiedApplication
        {"internal-dpnet-lobbied","QueryInterface",3},{"internal-dpnet-lobbied","AddRef",1},{"internal-dpnet-lobbied","Release",1},
        {"internal-dpnet-lobbied","Initialize",5},{"internal-dpnet-lobbied","RegisterProgram",3},{"internal-dpnet-lobbied","UnRegisterProgram",3},
        {"internal-dpnet-lobbied","Send",5},{"internal-dpnet-lobbied","SetAppAvailable",3},{"internal-dpnet-lobbied","UpdateStatus",4},
        {"internal-dpnet-lobbied","Close",2},{"internal-dpnet-lobbied","GetConnectionSettings",5},{"internal-dpnet-lobbied","SetConnectionSettings",4},
        // IDirectPlay8LobbyClient
        {"internal-dpnet-lobbyclient","QueryInterface",3},{"internal-dpnet-lobbyclient","AddRef",1},{"internal-dpnet-lobbyclient","Release",1},
        {"internal-dpnet-lobbyclient","Initialize",4},{"internal-dpnet-lobbyclient","EnumLocalPrograms",6},
        {"internal-dpnet-lobbyclient","ConnectApplication",6},{"internal-dpnet-lobbyclient","Send",5},
        {"internal-dpnet-lobbyclient","ReleaseApplication",3},{"internal-dpnet-lobbyclient","Close",2},
        {"internal-dpnet-lobbyclient","GetConnectionSettings",5},{"internal-dpnet-lobbyclient","SetConnectionSettings",4},
        // 集區執行緒（CreateThread 的進入點，參數為 slot）
        {"internal-dpnet-thread","Run",1},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_dpnet(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!dpnet_)dpnet_=std::make_shared<DpnetState>();
    if(service.family==std::string_view{"dpnet.dll"} && (service.symbol==std::string_view{"DllRegisterServer"} ||
                                                       service.symbol==std::string_view{"DllUnregisterServer"})){
        const WindowsCall call(state,memory,service);
        if(!runtime_.network.external_io && !registry_file_.empty())throw HostCallFault("比較模式不寫入持久 COM 登錄");
        const auto result=com_registry::update(runtime_.registry,registry_file_,registry_store_cache_,registry_view(0,x86_),
            std::span<const com_registry::ClassEntry>(dpnet_classes::classes),u"dpnet.dll",service.symbol==std::string_view{"DllUnregisterServer"},
            runtime_.system_filetime());
        if((result.error&0x80000000U)==0)for(const auto& path:result.changed)poll_registry_notifications(true,path,5);
        call.return_to(state,result.error);
        return std::nullopt;
    }
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(gs,m,service);
        const bool x86=x86_;const unsigned unit=x86?4U:8U;
        const auto holder=dpnet_;
        LobbyHost lobby_host;
        lobby_host.directory=[this]()->std::string{try{return mapping_session();}catch(const std::exception&){return {};}};
        lobby_host.pid=process_id();
        lobby_host.apps=[this]()->std::vector<Dp8App>{
            std::vector<Dp8App> out;
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error)return out;
            const auto prefix=registry_direct::folded(registry_view_path(std::u16string(applications_path),registry_view(0,x86_)))+u"\\";
            const auto& registry=runtime_.registry;
            for(auto it=registry.keys.lower_bound(prefix);it!=registry.keys.end() && it->first.starts_with(prefix) && out.size()<4096;++it){
                if(it->first.find(u'\\',prefix.size())!=std::u16string::npos)continue;
                const auto text=[&](std::u16string_view value){return registry_string(registry_direct::find_value(registry,it->first,value));};
                const auto id=text(u"GUID");if(!id)continue;
                const auto parsed=parse_windows_guid(*id,true);if(!parsed)continue;
                Dp8App app;app.guid=*parsed;app.name=text(u"ApplicationName").value_or(u"");
                app.command=text(u"CommandLine");app.directory=text(u"CurrentDirectory");app.description=text(u"Description");
                app.file=text(u"ExecutableFilename");app.path=text(u"ExecutablePath");
                app.launcher_file=text(u"LauncherFilename");app.launcher_path=text(u"LauncherPath");
                out.push_back(std::move(app));
            }
            return out;
        };
        lobby_host.update=[this](const Dp8App& app,bool remove)->std::uint32_t{
            const auto base=registry_view_path(std::u16string(applications_path),registry_view(0,x86_));
            const auto canonical=registry_direct::folded(base);
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_);
            if(transaction.error)return hr::generic;
            const auto before=runtime_.registry;
            const auto key=base+u"\\"+windows_guid_text(app.guid);
            const auto folded=registry_direct::folded(key);
            if(remove){
                if(!runtime_.registry.keys.contains(folded)){transaction.unchanged();return hr::not_registered;}
                registry_direct::erase_tree(runtime_.registry,folded);
            }else{
                const auto now=runtime_.system_filetime();
                if(runtime_.registry.keys.contains(folded))registry_direct::erase_tree(runtime_.registry,folded);
                registry_direct::ensure_key(runtime_.registry,key,now);
                const auto put=[&](std::u16string_view value_name,const std::optional<std::u16string>& text){
                    if(text)registry_direct::put_value(runtime_.registry,key,value_name,1,registry_direct::string_bytes(*text),now);
                };
                put(u"GUID",windows_guid_text(app.guid));put(u"ApplicationName",app.name);put(u"CommandLine",app.command);
                put(u"CurrentDirectory",app.directory);put(u"Description",app.description);put(u"ExecutableFilename",app.file);
                put(u"ExecutablePath",app.path);put(u"LauncherFilename",app.launcher_file);put(u"LauncherPath",app.launcher_path);
            }
            if(runtime_.registry.keys.size()>65536 || runtime_.registry.bytes>64*1024*1024){runtime_.registry=before;transaction.unchanged();return hr::out_of_memory;}
            if(transaction.commit()){runtime_.registry=before;return hr::generic;}
            poll_registry_notifications(true,canonical,5);
            return hr::ok;
        };
        Ops o{*holder,m,x86,runtime_.network.external_io,
            [this](std::string_view dll,std::string_view symbol){const auto stub=host_service_stub(dll,symbol);return stub.value?stub.value:resolve(dll,symbol).value;},
            [this](std::string_view family,std::string_view symbol){return resolve(family,symbol).value;},
            [this,&m](std::uint64_t size){return allocate_heap(m,size);},
            [this,&gs,&m](std::uint64_t block){if(block)(void)free_heap(m,block,gs);},
            [this,&m,unit,holder](std::string_view kind)->std::uint64_t{
                if(const auto found=holder->vtables.find(std::string(kind));found!=holder->vtables.end())return found->second;
                std::vector<std::string_view> methods;
                for(const auto& row:dpnet_service_descriptors())if(row.family==kind)methods.push_back(row.symbol);
                const auto table=runtime_allocate(m,Bytes(methods.size()*unit,0));if(!table)return 0;
                for(std::size_t i=0;i<methods.size();++i)m.store(GuestAddress{table+i*unit},static_cast<std::uint8_t>(unit*8),resolve(kind,methods[i]).value);
                holder->vtables.emplace(std::string(kind),table);
                return table;},
            [this,&m](const std::string& url)->std::uint64_t{return dpnaddr_from_url(m,utf8_to_utf16_lossy(url));},
            [this](std::uint64_t pointer){return dpnaddr_url_of(pointer);},
            [this,&gs,&m](std::uint64_t pointer){dpnaddr_release(gs,m,pointer);},
            std::move(lobby_host)};
        std::vector<std::uint64_t> a;for(unsigned i=0;i<service.arguments;++i)a.push_back(call(i));
        std::uint64_t result=0;
        if(service.family==std::string_view{"internal-dpnet-thread"})(void)co_await run_thread(o,static_cast<std::uint32_t>(a[0]));
        else result=co_await dpnet_call(o,service.family,service.symbol,std::move(a));
        call.return_to(gs,result);
        co_return std::nullopt;
    });
}

bool WindowsServices::dpnet_waiting()const{
    if(!dpnet_)return false;
    if(!dpnet_->retiring.empty())return true;
    for(const auto& [block,obj]:dpnet_->objects){
        if(obj->engine && (obj->engine->active() || !obj->engine->events.empty()))return true;
        if(obj->nat_started || (obj->lobby && obj->initialized))return true;
    }
    return false;
}

// 收送所有引擎、結束關閉中的引擎、排空 NAT 解析器的 socket，並檢查大廳紀錄；有待遞送的事件時喚醒集區執行緒
void WindowsServices::poll_dpnet(GuestMemory& memory){
    (void)memory;
    if(!dpnet_)return;
    auto& s=*dpnet_;
    bool pending=false;
    for(const auto& [block,obj]:s.objects){
        if(obj->engine && obj->engine->active())(void)obj->engine->pump();
        for(const auto& socket:obj->nat)drain_udp(socket.socket->fd);
        if(pending_events(*obj))pending=true;
    }
    for(std::size_t i=0;i<s.retiring.size();){
        auto& e=*s.retiring[i];
        if(e.active())(void)e.pump();
        e.events.clear();
        if(e.active())++i;
        else s.retiring.erase(s.retiring.begin()+static_cast<std::ptrdiff_t>(i));
    }
    if(s.objects.empty())return;
    std::string directory;
    for(const auto& [block,obj]:s.objects)
        if(obj->lobby && obj->initialized){
            try{directory=mapping_session();}catch(const std::exception&){directory.clear();}
            break;
        }
    if(!directory.empty() && lobby_poll(s,directory,process_id()))pending=true;
    if(pending)signal_wait_event(runtime_.wait_objects,s.pool.wake);
}

} // namespace x64arm
