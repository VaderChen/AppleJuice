#pragma once
#include <string_view>

namespace x64arm::atl {
struct RuntimeVersion {
    std::string_view dll, query_version, set_registration, get_registration;
    unsigned version;
    int registration_slot;
};
inline constexpr RuntimeVersion versions[]{
#define ATL_RUNTIME(tag,dll,version) {dll,"AtlV" #tag,{},{},version,-1},
#define ATL_REG_RUNTIME(tag,dll,version,slot) {dll,"AtlV" #tag,"AtlW" #tag,"AtlR" #tag,version,slot},
#include "atl_runtime_versions.inc"
#undef ATL_REG_RUNTIME
#undef ATL_RUNTIME
};
inline bool has_registration_state(std::string_view dll){
    for(const auto& version:versions)if(version.dll==dll)return version.registration_slot>=0;
    return false;
}
}
