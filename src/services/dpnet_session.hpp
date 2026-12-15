#pragma once
// DirectPlay 8 工作階段引擎（宿主端，不碰客體記憶體）：TCP/IP 服務提供者（IPv4 UDP）上的
// [MC-DPL8R] 可靠傳輸、[MC-DPLHP] 主機列舉與 [MC-DPL8CS] 核心協定。每個 IDirectPlay8Peer／Client／Server 一個 Engine。
// - 傳輸（dpnet_link.cpp）：每個遠端位址一條連線；CONNECT／CONNECTED 交握、8 位元序號、64 框架視窗、累積與選擇性確認、
//   重送（2.5×RTT＋100 毫秒，最多 10 次）、非保證框架逾時後以 send 遮罩宣告放棄、多框架訊息、合併酬載接收、KeepAlive、
//   END_STREAM 正常關閉與 HARD_DISCONNECT。簽章連線（FAST／FULL_SIGNED）不支援：不送也不接受 CONNECTED_SIGNED。
// - 列舉：主機在遊戲連接埠與共用的 6073（SO_REUSEPORT，DPNSESSION_NODPNSVR 時不開）接收 EnumQuery，回覆一律從遊戲連接埠送出。
//   沒有指定連接埠時遊戲連接埠取 2302～2400 第一個可用者。Connect 的主機位址沒有連接埠時先對 6073 送列舉找到遊戲連接埠。
// - 核心：名稱表、連線交握（用戶端／伺服器與點對點）、點對點網狀連線（既有同儕連向新同儕並送 SEND_PLAYER_DPNID）、
//   群組與資訊更新（非主機送 REQ_* 由主機廣播）、處理完成確認、TerminateSession／DestroyPeer、完整性檢查與主機移轉
//   （名稱表操作紀錄＋NAMETABLE_VERSION／REQ／ACK_NAMETABLE_OP／RESYNC_VERSION）。
// - 規格沒有定義的部分：主機拒絕群組／資訊請求時沒有回覆訊息，請求端先以本機名稱表驗證，主機拒絕時請求維持到關閉；
//   SetApplicationDesc 以自訂的 0xDD 訊息（內容為 80 位元組應用程式描述＋可變資料）通知其他參與者，與 Windows 互通未驗證。
// - 事件以佇列交給服務層，由客體執行緒依序呼叫訊息處理常式；需要回覆的事件（列舉查詢、連線指示、處理完成）帶 token。
#include "dpnet_wire.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace x64arm::dpnet {
using Clock=std::chrono::steady_clock;

