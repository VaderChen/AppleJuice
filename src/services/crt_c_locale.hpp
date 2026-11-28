#pragma once
#include "crt_classic_mask.h"
#include <cstdint>
#include <array>
#include <optional>
namespace x64arm::crt_c_locale {
// 同一分類表供 CRT 的直接查詢、wctype 遮罩及 __pctype_func 使用。
inline constexpr auto character_masks=[] {
    std::array<std::uint16_t,128> result{};
    for(unsigned c=0;c<result.size();++c)result[c]=crt_classic_mask(c);
    return result;
}();
inline constexpr std::uint16_t character_mask(std::uint32_t value){
    return value<character_masks.size()?character_masks[value]:0;
}
// 既有 CRT C／POSIX locale 的單位元組轉換；不混用 Windows ACP。
inline std::optional<std::uint8_t> encode(char16_t value){
    if(value>255)return std::nullopt;
    return static_cast<std::uint8_t>(value);
}
}
