#pragma once
#include "builtin_forwarder_table.hpp"
#include <array>

namespace x64arm::detail::odbc_cursor {
struct Entry {std::string_view name,wide;unsigned ordinal;};
// 兩個游標模組的公開名稱相同；Unicode 版的文字參數交給管理員的 W 入口。
inline constexpr Entry entries[]{
#define ODBC_CURSOR(name,wide,ordinal) {#name,#wide,ordinal},
#include "odbc_cursor_exports.inc"
#undef ODBC_CURSOR
};
static_assert(std::ranges::is_sorted(entries,{},&Entry::name));
inline constexpr auto names(bool wide){
    std::array<ForwardedExportName,std::size(entries)> out{};
    for(unsigned i=0;i<out.size();++i)
        out[i]={entries[i].name,3,wide?entries[i].wide:std::string_view{}};
    return out;
}
inline constexpr auto ansi_names=names(false),wide_names=names(true);
inline constexpr ForwardedExports forwarders[]{
    {"odbccr32.dll","odbc32.dll",ansi_names},{"odbccu32.dll","odbc32.dll",wide_names}
};
inline constexpr auto ordinals=[]{
    std::array<std::string_view,79> result{};
    for(const auto& entry:entries)result[entry.ordinal]=entry.name;
    return result;
}();
} // namespace x64arm::detail::odbc_cursor
