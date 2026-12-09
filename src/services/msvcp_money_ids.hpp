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
inline constexpr std::array<std::array<std::string_view,2>,3> intl_constants{{
    {"?intl@?$moneypunct@D$0A@@std@@2_NB","?intl@?$moneypunct@D$00@std@@2_NB"},
    {"?intl@?$moneypunct@G$0A@@std@@2_NB","?intl@?$moneypunct@G$00@std@@2_NB"},
    {"?intl@?$moneypunct@_W$0A@@std@@2_NB","?intl@?$moneypunct@_W$00@std@@2_NB"}
}};
inline constexpr unsigned punct_count=6;
inline constexpr std::array<std::array<std::string_view,3>,2> io_ids{{
    {"?id@?$money_get@DV?$istreambuf_iterator@DU?$char_traits@D@std@@@std@@@std@@2V0locale@2@A",
     "?id@?$money_get@GV?$istreambuf_iterator@GU?$char_traits@G@std@@@std@@@std@@2V0locale@2@A",
     "?id@?$money_get@_WV?$istreambuf_iterator@_WU?$char_traits@_W@std@@@std@@@std@@2V0locale@2@A"},
    {"?id@?$money_put@DV?$ostreambuf_iterator@DU?$char_traits@D@std@@@std@@@std@@2V0locale@2@A",
     "?id@?$money_put@GV?$ostreambuf_iterator@GU?$char_traits@G@std@@@std@@@std@@2V0locale@2@A",
     "?id@?$money_put@_WV?$ostreambuf_iterator@_WU?$char_traits@_W@std@@@std@@@std@@2V0locale@2@A"}
}};
inline constexpr unsigned facet_count=punct_count+6;
inline constexpr unsigned io_index(unsigned output,unsigned kind){return punct_count+3*output+kind;}
constexpr bool modern(unsigned version){return version==120 || version==140;}
inline constexpr unsigned punct_index(unsigned kind,unsigned international){return kind*2+international;}
inline constexpr unsigned modern_punct_size(unsigned word_size){
    // 七個原生寬度欄位、16 bytes 格式資料及 44 bytes _Cvtvec。
    return (7*word_size+60+word_size-1)&~(word_size-1);
}
}
