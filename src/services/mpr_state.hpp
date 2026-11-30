#pragma once
#include "x64arm/network_resources.hpp"
#include <map>

namespace x64arm {
struct MprState {
    // 磁碟機能力依目前網路登入範圍隔離；成功查詢卷資訊後才標記能力完整。
    struct DriveCapabilities {unsigned type,flags;bool probed;};
    std::map<std::string,std::map<unsigned,DriveCapabilities>> drive_capabilities;
    struct ExtendedError {std::uint32_t code{};std::u16string description,provider;};
    struct ThreadErrors { ExtendedError network, directory; };
    std::map<std::uint64_t,ThreadErrors> errors;
    struct Enumeration {std::string scope;std::vector<network_resources::Resource> values;std::size_t position{};};
    std::shared_ptr<network_resources::Backend> backend;
    std::map<std::uint64_t,Enumeration> enumerations;
    std::map<std::string,std::map<std::u16string,network_resources::Credentials>> credentials;
    network_resources::Credentials credentials_for(const std::string& scope,std::u16string_view server,
        std::span<const std::uint8_t> effective_sid,std::span<const std::uint8_t> primary_sid) const;
    std::uint64_t next_enumeration{0x620000};
};
}