namespace hr {
constexpr std::uint32_t ok=0,pending=0x0015800EU,equal=0x00158005U,not_equal=0x0015800AU,generic=0x80004005U,invalid_param=0x80070057U,
    unsupported=0x80004001U,no_interface=0x80004002U,out_of_memory=0x8007000EU,invalid_pointer=0x80004003U;
constexpr std::uint32_t make(std::uint32_t code){return 0x80158000U+code;}
constexpr std::uint32_t aborted=make(0x30),addressing=make(0x40),already_closing=make(0x50),already_connected=make(0x60),
    already_disconnecting=make(0x70),already_initialized=make(0x80),already_registered=make(0x90),buffer_too_small=make(0x100),
    cannot_cancel=make(0x110),cant_create_group=make(0x120),cant_create_player=make(0x130),cant_launch_application=make(0x140),
    connecting=make(0x150),connection_lost=make(0x160),conversion=make(0x170),data_too_large=make(0x175),does_not_exist=make(0x180),
    duplicate_command=make(0x190),endpoint_not_receiving=make(0x200),enum_query_too_large=make(0x210),enum_response_too_large=make(0x220),
    exception=make(0x230),group_not_empty=make(0x240),hosting=make(0x250),host_rejected_connection=make(0x260),
    host_terminated_session=make(0x270),incomplete_address=make(0x280),invalid_address_format=make(0x290),invalid_application=make(0x300),
    invalid_command=make(0x310),invalid_device_address=make(0x320),invalid_endpoint=make(0x330),invalid_flags=make(0x340),
    invalid_group=make(0x350),invalid_handle=make(0x360),invalid_host_address=make(0x370),invalid_instance=make(0x380),
    invalid_interface=make(0x390),invalid_object=make(0x400),invalid_password=make(0x410),invalid_player=make(0x420),
    invalid_priority=make(0x430),invalid_string=make(0x440),invalid_url=make(0x450),invalid_version=make(0x460),no_caps=make(0x470),
    no_connection=make(0x480),no_host_player=make(0x490),no_more_address_components=make(0x500),no_response=make(0x510),
    not_allowed=make(0x520),not_host=make(0x530),not_ready=make(0x540),not_registered=make(0x550),player_already_in_group=make(0x560),
    player_lost=make(0x570),player_not_in_group=make(0x580),player_not_reachable=make(0x590),send_too_large=make(0x600),
    session_full=make(0x610),table_full=make(0x620),timed_out=make(0x630),uninitialized=make(0x640),user_cancel=make(0x650);
}
// DPN_MSGID_*
namespace mid {
constexpr std::uint32_t base=0xFFFF0000U;
constexpr std::uint32_t add_player_to_group=base|0x1,application_desc=base|0x2,async_op_complete=base|0x3,client_info=base|0x4,
    connect_complete=base|0x5,create_group=base|0x6,create_player=base|0x7,destroy_group=base|0x8,destroy_player=base|0x9,
    enum_hosts_query=base|0xA,enum_hosts_response=base|0xB,group_info=base|0xC,host_migrate=base|0xD,indicate_connect=base|0xE,
    indicated_connect_aborted=base|0xF,peer_info=base|0x10,receive=base|0x11,remove_player_from_group=base|0x12,return_buffer=base|0x13,
    send_complete=base|0x14,server_info=base|0x15,terminate_session=base|0x16,create_thread=base|0x17,destroy_thread=base|0x18,
    nat_resolver_query=base|0x101;
}
// DPNSESSION_*
namespace session_flag {
constexpr std::uint32_t client_server=0x1,migrate_host=0x4,no_dpnsvr=0x40,require_password=0x80,no_enums=0x100,fast_signed=0x200,full_signed=0x400;
}
// DPNSEND_*
namespace send_flag {
constexpr std::uint32_t no_copy=0x1,no_complete=0x2,complete_on_process=0x4,guaranteed=0x8,non_sequential=0x10,no_loopback=0x20,
    priority_low=0x40,priority_high=0x80,coalesce=0x100,sync=0x80000000U;
}
// DPNDESTROYPLAYERREASON_*／DPNDESTROYGROUPREASON_*
namespace reason {
constexpr std::uint32_t normal=1,connection_lost=2,session_terminated=3,host_destroyed_player=4,auto_destructed=2;
}
constexpr std::uint32_t player_local=0x2,player_host=0x4,group_autodestruct=0x1;
constexpr std::uint32_t receive_guaranteed=0x1,receive_coalesced=0x2;
constexpr std::uint32_t info_name=0x1,info_data=0x2;
constexpr std::uint32_t max_enum_payload=983;
constexpr std::uint32_t update_application_desc=msg::update_application_desc; // 規格未定義，見檔頭

enum class Mode {peer,client,server};

struct Caps {
    std::uint32_t connect_timeout{200},connect_retries{14},keepalive{25000};
    // DPN_CAPS_EX
    std::uint32_t max_recv_message{0xFFFFFFFFU},send_retries{10},max_send_retry_interval{5000},drop_threshold{7},throttle{25},
        hard_disconnect_sends{3},max_hard_disconnect_period{500};
};
struct SpCaps {
    std::uint32_t threads{},enum_count{5},enum_retry{1500},enum_timeout{1500},buffers_per_thread{3},system_buffer{8192};
};
struct Adapter {Guid guid{};std::array<std::uint8_t,4> ip{};std::u16string name;};
// 本機 IPv4 介面（不含迴路；沒有任何介面時回 127.0.0.1）。GUID 由位址決定。
std::vector<Adapter> adapters();
Guid adapter_guid(const std::array<std::uint8_t,4>& ip);

