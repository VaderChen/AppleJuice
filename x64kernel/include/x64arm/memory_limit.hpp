#pragma once
#include <cstddef>
#include <cstdint>

namespace x64arm {
// 單一客體程序可提交容量（Windows 的 commit limit）與單一檔案映射的上限。
// 這是配額，不預先配置；實際值由啟動端依宿主實體記憶體決定。
// GuestMemory::maximum_capacity 另供一般物件長度的合理性檢查，不隨此值放寬。
inline constexpr std::size_t maximum_memory_limit = UINT64_C(64) * 1024 * 1024 * 1024;
}
