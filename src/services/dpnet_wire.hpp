#pragma once
// DirectPlay 8 的線上格式（只處理位元組，不碰 socket 與客體記憶體）：
// - [MC-DPL8R]：CFRAME（CONNECT／CONNECTED／HARD_DISCONNECT／SACK）與 DFRAME（含 SACK／send 遮罩與合併酬載）。
// - [MC-DPLHP]：EnumQuery／EnumResponse（第一個位元組為 0）。
// - [MC-DPL8CS]：核心訊息（dwPacketType 0xC1～0xE4）。可變欄位的 offset 一律從 dwPacketType 之後起算。
// - DN_ADDRESSING_URL：x-directplay:/provider=…;hostname=…;port=…（TCP/IP 服務提供者，IPv4）。
// 全部小端；格式錯誤以 std::nullopt 表示，呼叫端依規格忽略。
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::dpnet {
using Bytes=std::vector<std::uint8_t>;
using Guid=std::array<std::uint8_t,16>;
using View=std::span<const std::uint8_t>;

struct Addr {
    std::array<std::uint8_t,4> ip{};
    std::uint16_t port{};
    bool operator==(const Addr&) const=default;
    bool operator<(const Addr& o) const {return ip!=o.ip?ip<o.ip:port<o.port;}
};
std::string dotted(const Addr&);
std::optional<std::array<std::uint8_t,4>> parse_ipv4(std::string_view);

// ── 小端讀寫 ──
void put8(Bytes&,std::uint8_t);
void put16(Bytes&,std::uint16_t);
void put32(Bytes&,std::uint32_t);
void put64(Bytes&,std::uint64_t);
void put_guid(Bytes&,const Guid&);
void patch32(Bytes&,std::size_t at,std::uint32_t);
std::uint32_t get32(View,std::size_t at); // 呼叫端先確認範圍
class Reader {
public:
    explicit Reader(View d,std::size_t at=0):d_(d),at_(at){}
    std::uint8_t u8();
    std::uint16_t u16();
    std::uint32_t u32();
    std::uint64_t u64();
    Guid guid();
    View bytes(std::size_t n);
    bool ok() const {return !bad_;}
    std::size_t at() const {return at_;}
    std::size_t left() const {return bad_?0:d_.size()-at_;}
private:
    bool take(std::size_t n);
    View d_;std::size_t at_{};bool bad_{};
};
Bytes wide_bytes(std::u16string_view); // 含結尾 NUL
// 可變欄位（offset 從 base 起算；offset 0 表示沒有）。超出範圍為 nullopt。
std::optional<Bytes> blob(View packet,std::uint32_t offset,std::uint32_t size,std::size_t base=4);
// UTF-16 字串欄位：必須偶數長度且以 NUL 結尾（多餘的 NUL 去除）。沒有時為內層 nullopt。
std::optional<std::optional<std::u16string>> wide(View packet,std::uint32_t offset,std::uint32_t size,std::size_t base=4);

// ── 位址 URL ──
constexpr Guid sp_tcpip{0xa0,0x7b,0xfe,0xeb,0x8d,0x62,0xd2,0x11,0xae,0x0f,0x00,0x60,0x97,0xb0,0x14,0x11};
std::string guid_url_text(const Guid&); // %7BXXXXXXXX-…%7D
std::string tcpip_url(const Addr&,const std::optional<Guid>& device={});
// URL 的元件（鍵名不分大小寫、值已解除 % 跳脫）；不是 x-directplay:/ 開頭為 nullopt
struct UrlParts {
    std::optional<Guid> provider,device;
    std::optional<std::string> hostname;
    std::optional<std::uint16_t> port;
    bool bad_port{}; // port 不是 0～65535 的十進位數字
};
std::optional<UrlParts> parse_url(std::string_view url);
std::optional<Guid> parse_guid_text(std::string_view); // {XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}

// ── [MC-DPL8R] ──
constexpr std::uint32_t protocol_version=0x00010006U;
namespace cmd {
constexpr std::uint8_t data=0x01,reliable=0x02,sequential=0x04,poll=0x08,new_msg=0x10,end_msg=0x20,user1=0x40,user2=0x80,cframe=0x80;
}
namespace ctl {
constexpr std::uint8_t retry=0x01,keepalive=0x02,coalesce=0x04,end_stream=0x08,sack1=0x10,sack2=0x20,send1=0x40,send2=0x80;
}
namespace op {
constexpr std::uint8_t connect=0x01,connected=0x02,connected_signed=0x03,hard_disconnect=0x04,sack=0x06;
}
namespace sackf {
constexpr std::uint8_t response=0x01,sack1=0x02,sack2=0x04,send1=0x08,send2=0x10;
}
struct CFrame {
    std::uint8_t command{},opcode{},msg_id{},rsp_id{};
    std::uint32_t version{},session{},timestamp{};
    // SACK
    std::uint8_t flags{},retry{},nseq{},nrcv{};
    std::uint64_t sack_mask{},send_mask{};
};
std::optional<CFrame> parse_cframe(View);
Bytes cframe(std::uint8_t command,std::uint8_t opcode,std::uint8_t msg_id,std::uint8_t rsp_id,std::uint32_t session,std::uint32_t timestamp);
Bytes sack_frame(bool response,bool retry,std::uint8_t nseq,std::uint8_t nrcv,std::uint64_t sack_mask,std::uint64_t send_mask,std::uint32_t timestamp);
struct DFrame {
    std::uint8_t command{},control{},seq{},nrcv{};
    std::uint64_t sack_mask{},send_mask{};
    std::optional<std::uint32_t> session; // 1.5 以上的 KeepAlive
    View payload;
};
std::optional<DFrame> parse_dframe(View,bool keepalive_session);
Bytes dframe(std::uint8_t command,std::uint8_t control,std::uint8_t seq,std::uint8_t nrcv,std::uint64_t sack_mask,std::uint64_t send_mask,
             std::optional<std::uint32_t> session,View payload);
struct Piece {std::uint8_t command{};View data;};
// PACKET_CONTROL_COALESCE 的子酬載（1～32 個）
std::optional<std::vector<Piece>> split_coalesced(View payload);

// ── [MC-DPLHP] ──
constexpr std::uint16_t enum_port=6073;
constexpr std::uint16_t first_port=2302,last_port=2400;
struct AppDesc {
    std::uint32_t flags{},max_players{},current_players{};
    Guid instance{},application{};
    std::optional<std::u16string> name,password;
    Bytes reserved,app_reserved;
};
struct EnumQuery {std::uint16_t id{};std::optional<Guid> application;Bytes data;};
std::optional<EnumQuery> parse_enum_query(View);
Bytes enum_query(std::uint16_t id,const std::optional<Guid>& application,View data);
struct EnumResponse {std::uint16_t id{};AppDesc desc;Bytes data;};
std::optional<EnumResponse> parse_enum_response(View);
Bytes enum_response(std::uint16_t id,const AppDesc& desc,View data);

// ── [MC-DPL8CS] ──
namespace msg {
constexpr std::uint32_t connect_info=0xC1,send_connect_info=0xC2,ack_connect_info=0xC3,send_player_dpnid=0xC4,connect_failed=0xC5,
    instruct_connect=0xC6,instructed_connect_failed=0xC7,connect_attempt_failed=0xC8,nametable_version=0xC9,resync_version=0xCA,
    req_nametable_op=0xCB,ack_nametable_op=0xCC,host_migrate=0xCD,host_migrate_complete=0xCE,add_player=0xD0,destroy_player=0xD1,
    req_create_group=0xD2,req_add_player_to_group=0xD3,req_delete_player_from_group=0xD4,req_destroy_group=0xD5,req_update_info=0xD6,
    create_group=0xD7,destroy_group=0xD8,add_player_to_group=0xD9,delete_player_from_group=0xDA,update_info=0xDB,request_failed=0xDC,
    update_application_desc=0xDD,terminate_session=0xDF,req_process_completion=0xE0,process_completion=0xE1,req_integrity_check=0xE2,
    integrity_check=0xE3,integrity_check_response=0xE4;
}
// 名稱表項目旗標
namespace entry_flag {
constexpr std::uint32_t local=0x1,host=0x2,all_players=0x4,group=0x10,autodestruct=0x40,peer=0x100,client=0x200,server=0x400,
    connecting=0x1000,available=0x2000,disconnecting=0x4000;
}
constexpr std::uint32_t dnet_version=8; // DirectX 9.0
// 有 offset／size 欄位的封包：固定欄位先寫入，可變欄位最後依序附加並回填 offset（從 dwPacketType 之後起算）。
class Packet {
public:
    explicit Packet(std::uint32_t type){put32(b_,type);}
    Packet& u32(std::uint32_t v){put32(b_,v);return *this;}
    Packet& guid(const Guid& g){put_guid(b_,g);return *this;}
    // 留下 offset／size 兩個 DWORD，結尾附加 data（空的時兩者為 0）
    Packet& field(View data);
    Packet& text(const std::optional<std::u16string>& s);
    Bytes finish();
    std::size_t size() const {return b_.size();}
private:
    Bytes b_;std::vector<std::pair<std::size_t,Bytes>> tail_;
};
struct Entry {
    std::uint32_t dpnid{},owner{},flags{},version{},dnet_version{dpnet::dnet_version};
    std::optional<std::u16string> name;Bytes data;std::string url;
};
constexpr std::size_t entry_size=48;
void put_entry(Packet&,const Entry&);
std::optional<Entry> get_entry(View packet,std::size_t at);
struct Membership {std::uint32_t player{},group{},version{};};
// 應用程式描述（SEND_CONNECT_INFO 與 UPDATE_APPLICATION_DESC 中從 dwSize 到 guidApplication 的 80 位元組）
constexpr std::uint32_t app_desc_size=0x50;
void put_app_desc(Packet&,const AppDesc&);
std::optional<AppDesc> get_app_desc(View packet,std::size_t at,bool with_password);

struct ConnectInfo {
    std::uint32_t flags{},version{};
    std::optional<std::u16string> name,password;Bytes data,connect_data;std::string url;
    Guid instance{},application{};
};
constexpr std::uint32_t object_client=2,object_peer=4;
Bytes connect_info(const ConnectInfo&);
std::optional<ConnectInfo> parse_connect_info(View);
struct ConnectReply {
    Bytes reply;AppDesc desc;std::uint32_t dpnid{},version{};
    std::vector<Entry> entries;std::vector<Membership> memberships;
};
Bytes send_connect_info(const ConnectReply&);
std::optional<ConnectReply> parse_send_connect_info(View);
}
