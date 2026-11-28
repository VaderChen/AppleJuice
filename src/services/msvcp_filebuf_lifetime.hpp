#pragma once
#include "msvcp_fstream_access.hpp"
#include "msvcp_stringbuf_tables.hpp"

namespace x64arm::msvcp_filebuf {
inline constexpr std::array<std::string_view,3> table_names{
    "??_7?$basic_filebuf@DU?$char_traits@D@std@@@std@@6B@",
    "??_7?$basic_filebuf@GU?$char_traits@G@std@@@std@@6B@",
    "??_7?$basic_filebuf@_WU?$char_traits@_W@std@@@std@@6B@"};
inline std::span<const std::string_view> tables(std::string_view dll){
    if(msvcp_stringbuf::own_tables(dll).empty())return {};
    return std::span(table_names).first(dll=="msvcp60.dll"?2U:3U);
}
// 第二個唯讀頁的前十二格保留給字串串流，其後為各自 DLL 的 filebuf 虛擬表。
inline unsigned table_offset(unsigned k,unsigned p){return msvcp_stringbuf::table_offset(12+k,p);}
struct Lifetime {
    std::string dll,symbol,routine;
    unsigned arguments;
    bool win32;
};
inline bool lifetime_family(std::string_view name){
    return name.starts_with("??0?$basic_filebuf@") || name.starts_with("??1?$basic_filebuf@") ||
           name.starts_with("??4?$basic_filebuf@") || name.starts_with("??_F?$basic_filebuf@");
}
inline const auto& lifetimes(){
    static const auto entries=[]{
        std::vector<Lifetime> result;
        for(const auto& e:initializers()){
            const auto type="?$basic_filebuf@"+e.traits+"std@@";
            const std::string member=e.win32?"QAE":"QEAA";
            const auto profile=std::to_string(e.version)+"_"+std::to_string(e.kind);
            const auto add=[&](std::string symbol,const char* routine,unsigned args){
                result.push_back({e.dll,std::move(symbol),routine+profile,args+unsigned(!e.win32),e.win32});
            };
            add("??0"+type+member+(e.win32?"@PAU":"@PEAU")+"_iobuf@@@Z","fb_borrow",1);
            add("??0"+type+member+"@W4_Uninitialized@1@@Z","fb_bare",1);
            add("??_F"+type+member+"XXZ","fb_default",0);
            add("??1"+type+(e.win32?"UAE":"UEAA")+"@XZ","fb_destroy",0);
            if(e.version==60){
                const std::string ref=e.win32?"ABV01@@Z":"AEBV01@@Z";
                add("??0"+type+member+"@"+ref,"fb_copy",1);
                add("??4"+type+member+(e.win32?"AAV01@":"AEAV01@")+ref,"fb_assign",1);
            }
        }
        return result;
    }();
    return entries;
}
inline const Lifetime* lifetime(std::string_view dll,std::string_view symbol,bool win32){
    if(lifetime_family(symbol))for(const auto& e:lifetimes())
        if(e.win32==win32 && e.dll==dll && e.symbol==symbol)return &e;
    return nullptr;
}
}
