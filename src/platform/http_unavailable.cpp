#include "x64arm/autoproxy.hpp"
#include "x64arm/http_connection.hpp"
#include "x64arm/http_peer_certificate.hpp"
namespace x64arm {
std::shared_ptr<NativeHttp> start_native_http(HttpInput){return {};}
std::shared_ptr<NativeHttp> start_connected_http(HttpInput input,std::shared_ptr<HttpConnectionCache>&){
    return start_native_http(std::move(input));
}
std::shared_ptr<NativeAutoProxy> start_native_autoproxy(AutoProxyInput){return {};}
std::uint32_t reset_native_autoproxy(const std::string&,std::uint32_t){return 50;}
void close_native_autoproxy_session(const AutoProxyCacheScope&) noexcept {}
// 沒有宿主 JavaScript 引擎時無法執行 PAC 指令碼：ERROR_NOT_SUPPORTED（jsproxy 轉成 ERROR_CAN_NOT_COMPLETE）。
AutoProxyResult evaluate_autoproxy_script(const std::string&,const std::string&,const std::string&){AutoProxyResult result;result.error=50;return result;}
void remember_http_peer_certificate(std::string_view,std::string_view,HttpPeerCertificate){}
std::optional<HttpPeerCertificate> http_peer_certificate(std::string_view,std::string_view){return std::nullopt;}
}
