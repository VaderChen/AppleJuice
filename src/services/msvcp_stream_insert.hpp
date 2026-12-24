#pragma once
#include "msvcp_iostream_lifetime.hpp"
#include <map>

// VC11 起 basic_ostream 的整數、布林與指標多載（VC10 以前的 classic 語系不預先安裝數值 facet，仍走宿主服務）。
// 客體常式處理內建 facet 的常見情形，
// 其餘（自訂 facet、分組、tie、unitbuf、錯誤狀態、boolalpha）交回同一符號的宿主服務。
namespace x64arm::msvcp_stream_insert {
inline constexpr unsigned versions[]{110,120,140};
inline constexpr unsigned rows=std::size(versions),kinds=3;
// 順序與客體常式的 Insert 列舉相同；空字串代表 const void*。
inline constexpr std::string_view codes[]{"_N","F","G","H","I","J","K","_J","_K",""};
inline constexpr unsigned operations=std::size(codes);
// 每列依序為 ctype／num_put／numpunct 的 locale::id 儲存格，以及各自可接受的內建虛擬表。
inline constexpr unsigned facet_fields=9,text_limit=128;
inline constexpr std::string_view facets_table="insert_facets",hosts_table="insert_hosts",text_host="insert_text_host",
    lookup_hosts="insert_ctype_hosts",text_service="InsertStreamText";
struct Entry {
    std::string_view dll;
    unsigned version,row,kind,operation;
    bool win32;
    std::string name,routine;
};
inline unsigned row(unsigned version){
    for(unsigned i=0;i<rows;++i)if(versions[i]==version)return i;
    return rows;
}
inline std::string lookup_routine(unsigned version){return "insert_ctype"+std::to_string(version);}
inline std::string number_symbol(std::string_view prefix,unsigned kind,std::string_view suffix){
    const std::string unit(msvcp_basic_ios::units[kind]);
    return std::string(prefix)+"?$num_put@"+unit+"V?$ostreambuf_iterator@"+unit+"U?$char_traits@"+unit+"@std@@@std@@@std@@"+std::string(suffix);
}
inline std::string facet_symbol(std::string_view prefix,std::string_view type,unsigned kind,std::string_view suffix){
    return std::string(prefix)+std::string(type)+std::string(msvcp_basic_ios::units[kind])+"@std@@"+std::string(suffix);
}
inline const std::vector<Entry>& entries(){
    static const auto list=[]{
        std::vector<Entry> out;
        for(const auto& e:msvcp_iostream::entries()){
            const auto at=row(e.version);
            if(e.owner!=msvcp_iostream::Owner::Output || at==rows)continue;
            for(const bool win32:{true,false})for(unsigned op=0;op<operations;++op){
                const std::string argument=codes[op].empty()?(win32?"PBX":"PEBX"):std::string(codes[op]);
                out.push_back({e.dll,e.version,at,e.kind,op,win32,
                    "??6"+msvcp_iostream::scope(e.owner,e.kind)+(win32?"QAEAAV01@":"QEAAAEAV01@")+argument+"@Z",
                    "insert"+std::to_string(e.version)+"_"+std::to_string(e.kind)+"_"+std::to_string(op)});
            }
        }
        return out;
    }();
    return list;
}
inline const Entry* find(std::string_view dll,std::string_view name,bool win32){
    if(!name.starts_with("??6?$basic_ostream@"))return nullptr;
    using Key=std::pair<std::string_view,std::string_view>;
    static const auto index=[]{
        std::array<std::map<Key,const Entry*>,2> by_arch;
        for(const auto& e:entries())by_arch[e.win32].emplace(Key{e.dll,e.name},&e);
        return by_arch;
    }();
    const auto found=index[win32].find({dll,name});
    return found==index[win32].end()?nullptr:found->second;
}
}
