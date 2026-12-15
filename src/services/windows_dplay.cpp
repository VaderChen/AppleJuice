// dplayx.dll／dplay.dll：DirectPlay 4（DirectPlayCreate、DirectPlayEnumerateA／W、DirectPlayLobbyCreateA／W、類別工廠與
// DllRegisterServer）、IDirectPlay（DirectX 3）、IDirectPlay2／3／4 的 A／W 版與 IDirectPlayLobby／2／3 的 A／W 版。
// - 網路：只提供 TCP/IP 服務提供者（DPSPGUID_TCPIP），以宿主 socket 實作 [MC-DPL4CS]（dplay_session.cpp），可與
//   Windows 的 DirectPlay 互通。IPX、數據機與序列埠服務提供者回 DPERR_UNAVAILABLE。比較模式（不允許外部 I/O）下
//   開啟與列舉工作階段回 DPERR_UNAVAILABLE。
// - 訊息：引擎在呼叫 Receive／GetMessageCount 時與排程器輪詢（poll_dplay）時收送；本機玩家有新訊息時觸發其事件。
//   系統訊息只放一份，所有本機玩家都取得得到；DPRECEIVE_TOPLAYER 篩選時視為送給每個本機玩家。
// - 非同步傳送（DPSEND_ASYNC）一律立即完成：回 DPERR_PENDING 並排入 DPSYS_SENDCOMPLETE；送出佇列永遠是空的。
// - 安全工作階段（SSPI／CAPI 簽章與加密）、語音、群組擁有者與大廳伺服器工作階段（StartSession、群組連線設定）不支援。
// - 大廳：位址函式、應用程式登錄（HKLM\Software\Microsoft\DirectPlay\Applications）、RunApplication 啟動程式並傳遞連線設定、
//   大廳訊息與 Connect／ConnectEx。跨程序資料存在同一沙箱工作階段的宿主目錄（dplay_guest.inc 的 LobbyStore）。
//   被啟動程式結束的通知（DPLSYS_APPTERMINATED）要等該程式建立過大廳物件後才偵測得到。
// - IDirectPlay（DirectX 3）：v1 系統訊息只轉換新增／刪除玩家、群組成員與工作階段中斷，其他系統訊息經 v1 介面讀取時略過。
#include "x64arm/windows_services.hpp"
#include "x64arm/process_identity.hpp"
#include "x64arm/registry.hpp"
#include "x64arm/registry_store.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_guid.hpp"
#include "x64arm/windows_runtime.hpp"
#include "ansi_codepage.hpp"
#include "builtin_com_registry.hpp"
#include "dplay_classes.hpp"
#include "dplay_session.hpp"
#include "registry_direct_write.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#include <dirent.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace x64arm {
namespace {
using dplay::Bytes;using dplay::Clock;using dplay::Guid;using dplay::Name;using dplay::SessionDesc;
namespace hr=dplay::hr;
using namespace std::chrono_literals;
// 本機第一個啟用中、非 loopback 的 IPv4 介面位址；找不到時為 127.0.0.1（TCP/IP 服務提供者回報本機玩家位址用）
std::array<std::uint8_t,4> primary_ipv4(){
    std::array<std::uint8_t,4> out{127,0,0,1};
    ifaddrs* list=nullptr;if(::getifaddrs(&list)!=0)return out;
    for(const auto* item=list;item;item=item->ifa_next){
        if(!item->ifa_addr || item->ifa_addr->sa_family!=AF_INET)continue;
        if(!(item->ifa_flags&IFF_UP) || (item->ifa_flags&IFF_LOOPBACK))continue;
        const auto value=ntohl(reinterpret_cast<const sockaddr_in*>(item->ifa_addr)->sin_addr.s_addr);
        if(!value || (value>>24)==127)continue;
        out={static_cast<std::uint8_t>(value>>24),static_cast<std::uint8_t>(value>>16),static_cast<std::uint8_t>(value>>8),static_cast<std::uint8_t>(value)};
        break;
    }
    ::freeifaddrs(list);
    return out;
}
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
void need(bool ok,std::uint32_t code){if(!ok)fail(code);}
constexpr std::uint32_t s_false=1,e_pointer=0x80004003U,e_nointerface=0x80004002U,class_e_noaggregation=0x80040110U,
    class_e_classnotavailable=0x80040111U;
#include "dplay_guest.inc"

constexpr std::uint32_t open_join=1,open_create=2,open_return_status=0x80;
constexpr std::uint32_t enum_available=1,enum_all=2,enum_async=0x10,enum_stop_async=0x20,enum_password_required=0x40,enum_return_status=0x80;
constexpr std::uint32_t esc_timed_out=1;
constexpr std::uint32_t enum_local=8,enum_remote=0x10,enum_group=0x20,enum_session=0x80,enum_server_player=0x100,enum_spectator=0x200,
    enum_shortcut=0x400,enum_staging=0x800,enum_hidden=0x1000,enum_owner=0x2000;
constexpr std::uint32_t receive_all=1,receive_to_player=2,receive_from_player=4,receive_peek=8;
constexpr std::uint32_t send_guaranteed=1,send_high_priority=2,send_open_stream=8,send_close_stream=0x10,send_signed=0x20,send_encrypted=0x40,
    send_lobby_system=0x80,send_async=0x200,send_no_complete=0x400;
constexpr std::uint32_t data_local=1,data_guaranteed=2;
constexpr std::uint32_t player_caps_local=0x800; // DPPLAYERCAPS_LOCAL：GetPlayerCaps 查詢的是本機玩家
constexpr std::uint32_t caps_is_host=2,caps_guaranteed_optimized=0x20,caps_guaranteed_supported=0x40,caps_async_cancel=0x1000,
    caps_async_cancel_all=0x2000,caps_send_timeout=0x4000,caps_send_priority=0x8000,caps_async_supported=0x10000;
constexpr std::uint32_t connection_directplay=1,connection_lobby=2;
constexpr std::uint32_t queue_send=1,queue_receive=2;
constexpr std::uint32_t lmsg_system=1,lmsg_standard=2;
constexpr std::uint32_t lsys_settings_read=1,lsys_connect_failed=2,lsys_connect_succeeded=3,lsys_app_terminated=4,lsys_new_settings=10;
constexpr std::uint32_t lwait_cancel=1;
constexpr std::uint32_t player_type_group=0,player_type_player=1;
constexpr auto default_enum_timeout=1500ms;
constexpr auto async_session_lifetime=5s; // 非同步列舉：超過這段時間沒有回覆的工作階段自快取移除
constexpr std::uint32_t sp_version_major=6,sp_version_minor=0;
constexpr std::size_t max_data=std::size_t{1}<<20; // 玩家／群組資料與大廳訊息上限

enum Face:unsigned {face_v1=0,face_w=1,face_a=2,face_lobby_w=3,face_lobby_a=4,face_count=5};
constexpr std::array<std::string_view,face_count> face_family{"internal-dplay1","internal-dplay-w","internal-dplay-a","internal-dplobby-w","internal-dplobby-a"};

struct PlayObject {
    std::unique_ptr<dplay::Engine> engine;
    std::uint32_t refs{1};
    std::map<std::uint32_t,Guid> v1_sessions;std::uint32_t next_v1_session{1};  // IDirectPlay 的 dwSession
    Clock::time_point last_enum_send{};
    std::optional<std::uint32_t> open_request;   // Open(DPOPEN_JOIN) 進行中的加入請求（DPOPEN_RETURNSTATUS 會分次查詢）
};
struct LobbyLaunch {std::uint64_t event{};std::uint64_t seen{};};
struct LobbyObject {
    std::uint32_t refs{1};
    std::optional<LobbyConnection> own;      // 沒有被大廳啟動時 SetConnectionSettings(0) 設定的連線
    std::uint64_t app_event{},app_seen{};
    std::map<std::uint32_t,LobbyLaunch> launched; // RunApplication 啟動的程式（appID＝PID）
};
template<class Objects> void signal_event(Objects& objects,std::uint64_t handle){
    if(!handle)return;
    const auto w=objects.find(handle);
    if(w!=objects.end() && w->second.kind==WaitObject::Kind::Event)w->second.set_signal(true);
}
template<class Objects> void signal_players(Objects& objects,dplay::Engine& e){
    if(!e.notify_all && e.notify_players.empty())return;
    for(const auto& [id,p]:e.players){
        if(!p.local || p.system || p.group || !p.event)continue;
        if(e.notify_all || e.notify_players.contains(id))signal_event(objects,p.event);
    }
    e.notify_all=false;e.notify_players.clear();
}
std::optional<unsigned> play_face(const Guid& g){
    if(g==iid_unknown || g==iid_dp2 || g==iid_dp3 || g==iid_dp4)return face_w;
    if(g==iid_dp2a || g==iid_dp3a || g==iid_dp4a)return face_a;
    if(g==iid_dp1)return face_v1;
    return std::nullopt;
}
std::optional<unsigned> lobby_face(const Guid& g){
    if(g==iid_unknown || g==iid_lobby || g==iid_lobby2 || g==iid_lobby3)return face_lobby_w;
    if(g==iid_lobbya || g==iid_lobby2a || g==iid_lobby3a)return face_lobby_a;
    return std::nullopt;
}
std::string dotted(const dplay::SockAddr& a){
    return std::to_string(a.address[0])+"."+std::to_string(a.address[1])+"."+std::to_string(a.address[2])+"."+std::to_string(a.address[3]);
}
// 列舉回呼用的玩家／群組快照（回呼期間名稱表可能改變）
struct Listed {std::uint32_t id{},type{},flags{};Name name;};
std::uint32_t listed_flags(const dplay::Player& p){
    std::uint32_t f=p.local?enum_local:enum_remote;
    if(p.group)f|=enum_group|(p.flags&(enum_staging|enum_hidden));
    else f|=p.flags&(enum_server_player|enum_spectator);
    return f;
}
// EnumPlayers／EnumGroups／EnumGroupPlayers／EnumGroupsInGroup 的篩選；kind：0 玩家、1 群組、2 群組成員、3 群組內的群組
std::vector<Listed> list_players(const std::map<std::uint32_t,dplay::Player>& players,unsigned kind,std::uint32_t group,std::uint32_t flags){
    std::vector<Listed> out;
    const auto locality=[&](const dplay::Player& p){
        if((flags&enum_local) && !p.local)return false;
        if((flags&enum_remote) && p.local)return false;
        return true;
    };
    const auto owner=players.find(group);
    for(const auto& [id,p]:players){
        if(p.system || !locality(p))continue;
        bool take=false;std::uint32_t extra=0;
        switch(kind){
        case 0:
            if(p.group){take=(flags&enum_group)!=0;break;}
            take=true;
            if((flags&enum_server_player) && !(p.flags&enum_server_player))take=false;
            if((flags&enum_spectator) && !(p.flags&enum_spectator))take=false;
            break;
        case 1:
            take=p.group && !p.parent;
            if((flags&enum_staging) && !(p.flags&enum_staging))take=false;
            if((flags&enum_hidden) && !(p.flags&enum_hidden))take=false;
            break;
        case 2:
            take=!p.group && owner!=players.end() && owner->second.members.contains(id);
            if((flags&enum_server_player) && !(p.flags&enum_server_player))take=false;
            if((flags&enum_spectator) && !(p.flags&enum_spectator))take=false;
            break;
        default:{
            if(!p.group || owner==players.end())break;
            const bool child=p.parent==group,shortcut=owner->second.shortcuts.contains(id);
            take=(flags&enum_shortcut)?shortcut:(child || shortcut);
            if(shortcut && !child)extra=enum_shortcut;
            if((flags&enum_staging) && !(p.flags&enum_staging))take=false;
            if((flags&enum_hidden) && !(p.flags&enum_hidden))take=false;
            break;
        }
        }
        if(!take)continue;
        out.push_back({id,p.group?player_type_group:player_type_player,listed_flags(p)|extra,p.name});
    }
    return out;
}
}

