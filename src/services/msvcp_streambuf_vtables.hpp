#pragma once
#include "msvcp_stream_abi.hpp"
#include <array>
#include <span>

namespace x64arm::msvcp_streambuf {
inline constexpr std::array<std::string_view,3> table_symbols{
    "??_7?$basic_streambuf@DU?$char_traits@D@std@@@std@@6B@",
    "??_7?$basic_streambuf@GU?$char_traits@G@std@@@std@@6B@",
    "??_7?$basic_streambuf@_WU?$char_traits@_W@std@@@std@@6B@"};
inline constexpr std::array<std::string_view,3> unit_codes{"D","G","_W"};
inline constexpr std::array<std::string_view,8> table_providers{
    "msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp90.dll","msvcp100.dll","msvcp110.dll","msvcp120.dll","msvcp140.dll"};
inline constexpr std::string_view table_provider(std::string_view dll){
    if(dll=="msvcp80.dll")return "msvcp90.dll";
    if(dll=="msvcp120_app.dll")return "msvcp120.dll";
    if(dll=="msvcp_win.dll")return "msvcp140.dll";
    return dll;
}
inline constexpr std::span<const std::string_view> own_table_symbols(std::string_view dll){
    if(!msvcp_detail::stream_version(dll) || table_provider(dll)!=dll)return {};
    return std::span(table_symbols).first(dll=="msvcp60.dll"?2U:3U);
}
// 每個保留區包含 RTTI 完整物件定位器指標與至多十五個方法，固定在 .rdata 頁尾。
inline constexpr unsigned table_area=4096-3*16*8;
inline constexpr unsigned table_offset(unsigned index,unsigned pointer_size){return table_area+index*16*8+pointer_size;}
inline constexpr unsigned lifetime_unit(std::string_view symbol){
    return symbol.find("?$basic_streambuf@D")!=symbol.npos?0U:symbol.find("?$basic_streambuf@G")!=symbol.npos?1U:2U;
}
}
