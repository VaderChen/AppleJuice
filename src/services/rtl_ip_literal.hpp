#pragma once
#include <string_view>

namespace x64arm {
// 依 RtlIpv4StringToAddressExW／RtlIpv6StringToAddressExW 的完整字串規則辨認數值服務名稱。
bool rtl_ip_literal(std::u16string_view text);
}