struct DplayState {
    struct Interface {std::uint64_t object{};unsigned face{};};
    std::map<std::uint64_t,Interface> interfaces;                       // 介面指標 → 物件
    std::map<std::uint64_t,std::array<std::uint64_t,face_count>> blocks; // 物件 → 各介面指標
    std::map<std::uint64_t,PlayObject> plays;
    std::map<std::uint64_t,LobbyObject> lobbies;
    std::map<std::uint64_t,std::pair<bool,std::uint32_t>> factories;    // 類別工廠 → （大廳、參考計數）
    std::map<std::string,std::uint64_t,std::less<>> vtables;
    std::uint32_t locks{};
    std::uint64_t next_object{1};
    std::optional<LobbyStore> store;bool store_tried{};
    Clock::time_point last_lobby_poll{};
    // 大廳紀錄目錄（第一次使用時建立）；取得不到時大廳只能用程序內的連線設定
    const LobbyStore* lobby_store(const std::function<std::string()>& directory){
        if(!store_tried){
            store_tried=true;
            try{auto path=directory();if(!path.empty())store.emplace(std::move(path));}catch(const std::exception&){}
        }
        return store?&*store:nullptr;
    }
};

#define X64ARM_DPLAY_METHODS(F) \
    F(QueryInterface,3) F(AddRef,1) F(Release,1) F(AddPlayerToGroup,3) F(Close,1) F(CreateGroup,6) F(CreatePlayer,7) \
    F(DeletePlayerFromGroup,3) F(DestroyGroup,2) F(DestroyPlayer,2) F(EnumGroupPlayers,6) F(EnumGroups,5) F(EnumPlayers,5) \
    F(EnumSessions,6) F(GetCaps,3) F(GetGroupData,5) F(GetGroupName,4) F(GetMessageCount,3) F(GetPlayerAddress,4) F(GetPlayerCaps,4) \
    F(GetPlayerData,5) F(GetPlayerName,4) F(GetSessionDesc,3) F(Initialize,2) F(Open,3) F(Receive,6) F(Send,6) F(SetGroupData,5) \
    F(SetGroupName,4) F(SetPlayerData,5) F(SetPlayerName,4) F(SetSessionDesc,3) F(AddGroupToGroup,3) F(CreateGroupInGroup,7) \
    F(DeleteGroupFromGroup,3) F(EnumConnections,5) F(EnumGroupsInGroup,6) F(GetGroupConnectionSettings,5) F(InitializeConnection,3) \
    F(SecureOpen,5) F(SendChatMessage,5) F(SetGroupConnectionSettings,4) F(StartSession,3) F(GetGroupFlags,3) F(GetGroupParent,3) \
    F(GetPlayerAccount,5) F(GetPlayerFlags,3) F(GetGroupOwner,3) F(SetGroupOwner,3) F(SendEx,10) F(GetMessageQueue,6) \
    F(CancelMessage,3) F(CancelPriority,4)
#define X64ARM_DPLAY1_METHODS(F) \
    F(QueryInterface,3) F(AddRef,1) F(Release,1) F(AddPlayerToGroup,3) F(Close,1) F(CreatePlayer,5) F(CreateGroup,4) \
    F(DeletePlayerFromGroup,3) F(DestroyPlayer,2) F(DestroyGroup,2) F(EnableNewPlayers,2) F(EnumGroupPlayers,5) F(EnumGroups,5) \
    F(EnumPlayers,5) F(EnumSessions,6) F(GetCaps,2) F(GetMessageCount,3) F(GetPlayerCaps,3) F(GetPlayerName,6) F(Initialize,2) \
    F(Open,2) F(Receive,6) F(SaveSession,2) F(Send,6) F(SetPlayerName,4)
#define X64ARM_DPLOBBY_METHODS(F) \
    F(QueryInterface,3) F(AddRef,1) F(Release,1) F(Connect,4) F(CreateAddress,7) F(EnumAddress,5) F(EnumAddressTypes,5) \
    F(EnumLocalApplications,4) F(GetConnectionSettings,4) F(ReceiveLobbyMessage,6) F(RunApplication,5) F(SendLobbyMessage,5) \
    F(SetConnectionSettings,4) F(SetLobbyMessageEvent,4) F(CreateCompoundAddress,5) F(ConnectEx,5) F(RegisterApplication,3) \
    F(UnregisterApplication,3) F(WaitForConnectionSettings,2)
