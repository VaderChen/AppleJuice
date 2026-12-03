#pragma once
#include "x64arm/registry.hpp"
#include <array>

namespace x64arm::socket_namespace {
struct SocketProtocol { unsigned family, type, protocol, catalog; };
inline constexpr std::array<SocketProtocol,4> default_protocols{{
    {2,1,6,1}, {2,2,17,2}, {23,1,6,3}, {23,2,17,4}
}};
using TransportCatalog = std::array<SocketProtocol,default_protocols.size()>;
using ProviderOrder = std::array<std::uint32_t,default_protocols.size()>;
// 首字元在一般檔案的正規化鍵中不會出現。複製檔案控制代碼時保留此裝置識別。
inline constexpr std::string_view provider_change_file_key="\x01WinsockProviderChange";
std::uint64_t provider_generation(const RegistryState&);
TransportCatalog load_transport_catalog(const RegistryState&,bool catalog32);
bool valid_provider_order(const ProviderOrder&);
void save_provider_order(RegistryState&,bool catalog32,const ProviderOrder&);
}
