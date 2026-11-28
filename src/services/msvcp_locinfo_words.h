#pragma once

/* MSVCP 的布林名稱查詢都回傳程序生命週期內的唯讀窄字串。後兩項僅 VC6 匯出。 */
#define MSVCP_LOCINFO_WORDS(X) X(false,0) X(true,0) X(no,1) X(yes,1)

#ifdef __cplusplus
#include <string_view>
namespace x64arm::msvcp_locinfo_words {
struct Word {
    std::string_view x86,x64,reader,data;
    bool vc6_only;
};
#define MSVCP_WORD_ENTRY(word,vc6) \
    {"?_Get" #word "@_Locinfo@std@@QBEPBDXZ","?_Get" #word "@_Locinfo@std@@QEBAPEBDXZ", \
     "guest_locinfo_get_" #word,"guest_locinfo_text_" #word,vc6},
inline constexpr Word words[]{MSVCP_LOCINFO_WORDS(MSVCP_WORD_ENTRY)};
#undef MSVCP_WORD_ENTRY
inline const Word* binding(std::string_view name,bool x86){
    if(!name.starts_with("?_Get") || name.find("@_Locinfo@")==name.npos)return nullptr;
    for(const auto& word:words)if(name==(x86?word.x86:word.x64))return &word;
    return nullptr;
}
}
#endif
