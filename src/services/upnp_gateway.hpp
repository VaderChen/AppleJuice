#pragma once
// UPnP 網際網路閘道裝置（IGD）用戶端：宿主原生實作，供 DirectPlay NAT 輔助（dpnhupnp）等需要在路由器上
// 對映連接埠的元件共用。
// - 探索：以 SSDP M-SEARCH（239.255.255.250:1900，TTL 2，MX 1，300 毫秒後重送）搜尋 InternetGatewayDevice:1／:2 與
//   WANIPConnection 服務，收聽至少 1.2 秒；讀取各 LOCATION 描述檔的全部 WANIPConnection／WANPPPConnection 服務，
//   以 GetStatusInfo 與 GetExternalIPAddress 評估，優先使用已連線且有公開位址者（同分取先出現者）。
//   診斷用的 X64ARM_UPNP_GATEWAY_URL 指定描述檔網址時略過 SSDP（測試以本機假閘道驗證協定）。
// - 動作：SOAP 1.1 POST（SOAPAction: "服務型別#動作"），回應 200 取出輸出引數，500 取出 UPnPError 的 errorCode。
// - HTTP 經宿主原生傳輸（fetch_native_http），不使用代理。
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace x64arm::upnp {
using Ipv4=std::array<std::uint8_t,4>;
struct Gateway {
    std::string location,control_url,service_type;
    Ipv4 address{},local{}; // 閘道位址；本機朝向閘道的介面位址
    bool operator==(const Gateway&) const=default;
};
// error：0 成功；UPnP 錯誤碼（例如 714 NoSuchEntryInArray、718 ConflictInMappingEntry、725 OnlyPermanentLeasesSupported）；
// transport_error 表示連線、逾時或回應格式錯誤。
constexpr std::uint32_t transport_error=0xffffffffU;
struct Reply {std::uint32_t error{};std::map<std::string,std::string> values;};
using Arguments=std::vector<std::pair<std::string,std::string>>;

// 搜尋閘道；budget 是 SSDP 等待與描述檔讀取的總時限。
std::optional<Gateway> discover(std::chrono::milliseconds budget);
// 讀取描述檔建立閘道（SSDP 回應或診斷網址使用）。
std::optional<Gateway> from_description(const std::string& location,std::chrono::steady_clock::time_point deadline);
Reply call(const Gateway&,std::string_view action,const Arguments& arguments,std::chrono::milliseconds timeout);

// 共用的小工具（服務端解析位址與組 URL 也會用到）
std::optional<Ipv4> parse_ipv4(std::string_view text);
std::string format_ipv4(const Ipv4&);
std::string resolve_url(std::string_view base,std::string_view relative);
// 本機朝向 target 的介面位址（UDP connect 後 getsockname，不送出封包）
std::optional<Ipv4> local_address_toward(const Ipv4& target);
// XML 中第一個名稱為 name（忽略命名空間前置字）的元素文字內容，已解開基本實體
std::optional<std::string> element_text(std::string_view xml,std::string_view name);
}
