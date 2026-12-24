#pragma once
#include <map>
#include <string_view>
#include <vector>

namespace x64arm::detail {
// 匯出解析與固定映像容量共用同一份名稱目錄，含別名、轉發及稀疏序號。
// 名稱的儲存期涵蓋目錄本身，每個家族按位元組順序排列且不重複。
using BuiltinExportCatalog=std::map<std::string_view,std::vector<std::string_view>>;
const BuiltinExportCatalog& builtin_export_catalog();
}