struct Player {
    std::uint32_t id{},owner{},flags{},version{},dnet_version{dpnet::dnet_version};
    std::optional<std::u16string> name;Bytes data;std::string url;
    std::uint32_t link{};                    // 直接連線（本機玩家、群組與沒有連線者為 0）
    std::set<std::uint32_t> members;         // 群組成員
    bool indicated{};                        // 已排入 CREATE_PLAYER／CREATE_GROUP
    bool group() const {return flags&entry_flag::group;}
    bool local() const {return flags&entry_flag::local;}
};

struct Event {
    std::uint32_t type{};
    std::uint32_t player{},group{};
    std::uint32_t result{},reason{},flags{};
    std::uint64_t handle{},context{};
    std::uint64_t token{};                   // 需要回覆：answer_enum／answer_connect／processed；RECEIVE 為 0 時不需回覆
    Bytes data;
    std::optional<Addr> sender;Addr device;
    AppDesc desc;
    std::uint32_t rtt{},send_time{},max_response{};
};

struct ConnectionInfo {
    std::uint32_t rtt{},throughput{},peak_throughput{},bytes_sent_g{},packets_sent_g{},bytes_sent_ng{},packets_sent_ng{},bytes_retried{},
        packets_retried{},bytes_dropped{},packets_dropped{},messages_high{},messages_high_timeout{},messages_normal{},messages_normal_timeout{},
        messages_low{},messages_low_timeout{},bytes_received_g{},packets_received_g{},bytes_received_ng{},packets_received_ng{},messages_received{};
};

struct Socket {
    int fd{-1};
    Socket()=default;explicit Socket(int f):fd(f){}
    Socket(const Socket&)=delete;Socket& operator=(const Socket&)=delete;
    ~Socket();
};

class Engine {
public:
    Engine(Mode mode,bool external_io);
    ~Engine();
    Engine(const Engine&)=delete;Engine& operator=(const Engine&)=delete;

    const Mode mode;
    const bool external_io;
    enum class State {idle,connecting,connected,hosting,closing,closed};
    State state{State::idle};
    AppDesc desc;
    std::uint32_t local_id{},host_id{};
    std::map<std::uint32_t,Player> table;
    std::uint32_t nametable_version{};
    std::deque<Event> events;
    Caps caps;SpCaps sp;
    // 連線前的本機資訊（SetPeerInfo／SetClientInfo／SetServerInfo）
    std::optional<std::u16string> my_name;Bytes my_data;

    // ── 操作：回傳 HRESULT；hr::pending 表示以事件完成。sync 的操作不產生完成事件（Connect 除外），結果以 op_result 取得 ──
    std::uint32_t enum_hosts(const std::optional<Guid>& application,const std::optional<std::string>& host,std::uint16_t port,
                             std::uint16_t local_port,Bytes data,std::uint32_t count,std::uint32_t retry,std::uint32_t timeout,
                             std::uint64_t context,bool sync,std::uint64_t& handle);
    std::uint32_t connect(const AppDesc& wanted,const std::string& host,std::uint16_t port,std::uint16_t local_port,Bytes connect_data,
                          std::uint64_t player_context,std::uint64_t context,bool sync,std::uint64_t& handle);
    std::uint32_t host(const AppDesc& wanted,std::uint16_t port,std::uint64_t player_context);
    std::uint32_t send(std::uint32_t to,Bytes data,std::uint32_t timeout,std::uint64_t context,std::uint32_t flags,std::uint64_t& handle);
    std::uint32_t cancel(std::uint64_t handle);
    // DPNCANCEL_*：CONNECT／ENUM／SEND／ALL_OPERATIONS；PLAYER_SENDS 時 player 為對象（priority 位元篩選）
    std::uint32_t cancel_all(std::uint32_t flags,std::uint32_t player);
    std::uint32_t create_group(const std::optional<std::u16string>& name,const Bytes& data,std::uint32_t flags,std::uint64_t group_context,
                               std::uint64_t context,bool sync,std::uint64_t& handle);
    std::uint32_t destroy_group(std::uint32_t group,std::uint64_t context,bool sync,std::uint64_t& handle);
    std::uint32_t add_to_group(std::uint32_t group,std::uint32_t player,std::uint64_t context,bool sync,std::uint64_t& handle);
    std::uint32_t remove_from_group(std::uint32_t group,std::uint32_t player,std::uint64_t context,bool sync,std::uint64_t& handle);
    // target：0 為本機玩家（SetPeerInfo／SetClientInfo／SetServerInfo），否則為群組
    std::uint32_t set_info(std::uint32_t target,const std::optional<std::u16string>& name,const Bytes& data,std::uint32_t info_flags,
                           std::uint64_t context,bool sync,std::uint64_t& handle);
    std::uint32_t set_app_desc(const AppDesc& wanted);
    std::uint32_t destroy_player(std::uint32_t id,const Bytes& data);
    std::uint32_t terminate_session(const Bytes& data);
    // 關閉：取消所有操作並排入本機的 DESTROY_* 事件；immediate 時以 HARD_DISCONNECT 結束連線
    void close(bool immediate);
    // 服務層對需要回覆的事件的答覆
    void answer_enum(std::uint64_t token,bool respond,Bytes response);
    void answer_connect(std::uint64_t token,bool accept,Bytes reply,std::uint64_t player_context);
    void processed(std::uint64_t token);

