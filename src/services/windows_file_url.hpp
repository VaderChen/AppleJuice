#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace x64arm {
// 第二個結果指出輸入已是 URL，對應 Windows 的 S_FALSE。
std::pair<std::u16string,bool> file_url_from_path(std::u16string_view path);
std::optional<std::u16string> file_path_from_url(std::u16string_view url);
}
