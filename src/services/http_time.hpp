#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace x64arm {
// HTTP 日期（RFC 1123、RFC 850、asctime）轉成 SYSTEMTIME 的八個 16 位元欄位；星期依日期計算，毫秒為 0。
std::optional<std::array<std::uint16_t,8>> http_time_system_fields(std::string_view text);
}
