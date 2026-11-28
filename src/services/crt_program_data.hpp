#pragma once
#include "crt_timezone.hpp"
#include <optional>
#include <string_view>

namespace x64arm::detail {
inline constexpr unsigned crt_pgmptr_offset=144;
inline constexpr unsigned crt_wpgmptr_offset=152;

// CRT 存取函式回傳程序中穩定的資料格位址，供客體讀寫純量、指標或指標陣列。
struct CrtStartupCell {std::string_view name;unsigned offset;};
inline constexpr CrtStartupCell crt_startup_cells[]{
#define CRT_STARTUP_CELL(symbol,offset) {#symbol,offset},
#include "crt_startup_cells.inc"
#undef CRT_STARTUP_CELL
};
constexpr std::optional<unsigned> crt_startup_cell_offset(std::string_view getter) noexcept {
    if(!getter.starts_with("__"))return std::nullopt;
    for(const auto& cell:crt_startup_cells)if(cell.name==getter)return cell.offset;
    return std::nullopt;
}
}
