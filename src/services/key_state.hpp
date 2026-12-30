#pragma once
#include <cstdint>

namespace x64arm::detail {
// GetKeyState 的回傳值：Windows 把狀態位元組符號擴展成 SHORT，按下時是 0xFF80，程式也會以 & 0x80 判斷。
// 完整服務與 worker 本地服務共用。
constexpr std::uint32_t key_state_result(std::uint32_t byte) noexcept {return ((byte&0x80U)?0xff80U:0U)|(byte&1U);}
}
