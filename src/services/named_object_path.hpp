#pragma once
#include <string>
#include <string_view>

namespace x64arm::detail {
// Win32 具名物件名稱轉成 NT 物件路徑（kernelbase 以 session 的 BaseNamedObjects 目錄為根開啟的同一物件）：
// Global\X 在全域命名空間 \BaseNamedObjects\X；其他名稱（含 Local\X）在 session 本機命名空間 \Sessions\1\BaseNamedObjects\X。
// 前綴與物件管理員的名稱比對相同，不分大小寫。
inline std::u16string win32_object_nt_path(std::u16string name){
    const auto prefixed=[&](std::u16string_view prefix){
        if(name.size()<prefix.size())return false;
        for(std::size_t i=0;i<prefix.size();++i){
            auto c=name[i];if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
            if(c!=prefix[i])return false;
        }
        return true;
    };
    if(prefixed(u"global\\"))return u"\\BaseNamedObjects\\"+name.substr(7);
    if(prefixed(u"local\\"))name.erase(0,6);
    return u"\\Sessions\\1\\BaseNamedObjects\\"+name;
}
}
