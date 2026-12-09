#include "x64arm/autoproxy.hpp"
#include "x64arm/http_peer_certificate.hpp"
namespace x64arm {
std::shared_ptr<NativeHttp> start_native_http(HttpInput){return {};}
std::shared_ptr<NativeAutoProxy> start_native_autoproxy(AutoProxyInput){return {};}
std::uint32_t reset_native_autoproxy(const std::string&,std::uint32_t){return 50;}
void close_native_autoproxy_session(const AutoProxyCacheScope&) noexcept {}
void remember_http_peer_certificate(std::string_view,std::string_view,HttpPeerCertificate){}
std::optional<HttpPeerCertificate> http_peer_certificate(std::string_view,std::string_view){return std::nullopt;}
}