    // ── 查詢 ──
    struct OpState {bool done{};std::uint32_t result{};Bytes reply;std::uint32_t local{};};
    std::optional<OpState> op_result(std::uint64_t handle) const;
    void forget_op(std::uint64_t handle);
    const Player* player(std::uint32_t id) const;
    std::optional<std::string> address_of(std::uint32_t id) const;      // 遠端玩家的 URL
    std::optional<Addr> local_address() const;                          // 0.0.0.0:遊戲連接埠
    std::uint16_t game_port() const {return port_;}
    std::uint32_t send_queue(std::uint32_t id,std::uint32_t priorities,std::uint32_t& messages,std::uint32_t& bytes) const;
    std::optional<ConnectionInfo> connection_info(std::uint32_t id) const;
    std::uint32_t player_count() const;
    bool active() const;
    bool idle() const {return state==State::idle || state==State::closed;}

    // 收送與計時；回傳是否有新事件
    bool pump();
private:
    // ── 傳輸（dpnet_link.cpp） ──
    struct Frame {
        std::uint8_t seq{},command{},control{};Bytes payload;
        bool reliable{},keepalive{},end_stream{},sacked{};unsigned retries{};
        Clock::time_point sent{},due{};std::uint64_t message{};bool last{};
    };
    struct OutMessage {
        std::uint64_t id{};Bytes data;bool core{},reliable{},sequential{};std::size_t framed{};
        unsigned priority{1};std::optional<Clock::time_point> deadline;
    };
    // placeholder：對方以 send 遮罩宣告放棄的序號；delivered：非循序框架已提前交付
    struct InFrame {bool placeholder{},delivered{};std::uint8_t command{},control{};Bytes payload;};
    enum class LinkState {connect_out,connect_in,up,closing,down};
    struct Link {
        std::uint32_t id{};Addr peer;std::uint32_t session{};LinkState state{};
        std::uint8_t cframe_id{};unsigned connect_tries{};Clock::time_point connect_due{},started{};
        std::uint8_t next_send{},next_recv{};
        std::deque<Frame> window;
        std::array<std::deque<OutMessage>,3> queue;std::optional<OutMessage> current;
        std::map<std::uint64_t,std::pair<unsigned,bool>> inflight; // 訊息 → （未確認框架、已全部切出）
        std::map<std::uint8_t,InFrame> early;   // 序號 → 尚未依序處理的框架
        Bytes assembling;bool assembling_active{};bool assembling_reliable{};std::uint8_t assembling_user{};
        std::set<std::uint8_t> dropped;         // 放棄重送的非保證框架（依 send 遮罩告知對方）
        bool ack_needed{},ack_now{},ack_response{},ack_retry{};Clock::time_point ack_due{};
        Clock::time_point last_receive{},last_send{};
        double rtt{200.0};bool rtt_known{};
        bool closing_requested{},sent_end{},end_acked{},got_end{};Clock::time_point end_deadline{};
        bool hard{};unsigned hard_left{};Clock::time_point hard_due{};
        std::uint32_t remote_version{protocol_version};
        bool notified_up{},failed{},graceful{},reported{}; // reported：已通知核心連線結束
        ConnectionInfo stats;
        std::uint64_t bytes_window_start{};Clock::time_point throughput_start{};
    };
    std::map<std::uint32_t,Link> links_;std::map<Addr,std::uint32_t> by_addr_;std::uint32_t next_link_{1};
    std::shared_ptr<Socket> udp_,enum_udp_;std::uint16_t port_{};
    bool accepting_{};
    std::uint64_t next_message_{1};

