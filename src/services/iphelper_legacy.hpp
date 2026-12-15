#pragma once
#include <span>
#include <functional>
#include "x64arm/network.hpp"
#include <string_view>
#include <span>

namespace x64arm::iphelper {
struct Blob {
    std::vector<std::uint8_t> bytes;
    std::vector<std::size_t> pointers;
    void relocate(std::uint64_t base,unsigned unit);
};
using InterfaceStack=std::set<std::pair<std::uint32_t,std::uint32_t>>;
std::uint32_t interface_stack(const NetworkConfiguration&,InterfaceStack&);
bool capture_metadata(NetworkConfiguration&,bool* dns_captured=nullptr);
// 介面的本地化顯示名稱（SCNetworkInterfaceCopyAll 約 15 ms）；只在輸出描述字串的 API 第一次需要時取得。
void capture_interface_descriptions(NetworkConfiguration&);
std::uint32_t dhcp_inform(const NetworkInterface&,std::span<const std::uint8_t> requested,const std::map<std::uint8_t,std::vector<std::uint8_t>>& send,std::span<const std::uint8_t> class_id,std::map<std::uint8_t,std::vector<std::uint8_t>>& result);
// DHCPv6 交換（RFC 8415）：自介面的 UDP 546 埠送出 message（前 4 位元組為訊息型別與交易識別碼）給 All_DHCP_Relay_Agents_and_Servers（ff02::1:2 埠 547），
// 等待來自 547 埠、交易識別碼相同、型別在 accepted 內且通過 valid 檢查（RFC 8415 第 16 節的 Client／Server Identifier 等規則由呼叫端提供）的回覆；
// 不合格的封包丟棄後繼續等待。最多 attempts 次、每次 1 秒。回傳 Win32 錯誤碼（逾時 ERROR_TIMEOUT）。
std::uint32_t dhcpv6_exchange(const NetworkInterface&,std::span<const std::uint8_t> message,std::span<const std::uint8_t> accepted,std::vector<std::uint8_t>& reply,
    const std::function<bool(std::span<const std::uint8_t>)>& valid,unsigned attempts=3);
Blob adapters(const NetworkConfiguration&,bool x86);
Blob fixed_info(const NetworkConfiguration&,bool x86);
std::vector<std::uint8_t> interface_row(const NetworkInterface&);
Blob interface_table(const NetworkConfiguration&,bool sorted);
}
