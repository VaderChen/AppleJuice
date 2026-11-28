#pragma once
#include "msvcp_basic_ios_exports.hpp"
#include "msvcp_ostream_manip.hpp"

namespace x64arm::msvcp_stream_position {
enum class Method {Tell,Offset,Position};
struct Entry {
    std::string_view dll;
    std::string name,buffer_member,flush;
    Method method;
    unsigned kind,args,wide;
    bool input,win32;
};
inline bool family(std::string_view name){
    return name.starts_with("?tellg@?$basic_istream@") || name.starts_with("?seekg@?$basic_istream@")
        || name.starts_with("?tellp@?$basic_ostream@") || name.starts_with("?seekp@?$basic_ostream@");
}
inline const auto& entries(){
    static const auto result=[]{
        std::vector<Entry> members;
        for(const auto& dll:msvcp_lockit::modules){
            if(dll.managed || dll.name=="msvcp120_app.dll" || dll.name=="msvcp_win.dll")continue;
            for(bool win32:{true,false}){
                if(!win32 && (dll.version==70 || dll.version==71))continue;
                const std::string access=win32?"QAE":"QEAA",ref=win32?"AAV":"AEAV";
                const std::string pos=dll.version>=140?"?$fpos@U_Mbstatet@@@2@":"?$fpos@H@2@";
                const std::string off=win32 && dll.version<100?"J":"_J",dir=dll.version==60?"W4seekdir@ios_base@2@":"H";
                for(unsigned k=0;k<msvcp_basic_ios::count(dll.version);++k){
                    const std::string unit(msvcp_basic_ios::units[k]);
                    const auto traits=unit+"U?$char_traits@"+unit+"@std@@@std@@"+access;
                    const auto buf="@?$basic_streambuf@"+traits+"?AV"+pos;
                    const auto seekoff="?pubseekoff"+buf+off+dir+"H@Z",seekpos="?pubseekpos"+buf+"V32@H@Z";
                    const auto& flush=msvcp_ostream_manip::member(k,msvcp_ostream_manip::FlushMember);
                    for(bool input:{true,false}){
                        const auto owner=(input?"@?$basic_istream@":"@?$basic_ostream@")+traits;
                        const auto seek=(input?"?seekg":"?seekp")+owner+ref+"12@";
                        const auto add=[&](Method m,std::string name,const std::string& nested,unsigned args,unsigned mask=0){
                            members.push_back({dll.name,std::move(name),nested,std::string(win32?flush.x86:flush.x64),
                                m,k,args+unsigned(!win32),mask,input,win32});
                        };
                        add(Method::Tell,(input?"?tellg":"?tellp")+owner+"?AV"+pos+"XZ",seekoff,1);
                        add(Method::Offset,seek+off+dir+"@Z",seekoff,2,win32 && dll.version>=100?1U:0U);
                        add(Method::Position,seek+"V"+pos+"@Z",seekpos,win32?6U:1U);
                    }
                }
            }
        }
        return members;
    }();
    return result;
}
inline const Entry* find(std::string_view dll,std::string_view name,bool win32){
    if(family(name))for(const auto& e:entries())if(e.dll==dll && e.win32==win32 && e.name==name)return &e;
    return nullptr;
}
}
