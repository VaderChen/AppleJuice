#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace x64arm::crt_locale_exports {
struct Provider {
    std::string_view module;
    unsigned version;
    bool win32_only;
};
inline constexpr Provider providers[]{
    {"msvcrt.dll", 0, false}, {"msvcrtd.dll", 0, true},
    {"msvcr70.dll", 70, true}, {"msvcr71.dll", 71, true},
    {"msvcr80.dll", 80, false}, {"msvcr90.dll", 90, false},
    {"msvcr100.dll", 100, false}, {"msvcr110.dll", 110, false},
    {"msvcr120.dll", 120, false}
};
inline constexpr const Provider* provider(std::string_view name) {
    if(!name.starts_with("msvcr"))return nullptr;
    for(const auto& item:providers)if(item.module==name)return &item;
    return nullptr;
}
// LCID 與碼頁在 PE32 和 PE32+ 都是 DWORD。每個實體 CRT 的可寫 PE 區段各持有一份。
struct Data {
    std::uint32_t writers,readers,ctype,collate;
    std::array<std::uint32_t,6> handles;
};
struct Field {std::string_view name; std::size_t offset;};
inline constexpr Field fields[]{
    {"__setlc_active",offsetof(Data,writers)}, {"__unguarded_readlc_active",offsetof(Data,readers)},
    {"__lc_codepage",offsetof(Data,ctype)}, {"__lc_collate_cp",offsetof(Data,collate)},
    {"__lc_handle",offsetof(Data,handles)}
};
inline constexpr std::span<const Field> exports(std::string_view module,bool x86) {
    const auto* owner=provider(module);
    if(!owner || (!x86 && owner->win32_only))return {};
    return std::span(fields).first(owner->version>=100?2:5);
}
inline constexpr std::string_view writers_query="___setlc_active_func";
inline constexpr std::string_view readers_query="___unguarded_readlc_active_add_func";
static_assert(sizeof(Data)==40);
}
