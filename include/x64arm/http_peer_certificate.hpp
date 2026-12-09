#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm {
// 原生 HTTP 後端在每次 HTTPS 傳輸後記下的伺服器憑證與連線參數（依主機與連接埠，本程序內保留最近 256 筆）。
// WinINet 的 InternetGetCertByURL、InternetGetSecurityInfoByURL、InternetShowSecurityInfoByURL 由此取得資料。
struct HttpPeerCertificate {
    std::vector<std::uint8_t> der;      // 伺服器端憑證（葉憑證）的 DER
    std::string protocol,cipher;        // 例如 "TLSv1.3"、"TLS_AES_256_GCM_SHA384"
    std::uint32_t strength{};           // 對稱金鑰位元數
    bool verified{};                    // 憑證鏈驗證結果（套用例外前）
};
void remember_http_peer_certificate(std::string_view host,std::string_view port,HttpPeerCertificate certificate);
std::optional<HttpPeerCertificate> http_peer_certificate(std::string_view host,std::string_view port);
}