    std::uint32_t bind_game(std::uint16_t port);
    bool bind_enum();
    void close_sockets();
    void send_raw(const Addr& to,const Bytes& packet);
    Link* link(std::uint32_t id);
    const Link* link(std::uint32_t id) const;
    std::uint32_t open_link(const Addr& to);           // 開始連出（回傳連線 ID）
    std::uint64_t link_send(std::uint32_t id,Bytes data,bool core,bool reliable,bool sequential,unsigned priority,
                            std::optional<Clock::time_point> deadline={});
    void link_close(std::uint32_t id,bool hard);
    void receive_datagram(std::span<const std::uint8_t> data,const Addr& from,bool enum_socket);
    void receive_cframe(const CFrame& f,const Addr& from);
    void receive_dframe(Link& l,std::span<const std::uint8_t> data);
    void process_acks(Link& l,std::uint8_t nrcv,std::uint64_t sack_mask,std::uint8_t seq_base,std::uint64_t send_mask,Clock::time_point now);
    void deliver_frame(Link& l,std::uint8_t command,std::uint8_t control,std::span<const std::uint8_t> payload);
    void deliver_piece(Link& l,std::uint8_t command,std::span<const std::uint8_t> data,bool coalesced);
    void advance_receive(Link& l);
    void fill_window(Link& l,Clock::time_point now);
    void transmit(Link& l,Frame& f,bool retry,Clock::time_point now);
    std::uint64_t sack_mask_of(const Link& l) const;
    std::uint64_t send_mask_of(const Link& l,std::uint8_t seq) const;
    void send_sack(Link& l,Clock::time_point now);
    void link_timers(Link& l,Clock::time_point now);
    void link_up(Link& l,Clock::time_point now);
    void link_down(Link& l,bool graceful);
    void finish_messages(Link& l,std::uint32_t result);
    void settle(Link& l,std::uint64_t message);
    void schedule_ack(Link& l,bool poll,bool retry,bool quick,Clock::time_point now);
    void flush();                                       // 把佇列中的訊息切成框架送出（所有連線）
    Clock::duration retry_timeout(const Link& l,unsigned retries) const;

    // ── 核心（dpnet_session.cpp） ──
    struct Op {
        enum class Kind {enumerate,connect,send,group,info} kind{};
        std::uint64_t context{};bool sync{};bool done{};std::uint32_t result{};Bytes reply;std::uint32_t local{};
        unsigned pending{};                       // 傳送：尚未完成的連線訊息
        bool no_complete{},complete_on_process{};std::uint32_t send_start{};std::uint32_t target{};
        std::uint32_t request{};                  // 群組／資訊請求的 packet context
        std::uint32_t priority{1};std::uint64_t group_context{};
    };
    std::map<std::uint64_t,Op> ops_;std::uint64_t next_handle_{1};
    std::map<std::uint64_t,std::uint64_t> message_op_;     // 連線訊息 → 操作
    std::map<std::uint32_t,std::pair<std::uint64_t,std::uint32_t>> completion_op_; // 處理完成 context → （操作、連線；本機為 0）
    std::uint32_t next_context_{1};
    std::map<std::uint64_t,std::pair<std::uint32_t,std::uint32_t>> completions_; // 收到的 token → （連線、context；本機為連線 0）
    std::set<std::uint64_t> abandoned_;                     // 連線指示等待答覆時連線已中斷
    std::map<std::uint32_t,std::vector<Event>> held_;       // 尚未指示 CREATE_PLAYER 的玩家送來的資料
    std::map<std::uint32_t,std::uint32_t> peer_versions_;   // 主機：各同儕回報的名稱表版本
    std::uint32_t resync_{};
    std::map<std::uint32_t,std::uint64_t> requests_;       // 群組／資訊請求 context → 操作
    struct PendingRequest {Bytes packet;std::uint32_t sent_to{};};  // sent_to：送出時的主機（0＝沒有送出）
    std::map<std::uint32_t,PendingRequest> request_packets_; // 尚未完成的請求封包（主機移轉完成後重送給新主機）
    std::uint64_t next_token_{1};

