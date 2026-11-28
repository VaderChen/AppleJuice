#pragma once
#include <array>
#include <string_view>

namespace x64arm::crt_nls {
// 同一個 cdecl 名稱在 VC8 加入 _locale_t，VC10 的 W 版又移除了它及末端碼頁。
// 每列依序為比較 A/W、映射 A/W、地區資料 W、字元分類 W。
struct Entry { const char* routine{}; unsigned arguments{}; };
using Entries = std::array<Entry,6>;
inline constexpr std::array<std::string_view,6> names{
    "__crtCompareStringA","__crtCompareStringW","__crtLCMapStringA",
    "__crtLCMapStringW","__crtGetLocaleInfoW","__crtGetStringTypeW"};
inline constexpr Entries system{{
    {"system_compare_a",6},{"lcid_compare_w",6},{"lcid_map_a",8},
    {"lcid_map_w",6},{"lcid_info",4},{"context_type",5}}};
inline constexpr Entries vc7{{
    {"lcid_compare_a",7},{"lcid_compare_w",7},{"lcid_map_a",8},
    {"lcid_map_w",7},{"lcid_info",5},{"lcid_type",6}}};
inline constexpr Entries debug{{vc7[0],{},vc7[2],{},vc7[4],{}}};
inline constexpr Entries vc89{{
    {"context_compare_a",8},{"context_compare_w",8},{"context_map_a",9},
    {"context_map_w",8},{"context_info",6},{"context_type",7}}};
inline constexpr Entries vc10{{vc89[0],system[1],vc89[2],system[3],{},{}}};
inline constexpr Entries named{{
    {"named_compare_a",7},{"named_compare_w",6},{"named_map_a",8},
    {"named_map_w",6},{},{}}};
inline constexpr Entries named_context{{{"context_named_compare_a",8},{},{"context_named_map_a",9},{},{},{}}};
struct Provider { std::string_view module; const Entries& entries; };
inline constexpr Provider providers[]{
    {"msvcrt.dll",system},{"msvcrtd.dll",debug},{"msvcr70.dll",vc7},{"msvcr71.dll",vc7},
    {"msvcr80.dll",vc89},{"msvcr90.dll",vc89},{"msvcr100.dll",vc10},
    {"msvcp140.dll",named},{"internal-crt-legacy",named_context}};

inline const Entry* binding(std::string_view module,std::string_view symbol) {
    if (!symbol.starts_with("__crt")) return nullptr;
    for (const auto& provider : providers) {
        if (provider.module != module) continue;
        for (unsigned i=0; i<names.size(); ++i)
            if (names[i]==symbol && provider.entries[i].routine) return &provider.entries[i];
    }
    return nullptr;
}
}
