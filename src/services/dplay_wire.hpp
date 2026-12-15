#pragma once
// DirectPlay 4 協定（[MC-DPL4CS]）的線上格式：DPSP_MSG_HEADER、DPSESSIONDESC2、DPLAYI_PACKEDPLAYER、DPLAYI_SUPERPACKEDPLAYER 與各訊息。
// 全部是小端；SOCKADDR_IN 以 x86 記憶體形式（family 小端，port 與位址為網路序）。訊息內的 offset 從 Signature 起算。
// 只處理位元組，不碰客體記憶體與 socket；格式錯誤以 std::nullopt 表示（呼叫端依規格忽略不合格的封包）。
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace x64arm::dplay {
using Guid=std::array<std::uint8_t,16>;
using Bytes=std::vector<std::uint8_t>;

constexpr std::uint32_t signature=0x79616c70U;   // 'play'
constexpr std::uint16_t protocol_version=14;     // DX9VERSION
constexpr std::uint16_t enum_port=47624;
constexpr std::uint16_t first_port=2300,last_port=2400;
constexpr std::uint32_t token_remote=0xFABU,token_forward=0xCABU,token_server=0xBABU;
constexpr std::size_t prefix_size=20;            // size/token + SockAddr
constexpr std::size_t header_size=28;            // prefix + Signature + Command + Version
constexpr std::size_t max_message=0xFFFFFU;      // size 欄位 20 位元
constexpr std::size_t session_desc_size=80;
constexpr std::size_t packed_fixed=48;

namespace command {
constexpr std::uint16_t enum_sessions_reply=0x01,enum_sessions=0x02,enum_players_reply=0x03,enum_player=0x04,request_player_id=0x05,
    request_group_id=0x06,request_player_reply=0x07,create_player=0x08,create_group=0x09,player_message=0x0A,delete_player=0x0B,
    delete_group=0x0C,add_player_to_group=0x0D,delete_player_from_group=0x0E,player_data_changed=0x0F,player_name_changed=0x10,
    group_data_changed=0x11,group_name_changed=0x12,add_forward_request=0x13,packet=0x15,ping=0x16,ping_reply=0x17,you_are_dead=0x18,
    player_wrapper=0x19,session_desc_changed=0x1A,challenge=0x1C,access_granted=0x1D,logon_denied=0x1E,auth_error=0x1F,negotiate=0x20,
    challenge_response=0x21,signed_message=0x22,add_forward_reply=0x24,ask4multicast=0x25,ask4multicast_guaranteed=0x26,
    add_shortcut_to_group=0x27,delete_group_from_group=0x28,super_enum_players_reply=0x29,key_exchange=0x2B,key_exchange_reply=0x2C,
    chat=0x2D,add_forward=0x2E,add_forward_ack=0x2F,packet2_data=0x30,packet2_ack=0x31,i_am_name_server=0x35,voice=0x36,
    multicast_delivery=0x37,create_player_verify=0x38;
}
// 名稱表中玩家／群組的線上旗標
constexpr std::uint32_t player_system=1,player_name_server=2,player_in_group=4,player_local=8;
// DPSP_MSG_ENUMSESSIONS 旗標
constexpr std::uint32_t enum_available=1,enum_all=2,enum_password_required=0x40;

struct SockAddr {
    std::array<std::uint8_t,4> address{};
    std::uint16_t port{};
    bool operator==(const SockAddr&) const=default;
    bool operator<(const SockAddr& o) const {return address!=o.address?address<o.address:port<o.port;}
};
void put_sockaddr(Bytes&,const SockAddr&);
std::optional<SockAddr> get_sockaddr(std::span<const std::uint8_t>);

struct SessionDesc {
    std::uint32_t flags{};
    Guid instance{},application{};
    std::uint32_t max_players{},current_players{},reserved1{},reserved2{};
    std::array<std::uint32_t,4> user{};
    std::optional<std::u16string> name,password;
};
void put_session_desc(Bytes&,const SessionDesc&);  // 80 位元組（名稱與密碼另外放）
std::optional<SessionDesc> get_session_desc(std::span<const std::uint8_t>);

// 名稱表項目（玩家、群組或系統玩家）
struct Entry {
    std::uint32_t flags{},id{},system_player{},version{protocol_version},parent{};
    std::optional<std::u16string> short_name,long_name;
    Bytes sp_data,data;
    std::vector<std::uint32_t> members;   // 群組成員（玩家）
    std::vector<std::uint32_t> shortcuts; // 群組內的群組捷徑
};
// 服務提供者資料：TCP 位址、UDP 位址（各 16 位元組）
Bytes sp_data(const SockAddr& stream,const SockAddr& datagram);
std::optional<std::pair<SockAddr,SockAddr>> sp_addresses(std::span<const std::uint8_t>);

void put_packed(Bytes&,const Entry&);
std::optional<Entry> get_packed(std::span<const std::uint8_t>,std::size_t& used);
void put_super_packed(Bytes&,const Entry&,bool include_members,bool include_shortcuts);
std::optional<Entry> get_super_packed(std::span<const std::uint8_t>,std::size_t& used);

// 訊息：prefix（size/token + SockAddr）+ 'play' + Command + Version + 內容。build 回傳整則（含 size/token）。
class Builder {
public:
    Builder(std::uint16_t command,const SockAddr& reply,std::uint32_t token=token_remote);
    Builder& u16(std::uint16_t v);
    Builder& u32(std::uint32_t v);
    Builder& guid(const Guid& g);
    Builder& bytes(std::span<const std::uint8_t> b);
    Builder& text(const std::u16string& s); // 含結尾 NUL
    std::uint32_t offset() const; // 目前位置相對 Signature
    void patch_u32(std::uint32_t at,std::uint32_t v); // at 相對 Signature
    Bytes finish();
private:
    Bytes b_;std::uint32_t token_;
};
// 應用程式訊息（沒有 'play'）
Bytes player_message(const SockAddr& reply,std::optional<std::pair<std::uint32_t,std::uint32_t>> ids,std::span<const std::uint8_t> data,std::uint32_t token=token_remote);

struct Frame {
    std::uint32_t token{};
    SockAddr reply{};
    bool system{};
    std::uint16_t command{},version{};
    std::span<const std::uint8_t> body; // 系統訊息從 Signature 起；應用訊息是 prefix 之後的內容
};
// 解析一則完整訊息（UDP 資料報或已依 size 切出的 TCP 訊息）
std::optional<Frame> parse(std::span<const std::uint8_t> message);
// TCP 串流：回傳下一則的大小（不足 4 位元組時 0）；大小不合理時 std::nullopt
std::optional<std::size_t> stream_size(std::span<const std::uint8_t> buffered);

// 讀取工具（offset 相對 body）
std::optional<std::uint32_t> u32_at(std::span<const std::uint8_t> body,std::size_t at);
std::optional<Guid> guid_at(std::span<const std::uint8_t> body,std::size_t at);
// 從 offset 讀到 NUL 的 UTF-16（offset 0 表示沒有）
std::optional<std::optional<std::u16string>> text_at(std::span<const std::uint8_t> body,std::uint32_t offset);
}
