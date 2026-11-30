#pragma once
#include <string_view>

namespace x64arm::crt_legacy_type_info {
enum class Method { Name, NameWithoutRoot, Destroy };
struct Entry {
    std::string_view win32, win64, routine;
    Method method;
    bool is_static;
    constexpr std::string_view symbol(bool x86) const { return x86 ? win32 : win64; }
};
inline constexpr Entry name_base{"?_Name_base@type_info@@CAPBDPBV1@PAU__type_info_node@@@Z",
    "?_Name_base@type_info@@CAPEBDPEBV1@PEAU__type_info_node@@@Z", "typeInfoName", Method::Name, true};
inline constexpr Entry destructor{"?_Type_info_dtor@type_info@@CAXPAV1@@Z",
    "?_Type_info_dtor@type_info@@CAXPEAV1@@Z", "typeInfoDestroy", Method::Destroy, true};
inline constexpr Entry entries[]{
    name_base,
    {"?_Name_base_internal@type_info@@CAPBDPBV1@PAU__type_info_node@@@Z", "?_Name_base_internal@type_info@@CAPEBDPEBV1@PEAU__type_info_node@@@Z", "typeInfoName", Method::Name, true},
    destructor,
    {"?_Type_info_dtor_internal@type_info@@CAXPAV1@@Z", "?_Type_info_dtor_internal@type_info@@CAXPEAV1@@Z", "typeInfoDestroy", Method::Destroy, true},
    {"?name@type_info@@QBEPBDPAU__type_info_node@@@Z", "?name@type_info@@QEBAPEBDPEAU__type_info_node@@@Z", "typeInfoMemberName", Method::Name, false},
    {"?_name_internal_method@type_info@@QBEPBDPAU__type_info_node@@@Z", "?_name_internal_method@type_info@@QEBAPEBDPEAU__type_info_node@@@Z", "typeInfoMemberName", Method::Name, false},
    {"?name@type_info@@QBEPBDXZ", "?name@type_info@@QEBAPEBDXZ", "typeInfoMemberNameNoRoot", Method::NameWithoutRoot, false},
    {"??1type_info@@UAE@XZ", "??1type_info@@UEAA@XZ", "typeInfoMemberDestroy", Method::Destroy, false},
    {"?_type_info_dtor_internal_method@type_info@@QAEXXZ", "?_type_info_dtor_internal_method@type_info@@QEAAXXZ", "typeInfoMemberDestroy", Method::Destroy, false}
};
constexpr const Entry* find(std::string_view name) {
    if (!name.starts_with('?') || name.find("type_info@@") == name.npos) return nullptr;
    for (const auto& entry : entries)
        if (entry.win32 == name || entry.win64 == name) return &entry;
    return nullptr;
}
}
