#pragma once
#include "x64arm/machine_clock.hpp"
#include <optional>
#include <vector>

// 以 ICU 的時區規則與 Windows 名稱對照產生 DYNAMIC_TIME_ZONE_INFORMATION（Win32 版面，日期為 SYSTEMTIME 順序）。
namespace x64arm::host_time_zone {
// 宿主目前的時區；無法判定時沒有值。X64ARM_HOST_TIME_ZONE=0 停用（客體維持 UTC），其他值視為指定的 IANA 名稱。
std::optional<MachineTimeZone> current();
// Windows 時區目錄，依名稱排序。第一次使用時建立。
const std::vector<MachineTimeZone>& catalog();
}
