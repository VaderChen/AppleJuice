#pragma once
#include <string_view>

namespace x64arm::msvcp_yarn {
// 只辨認成員所屬的類別；其他函式的參數也可能出現 _Yarn 的修飾名。
inline bool member(std::string_view name) {
    if(name.starts_with("??"))return name.substr(3).starts_with("?$_Yarn@");
    const auto scope=name.find('@');
    return scope!=name.npos && name.substr(scope+1).starts_with("?$_Yarn@");
}
inline bool win32_member(std::string_view name) {
    return name.find("@@QAE")!=name.npos || name.find("@@QBE")!=name.npos || name.find("@@AAE")!=name.npos;
}
inline std::string_view resident_query(std::string_view name) {
    if(!member(name))return {};
    if(name.starts_with("?c_str@") || name.starts_with("?_C_str@"))return "guest_yarn_data";
    if(name.starts_with("?empty@") || name.starts_with("?_Empty@"))return "guest_yarn_empty";
    return {};
}
}