#define X64ARM_DPLAY_ROW_W(n,a) {"internal-dplay-w",#n,a},
#define X64ARM_DPLAY_ROW_A(n,a) {"internal-dplay-a",#n,a},
#define X64ARM_DPLAY_ROW_1(n,a) {"internal-dplay1",#n,a},
#define X64ARM_DPLOBBY_ROW_W(n,a) {"internal-dplobby-w",#n,a},
#define X64ARM_DPLOBBY_ROW_A(n,a) {"internal-dplobby-a",#n,a},

std::span<const WindowsServiceDescriptor> dplay_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"dplayx.dll","DirectPlayCreate",3},{"dplayx.dll","DirectPlayEnumerateA",2},{"dplayx.dll","DirectPlayEnumerateW",2},
        {"dplayx.dll","DirectPlayEnumerate",2},{"dplayx.dll","DirectPlayLobbyCreateA",5},{"dplayx.dll","DirectPlayLobbyCreateW",5},
        {"dplayx.dll","DllCanUnloadNow",0},{"dplayx.dll","DllGetClassObject",3},{"dplayx.dll","DllRegisterServer",0},
        {"dplayx.dll","DllUnregisterServer",0},
        {"dplay.dll","DirectPlayCreate",3},{"dplay.dll","DirectPlayEnumerate",2},
        X64ARM_DPLAY_METHODS(X64ARM_DPLAY_ROW_W)
        X64ARM_DPLAY_METHODS(X64ARM_DPLAY_ROW_A)
        X64ARM_DPLAY1_METHODS(X64ARM_DPLAY_ROW_1)
        X64ARM_DPLOBBY_METHODS(X64ARM_DPLOBBY_ROW_W)
        X64ARM_DPLOBBY_METHODS(X64ARM_DPLOBBY_ROW_A)
        {"internal-dplay-factory","QueryInterface",3},{"internal-dplay-factory","AddRef",1},{"internal-dplay-factory","Release",1},
        {"internal-dplay-factory","CreateInstance",4},{"internal-dplay-factory","LockServer",2},
    };
    return rows;
}
#undef X64ARM_DPLAY_ROW_W
#undef X64ARM_DPLAY_ROW_A
#undef X64ARM_DPLAY_ROW_1
#undef X64ARM_DPLOBBY_ROW_W
#undef X64ARM_DPLOBBY_ROW_A
#undef X64ARM_DPLAY_METHODS
#undef X64ARM_DPLAY1_METHODS
#undef X64ARM_DPLOBBY_METHODS

// 物件的介面指標（第一次要求時建立）
std::uint64_t WindowsServices::dplay_interface(GuestMemory& memory,std::uint64_t object,unsigned face){
    auto& s=*dplay_;
    auto& slots=s.blocks[object];
    if(slots[face])return slots[face];
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto family=face_family[face];
    std::uint64_t table=0;
    if(const auto found=s.vtables.find(family);found!=s.vtables.end())table=found->second;
    else{
        std::vector<std::string_view> methods;
        for(const auto& row:dplay_service_descriptors())if(row.family==family)methods.push_back(row.symbol);
        table=runtime_allocate(memory,Bytes(methods.size()*unit,0));need(table!=0,hr::out_of_memory);
        for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{table+i*unit},bits,resolve(family,methods[i]).value);
        s.vtables.emplace(std::string(family),table);
    }
    const auto block=allocate_heap(memory,unit);need(block!=0,hr::out_of_memory);
    memory.store(GuestAddress{block},bits,table);
    slots[face]=block;s.interfaces[block]={object,face};
    return block;
}

bool WindowsServices::dplay_waiting()const{
    if(!dplay_)return false;
    for(const auto& [id,o]:dplay_->plays)if(o.engine->active())return true;
    for(const auto& [id,l]:dplay_->lobbies)if(l.app_event || !l.launched.empty())return true;
    return false;
}

// 收送所有工作階段、重送非同步列舉，並檢查大廳紀錄的新訊息與被啟動程式是否結束
void WindowsServices::poll_dplay(GuestMemory& memory){
    (void)memory;
    if(!dplay_)return;
    auto& s=*dplay_;
    const auto now=Clock::now();
    for(auto& [id,o]:s.plays){
        auto& e=*o.engine;
        if(!e.active())continue;
        if(e.enumerating && now-o.last_enum_send>=1s){
            e.prune_found(now,async_session_lifetime);
            (void)e.start_enum(e.enum_app,e.enum_flags,e.enum_password);o.last_enum_send=now;
        }
        (void)e.pump();
        signal_players(runtime_.wait_objects,e);
    }
    if(s.lobbies.empty() || !s.store || now-s.last_lobby_poll<100ms)return;
    s.last_lobby_poll=now;
    const auto self=process_id();
    for(auto& [id,l]:s.lobbies){
        if(l.app_event)
            if(const auto rec=s.store->read(self);rec && rec->sent_to_app>l.app_seen){l.app_seen=rec->sent_to_app;signal_event(runtime_.wait_objects,l.app_event);}
        for(auto& [pid,launch]:l.launched){
            bool fresh=false;
            (void)s.store->update(pid,false,[&](LobbyRecord& rec){
                bool changed=false;
                if(rec.app && process_identity::query(rec.app.pid).gone(rec.app)){
                    LobbyMessage m;m.flags=lmsg_system;m.data.assign(20,0);le32(m.data,0,lsys_app_terminated);
                    if(rec.connection)std::copy(rec.connection->session.instance.begin(),rec.connection->session.instance.end(),m.data.begin()+4);
                    if(rec.to_lobby.size()<lobby_queue_limit){rec.to_lobby.push_back(std::move(m));++rec.sent_to_lobby;}
                    rec.app={};changed=true;
                }
                if(rec.sent_to_lobby>launch.seen){launch.seen=rec.sent_to_lobby;fresh=true;}
                return changed;
            });
            if(fresh)signal_event(runtime_.wait_objects,launch.event);
        }
    }
}

