#pragma once
#include "msvcp_basic_ios.hpp"
#include "msvcp_lockit_exports.hpp"
#include <array>
#include <vector>

namespace x64arm::msvcp_basic_ios {
inline constexpr std::array<std::string_view,3> tables{"??_7?$basic_ios@DU?$char_traits@D@std@@@std@@6B@",
    "??_7?$basic_ios@GU?$char_traits@G@std@@@std@@6B@","??_7?$basic_ios@_WU?$char_traits@_W@std@@@std@@6B@"};
inline constexpr std::string_view units[]{"D","G","_W"};
inline constexpr std::string_view deleters[]{"internal-msvcp-basic-ios-delete32","internal-msvcp-basic-ios-delete64"};
enum class Method {Default,Copy,Buffer,StandardBuffer,Init,Destroy,Widen,Narrow,Displacement};
struct Entry {std::string_view dll;std::string name,routine;Method method;unsigned kind,args;bool win32;};
inline std::string displacement_name(std::string_view owner,unsigned kind,unsigned slot,bool win32){
    const std::string unit(units[kind]);
    return "?_Add_vtordisp"+std::to_string(slot)+"@?$basic_"+std::string(owner)+"@"+unit+
        "U?$char_traits@"+unit+"@std@@@std@@"+(win32?"UAEXXZ":"UEAAXXZ");
}
inline std::string name(Method method,unsigned kind,bool win32){
    const std::string c(units[kind]),traits=c+"U?$char_traits@"+c+"@std@@";
    const auto owner="?$basic_ios@"+traits+"@std@@";
    const std::string buffer=(win32?"PAV":"PEAV")+std::string("?$basic_streambuf@")+traits;
    const std::string query=win32?"QBE":"QEBA";
    switch(method){
    case Method::Displacement:break;
    case Method::Default:return "??0"+owner+(win32?"IAE@XZ":"IEAA@XZ");
    case Method::Copy:return "??0"+owner+(win32?"QAE@ABV01@@Z":"QEAA@AEBV01@@Z");
    case Method::Buffer:return "??0"+owner+(win32?"QAE@":"QEAA@")+buffer+"@1@@Z";
    case Method::StandardBuffer:return "??0"+owner+(win32?"QAE@":"QEAA@")+buffer+"@1@_N@Z";
    case Method::Init:return "?init@"+owner+(win32?"IAEX":"IEAAX")+buffer+"@2@_N@Z";
    case Method::Destroy:return "??1"+owner+(win32?"UAE@XZ":"UEAA@XZ");
    case Method::Widen:return "?widen@"+owner+query+c+"D@Z";
    case Method::Narrow:return "?narrow@"+owner+query+"D"+c+"D@Z";
    }
    return {};
}
inline const auto& entries(){
    static const auto result=[]{
        std::vector<Entry> out;
        for(const auto& dll:msvcp_lockit::modules){
            if(dll.managed || dll.name=="msvcp120_app.dll" || dll.name=="msvcp_win.dll")continue;
            for(bool win32:{true,false}){
                if(!win32 && (dll.version==70 || dll.version==71))continue;
                for(unsigned k=0;k<count(dll.version);++k){
                    if(dll.version==110){
                        for(auto owner:{"ios","istream","ostream"}){
                            const std::string_view stream(owner);
                            for(unsigned slot=1;slot<=2;++slot){
                                if((stream=="istream" && slot!=1) || (stream=="ostream" && slot!=2))continue;
                                const auto symbol=displacement_name(owner,k,slot,win32);
                                out.push_back({dll.name,symbol,"typed_ios_vtordisp",Method::Displacement,k,unsigned(!win32),win32});
                            }
                        }
                    }
                    for(auto m:{Method::Default,Method::Copy,Method::Buffer,Method::StandardBuffer,Method::Init,Method::Destroy,Method::Widen,Method::Narrow}){
                        if(m==Method::StandardBuffer && dll.version<120)continue;
                        if(m==Method::Copy && dll.version!=60)continue;
                        const unsigned args=m==Method::StandardBuffer || m==Method::Init || m==Method::Narrow?2:m==Method::Default || m==Method::Destroy?0:1;
                        std::string routine;
                        if(m==Method::Default || m==Method::Copy || m==Method::Widen || m==Method::Narrow)
                            routine="typed_ios"+std::to_string(dll.version)+"_"+std::to_string(k)+
                                (m==Method::Default?"_construct":m==Method::Copy?"_copy":m==Method::Widen?"_widen":"_narrow");
                        else if(dll.version>=110 && (m==Method::Init || m==Method::Destroy))
                            routine="typed_ios"+std::to_string(dll.version)+"_"+std::to_string(k)+(m==Method::Init?"_init":"_destroy");
                        out.push_back({dll.name,name(m,k,win32),std::move(routine),m,k,args+unsigned(!win32),win32});
                    }
                }
            }
        }
        return out;
    }();return result;
}
inline bool family(std::string_view n){
    return n.starts_with("?_Add_vtordisp1@?$basic_") || n.starts_with("?_Add_vtordisp2@?$basic_") ||
        n.starts_with("??0?$basic_ios@") || n.starts_with("??1?$basic_ios@") || n.starts_with("?init@?$basic_ios@") ||
        n.starts_with("?widen@?$basic_ios@") || n.starts_with("?narrow@?$basic_ios@");
}
inline const Entry* find(std::string_view dll,std::string_view n,bool win32){
    if(family(n))for(const auto& e:entries())if(e.win32==win32 && e.dll==dll && e.name==n)return &e;
    return nullptr;
}
}
