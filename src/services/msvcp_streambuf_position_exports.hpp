#pragma once
#include "msvcp_stream_abi.hpp"
#include "msvcp_ios_copyfmt.hpp"
#include "msvcp_ios_transfer.hpp"
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace x64arm::msvcp_streambuf {
struct MemberBinding {
    std::string routine;
    unsigned parameters,wide_arguments;
    bool x86;
    msvcp_ios::Accessor ios_accessor{};
    msvcp_ios::Change ios_change{};
    msvcp_ios::Transfer ios_transfer{};
    msvcp_ios::CopyFormat copy_format{};
};
using MemberKey=std::pair<unsigned,std::string>;
inline const auto& position_bindings(){
    static const auto bindings=[]{
        std::map<MemberKey,MemberBinding> out;
        for(unsigned ver:{60U,70U,71U,80U,90U,100U,110U,120U,140U})for(bool x86:{true,false}){
            if(!x86 && (ver==70 || ver==71))continue;
            const bool wide=!x86 || ver>=100;
            const unsigned layout=ver<80?60U:ver<100?90U:100U;
            const std::string family="guest_stream_pos"+std::to_string(layout)+"_";
            const std::string pub=x86?"QAE":"QEAA",base=x86?"MAE":"MEAA";
            const std::string fpos=ver>=140?"?AV?$fpos@U_Mbstatet@@@2@":"?AV?$fpos@H@2@";
            const std::string flags=ver==60?"W4seekdir@ios_base@2@H":"HH";
            const std::string offset=wide?"_J":"J",count=wide?"_J":"H";
            for(std::string t:{"D","G","_W"}){
                if(ver==60 && t=="_W")continue;
                const auto stem="@?$basic_streambuf@"+t+"U?$char_traits@"+t+"@std@@@std@@";
                const auto add=[&](std::string method,const std::string& abi,const std::string& routine,unsigned args,unsigned mask=0){
                    out.emplace(MemberKey{ver,"?"+method+stem+abi},MemberBinding{routine,args+unsigned(!x86),x86 && wide?mask:0U,x86});
                };
                const auto buffer=std::string(x86?"PAV12@PA":"PEAV12@PEA")+t+count+"@Z";
                add("setbuf",base+buffer,"guest_stream_setbuf"+std::string(wide?"64":"32"),2,2);
                add("pubsetbuf",pub+buffer,family+"setbuf",2,2);
                add("sync",base+"HXZ","guest_stream_sync",0);
                add("pubsync",pub+"HXZ",family+"sync",0);
                add("seekoff",base+fpos+offset+flags+"@Z","guest_stream_seekoff"+std::string(wide?"64":"32"),4,2);
                add("pubseekoff",pub+fpos+offset+flags+"@Z",family+"seekoff",4,2);
                add("pubseekoff",pub+fpos+offset+(ver==60?"FF":"II")+"@Z",family+(ver==60?"seekoff_short":"seekoff"),4,2);
                const unsigned pos_args=x86?8U:3U;
                add("seekpos",base+fpos+"V32@H@Z","guest_stream_seekpos",pos_args);
                add("pubseekpos",pub+fpos+"V32@H@Z",family+"seekpos",pos_args);
                add("pubseekpos",pub+fpos+(ver==60?"V32@F@Z":"V32@I@Z"),family+(ver==60?"seekpos_short":"seekpos"),pos_args);
            }
        }
        return out;
    }();
    return bindings;
}
}
