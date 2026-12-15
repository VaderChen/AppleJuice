#pragma once
#include "x64arm/http.hpp"
#include <cstdint>
#include <memory>
#include <string>

namespace x64arm {
namespace autoproxy {
inline constexpr std::uint32_t reset_state=0x1, reset_current_wpad=0x2, reset_all_wpad=0x4,
    reset_scripts=0x8, reset_all=0xffff, reset_notification=0x10000, reset_service=0x20000,
    reset_resolvers=0x40000;
}
struct AutoProxyCacheScope {
    std::string directory;
    // 兩欄皆為零時使用沙箱內所有客體程序共用的非同步服務快取。
    std::uint64_t process{},session{};
};
struct AutoProxyInput {
    HttpInput http;
    std::string target_url,script_url;
    AutoProxyCacheScope cache;
    std::uint32_t detect_flags{},flags{};
    bool discovery_only{},auto_logon{};
};
struct AutoProxyEntry {
    std::string host;
    std::uint32_t scheme{};
    std::uint16_t port{};
    bool proxy{},bypass{};
    bool operator==(const AutoProxyEntry&) const = default;
};
struct AutoProxyResult {
    std::uint32_t error{};
    std::string script_url,proxy;
    std::vector<AutoProxyEntry> entries;
};
class NativeAutoProxy {
public:
    virtual ~NativeAutoProxy()=default;
    virtual bool done() const=0;
    virtual AutoProxyResult take()=0;
    virtual void cancel() noexcept {}
};
std::shared_ptr<NativeAutoProxy> start_native_autoproxy(AutoProxyInput);
std::uint32_t reset_native_autoproxy(const std::string& directory,std::uint32_t flags);
// 同步執行呼叫端提供的 PAC 指令碼（jsproxy 的自動代理 DLL 介面）；不下載、不快取。DIRECT 為 proxy=false 的項目。
AutoProxyResult evaluate_autoproxy_script(const std::string& source,const std::string& target_url,const std::string& host);
void close_native_autoproxy_session(const AutoProxyCacheScope&) noexcept;
struct PendingAutoProxy {
    std::uint64_t session{};
    std::shared_ptr<NativeAutoProxy> task;
};
}