std::optional<std::uint32_t> WindowsServices::invoke_dplay(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!dplay_)dplay_=std::make_shared<DplayState>();
    const std::string_view family=service.family,name=service.symbol;
    const bool play=family=="internal-dplay-w" || family=="internal-dplay-a",v1=family=="internal-dplay1";
    const bool lobby=family=="internal-dplobby-w" || family=="internal-dplobby-a";
    const bool blocking=
        ((family=="dplayx.dll" || family=="dplay.dll") && name.starts_with("DirectPlayEnumerate")) ||
        ((play || v1) && (name=="EnumGroupPlayers" || name=="EnumGroups" || name=="EnumPlayers" || name=="EnumSessions" || name=="Open" ||
                          name=="SecureOpen" || name=="CreatePlayer" || name=="CreateGroup" || name=="CreateGroupInGroup" ||
                          name=="EnumConnections" || name=="EnumGroupsInGroup")) ||
        (lobby && (name=="Connect" || name=="ConnectEx" || name=="EnumAddress" || name=="EnumAddressTypes" ||
                   name=="EnumLocalApplications" || name=="RunApplication"));
    if(blocking || service_callback::completed(this,threads_.current,service.symbol,state))return dplay_blocking(state,memory,service);

    const WindowsCall arg(state,memory,service);
    const auto done=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    auto& s=*dplay_;
    const unsigned unit=x86_?4U:8U;
    const Guest g{memory,unit};
    const auto dword=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    // (lpData, lpdwDataSize)：lpData 為 NULL 或大小不足時回 DPERR_BUFFERTOOSMALL 並寫入需要的大小
    const auto give=[&](std::uint64_t data,std::uint64_t size_ptr,const std::function<Bytes(std::uint64_t)>& build)->std::uint32_t{
        need(size_ptr!=0,hr::invalid_params);
        const auto needed=build(0).size();need(needed<=UINT32_MAX,hr::out_of_memory);
        const auto have=g.u32(size_ptr);g.put32(size_ptr,static_cast<std::uint32_t>(needed));
        if(!data || have<needed)return hr::buffer_too_small;
        g.write(data,build(data));return hr::ok;
    };
    const auto lobby_store=[&]{return s.lobby_store([this]{return mapping_session();});};
    const auto new_play=[&](bool initialized)->std::uint64_t{
        need(s.plays.size()<4096,hr::out_of_memory);
        const auto id=s.next_object++;
        PlayObject o;o.engine=std::make_unique<dplay::Engine>(runtime_.network.external_io);o.engine->sp_initialized=initialized;
        s.plays.emplace(id,std::move(o));
        return id;
    };
    const auto new_lobby=[&]()->std::uint64_t{
        need(s.lobbies.size()<4096,hr::out_of_memory);
        const auto id=s.next_object++;s.lobbies.emplace(id,LobbyObject{});
        // 被大廳啟動的程式：記下本程序身分，讓大廳程式偵測結束
        if(const auto* store=lobby_store()){
            const auto self=process_identity::query(static_cast<std::uint32_t>(::getpid()));
            if(!self.error && self.identity)
                (void)store->update(process_id(),false,[&](LobbyRecord& rec){if(rec.app==self.identity)return false;rec.app=self.identity;return true;});
        }
        return id;
    };
    const auto drop_object=[&](std::uint64_t id){
        if(const auto found=s.blocks.find(id);found!=s.blocks.end()){
            for(const auto block:found->second)if(block){s.interfaces.erase(block);(void)free_heap(memory,block,state);}
            s.blocks.erase(found);
        }
        if(const auto p=s.plays.find(id);p!=s.plays.end()){p->second.engine->close();s.plays.erase(p);}
        s.lobbies.erase(id);
    };
    const auto put_out=[&](std::uint64_t out,std::uint64_t value){g.put_ptr(out,value);};

    try{
        // ── 匯出 ──
        if(family=="dplayx.dll" || family=="dplay.dll"){
            if(name=="DllCanUnloadNow")return done(s.locks || !s.plays.empty() || !s.lobbies.empty() || !s.factories.empty()?s_false:hr::ok);
            if(name=="DllRegisterServer" || name=="DllUnregisterServer"){
                if(!runtime_.network.external_io && !registry_file_.empty())throw HostCallFault("比較模式不寫入持久 COM 登錄");
                const auto result=com_registry::update(runtime_.registry,registry_file_,registry_store_cache_,registry_view(0,x86_),
                    std::span<const com_registry::ClassEntry>(dplay_classes::classes),u"dplayx.dll",name=="DllUnregisterServer",runtime_.system_filetime());
                if((result.error&0x80000000U)==0)for(const auto& path:result.changed)poll_registry_notifications(true,path,5);
                return done(result.error);
            }
            if(name=="DllGetClassObject"){
                const auto out=arg(2);need(out!=0,e_pointer);put_out(out,0);need(arg(0)!=0 && arg(1)!=0,e_pointer);
                const auto clsid=g.guid(arg(0));
                if(clsid!=clsid_directplay && clsid!=clsid_lobby)return done(class_e_classnotavailable);
                const auto iid=g.guid(arg(1));
                if(iid!=iid_class_factory && iid!=iid_unknown)return done(e_nointerface);
                need(s.factories.size()<4096,hr::out_of_memory);
                std::uint64_t table=0;
                if(const auto found=s.vtables.find("internal-dplay-factory");found!=s.vtables.end())table=found->second;
                else{
                    std::vector<std::string_view> methods;
                    for(const auto& row:dplay_service_descriptors())if(row.family==std::string_view{"internal-dplay-factory"})methods.push_back(row.symbol);
                    table=runtime_allocate(memory,Bytes(methods.size()*unit,0));need(table!=0,hr::out_of_memory);
                    for(std::size_t i=0;i<methods.size();++i)g.put_ptr(table+i*unit,resolve("internal-dplay-factory",methods[i]).value);
                    s.vtables.emplace("internal-dplay-factory",table);
                }
                const auto block=allocate_heap(memory,unit);need(block!=0,hr::out_of_memory);
                g.put_ptr(block,table);s.factories.emplace(block,std::pair{clsid==clsid_lobby,1U});
                put_out(out,block);return done(hr::ok);
            }
            if(name=="DirectPlayCreate"){
                // (lpGUID, lplpDP, pUnk)：GUID_NULL 建立未初始化的物件（之後以 InitializeConnection 指定）
                const auto out=arg(1);need(out!=0,hr::invalid_params);put_out(out,0);
                if(arg(2))return done(class_e_noaggregation);
                need(arg(0)!=0,hr::invalid_params);
                const auto sp=g.guid(arg(0));
                if(sp!=Guid{} && sp!=sp_tcpip)return done(hr::unavailable);
                const auto id=new_play(sp==sp_tcpip);
                put_out(out,dplay_interface(memory,id,face_v1));return done(hr::ok);
            }
            // DirectPlayLobbyCreateA/W(lpGUIDDSP, lplpDPL, lpUnk, lpData, dwDataSize)
            const auto out=arg(1);need(out!=0,hr::invalid_params);put_out(out,0);
            if(arg(2))return done(class_e_noaggregation);
            if(arg(0) && g.guid(arg(0))!=Guid{})return done(hr::invalid_params);
            if(arg(3) || dword(4))return done(hr::invalid_params);
            const auto id=new_lobby();
            put_out(out,dplay_interface(memory,id,name=="DirectPlayLobbyCreateW"?face_lobby_w:face_lobby_a));return done(hr::ok);
        }
        if(family=="internal-dplay-factory"){
            const auto found=s.factories.find(arg(0));
            if(found==s.factories.end())return done(e_pointer);
            if(name=="AddRef")return done(++found->second.second);
            if(name=="Release"){
                const auto count=--found->second.second;
                if(!count){s.factories.erase(found);(void)free_heap(memory,arg(0),state);}
                return done(count);
            }
            if(name=="QueryInterface"){
                const auto out=arg(2);need(out!=0,e_pointer);put_out(out,0);need(arg(1)!=0,e_pointer);
                const auto iid=g.guid(arg(1));
                if(iid!=iid_class_factory && iid!=iid_unknown)return done(e_nointerface);
                ++found->second.second;put_out(out,arg(0));return done(hr::ok);
            }
            if(name=="LockServer"){
                if(dword(1)){if(s.locks<UINT32_MAX)++s.locks;}else if(s.locks)--s.locks;
                return done(hr::ok);
            }
            // CreateInstance(pUnkOuter, riid, ppv)
            const auto out=arg(3);need(out!=0,e_pointer);put_out(out,0);
            if(arg(1))return done(class_e_noaggregation);
            need(arg(2)!=0,e_pointer);
            const auto iid=g.guid(arg(2));
            if(found->second.first){
                const auto face=lobby_face(iid);if(!face)return done(e_nointerface);
                put_out(out,dplay_interface(memory,new_lobby(),*face));return done(hr::ok);
            }
            const auto face=play_face(iid);if(!face)return done(e_nointerface);
            put_out(out,dplay_interface(memory,new_play(false),*face));return done(hr::ok);
        }

        // ── 介面方法：共同的 IUnknown ──
        const auto self=s.interfaces.find(arg(0));
        if(self==s.interfaces.end())return done(hr::invalid_object);
        const auto object=self->second.object;const auto face=self->second.face;
        const bool face_ok=v1?face==face_v1:play?(face==face_w || face==face_a):lobby?(face==face_lobby_w || face==face_lobby_a):false;
        if(!face_ok || ((play || v1)?!s.plays.contains(object):!s.lobbies.contains(object)))return done(hr::invalid_object);
        const bool wide=face==face_w || face==face_lobby_w;
        std::uint32_t* refs=nullptr;
        if(const auto p=s.plays.find(object);p!=s.plays.end())refs=&p->second.refs;
        else if(const auto l=s.lobbies.find(object);l!=s.lobbies.end())refs=&l->second.refs;
        if(!refs)return done(hr::invalid_object);
        if(name=="AddRef")return done(++*refs);
        if(name=="Release"){
            const auto count=--*refs;
            if(!count)drop_object(object);
            return done(count);
        }
        if(name=="QueryInterface"){
            const auto out=arg(2);need(out!=0,e_pointer);put_out(out,0);need(arg(1)!=0,e_pointer);
            const auto iid=g.guid(arg(1));
            const auto target=lobby?lobby_face(iid):play_face(iid);
            if(!target)return done(e_nointerface);
            ++*refs;put_out(out,dplay_interface(memory,object,*target));return done(hr::ok);
        }

        if(play || v1){
            auto& o=s.plays.at(object);auto& e=*o.engine;
            const auto after=[&](std::uint32_t result){signal_players(runtime_.wait_objects,e);return done(result);};
            const auto find=[&](std::uint32_t id,bool group)->dplay::Player*{
                const auto it=e.players.find(id);
                if(it==e.players.end() || it->second.system || it->second.group!=group)return nullptr;
                return &it->second;
            };
            const auto local_player=[&](std::uint32_t id){const auto* p=find(id,false);return p && p->local;};
            const auto caps=[&](std::uint64_t p,std::uint32_t flags,const dplay::Player* player=nullptr){
                need(p!=0 && g.u32(p)==caps_size,hr::invalid_params);
                Bytes b(caps_size,0);le32(b,0,caps_size);
                std::uint32_t f=caps_guaranteed_optimized|caps_guaranteed_supported|caps_async_supported|caps_send_priority|caps_send_timeout|
                    caps_async_cancel|caps_async_cancel_all;
                if(e.open && e.host)f|=caps_is_host;
                if(player && player->local)f|=player_caps_local;
                le32(b,4,f);le32(b,8,static_cast<std::uint32_t>(dplay::max_app_message));le32(b,12,0);le32(b,16,65536);
                le32(b,20,(flags&1)?0U:0U);le32(b,24,(flags&1)?100U:50U);le32(b,28,65536);le32(b,32,static_cast<std::uint32_t>(dplay::header_size));
                le32(b,36,static_cast<std::uint32_t>(default_enum_timeout.count()));
                g.write(p,b);
            };
            // Receive(lpidFrom, lpidTo, dwFlags, lpData, lpdwDataSize)：IDirectPlay 與 IDirectPlay2～4 共用
            const auto receive=[&]()->std::uint32_t{
                const auto from_ptr=arg(1),to_ptr=arg(2),data=arg(4),size_ptr=arg(5);auto flags=dword(3);
                need(from_ptr && to_ptr && size_ptr,hr::invalid_params);
                if(flags&~(receive_all|receive_to_player|receive_from_player|receive_peek))return hr::invalid_flags;
                if(!(flags&(receive_to_player|receive_from_player)) || (flags&receive_all))flags=(flags&receive_peek)|receive_all;
                const auto from=g.u32(from_ptr),to=g.u32(to_ptr);
                if((flags&receive_to_player) && !local_player(to))return hr::invalid_player;
                if(e.active()){(void)e.pump();signal_players(runtime_.wait_objects,e);}
                for(auto it=e.queue.begin();it!=e.queue.end();){
                    if(!e.matches(*it,flags,from,to)){++it;continue;}
                    std::optional<Bytes> old;
                    if(face==face_v1 && it->system){old=system_message1(it->sys);if(!old){it=e.queue.erase(it);continue;}}
                    const auto build=[&](std::uint64_t base)->Bytes{
                        if(!it->system)return it->data;
                        if(old)return *old;
                        return system_message(it->sys,base,unit,wide);
                    };
                    const auto needed=build(0).size();
                    const auto have=g.u32(size_ptr);g.put32(size_ptr,static_cast<std::uint32_t>(needed));
                    if(!data || have<needed)return hr::buffer_too_small;
                    g.write(data,build(data));
                    std::uint32_t recipient=it->to;
                    if(!recipient && (flags&receive_to_player))recipient=to;
                    if(!recipient)for(const auto& [id,p]:e.players)if(p.local && !p.system && !p.group){recipient=id;break;}
                    g.put32(from_ptr,it->system?dplay::id_sysmsg:it->from);g.put32(to_ptr,recipient);
                    if(!(flags&receive_peek))e.queue.erase(it);
                    return hr::ok;
                }
                return hr::no_messages;
            };
            // Send(idFrom, idTo, dwFlags, lpData, dwDataSize)
            const auto send=[&](std::uint32_t flags,std::uint32_t priority)->std::uint32_t{
                const auto from=dword(1),to=dword(2),size=dword(5);const auto data=arg(4);
                if(!e.open)return hr::invalid_params;
                if(e.lost)return hr::session_lost;
                if(flags&~(send_guaranteed|send_high_priority|send_open_stream|send_close_stream|send_signed|send_encrypted|send_lobby_system|
                           send_async|send_no_complete))return hr::invalid_flags;
                if(flags&(send_signed|send_encrypted|send_lobby_system))return hr::invalid_flags; // 沒有安全工作階段與大廳伺服器
                if(!local_player(from))return hr::invalid_player;
                need(size==0 || data!=0,hr::invalid_params);
                if(size>dplay::max_app_message)return hr::send_too_big;
                const auto bytes=g.bytes(data,size);
                return e.send(from,to,bytes,(flags&send_guaranteed)!=0,priority);
            };
            const auto get_data=[&](std::uint32_t id,bool group,std::uint64_t data,std::uint64_t size_ptr,std::uint32_t flags)->std::uint32_t{
                if(flags&~data_local)return hr::invalid_flags;
                const auto* p=find(id,group);if(!p)return group?hr::invalid_group:hr::invalid_player;
                const auto bytes=(flags&data_local)?p->local_data:p->remote_data;
                return give(data,size_ptr,[&](std::uint64_t){return bytes;});
            };
            const auto get_name=[&](std::uint32_t id,bool group,std::uint64_t data,std::uint64_t size_ptr)->std::uint32_t{
                const auto* p=find(id,group);if(!p)return group?hr::invalid_group:hr::invalid_player;
                const auto n=p->name;
                return give(data,size_ptr,[&](std::uint64_t base){Packer pk(base,unit,name_size(unit));put_name(pk,0,n,wide);return pk.bytes();});
            };
            const auto set_data=[&](std::uint32_t id,bool group,std::uint64_t data,std::uint32_t size,std::uint32_t flags)->std::uint32_t{
                if(flags&~(data_local|data_guaranteed))return hr::invalid_flags;
                need(size==0 || data!=0,hr::invalid_params);
                if(size>max_data)return hr::invalid_params;
                return e.set_data(id,group,g.bytes(data,size),(flags&data_local)!=0,(flags&data_guaranteed)!=0);
            };
            const auto set_name=[&](std::uint32_t id,bool group,std::uint64_t name_ptr,std::uint32_t flags)->std::uint32_t{
                if(flags&~(data_local|data_guaranteed))return hr::invalid_flags;
                return e.set_name(id,group,read_name(g,name_ptr,wide),(flags&data_local)!=0);
            };

            if(v1){
                if(name=="AddPlayerToGroup")return after(e.add_to_group(dword(1),dword(2)));
                if(name=="DeletePlayerFromGroup")return after(e.remove_from_group(dword(1),dword(2)));
                if(name=="Close"){e.close();o.open_request.reset();return done(hr::ok);}
                if(name=="DestroyPlayer")return after(e.destroy(dword(1),false));
                if(name=="DestroyGroup")return after(e.destroy(dword(1),true));
                if(name=="EnableNewPlayers"){
                    if(!e.open)return done(hr::invalid_params);
                    if(!e.host)return done(hr::access_denied);
                    auto desc=e.session;
                    if(dword(1))desc.flags&=~dplay::session_new_players_disabled;else desc.flags|=dplay::session_new_players_disabled;
                    return after(e.set_session_desc(desc,false));
                }
                if(name=="GetCaps"){caps(arg(1),0);return done(hr::ok);}
                if(name=="GetPlayerCaps"){const auto* p=find(dword(1),false);if(!p)return done(hr::invalid_player);caps(arg(2),0,p);return done(hr::ok);}
                if(name=="GetMessageCount"){
                    need(arg(2)!=0,hr::invalid_params);
                    if(!local_player(dword(1)))return done(hr::invalid_player);
                    if(e.active()){(void)e.pump();signal_players(runtime_.wait_objects,e);}
                    std::uint32_t count=0;
                    for(const auto& m:e.queue)if(e.matches(m,receive_to_player,0,dword(1)) && (!m.system || system_message1(m.sys)))++count;
                    g.put32(arg(2),count);return done(hr::ok);
                }
                if(name=="GetPlayerName"){
                    // (idPlayer, lpNickName, lpdwNickNameLength, lpFullName, lpdwFullNameLength)
                    const auto* p=find(dword(1),false);if(!p)return done(hr::invalid_player);
                    need(arg(3)!=0 && arg(5)!=0,hr::invalid_params);
                    bool small=false;
                    const auto one=[&](std::uint64_t buffer,std::uint64_t length,const std::optional<std::u16string>& text){
                        const auto bytes=encode_text(text.value_or(u""),false);
                        const auto have=g.u32(length);g.put32(length,static_cast<std::uint32_t>(bytes.size()));
                        if(!buffer || have<bytes.size()){small=true;return;}
                        g.write(buffer,bytes);
                    };
                    one(arg(2),arg(3),p->name.short_name);one(arg(4),arg(5),p->name.long_name);
                    return done(small?hr::buffer_too_small:hr::ok);
                }
                if(name=="Initialize")return done(hr::already_initialized);
                if(name=="Receive")return after(receive());
                if(name=="SaveSession")return done(hr::unsupported);
                if(name=="Send")return after(send(dword(3)&send_guaranteed,0));
                if(name=="SetPlayerName"){
                    Name n;n.short_name=g.text(arg(2),false);n.long_name=g.text(arg(3),false);
                    return after(e.set_name(dword(1),false,n,false));
                }
                return done(hr::unsupported);
            }

            // ── IDirectPlay2／3／4（A／W） ──
            if(name=="AddPlayerToGroup")return after(e.add_to_group(dword(1),dword(2)));
            if(name=="DeletePlayerFromGroup")return after(e.remove_from_group(dword(1),dword(2)));
            if(name=="AddGroupToGroup")return after(e.add_group_to_group(dword(1),dword(2)));
            if(name=="DeleteGroupFromGroup")return after(e.remove_group_from_group(dword(1),dword(2)));
            if(name=="Close"){e.close();o.open_request.reset();return done(hr::ok);}
            if(name=="DestroyPlayer")return after(e.destroy(dword(1),false));
            if(name=="DestroyGroup")return after(e.destroy(dword(1),true));
            if(name=="GetCaps"){if(dword(2)&~1U)return done(hr::invalid_flags);caps(arg(1),dword(2));return done(hr::ok);}
            if(name=="GetPlayerCaps"){
                if(dword(3)&~1U)return done(hr::invalid_flags);
                const auto* p=find(dword(1),false);if(!p)return done(hr::invalid_player);
                caps(arg(2),dword(3),p);return done(hr::ok);
            }
            if(name=="GetGroupData")return done(get_data(dword(1),true,arg(2),arg(3),dword(4)));
            if(name=="GetPlayerData")return done(get_data(dword(1),false,arg(2),arg(3),dword(4)));
            if(name=="GetGroupName")return done(get_name(dword(1),true,arg(2),arg(3)));
            if(name=="GetPlayerName")return done(get_name(dword(1),false,arg(2),arg(3)));
            if(name=="SetGroupData")return after(set_data(dword(1),true,arg(2),dword(3),dword(4)));
            if(name=="SetPlayerData")return after(set_data(dword(1),false,arg(2),dword(3),dword(4)));
            if(name=="SetGroupName")return after(set_name(dword(1),true,arg(2),dword(3)));
            if(name=="SetPlayerName")return after(set_name(dword(1),false,arg(2),dword(3)));
            if(name=="GetMessageCount"){
                need(arg(2)!=0,hr::invalid_params);
                if(!local_player(dword(1)))return done(hr::invalid_player);
                if(e.active()){(void)e.pump();signal_players(runtime_.wait_objects,e);}
                std::uint32_t count=0;for(const auto& m:e.queue)if(e.matches(m,receive_to_player,0,dword(1)))++count;
                g.put32(arg(2),count);return done(hr::ok);
            }
            if(name=="GetMessageQueue"){
                // (idFrom, idTo, dwFlags, lpdwNumMsgs, lpdwNumBytes)
                const auto flags=dword(3);
                if(flags&~(queue_send|queue_receive) || flags==(queue_send|queue_receive))return done(hr::invalid_flags);
                const auto from=dword(1),to=dword(2);
                if(from && !e.players.contains(from))return done(hr::invalid_player);
                if(to && !e.players.contains(to))return done(hr::invalid_player);
                std::uint32_t count=0,bytes=0;
                if(flags&queue_receive)
                    for(const auto& m:e.queue){
                        if(from && (m.system || m.from!=from))continue;
                        if(to && m.to && m.to!=to)continue;
                        ++count;bytes+=static_cast<std::uint32_t>(m.system?system_message(m.sys,0,unit,wide).size():m.data.size());
                    }
                if(arg(4))g.put32(arg(4),count);
                if(arg(5))g.put32(arg(5),bytes);
                return done(hr::ok);
            }
            if(name=="GetPlayerAddress"){
                const auto* p=find(dword(1),false);if(!p)return done(hr::invalid_player);
                dplay::SockAddr where{primary_ipv4(),e.game_port()};
                if(!p->local)if(const auto sp=e.players.find(p->system_player);sp!=e.players.end())where=sp->second.stream;
                std::vector<AddressPart> parts{{aid_service_provider,guid_bytes(sp_tcpip)}};
                const auto host=dotted(where);
                parts.push_back({wide?aid_inetw:aid_inet,encode_text(utf8_to_utf16(host),wide)});
                parts.push_back({aid_inet_port,Bytes{static_cast<std::uint8_t>(where.port),static_cast<std::uint8_t>(where.port>>8)}});
                const auto address=build_address(parts);
                return done(give(arg(2),arg(3),[&](std::uint64_t){return address;}));
            }
            if(name=="GetSessionDesc"){
                if(!e.open)return done(hr::no_sessions);
                auto d=e.session;d.current_players=e.player_count();
                if(!e.host)d.password.reset();
                return done(give(arg(1),arg(2),[&](std::uint64_t base){Packer pk(base,unit,session_size(unit));put_session(pk,0,d,wide);return pk.bytes();}));
            }
            if(name=="SetSessionDesc"){
                if(dword(2))return done(hr::invalid_flags);
                if(!e.open)return done(hr::no_sessions);
                const auto d=read_session(g,arg(1),wide);if(!d)return done(hr::invalid_params);
                return after(e.set_session_desc(*d,false));
            }
            if(name=="Initialize")return done(hr::already_initialized);
            if(name=="InitializeConnection"){
                if(dword(2))return done(hr::invalid_flags);
                if(e.sp_initialized)return done(hr::already_initialized);
                need(arg(1)!=0,hr::invalid_params);
                const auto total=g.u32(arg(1)+16)==4?g.u32(arg(1)+20):0U;
                need(g.guid(arg(1))==aid_total_size && total>=24 && total<=65536,hr::invalid_params);
                const auto parts=parse_address(g.bytes(arg(1),total));if(!parts)return done(hr::invalid_params);
                const auto target=inet_target(*parts);
                if(target.lobby_provider)return done(hr::unavailable);
                if(!target.sp)return done(hr::invalid_params);
                if(*target.sp!=sp_tcpip)return done(hr::unavailable);
                e.target_host=target.host;e.target_port=target.port;e.sp_initialized=true;
                return done(hr::ok);
            }
            if(name=="Receive")return after(receive());
            if(name=="Send")return after(send(dword(3),0));
            if(name=="SendEx"){
                // (idFrom, idTo, dwFlags, lpData, dwDataSize, dwPriority, dwTimeout, lpContext, lpdwMsgID)
                const auto flags=dword(3),priority=dword(6);
                if(priority>65535)return done(hr::invalid_priority);
                const auto result=send(flags,priority);
                if(result!=hr::ok || !(flags&send_async))return after(result);
                const auto id=e.next_msg_id++;if(!e.next_msg_id)e.next_msg_id=1;
                if(arg(9))g.put32(arg(9),id);
                if(!(flags&send_no_complete)){
                    dplay::Message m;m.system=true;m.to=dword(1);m.sys.type=dplay::sys::send_complete;m.sys.player=dword(1);m.sys.id=dword(2);
                    m.sys.send_flags=flags;m.sys.priority=priority;m.sys.timeout=dword(7);m.sys.context=arg(8);m.sys.msg_id=id;m.sys.result=hr::ok;
                    if(e.queue.size()<e.queue_limit_messages){e.queue.push_back(std::move(m));e.notify_players.insert(dword(1));}
                }
                return after(hr::pending);
            }
            if(name=="SendChatMessage"){
                // (idFrom, idTo, dwFlags, lpChatMessage)
                if(dword(3)&~send_guaranteed)return done(hr::invalid_flags);
                if(!e.open)return done(hr::invalid_params);
                if(!local_player(dword(1)))return done(hr::invalid_player);
                const auto chat=arg(4);need(chat!=0 && g.u32(chat)==chat_size(unit),hr::invalid_params);
                const auto text=g.text(g.ptr(chat+8),wide);need(text.has_value(),hr::invalid_params);
                return after(e.chat(dword(1),dword(2),*text,(dword(3)&send_guaranteed)!=0));
            }
            if(name=="GetGroupFlags" || name=="GetPlayerFlags"){
                const bool group=name=="GetGroupFlags";
                need(arg(2)!=0,hr::invalid_params);
                const auto* p=find(dword(1),group);if(!p)return done(group?hr::invalid_group:hr::invalid_player);
                g.put32(arg(2),p->flags|(p->local?dplay::flag_local:0U));return done(hr::ok);
            }
            if(name=="GetGroupParent"){
                need(arg(2)!=0,hr::invalid_params);
                const auto* p=find(dword(1),true);if(!p)return done(hr::invalid_group);
                g.put32(arg(2),p->parent);return done(hr::ok);
            }
            if(name=="GetPlayerAccount"){
                if(!find(dword(1),false))return done(hr::invalid_player);
                return done(hr::unavailable); // 只有安全工作階段有帳戶資訊
            }
            if(name=="CancelMessage"){
                if(dword(2))return done(hr::invalid_flags);
                return done(dword(1)?hr::unknown_message:hr::ok); // 送出一律立即完成，沒有可取消的訊息
            }
            if(name=="CancelPriority"){
                if(dword(3))return done(hr::invalid_flags);
                if(dword(1)>dword(2) || dword(2)>65535)return done(hr::invalid_priority);
                return done(hr::ok);
            }
            // 大廳伺服器工作階段專用：GetGroupOwner、SetGroupOwner、StartSession、Get/SetGroupConnectionSettings
            return done(hr::unsupported);
        }

        // ── IDirectPlayLobby／2／3（A／W） ──
        auto& l=s.lobbies.at(object);
        const auto* store=lobby_store();
        const auto me=process_id();
        const auto lobbied=[&]{return store && store->read(me).has_value();};
        const auto read_connection=[&](std::uint64_t p)->LobbyConnection{
            need(p!=0 && g.u32(p)==connection_size(unit),hr::invalid_params);
            LobbyConnection c;c.flags=g.u32(p+4);
            const auto desc=read_session(g,g.ptr(p+8),wide);need(desc.has_value(),hr::invalid_params);c.session=*desc;
            if(const auto n=g.ptr(p+8+unit))c.player=read_name(g,n,wide);
            c.sp=g.guid(p+8+2*unit);
            const auto address=g.ptr(p+24+2*unit);const auto size=g.u32(p+24+3*unit);
            need(size<=65536 && (size==0 || address!=0),hr::invalid_params);
            c.address=g.bytes(address,size);
            if(!c.address.empty() && !parse_address(c.address))fail(hr::invalid_params);
            return c;
        };
        const auto pack_connection=[&](const LobbyConnection& c,std::uint64_t base)->Bytes{
            Packer pk(base,unit,connection_size(unit));
            pk.u32(0,connection_size(unit));pk.u32(4,c.flags);
            const auto desc=pk.reserve(session_size(unit));put_session(pk,desc,c.session,wide);pk.ptr(8,pk.address(desc));
            if(c.player){const auto n=pk.reserve(name_size(unit));put_name(pk,n,*c.player,wide);pk.ptr(8+unit,pk.address(n));}
            pk.guid(8+2*unit,c.sp);
            pk.ptr(24+2*unit,c.address.empty()?0:pk.append(c.address));pk.u32(24+3*unit,static_cast<std::uint32_t>(c.address.size()));
            return pk.bytes();
        };
        const auto system_lobby_message=[&](std::uint32_t type,const Guid& instance){
            LobbyMessage m;m.flags=lmsg_system;m.data.assign(20,0);le32(m.data,0,type);
            std::copy(instance.begin(),instance.end(),m.data.begin()+4);return m;
        };
        if(name=="CreateAddress"){
            // (guidSP, guidDataType, lpData, dwDataSize, lpAddress, lpdwAddressSize)
            need(arg(1)!=0 && arg(2)!=0 && arg(6)!=0,hr::invalid_params);
            const auto size=dword(4);need(size<=65536 && (size==0 || arg(3)!=0),hr::invalid_params);
            std::vector<AddressPart> parts{{aid_service_provider,guid_bytes(g.guid(arg(1)))},{g.guid(arg(2)),g.bytes(arg(3),size)}};
            const auto address=build_address(parts);
            return done(give(arg(5),arg(6),[&](std::uint64_t){return address;}));
        }
        if(name=="CreateCompoundAddress"){
            // (lpElements, dwElementCount, lpAddress, lpdwAddressSize)：DPCOMPOUNDADDRESSELEMENT {GUID, DWORD, LPVOID}
            const auto count=dword(2);need(arg(4)!=0 && count<=256 && (count==0 || arg(1)!=0),hr::invalid_params);
            const auto stride=unit==4?24U:32U;std::vector<AddressPart> parts;std::size_t total=0;
            for(std::uint32_t i=0;i<count;++i){
                const auto at=arg(1)+std::uint64_t{i}*stride;
                AddressPart part{g.guid(at),{}};const auto size=g.u32(at+16);const auto data=g.ptr(at+(unit==4?20:24));
                need(size<=65536 && (size==0 || data!=0),hr::invalid_params);
                total+=size;need(total<=std::size_t{1}<<20,hr::invalid_params);
                part.data=g.bytes(data,size);parts.push_back(std::move(part));
            }
            const auto address=build_address(parts);
            return done(give(arg(3),arg(4),[&](std::uint64_t){return address;}));
        }
        if(name=="GetConnectionSettings"){
            // (dwAppID, lpData, lpdwDataSize)
            const auto app=dword(1);
            std::optional<LobbyConnection> c;
            if(!app){
                if(store)(void)store->update(me,false,[&](LobbyRecord& rec){c=rec.connection;return false;});
                if(!c)c=l.own;
                if(!c)return done(hr::not_lobbied);
            }else{
                if(!l.launched.contains(app) || !store)return done(hr::invalid_params);
                (void)store->update(app,false,[&](LobbyRecord& rec){c=rec.connection;return false;});
                if(!c)return done(hr::invalid_params);
            }
            const auto result=give(arg(2),arg(3),[&](std::uint64_t base){return pack_connection(*c,base);});
            // 被啟動的程式第一次讀到設定：通知大廳程式（DPLSYS_CONNECTIONSETTINGSREAD）
            if(result==hr::ok && !app && store)
                (void)store->update(me,false,[&](LobbyRecord& rec){
                    if((rec.state&lobby_settings_read) || !rec.connection)return false;
                    rec.state|=lobby_settings_read;
                    if(rec.to_lobby.size()<lobby_queue_limit){rec.to_lobby.push_back(system_lobby_message(lsys_settings_read,rec.connection->session.instance));++rec.sent_to_lobby;}
                    return true;
                });
            return done(result);
        }
        if(name=="SetConnectionSettings"){
            // (dwFlags, dwAppID, lpConn)
            if(dword(1))return done(hr::invalid_flags);
            const auto c=read_connection(arg(3));const auto app=dword(2);
            if(!app){
                bool stored=false;
                if(store)stored=store->update(me,false,[&](LobbyRecord& rec){rec.connection=c;return true;});
                if(!stored)l.own=c;
                return done(hr::ok);
            }
            if(!l.launched.contains(app) || !store)return done(hr::invalid_params);
            const bool updated=store->update(app,false,[&](LobbyRecord& rec){
                rec.connection=c;rec.state&=~lobby_settings_read;
                if(rec.to_app.size()<lobby_queue_limit){rec.to_app.push_back(system_lobby_message(lsys_new_settings,c.session.instance));++rec.sent_to_app;}
                return true;
            });
            return done(updated?hr::ok:hr::invalid_params);
        }
        if(name=="SendLobbyMessage"){
            // (dwFlags, dwAppID, lpData, dwDataSize)
            if(dword(1) && dword(1)!=lmsg_standard)return done(hr::invalid_flags);
            const auto size=dword(4);need(size<=max_data && (size==0 || arg(3)!=0),hr::invalid_params);
            LobbyMessage m;m.flags=lmsg_standard;m.data=g.bytes(arg(3),size);
            const auto app=dword(2);
            if(!app){
                if(!store)return done(hr::not_lobbied);
                bool full=false;
                const bool ok=store->update(me,false,[&](LobbyRecord& rec){
                    if(rec.to_lobby.size()>=lobby_queue_limit){full=true;return false;}
                    rec.to_lobby.push_back(std::move(m));++rec.sent_to_lobby;return true;
                });
                return done(full?hr::busy:ok?hr::ok:hr::not_lobbied);
            }
            if(!l.launched.contains(app) || !store)return done(hr::invalid_params);
            bool full=false;
            const bool ok=store->update(app,false,[&](LobbyRecord& rec){
                if(rec.to_app.size()>=lobby_queue_limit){full=true;return false;}
                rec.to_app.push_back(std::move(m));++rec.sent_to_app;return true;
            });
            return done(full?hr::busy:ok?hr::ok:hr::invalid_params);
        }
        if(name=="ReceiveLobbyMessage"){
            // (dwFlags, dwAppID, lpdwMessageFlags, lpData, lpdwDataSize)
            if(dword(1))return done(hr::invalid_flags);
            need(arg(3)!=0 && arg(5)!=0,hr::invalid_params);
            const auto app=dword(2);
            if(app && !l.launched.contains(app))return done(hr::invalid_params);
            if(!store)return done(app?hr::invalid_params:hr::not_lobbied);
            std::uint32_t result=hr::no_messages;bool exists=false;
            (void)store->update(app?app:me,false,[&](LobbyRecord& rec){
                exists=true;
                auto& q=app?rec.to_lobby:rec.to_app;
                if(q.empty())return false;
                const auto& m=q.front();
                g.put32(arg(3),m.flags);
                const auto have=g.u32(arg(5));g.put32(arg(5),static_cast<std::uint32_t>(m.data.size()));
                if(!arg(4) || have<m.data.size()){result=hr::buffer_too_small;return false;}
                g.write(arg(4),m.data);q.pop_front();result=hr::ok;return true;
            });
            if(!exists)return done(app?hr::invalid_params:hr::not_lobbied);
            return done(result);
        }
        if(name=="SetLobbyMessageEvent"){
            // (dwFlags, dwAppID, hReceiveEvent)
            if(dword(1))return done(hr::invalid_flags);
            const auto app=dword(2);
            if(!app){
                if(!lobbied())return done(hr::not_lobbied);
                l.app_event=arg(3);l.app_seen=0;return done(hr::ok);
            }
            const auto found=l.launched.find(app);if(found==l.launched.end())return done(hr::invalid_params);
            found->second.event=arg(3);found->second.seen=0;return done(hr::ok);
        }
        if(name=="WaitForConnectionSettings"){
            const auto flags=dword(1);
            if(flags&~lwait_cancel)return done(hr::invalid_flags);
            if(!store)return done(hr::not_lobbied);
            if(flags&lwait_cancel){
                (void)store->update(me,false,[&](LobbyRecord& rec){if(!(rec.state&lobby_waiting))return false;rec.state&=~lobby_waiting;return true;});
                return done(hr::ok);
            }
            // 等待大廳程式以 RunApplication 送來新設定：記下本程序與目前的應用程式 GUID
            const auto self_identity=process_identity::query(static_cast<std::uint32_t>(::getpid()));
            const bool ok=store->update(me,true,[&](LobbyRecord& rec){
                rec.state=(rec.state&~lobby_settings_read)|lobby_waiting;
                if(!self_identity.error && self_identity.identity)rec.app=self_identity.identity;
                const auto& current=rec.connection?std::optional<LobbyConnection>(rec.connection):l.own;
                if(current)rec.application=current->session.application;
                return true;
            });
            return done(ok?hr::ok:hr::generic);
        }
        if(name=="RegisterApplication" || name=="UnregisterApplication"){
            if(dword(1))return done(hr::invalid_flags);
            need(arg(2)!=0,hr::invalid_params);
            const auto base=registry_view_path(u"\x02\\SOFTWARE\\Microsoft\\DirectPlay\\Applications",registry_view(0,x86_));
            const auto canonical=applications_key(registry_view(0,x86_));
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_);
            if(transaction.error)return done(hr::generic);
            const auto before=runtime_.registry;
            const auto now=runtime_.system_filetime();
            // 依 Guid 值找已登錄的應用程式
            const auto find_app=[&](const Guid& id)->std::optional<std::u16string>{
                for(const auto& app:registered_apps(runtime_.registry,canonical))if(app.guid==id)return app.key;
                return std::nullopt;
            };
            std::uint32_t result=hr::ok;
            if(name=="UnregisterApplication"){
                const auto key=find_app(g.guid(arg(2)));
                if(!key){transaction.unchanged();return done(hr::unknown_application);}
                registry_direct::erase_tree(runtime_.registry,*key);
            }else{
                const auto desc=arg(2);const auto size=g.u32(desc);
                const auto size1=unit==4?52U:80U,size2=unit==4?56U:88U;
                if(size!=size1 && size!=size2){transaction.unchanged();return done(hr::invalid_params);}
                const auto app_name=g.text(g.ptr(desc+8),wide);const auto app=g.guid(desc+8+unit);
                const auto after_guid=desc+24+unit;
                const auto file=g.text(g.ptr(after_guid),wide),command=g.text(g.ptr(after_guid+unit),wide),path=g.text(g.ptr(after_guid+2*unit),wide);
                const auto directory=g.text(g.ptr(after_guid+3*unit),wide);
                const auto description_a=g.text(g.ptr(after_guid+4*unit),false),description_w=g.text(g.ptr(after_guid+5*unit),true);
                const auto launcher=size==size2?g.text(g.ptr(after_guid+6*unit),wide):std::nullopt;
                if(!app_name || app_name->empty() || app_name->find(u'\\')!=std::u16string::npos || !file || !path){transaction.unchanged();return done(hr::invalid_params);}
                if(const auto old=find_app(app))registry_direct::erase_tree(runtime_.registry,*old);
                const auto display=base+u"\\"+*app_name;
                const auto put=[&](std::u16string_view value_name,const std::optional<std::u16string>& text){
                    if(text)registry_direct::put_value(runtime_.registry,display,value_name,1,registry_direct::string_bytes(*text),now);
                };
                registry_direct::ensure_key(runtime_.registry,display,now);
                put(u"Guid",windows_guid_text(app));put(u"File",file);put(u"CommandLine",command);put(u"Path",path);put(u"CurrentDirectory",directory);
                put(u"Description",description_a);put(u"DescriptionW",description_w);put(u"LauncherName",launcher);
            }
            if(runtime_.registry.keys.size()>65536 || runtime_.registry.bytes>64*1024*1024)result=hr::out_of_memory;
            if(result!=hr::ok){runtime_.registry=before;transaction.unchanged();return done(result);}
            if(transaction.commit()){runtime_.registry=before;return done(hr::generic);}
            poll_registry_notifications(true,canonical,5);
            return done(hr::ok);
        }
        return done(hr::unsupported);
    }
    catch(const Failure& f){return done(f.code);}
    catch(const MemoryFault&){return done(hr::invalid_params);}
    catch(const HostCallFault&){return done(hr::invalid_params);}
    catch(const std::invalid_argument&){return done(hr::invalid_params);}
    catch(const std::length_error&){return done(hr::invalid_params);}
    catch(const std::bad_alloc&){return done(hr::out_of_memory);}
    catch(const std::exception&){return done(hr::generic);}
}

#include "dplay_blocking.inc"
}
