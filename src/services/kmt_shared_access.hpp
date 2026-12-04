#pragma once

#include "x64arm/process_identity.hpp"
#include <optional>
#include <string>

namespace x64arm {
struct DXCoreState;

struct KmtResourceIdentity {
    ProcessIdentity creator;
    std::uint64_t object{};

    explicit operator bool()const{return creator && object;}
};

std::optional<KmtResourceIdentity> kmt_imported_resource(const std::shared_ptr<DXCoreState>&,std::uint64_t);
void remember_kmt_imported_resource(std::shared_ptr<DXCoreState>&,std::uint64_t,KmtResourceIdentity);
void forget_kmt_imported_resource(const std::shared_ptr<DXCoreState>&,std::uint64_t);

// 沒有個別設定時維持原有共用權限。設定只影響後續開啟，與 NT 區段的 DACL 同時適用。
std::uint32_t kmt_shared_access(const std::string& directory,KmtResourceIdentity resource,
                                ProcessIdentity client,std::optional<bool> configured={});
}
