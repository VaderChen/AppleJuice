#pragma once

#include <cstdint>
#include <memory>

namespace x64arm {
struct DXCoreState;

namespace kmt_device_removal {
// 程序資訊通道的查詢由目標程序彙整自己的裝置宣告。
inline constexpr std::uint32_t query_operation=20;
bool declared(const std::shared_ptr<DXCoreState>& state,std::uint32_t device);
void declare(std::shared_ptr<DXCoreState>& state,std::uint32_t device,bool supported);
}
}
