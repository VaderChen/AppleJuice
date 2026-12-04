#pragma once
#include <cstdint>
#include <compare>
#include <optional>
#include <string>
#include <variant>
#include <vector>
namespace x64arm {
struct WinTrustVerification {
    std::uint64_t provider{},signer{},certificate_array{};
    std::uint32_t certificate_count{},signature_status{};
    std::vector<std::uint64_t> allocations,certificates;
    bool operator==(const WinTrustVerification&)const=default;
};
struct WinTrustUsage {
    std::string oid;
    std::uint64_t module{},release{};
    bool busy{};
    bool operator==(const WinTrustUsage&)const=default;
};
struct WinTrustContextKey {
    enum class Kind { Verification, Usage } kind;
    std::uint64_t token;
    auto operator<=>(const WinTrustContextKey&)const=default;
};
using WinTrustState=std::variant<WinTrustVerification,WinTrustUsage>;
struct CatalogAdmin {std::string subsystem,algorithm{"SHA1"};bool operator==(const CatalogAdmin&)const=default;};
struct CatalogContext {std::uint64_t admin{};std::string path;bool operator==(const CatalogContext&)const=default;};
// CryptCATOpen 開啟的目錄（windows_wintrust_catalog.inc）：成員與屬性以宿主資料保存；客體端 CRYPTCATMEMBER／CRYPTCATATTRIBUTE 首次回傳時配置於程序堆積，
// 位址保留到 CryptCATClose（同一成員重複回傳相同指標），allocations 為全部配置。
struct CatalogAttributeEntry {std::u16string tag;std::uint32_t flags{};std::vector<std::uint8_t> value;std::uint64_t guest{};bool operator==(const CatalogAttributeEntry&)const=default;};
struct CatalogMemberEntry {std::u16string tag,file,subject;std::uint32_t version{};std::vector<std::uint8_t> indirect;std::vector<CatalogAttributeEntry> attributes;std::uint64_t guest{};
    bool operator==(const CatalogMemberEntry&)const=default;};
struct CatalogDefinitionLine {
    std::u16string text,value;
    std::uint32_t offset{},next{};
    std::uint64_t guest{};
    bool operator==(const CatalogDefinitionLine&)const=default;
};
struct CatalogDefinitionMember {
    std::u16string tag,subject;
    CatalogDefinitionLine line;
    std::vector<CatalogDefinitionLine> attributes;
    std::uint64_t guest_tag{},guest_member{};
    bool duplicate{};
    bool operator==(const CatalogDefinitionMember&)const=default;
};
struct CatalogDefinition {
    std::u16string directory;
    std::vector<CatalogDefinitionLine> attributes;
    std::vector<CatalogDefinitionMember> members;
    std::uint64_t guest{},file{};
    std::uint32_t size{};
    bool sha256{};
    bool operator==(const CatalogDefinition&)const=default;
};
struct CatalogDocument {std::string path;std::uint32_t version{1};std::vector<std::uint8_t> identifier;std::vector<CatalogMemberEntry> members;std::vector<CatalogAttributeEntry> attributes;
    std::vector<std::uint64_t> allocations;std::optional<CatalogDefinition> definition;
    bool operator==(const CatalogDocument&)const=default;};
}
