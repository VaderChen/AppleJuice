#pragma once
#include "x64arm/memory.hpp"
#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace x64arm {
struct SecurityDescriptorError { std::uint32_t code; };
namespace security {
using Bytes = std::vector<std::uint8_t>;
using NameResolver = std::function<Bytes(std::string_view)>;

struct SecurityAcl {
    Bytes bytes;
    std::vector<std::size_t> offsets;
    std::size_t used{8};
};
struct SecurityDescriptor {
    std::uint16_t control{};
    std::uint8_t rm_control{};
    std::array<std::uint64_t,4> parts{}; // owner、group、SACL、DACL
    std::array<Bytes,4> data;
};
// 物件 ACE（ACCESS_ALLOWED／DENIED／SYSTEM_AUDIT／ALARM_OBJECT_ACE，類型 5～8）的 GUID 欄位；
// flags 的 bit 0 為 ObjectType、bit 1 為 InheritedObjectType 是否存在。
using Guid = std::array<std::uint8_t,16>;
struct AceObjects {
    std::uint32_t flags{};
    Guid type{}, inherited{};
    bool operator==(const AceObjects&) const = default;
};
// 一般 ACE（0～3、0x11、0x13、0x14）與物件 ACE 共用；objects 有值即物件 ACE 版面。
// application：回呼 ACE（9～16）、資源屬性（0x12）與存取篩選（0x15）在 SID 之後的應用資料（條件運算式「artx」或
// CLAIM_SECURITY_ATTRIBUTE_RELATIVE_V1），讀取時含 ACE 結尾的補齊位元組，編碼時補齊到 4 位元組。
struct ExplicitAce {
    std::uint8_t type{}, flags{};
    std::uint32_t mask{};
    Bytes sid;
    std::optional<AceObjects> objects{};
    Bytes application{};
};
using AceRecord = ExplicitAce;
// 借用已驗證 ACE 的 SID；有效期間由呼叫端的 ACL 儲存空間決定。
struct ExplicitAceView {
    std::uint8_t type{}, flags{};
    std::uint32_t mask{};
    std::span<const std::uint8_t> sid;
};
struct ExplicitEntry {
    std::uint32_t mode{};
    ExplicitAce ace;
};
// 物件 ACE 版面：允許／拒絕／稽核／警示物件 ACE（5～8）與其回呼版本（11、12、15、16）。
constexpr bool object_ace_type(unsigned type) { return (type>=5 && type<=8) || type==11 || type==12 || type==15 || type==16; }
constexpr bool callback_ace_type(unsigned type) { return type>=9 && type<=16; }
// SID 之後帶應用資料的 ACE：回呼 ACE、資源屬性（0x12）、存取篩選（0x15）。
constexpr bool application_ace_type(unsigned type) { return callback_ace_type(type) || type==0x12 || type==0x15; }
// 基本種類：允許 0、拒絕 1、稽核 2、警示 3（物件與回呼版本歸入同一種）；其他型別原值回傳。
constexpr unsigned ace_base_kind(unsigned type) {
    switch(type){
    case 0: case 5: case 9: case 11: return 0;
    case 1: case 6: case 10: case 12: return 1;
    case 2: case 7: case 13: case 15: return 2;
    case 3: case 8: case 14: case 16: return 3;
    default: return type;
    }
}
// 繼承選項：mapping 不為空時對有效 ACE 套用 generic 對應；object_types 是新物件的型別 GUID；
// auto_inherit 決定是否標記 INHERITED_ACE（Windows 2000 自動繼承）。
struct InheritOptions {
    const std::array<std::uint32_t,4>* mapping{};
    std::span<const Guid> object_types;
    bool container{}, auto_inherit{true};
};
struct TrusteeLayout {
    unsigned unit, size, name_offset, entry_size, trustee_offset;
};
constexpr TrusteeLayout trustee_layout(bool x86) {
    return x86 ? TrusteeLayout{4,20,16,32,12} : TrusteeLayout{8,32,24,48,16};
}
struct KnownAccount {
    std::string_view name, domain;
    std::uint8_t authority, count;
    std::array<std::uint32_t,2> subauthorities;
    std::uint32_t type;
};

Bytes read_sid(const GuestMemory&, std::uint64_t);
SecurityAcl parse_acl(std::span<const std::uint8_t>);
SecurityAcl read_acl(const GuestMemory&, std::uint64_t);
// GENERIC_MAPPING（Read、Write、Execute、All）。
std::array<std::uint32_t,4> read_mapping(const GuestMemory&, std::uint64_t);
SecurityDescriptor read_descriptor(const GuestMemory&, std::uint64_t, bool x86, bool contents);
std::uint32_t absolute_descriptor_in_place(GuestMemory&, std::uint64_t address, std::uint64_t size_pointer, bool x86);
bool valid_relative_descriptor(const GuestMemory&, std::uint64_t address, std::uint32_t length, std::uint32_t required);
Bytes relative_descriptor(const SecurityDescriptor&);
SecurityDescriptor parse_relative_descriptor(std::span<const std::uint8_t>);
// 依 SECURITY_INFORMATION（OWNER／GROUP／DACL／SACL／LABEL）取出描述元的部分與相關控制位元。
SecurityDescriptor select_descriptor(const SecurityDescriptor&, std::uint32_t information);
SecurityDescriptor inherit_descriptor(SecurityDescriptor child,const SecurityDescriptor& parent,
                                      const Bytes& owner,const Bytes& group,bool container);
ExplicitAce basic_ace(std::span<const std::uint8_t>);
ExplicitAceView basic_ace_view(std::span<const std::uint8_t>);
Bytes encode_ace(const ExplicitAce&);
Bytes encode_acl(const std::vector<Bytes>&, unsigned revision = 2);
AceRecord read_ace(std::span<const std::uint8_t>);
// ACL 的各 ACE 原始位元組（已驗證長度）；空 span 視為沒有 ACE。
std::vector<Bytes> acl_entries(std::span<const std::uint8_t>);
// 含物件 ACE 時 ACL 版本須為 ACL_REVISION_DS（4）。
unsigned acl_revision(const std::vector<Bytes>&, unsigned minimum = 2);
// 父層 ACL 對新物件可繼承的 ACE；CREATOR OWNER／GROUP 以新物件擁有者／群組取代，必要時拆成有效與僅繼承兩筆。
std::vector<Bytes> inherited_aces(std::span<const std::uint8_t> parent, const Bytes& owner, const Bytes& group,
                                  const InheritOptions&);
// TRUSTEE_IS_SID／NAME／OBJECTS_AND_SID／OBJECTS_AND_NAME；objects 不為空時回傳物件 GUID（OBJECTS_AND_* 形式）。
Bytes read_trustee(const GuestMemory&, std::uint64_t, bool x86, bool wide, const NameResolver&,
                   std::optional<AceObjects>* objects = nullptr);
std::vector<ExplicitEntry> read_explicit_entries(const GuestMemory&, std::uint64_t, std::uint32_t,
                                                bool x86, bool wide, const NameResolver&);
Bytes merge_acl(std::span<const std::uint8_t>, const std::vector<ExplicitEntry>&);
bool same_name(std::string_view, std::string_view);
const KnownAccount* find_account(std::string_view);
const KnownAccount* find_account(std::span<const std::uint8_t>);
Bytes account_sid(const KnownAccount&);
struct AccountIdentity {
    Bytes sid;
    std::string_view name, domain;
    std::uint32_t type;
};
std::optional<AccountIdentity> resolve_account(std::string_view, std::span<const std::uint8_t> primary_sid);
std::optional<AccountIdentity> resolve_account(std::span<const std::uint8_t>, std::span<const std::uint8_t> primary_sid);
Bytes unix_sid(bool group, std::uint32_t id);
}
}