    // 列舉
    struct Enumeration {
        std::uint64_t handle{};std::optional<Guid> application;Addr target;Bytes data;
        std::uint32_t remaining{},retry{},timeout{};Clock::time_point next_send{},deadline{};bool infinite{};
        std::map<std::uint16_t,Clock::time_point> sent;std::uint16_t next_id{};
    };
    std::vector<Enumeration> enums_;
    struct Query {Addr from;std::uint16_t id{};};
    std::map<std::uint64_t,Query> queries_;

    // 連線（連入方：主機／伺服器；連出方：同儕／用戶端）
    struct Joiner {
        std::uint32_t link{};enum class Stage {wait_info,indicating,wait_ack} stage{Stage::wait_info};
        ConnectInfo info;std::uint64_t token{};std::uint32_t dpnid{};std::uint64_t context{};Clock::time_point deadline{};
    };
    std::map<std::uint32_t,Joiner> joiners_;               // 連線 ID → 加入者
    struct Joining {
        enum class Stage {discover,linking,wait_info,wait_peers} stage{Stage::linking};
        std::uint64_t handle{};std::uint32_t link{};AppDesc wanted;Bytes connect_data;std::uint64_t player_context{};
        Addr host;std::uint16_t discover_id{};unsigned discover_tries{};Clock::time_point next_try{},deadline{};
        std::set<std::uint32_t> waiting;Bytes reply;ConnectReply info;
    };
    std::optional<Joining> joining_;
    std::map<std::uint32_t,std::uint32_t> link_player_;    // 連線 → 遠端玩家
    std::map<std::uint32_t,std::uint32_t> instructed_;     // 連出中的連線 → 新同儕（INSTRUCT_CONNECT）
    std::map<std::uint32_t,Clock::time_point> stray_;      // 尚未表明身分的連入連線 → 期限
    std::map<std::uint32_t,std::uint64_t> join_context_;   // 主機：新玩家 → INDICATE_CONNECT 給的 context
    std::uint64_t host_player_context_{};
    // 主機配置
    std::uint32_t next_index_{1};
    // 名稱表操作紀錄（主機移轉用）：版本 → 完整封包
    std::map<std::uint32_t,Bytes> ops_log_;
    // 完整性檢查（主機）：受檢者 → 請求者
    std::map<std::uint32_t,std::uint32_t> integrity_;
    // 主機移轉
    struct Migration {std::uint32_t old_host{};std::set<std::uint32_t> waiting;std::map<std::uint32_t,std::uint32_t> versions;Clock::time_point deadline{};
        std::optional<std::uint32_t> asked;
        std::vector<std::uint32_t> dropped;   // 已在本機移除、完成時廣播 DESTROY_PLAYER 的玩家（略過的候選者）
        std::vector<std::pair<std::uint32_t,std::uint32_t>> removals;  // 移轉中要移除的玩家與原因（完成時以 host_remove_player 移除）
        bool forced{};                        // 逾時：不再向同儕要操作，直接完成
    };
    std::optional<Migration> migration_;
    // 非主機：等候選者送 HOST_MIGRATE（候選者、期限、最初失去的主機、逾時或斷線而略過的候選者）
    struct AwaitingHost {std::uint32_t candidate{};Clock::time_point deadline{};std::uint32_t original{};std::vector<std::uint32_t> dropped;};
    std::optional<AwaitingHost> awaiting_host_;
    std::vector<std::pair<std::uint32_t,Bytes>> deferred_requests_; // 新主機：移轉完成前收到的請求（請求者、封包）
    bool terminated_{};

