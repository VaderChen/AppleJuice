#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace x64arm {
struct LdapCertificateRequest {
    std::string url,username,password;
    std::uint64_t session{};
    std::uint32_t timeout{};
    std::size_t byte_limit{};
    bool base_only{},ipv4_only{},sign{},store{},credentials{},parse_only{};
};
struct LdapCertificateValue {
    std::uint32_t entry{};
    std::string attribute;
    std::vector<std::uint8_t> bytes;
};
struct LdapCertificateResult {
    std::uint32_t error{},ldap_error{};
    std::vector<LdapCertificateValue> values;
};
}
