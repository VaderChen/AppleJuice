#pragma once
#include "msvcp_lockit_exports.hpp"
#include <array>
#include <span>
#include <string>
#include <vector>

namespace x64arm::msvcp_stringbuf {
inline constexpr std::array<std::string_view,3> tables{
    "??_7?$basic_stringbuf@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@6B@",
    "??_7?$basic_stringbuf@GU?$char_traits@G@std@@V?$allocator@G@2@@std@@6B@",
    "??_7?$basic_stringbuf@_WU?$char_traits@_W@std@@V?$allocator@_W@2@@std@@6B@"};
inline constexpr std::string_view deleters[][2]{
    {"internal-msvcp-stringbuf-char-delete32","internal-msvcp-stringbuf-char-delete64"},
    {"internal-msvcp-stringbuf-short-delete32","internal-msvcp-stringbuf-short-delete64"},
    {"internal-msvcp-stringbuf-wchar-delete32","internal-msvcp-stringbuf-wchar-delete64"}};
inline int deleting_unit(std::string_view family,bool win32){
    for(unsigned i=0;i<tables.size();++i)if(family==deleters[i][!win32])return static_cast<int>(i);
    return -1;
}
inline constexpr unsigned unit_count(unsigned version){return version==60?2U:3U;}
inline constexpr std::array<std::string_view,4> classes{"stringbuf","ostringstream","istringstream","stringstream"};
inline std::span<const std::string> own_tables(std::string_view dll){
    const auto* module=msvcp_lockit::module(dll);
    if(!module || module->managed || module->version>90)return {};
    static const auto groups=[]{
        std::array<std::vector<std::string>,2> result;
        for(unsigned group=0;group<2;++group)
            for(const auto name:classes)for(unsigned unit=0;unit<2+group;++unit){
                std::string symbol(tables[unit]);
                symbol.replace(symbol.find("stringbuf"),9,name);
                result[group].push_back(std::move(symbol));
            }
        return result;
    }();
    return groups[module->version!=60];
}
inline constexpr std::string_view stream_delete[]{"internal-msvcp-stringbuf-stream-delete32","internal-msvcp-stringbuf-stream-delete64"};
// 額外的唯讀頁放置各字元型別的 COL 指標與虛擬方法，兩種 ABI 共用保留範圍。
inline unsigned table_offset(unsigned unit,unsigned pointer_bytes){return 4096+unit*16*8+pointer_bytes;}
inline unsigned readonly_size(std::string_view dll){return own_tables(dll).empty()?4096U:8192U;}
}
