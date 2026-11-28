#pragma once
#include <string_view>

namespace x64arm::msvcp_smf {
// 描述表已核對完整名稱及堆疊位元組數，宿主與常駐入口共用相同的函式名稱。
inline std::string_view operation(std::string_view symbol){
    if(symbol.starts_with("___std_smf_"))symbol.remove_prefix(1);
    symbol.remove_prefix(std::string_view("__std_smf_").size());
    return symbol.substr(0,symbol.find('@'));
}
}