    std::uint64_t new_op(Op op);
    void complete_op(std::uint64_t handle,std::uint32_t result);
    void post(Event e);
    std::uint32_t make_dpnid();
    std::uint32_t bump_version();
    Entry entry_of(const Player& p) const;
    Player player_of(const Entry& e) const;
    std::string url_for(const Addr& a) const;
    void send_core(std::uint32_t link,Bytes packet);
    void send_core_to(std::uint32_t player,Bytes packet);
    void broadcast_core(const Bytes& packet,std::uint32_t except=0);   // 所有直接連線的遠端玩家
    void log_op(std::uint32_t version,const Bytes& packet);
    // 名稱表操作（本機套用＋事件）
    void add_entry(Player p,bool indicate);
    void remove_player(std::uint32_t id,std::uint32_t why,bool notify);
    void remove_group(std::uint32_t id,std::uint32_t why);
    void indicate_player(Player& p,std::uint64_t context);
    void indicate_group(Player& g,std::uint64_t context);
    void apply_op(std::span<const std::uint8_t> packet,std::uint32_t from_link);
    // 處理收到的核心訊息
    void core_message(std::uint32_t link,std::span<const std::uint8_t> packet);
    void app_message(std::uint32_t link,Bytes data,bool reliable,bool coalesced);
    void on_link_up(std::uint32_t link);
    void on_link_down(std::uint32_t link,bool graceful);
    void on_enum_query(const Addr& from,const EnumQuery& q);
    void on_enum_response(const Addr& from,const EnumResponse& r);
    void handle_connect_info(std::uint32_t link,std::span<const std::uint8_t> packet);
    void handle_send_connect_info(std::uint32_t link,std::span<const std::uint8_t> packet);
    void finish_join(std::uint32_t result,Bytes reply={});
    void complete_peer_join();
    void reject(std::uint32_t link,std::uint32_t result,const Bytes& reply);
    void accept_joiner(Joiner& j);
    void joiner_acked(std::uint32_t link);
    void lose_session(std::uint32_t result,const Bytes& data);
    void begin_migration(std::uint32_t old_host);
    void finish_migration();
    void session_timers(Clock::time_point now);
    void enum_timers(Clock::time_point now);
    void message_done(std::uint64_t message,std::uint32_t result);
    void finish_send(std::uint64_t handle,std::uint32_t result); // 一個收件者完成
    bool unqueue(std::uint64_t message);
    std::vector<std::uint32_t> expand(std::uint32_t to) const;
    // 主機端的名稱表操作（本機 API 與同儕請求共用）
    std::uint32_t host_create_group(const std::optional<std::u16string>& name,const Bytes& data,std::uint32_t flags,std::uint32_t requester,
                                    std::uint32_t ctx,std::uint64_t group_context);
    std::uint32_t host_destroy_group(std::uint32_t group,std::uint32_t requester,std::uint32_t ctx,std::uint32_t why);
    std::uint32_t host_membership(std::uint32_t group,std::uint32_t player,bool add,std::uint32_t requester,std::uint32_t ctx);
    std::uint32_t host_update_info(std::uint32_t id,std::uint32_t flags,const std::optional<std::u16string>& name,const Bytes& data,
                                   std::uint32_t requester,std::uint32_t ctx);
    void host_remove_player(std::uint32_t id,std::uint32_t why);  // 本機移除＋廣播 DESTROY_PLAYER＋自動銷毀群組
    void complete_request(std::uint32_t requester,std::uint32_t ctx,std::uint64_t group_context_from_op=0);
    void request(Bytes packet,std::uint32_t ctx);
    void redirect_requests();
    void migration_step();
    void retire_player(std::uint32_t id,std::uint32_t why);
    std::uint32_t host_request(std::uint32_t from,std::span<const std::uint8_t> packet,std::uint64_t group_context);
    std::uint32_t local_op(Op op,std::uint64_t& handle);         // 立即完成的操作（sync 時不產生事件）
};
}
