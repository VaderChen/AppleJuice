#pragma once
#include <algorithm>
#include <string_view>
namespace x64arm::mailslot {
inline bool equal_ascii(std::u16string_view left,std::u16string_view right) {
    return left.size()==right.size() && std::equal(left.begin(),left.end(),right.begin(),[](char16_t a,char16_t b){
        const auto upper=[](char16_t c){return c>=u'a' && c<=u'z'?static_cast<char16_t>(c-32):c;};
        return upper(a)==upper(b);
    });
}
// 回傳郵槽的 UNC 伺服器名稱；本機裝置命名空間使用 "."。
inline std::u16string_view server(std::u16string_view name) {
    if(!name.starts_with(u"\\\\"))return {};
    const auto end=name.find(u'\\',2);
    if(end==name.npos || !equal_ascii(name.substr(end,10),u"\\mailslot\\"))return {};
    return name.substr(2,end-2);
}
}
