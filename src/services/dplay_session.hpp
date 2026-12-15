#pragma once
// DirectPlay 4 工作階段引擎（宿主端，不碰客體記憶體）：TCP/IP 服務提供者的 socket、名稱表、訊息佇列與 [MC-DPL4CS] 協定處理。
// - 每個 DirectPlay 物件一個 Engine。遊戲連接埠在 2300～2400 中取第一個 TCP 與 UDP 都可用者；主機另在 47624（或 DPAID_INetPort）
//   以 UDP 接收 DPSP_MSG_ENUMSESSIONS。系統訊息與保證訊息走 TCP（送往對方的接聽位址，每個目的地一條連出連線），
//   非保證的小訊息走 UDP；超過 udp_limit 的非保證訊息改走 TCP（交付保證是非保證的超集合）。
// - 服務提供者資料中的位址以 0.0.0.0 送出，接收端以封包來源位址補上（規格允許）；主機轉送加入者時填入補好的位址。
// - 名稱表 ID 依規格由主機配置：低 16 位元為未使用的索引、高 16 位元為遞增唯一值，再與 Reserved1 XOR。
// - 系統訊息只在佇列中放一份（to=0），所有本機玩家都可取得；DPRECEIVE_TOPLAYER 篩選時視為送給每個本機玩家。
// - 安全工作階段（SSPI／CAPI）、語音與群組擁有者沒有線上格式：收到相關訊息時忽略。
#include "dplay_wire.hpp"
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace x64arm::dplay {
using Clock=std::chrono::steady_clock;

namespace hr {
constexpr std::uint32_t ok=0,pending=0x8000000AU,invalid_params=0x80070057U,out_of_memory=0x8007000EU,unsupported=0x80004001U,generic=0x80004005U,
    no_interface=0x80004002U;
constexpr std::uint32_t make(std::uint32_t code){return 0x88770000U|code;}
constexpr std::uint32_t already_initialized=make(5),access_denied=make(10),active_players=make(20),buffer_too_small=make(30),
    cant_add_player=make(40),cant_create_group=make(50),cant_create_player=make(60),cant_create_session=make(70),invalid_flags=make(120),
    invalid_object=make(130),invalid_player=make(150),invalid_group=make(155),no_caps=make(160),no_connection=make(170),no_messages=make(190),
    no_name_server_found=make(200),no_players=make(210),no_sessions=make(220),send_too_big=make(230),timeout=make(240),unavailable=make(250),
    busy=make(270),user_cancel=make(280),player_lost=make(300),session_lost=make(310),uninitialized=make(320),no_new_players=make(330),
    invalid_password=make(340),connecting=make(350),connection_lost=make(360),unknown_message=make(370),cancel_failed=make(380),
    invalid_priority=make(390),not_handled=make(400),cancelled=make(410),aborted=make(420),buffer_too_large=make(1000),
    cant_create_process=make(1010),app_not_started=make(1020),invalid_interface=make(1030),no_service_provider=make(1040),
    unknown_application=make(1050),not_lobbied=make(1070),service_provider_loaded=make(1080),already_registered=make(1090),
    not_registered=make(1100),cant_load_security_package=make(2040),logon_denied=make(2080);
}
namespace sys {
constexpr std::uint32_t create=0x0003,destroy=0x0005,add_player_to_group=0x0007,delete_player_from_group=0x0021,session_lost=0x0031,
    host=0x0101,set_data=0x0102,set_name=0x0103,set_session_desc=0x0104,add_group_to_group=0x0105,delete_group_from_group=0x0106,
    chat=0x0109,send_complete=0x010D;
}
// API 層的玩家／群組旗標（DPPLAYER_*／DPGROUP_*）
constexpr std::uint32_t flag_server_player=0x100,flag_spectator=0x200,flag_local=0x8,flag_staging_area=0x800,flag_hidden=0x1000;
// DPSESSION_*
constexpr std::uint32_t session_new_players_disabled=1,session_migrate_host=4,session_no_message_id=8,session_join_disabled=0x20,
    session_keep_alive=0x40,session_no_data_messages=0x80,session_secure_server=0x100,session_private=0x200,
    session_password_required=0x400,session_multicast_server=0x800,session_client_server=0x1000,session_directplay_protocol=0x2000;
constexpr std::uint32_t id_sysmsg=0,id_all=0,id_server=1,id_unknown=0xFFFFFFFFU;
constexpr std::size_t udp_limit=1400;
constexpr std::size_t max_app_message=max_message-header_size-8;

struct Name {
    std::optional<std::u16string> short_name,long_name;
};
struct Player {
    std::uint32_t id{};
    bool group{},system{},local{};
    std::uint32_t flags{};           // flag_*（API 旗標）
    std::uint32_t system_player{};   // 所屬系統玩家（系統玩家為自己）
    Name name;
    Bytes remote_data,local_data;
    std::set<std::uint32_t> members;   // 群組內的玩家
    std::set<std::uint32_t> shortcuts; // AddGroupToGroup 加入的群組
    std::uint32_t parent{};            // CreateGroupInGroup 的上層群組
    std::uint64_t event{};             // 本機玩家的事件 HANDLE
    SockAddr stream,datagram;          // 系統玩家的 TCP／UDP 位址
    std::uint32_t version{protocol_version};
    Clock::time_point last_seen{};unsigned missed_pings{};
};
struct SystemMessage {
    std::uint32_t type{};
    std::uint32_t player_type{},id{},current_players{},parent{},flags{};
    Bytes data,local_data;
    Name name;
    std::uint32_t group{},player{};
    SessionDesc desc;
    std::u16string text;std::uint32_t chat_flags{},to_group{};
    std::uint32_t send_flags{},priority{},timeout{},msg_id{},result{},send_time{};std::uint64_t context{};
};
struct Message {
    std::uint32_t from{},to{};
    bool system{};
    Bytes data;
    SystemMessage sys;
    std::uint32_t priority{};
};
struct FoundSession {
    SessionDesc desc;
    SockAddr host;           // 主機的 TCP 接聽位址
    Clock::time_point seen{};
};

struct Socket {
    int fd{-1};
    Socket()=default;explicit Socket(int f):fd(f){}
    Socket(const Socket&)=delete;Socket& operator=(const Socket&)=delete;
    ~Socket();
};
struct Stream {
    std::shared_ptr<Socket> socket;
    SockAddr peer;           // 連出：目的地接聽位址；連入：對方來源位址
    bool outgoing{},connected{},failed{};
    Bytes in,out;
    Clock::time_point started{};
};

class Engine {
public:
    explicit Engine(bool external_io);
    ~Engine();
    Engine(const Engine&)=delete;Engine& operator=(const Engine&)=delete;

    // ── 服務提供者 ──
    bool sp_initialized{};
    std::optional<std::string> target_host; // DPAID_INet：列舉／加入的對象（空白時廣播）
    std::uint16_t target_port{};            // DPAID_INetPort：主機列舉連接埠
    bool external_io{};

    // ── 工作階段 ──
    bool open{},host{},lost{};
    SessionDesc session;               // name／password 存在 session 內
    std::uint32_t system_id{},name_server{};
    std::map<std::uint32_t,Player> players; // 玩家、群組與系統玩家
    std::deque<Message> queue;
    std::uint32_t queue_limit_messages{65536};
    std::map<Guid,FoundSession> found;  // EnumSessions 結果
    bool enumerating{};Clock::time_point enum_started{};Guid enum_app{};std::uint32_t enum_flags{};std::optional<std::u16string> enum_password;
    std::uint32_t next_msg_id{1};

    // 非同步請求（加入、要求 ID、列舉玩家）
    struct Request {
        std::uint32_t kind{};         // 1=ID、2=加入、3=列舉玩家
        bool done{};std::uint32_t result{hr::ok};std::uint32_t id{};
        std::vector<Player> listed;   // ENUMPLAYERSREPLY
        SessionDesc listed_desc;
        Clock::time_point deadline{};
    };
    std::map<std::uint32_t,Request> requests;std::uint32_t next_request{1};
    std::optional<std::uint32_t> join_request;   // 等待 SUPERENUMPLAYERSREPLY／ADDFORWARDREPLY
    std::optional<std::uint32_t> id_request;     // 等待 REQUESTPLAYERREPLY（規格中一次只有一個）
    std::optional<std::uint32_t> enum_players_request;

    // ── 操作（回傳 HRESULT；hr::pending 表示等待請求完成） ──
    std::uint32_t start_enum(const Guid& app,std::uint32_t flags,const std::optional<std::u16string>& password);
    void stop_enum();
    // 刪除 max_age 內沒有再回覆的工作階段（非同步列舉的快取淘汰）
    void prune_found(Clock::time_point now,Clock::duration max_age);
    // keep_instance：沿用 desc.instance（大廳指定的工作階段 GUID）；否則產生新的
    std::uint32_t create_session(const SessionDesc& desc,bool keep_instance=false);
    std::uint32_t begin_join(const Guid& instance,const std::optional<std::u16string>& password,std::uint32_t& request);
    void finish_join(bool ok);
    std::uint32_t begin_request_id(bool group,std::uint32_t& request);
    std::uint32_t allocate_id(bool group,std::uint32_t flags,std::uint32_t& id); // 主機本地配置
    std::uint32_t add_local_player(std::uint32_t id,const Name& name,const Bytes& data,std::uint32_t flags,std::uint64_t event);
    std::uint32_t add_local_group(std::uint32_t id,std::uint32_t parent,const Name& name,const Bytes& data,std::uint32_t flags);
    std::uint32_t destroy(std::uint32_t id,bool group);
    std::uint32_t add_to_group(std::uint32_t group,std::uint32_t player);
    std::uint32_t remove_from_group(std::uint32_t group,std::uint32_t player);
    std::uint32_t add_group_to_group(std::uint32_t parent,std::uint32_t group);
    std::uint32_t remove_group_from_group(std::uint32_t parent,std::uint32_t group);
    std::uint32_t set_data(std::uint32_t id,bool group,const Bytes& data,bool local,bool guaranteed);
    std::uint32_t set_name(std::uint32_t id,bool group,const Name& name,bool local);
    std::uint32_t set_session_desc(const SessionDesc& desc,bool local);
    std::uint32_t send(std::uint32_t from,std::uint32_t to,std::span<const std::uint8_t> data,bool guaranteed,std::uint32_t priority);
    std::uint32_t chat(std::uint32_t from,std::uint32_t to,const std::u16string& text,bool guaranteed);
    std::uint32_t begin_enum_players(const Guid& instance,std::uint32_t& request);
    void close();

    // 收送與計時；回傳是否有新訊息進入佇列
    bool pump();
    bool active() const;
    // 依目的地篩選佇列訊息
    bool matches(const Message& m,std::uint32_t flags,std::uint32_t from,std::uint32_t to) const;
    std::uint32_t player_count() const; // 不含群組與系統玩家
    std::set<std::uint32_t> recipients(std::uint32_t to) const; // 展開群組／全部玩家
    std::set<std::uint32_t> notify_players; // 本輪有新訊息的本機玩家（服務層據此觸發事件）
    bool notify_all{};

    // 診斷：目前使用的連接埠
    std::uint16_t game_port() const {return port_;}
    std::uint16_t enum_port_bound() const {return enum_bound_;}
private:
    std::shared_ptr<Socket> listen_,udp_,enum_udp_;
    std::uint16_t port_{},enum_bound_{};
    std::vector<Stream> streams_;
    // 加入：1=等待 ID、2=等待名稱表
    SockAddr host_address_;unsigned join_stage_{};std::optional<std::u16string> join_password_;
    // 主機：ID 配置
    std::uint32_t uniqueness_{1};
    std::set<std::uint16_t> indices_;
    // 主機：等待 ADDFORWARDACK 的加入者
    struct PendingJoin {std::uint32_t joiner{};SockAddr reply;std::set<std::uint32_t> waiting;Clock::time_point deadline{};};
    std::vector<PendingJoin> joins_;
    // 分段重組
    struct Reassembly {std::uint32_t total{},received{};Bytes data;std::vector<bool> got;Clock::time_point started{};};
    std::map<Guid,Reassembly> fragments_;
    Clock::time_point last_ping_{};

    std::uint32_t bind_ports();
    bool bind_enum();
    void close_sockets();
    SockAddr reply_address() const; // 標頭中的回覆位址（0.0.0.0:遊戲埠）
    std::uint32_t make_id(bool server);
    void release_id(std::uint32_t id);
    Stream* stream_to(const SockAddr& target);
    void send_tcp(const SockAddr& target,Bytes message);
    void send_udp(const SockAddr& target,const Bytes& message);
    void send_system(std::uint32_t system_player,Bytes message); // 送到系統玩家的 TCP 位址
    void broadcast(const Bytes& message,std::uint32_t except=0);   // 送給所有遠端系統玩家
    void enqueue(Message m);
    void sys_message(SystemMessage s);
    void local_sys_message(SystemMessage s,std::uint32_t subject); // 只在有其他本機玩家時排入
    Entry entry_of(const Player& p,bool for_wire) const;
    Player player_of(const Entry& e,bool group) const;
    void remove_player(std::uint32_t id,bool notify);
    void lose_system_player(std::uint32_t system);
    void drop_system(std::uint32_t system); // 主機：宣告系統玩家離開並移除
    void become_host();
    Bytes name_table(std::uint16_t command,bool super_packed,bool include_password);
    void handle(std::span<const std::uint8_t> message,const SockAddr& source,bool tcp);
    void handle_system(const Frame& f,const SockAddr& source,const SockAddr& reply);
    void handle_app(std::span<const std::uint8_t> body,bool tcp);
    void flush(std::chrono::milliseconds limit); // 關閉前送出已排入的 TCP 資料（有上限）
    void timers(Clock::time_point now);
};
}
