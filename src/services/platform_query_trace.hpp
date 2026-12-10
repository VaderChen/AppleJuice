#pragma once
// 診斷（X64ARM_TRACE_PLATFORM_QUERIES=1，預設關閉）：列出程式向平台查詢的登錄鍵值、套件家族與系統服務名稱及結果碼，
// 用來找出相容性檢查讀取了哪些不存在的項目。只在各服務的宿主路徑輸出一行，不讀寫客體狀態、不關閉任何快速路徑。
#include <cstdio>
#include <cstdlib>
#include <string_view>
namespace x64arm::detail {
inline bool platform_query_trace(){
    static const bool enabled=[]{const auto* value=std::getenv("X64ARM_TRACE_PLATFORM_QUERIES");return value && std::string_view(value)=="1";}();
    return enabled;
}
// kind：registry／package／service；subject：機碼路徑或查詢對象；detail：子鍵、值名稱等補充；status：該次呼叫的結果碼。
inline void platform_query(std::string_view kind,std::string_view api,std::string_view subject,std::string_view detail,unsigned long long status){
    std::fprintf(stderr,"[platform-query] %.*s %.*s subject=%.*s detail=%.*s status=%llu\n",static_cast<int>(kind.size()),kind.data(),
        static_cast<int>(api.size()),api.data(),static_cast<int>(subject.size()),subject.data(),static_cast<int>(detail.size()),detail.data(),status);
}
}
