#pragma once
#include "msvcp_basic_ios_exports.hpp"

namespace x64arm::msvcp_ios_locale {
inline constexpr std::string_view get(bool win32){
    return win32?"?getloc@ios_base@std@@QBE?AVlocale@2@XZ":"?getloc@ios_base@std@@QEBA?AVlocale@2@XZ";
}
struct Entry {
    std::string_view dll;
    std::string name,routine,pubimbue;
    unsigned arguments;
    bool win32;
};
inline bool family(std::string_view name){
    return name.starts_with("?imbue@ios_base@") || name.starts_with("?getloc@ios_base@") || name.starts_with("?imbue@?$basic_ios@");
}
inline const auto& entries(){
    static const auto symbols=[]{
        std::vector<Entry> out;
        for(const auto& dll:msvcp_lockit::modules){
            if(dll.managed || dll.name=="msvcp120_app.dll" || dll.name=="msvcp_win.dll")continue;
            for(bool win32:{true,false}){
                const unsigned ver=dll.version;
                if(!win32 && (ver==70 || ver==71))continue;
                const auto abi=win32?"QAE?AVlocale@2@ABV32@@Z":"QEAA?AVlocale@2@AEBV32@@Z";
                const unsigned nargs=2+unsigned(!win32);
                const unsigned layout=ver==80 || ver==90?71:ver==120?110:ver;
                out.push_back({dll.name,std::string(get(win32)),"ios_getloc"+std::to_string(layout),{},nargs-1,win32});
                out.push_back({dll.name,std::string("?imbue@ios_base@std@@")+abi,{},{},nargs,win32});
                for(unsigned k=0;k<msvcp_basic_ios::count(ver);++k){
                    const std::string unit(msvcp_basic_ios::units[k]);
                    const auto suffix=unit+"U?$char_traits@"+unit+"@std@@@std@@"+abi;
                    out.push_back({dll.name,"?imbue@?$basic_ios@"+suffix,{},"?pubimbue@?$basic_streambuf@"+suffix,nargs,win32});
                }
            }
        }
        return out;
    }();
    return symbols;
}
inline const Entry* find(std::string_view dll,std::string_view name,bool win32){
    if(family(name))for(const auto& entry:entries())if(entry.win32==win32 && entry.dll==dll && entry.name==name)return &entry;
    return nullptr;
}
}
