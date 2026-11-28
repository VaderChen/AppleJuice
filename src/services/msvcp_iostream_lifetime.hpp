#pragma once
#include "msvcp_basic_ios_exports.hpp"
#include "msvcp_iostream_layout.hpp"
#include "msvcp_stringbuf_tables.hpp"

namespace x64arm::msvcp_iostream {
inline constexpr std::string_view classes[]{"","ostream","istream","iostream"};
inline constexpr unsigned image_slots=2;
constexpr auto image_address(bool win32){
    constexpr unsigned slot=41+image_slots-1;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(win32?ExecutionMode::X86:ExecutionMode::X64,slot);
}
enum class Destruction {Base,Complete,Vector};
inline std::string scope(Owner owner,unsigned kind){
    const std::string unit(msvcp_basic_ios::units[kind]);
    return "?$basic_"+std::string(classes[static_cast<unsigned>(owner)])+"@"+unit+"U?$char_traits@"+unit+"@std@@@std@@";
}
struct Entry {
    std::string_view dll;
    unsigned version,row,kind;
    Owner owner;
    std::string table,base32,base64,complete32,complete64;
    std::string routine(Destruction op)const{
        const char* prefix=op==Destruction::Base?"iob":op==Destruction::Complete?"ioc":"iov";
        return prefix+std::to_string(version)+"_"+std::to_string(static_cast<unsigned>(owner))+"_"+std::to_string(kind);
    }
};
inline const auto& entries(){
    static const auto all=[]{
        std::vector<Entry> out;
        unsigned row=0;
        for(const auto& module:msvcp_lockit::modules){
            if(module.managed || module.name=="msvcp120_app.dll" || module.name=="msvcp_win.dll")continue;
            for(auto owner:{Owner::Output,Owner::Input,Owner::Both})for(unsigned k=0;k<msvcp_basic_ios::count(module.version);++k){
                const auto type=scope(owner,k);
                out.push_back({module.name,module.version,row,k,owner,"??_7"+type+"6B@","??1"+type+"UAE@XZ","??1"+type+"UEAA@XZ",
                    "??_D"+type+"QAEXXZ","??_D"+type+"QEAAXXZ"});
            }
            ++row;
        }
        return out;
    }();
    return all;
}
inline bool family(std::string_view symbol){
    if(symbol.starts_with("??1"))symbol.remove_prefix(3);
    else if(symbol.starts_with("??_D") || symbol.starts_with("??_7"))symbol.remove_prefix(4);
    else return false;
    return symbol.starts_with("?$basic_istream@") || symbol.starts_with("?$basic_ostream@") || symbol.starts_with("?$basic_iostream@");
}
inline const Entry* find(std::string_view dll,std::string_view symbol,bool win32){
    if(family(symbol))for(const auto& e:entries())if(e.dll==dll && (win32 || (e.version!=70 && e.version!=71)) &&
        (symbol==e.table || symbol==(win32?e.base32:e.base64) || symbol==(win32?e.complete32:e.complete64)))return &e;
    return nullptr;
}
inline std::span<const std::string> tables(std::string_view dll){
    const auto* mod=msvcp_lockit::module(dll);
    if(!mod || mod->managed || dll=="msvcp120_app.dll" || dll=="msvcp_win.dll")return {};
    static const auto groups=[]{
        std::array<std::vector<std::string>,2> out;
        for(const auto& e:entries())if(e.version==60 || e.version==140)out[e.version!=60].push_back(e.table);
        return out;
    }();
    return groups[mod->version!=60];
}
constexpr unsigned table_offset(unsigned index,unsigned p){return 4096+24*128+index*32+p;}
static_assert(table_offset(8,8)+3*8<=8192);
inline unsigned readonly_size(std::string_view dll){
    if(tables(dll).empty())return msvcp_stringbuf::readonly_size(dll);
    return dll=="msvcp90.dll"?8192U:12288U;
}
}
