#pragma once
#include <array>
#include <string_view>

namespace x64arm::msvcp_money {
// 客體程式 inline 的 use_facet、安裝 facet 與串流查找必須共用 CRT 中同一格 id。
inline constexpr std::array<std::array<std::string_view,2>,3> punct_ids{{
    {"?id@?$moneypunct@D$0A@@std@@2V0locale@2@A","?id@?$moneypunct@D$00@std@@2V0locale@2@A"},
    {"?id@?$moneypunct@G$0A@@std@@2V0locale@2@A","?id@?$moneypunct@G$00@std@@2V0locale@2@A"},
    {"?id@?$moneypunct@_W$0A@@std@@2V0locale@2@A","?id@?$moneypunct@_W$00@std@@2V0locale@2@A"}
}};
}
