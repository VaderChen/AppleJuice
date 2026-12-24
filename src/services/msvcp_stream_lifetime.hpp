#pragma once
#include "msvcp_basic_ios_exports.hpp"
#include "msvcp_ios_base_exports.hpp"
#include "msvcp_streambuf_vtables.hpp"
#include "msvcp_stream_insert.hpp"

// VC11 起串流物件的建構、初始化與解構。全域語系仍是 classic、facet 為內建且物件沒有附加事件時全部在客體完成；
// 其餘情形（自訂語系、標準串流登錄、iword／事件串列、最後一個參考、配置失敗）交回同一符號的宿主服務。
namespace x64arm::msvcp_stream_lifetime {
// 版本列的順序沿用 msvcp_stream_insert::versions；字元類別順序沿用 msvcp_basic_ios::units。
enum class Host : unsigned {BufferCreate=0,BufferDestroy=3,Init=6,Destroy=9,BaseInit=12,BaseDestroy,BaseCleanup,Count};
// 每列依序為「classic 全域語系」儲存格的位址、內建 _Locimp 虛擬表，以及三種 basic_streambuf 虛擬表。
inline constexpr unsigned fields=5;
inline constexpr std::string_view fields_table="stream_life_fields",hosts_table="stream_life_hosts",
    heap_table="stream_life_heap",initialize_host="stream_life_initialize_host",
    initialize_routine="stream_life_initialize",retain_routine="stream_life_retain",release_routine="stream_life_release";
inline std::string host_symbol(unsigned slot,bool win32){
    using enum Host;
    const auto kind=slot%3;
    if(slot<static_cast<unsigned>(Init)){
        const std::string unit(msvcp_streambuf::unit_codes[kind]);
        const auto type="?$basic_streambuf@"+unit+"U?$char_traits@"+unit+"@std@@@std@@";
        return slot<static_cast<unsigned>(BufferDestroy)?"??0"+type+(win32?"IAE@XZ":"IEAA@XZ"):"??1"+type+(win32?"UAE@XZ":"UEAA@XZ");
    }
    if(slot<static_cast<unsigned>(BaseInit))
        return msvcp_basic_ios::name(slot<static_cast<unsigned>(Destroy)?msvcp_basic_ios::Method::Init:msvcp_basic_ios::Method::Destroy,kind,win32);
    const auto method=slot==static_cast<unsigned>(BaseInit)?msvcp_ios_base::Method::Init:
        slot==static_cast<unsigned>(BaseDestroy)?msvcp_ios_base::Method::Destroy:msvcp_ios_base::Method::Cleanup;
    for(const auto& e:msvcp_ios_base::entries())if(e.dll=="msvcp140.dll" && e.win32==win32 && e.method==method)return std::string(e.symbol);
    return {};
}
// facet 的 _Incref／_Decref 虛擬函式：只更動 32 位元計數，物件的刪除仍由呼叫端執行。
inline std::string_view reference_routine(std::string_view family,std::string_view symbol){
    if((family!="internal-msvcp140" && family!="internal-msvcp120") || symbol.empty())return {};
    symbol.remove_prefix(1);
    return symbol.starts_with("FacetIncref")?retain_routine:symbol.starts_with("FacetDecref")?release_routine:std::string_view{};
}
}
