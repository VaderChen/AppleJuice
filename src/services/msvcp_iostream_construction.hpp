#pragma once
#include "msvcp_iostream_lifetime.hpp"
#include <map>

namespace x64arm::msvcp_iostream {
struct MemberBinding {
    const Entry* type;
    std::string name,routine;
    unsigned args;
    bool win32;
};
inline std::string_view forwarded_provider(std::string_view dll){
    if(dll=="msvcp120_app.dll")return "msvcp120.dll";
    if(dll=="msvcp_win.dll")return "msvcp140.dll";
    return {};
}
inline bool bound_member_family(std::string_view symbol){
    if((symbol.starts_with("??5?$basic_istream@") || symbol.starts_with("??6?$basic_ostream@")) && symbol.find("@P6A")!=symbol.npos)return true;
    if(!symbol.starts_with("??0") && !symbol.starts_with("??4"))return false;
    const auto type=symbol.substr(3);
    return type.starts_with("?$basic_istream@") || type.starts_with("?$basic_ostream@") || type.starts_with("?$basic_iostream@");
}
inline const auto& bound_members(){
    static const auto all=[]{
        std::vector<MemberBinding> out;
        for(const auto& e:entries())for(bool x86:{true,false}){
            if(!x86 && (e.version==70 || e.version==71))continue;
            const auto type=scope(e.owner,e.kind);
            const std::string abi=x86?"QAE":"QEAA",prot=x86?"IAE":"IEAA";
            const std::string unit(msvcp_basic_ios::units[e.kind]);
            const auto buf=std::string(x86?"PAV":"PEAV")+"?$basic_streambuf@"+unit+"U?$char_traits@"+unit+"@std@@@1@";
            const auto add=[&](std::string symbol,const char* operation,unsigned stack){
                const auto tag=std::to_string(e.version)+"_"+std::to_string(static_cast<unsigned>(e.owner))+"_"+std::to_string(e.kind);
                out.push_back({&e,std::move(symbol),operation+tag,stack+unsigned(!x86),x86});
            };
            if(e.owner!=Owner::Both){
                const std::string ref=x86?"AAV":"AEAV";
                const auto start=(e.owner==Owner::Input?"??5":"??6")+type+abi+ref+"01@P6A"+ref;
                const auto bind=[&](const std::string& arguments,const char* routine){
                    out.push_back({&e,start+arguments,routine,1U+unsigned(!x86),x86});
                };
                bind("01@"+ref+"01@@Z@Z","apply_stream");
                bind("ios_base@1@"+ref+"21@@Z@Z","apply_ios");
                bind("?$basic_ios@"+unit+"U?$char_traits@"+unit+"@std@@@1@"+ref+"21@@Z@Z","apply_ios");
            }
            const auto prefix="??0"+type+abi+"@";
            const auto tag=prefix+"W4_Uninitialized@1@";
            if(e.owner==Owner::Both)add(prefix+buf+"@Z","buffer",2);
            else{
                if(e.owner==Owner::Input?(e.version!=70 && e.version!=71):e.version!=60)
                    add(prefix+buf+"_N@Z","buffer",3);
                if(e.owner==Owner::Input?e.version>=70:e.version==60)
                    add(prefix+buf+"_N1@Z","conditional",4);
                if(e.owner==Owner::Input || e.version<=80)add(tag+"@Z","bare",2);
                if(e.owner==Owner::Output && e.version>=80)add(tag+"_N@Z","standard",3);
            }
            if(e.version==60){
                const std::string ref=x86?"ABV01@@Z":"AEBV01@@Z";
                add(prefix+ref,"copy",2);
                add("??4"+type+abi+(x86?"AAV01@":"AEAV01@")+ref,"assign",1);
            }
            if(e.version>=100)add("??0"+type+(e.version==100?abi:prot)+(x86?"@$$QAV01@@Z":"@$$QEAV01@@Z"),"move",2);
        }
        return out;
    }();return all;
}
inline const MemberBinding* bound_member(std::string_view dll,std::string_view name,bool x86){
    if(!bound_member_family(name))return nullptr;
    using Key=std::pair<std::string_view,std::string_view>;
    static const auto index=[]{
        std::array<std::map<Key,const MemberBinding*>,2> result;
        for(const auto& e:bound_members())result[e.win32].emplace(Key{e.type->dll,e.name},&e);
        return result;
    }();
    const auto& names=index[x86];
    const auto i=names.find({dll,name});
    return i==names.end()?nullptr:i->second;
}
}
