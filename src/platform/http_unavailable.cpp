#include "x64arm/autoproxy.hpp"
namespace x64arm {
std::shared_ptr<NativeHttp> start_native_http(HttpInput){return {};}
std::shared_ptr<NativeAutoProxy> start_native_autoproxy(AutoProxyInput){return {};}
std::uint32_t reset_native_autoproxy(const std::string&,std::uint32_t){return 50;}
void close_native_autoproxy_session(const AutoProxyCacheScope&) noexcept {}
}
