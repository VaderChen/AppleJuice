#pragma once
#include "msvcp_lockit_exports.hpp"
#include <vector>

namespace x64arm::msvcp_ios_base {
enum class Method {Default,Copy,Destroy,Cleanup,Init,Add};
struct Entry {
    std::string_view dll,symbol;
    std::string routine;
    Method method;
    unsigned arguments;
    bool win32,stat;
};
inline const auto& entries(){
    static const auto values=[]{
        std::vector<Entry> list;
        for(const auto& dll:msvcp_lockit::modules){
            if(dll.managed || dll.name=="msvcp_win.dll" || dll.name=="msvcp120_app.dll")continue;
            for(bool win32:{true,false}){
                const unsigned ver=dll.version;
                if(!win32 && (ver==70 || ver==71))continue;
                const auto add=[&](Method method,std::string_view x86,std::string_view x64,bool stat=false){
                    std::string routine;
                    if(method==Method::Default || method==Method::Copy)
                        routine="ios_base"+std::to_string(ver)+(method==Method::Copy?"_copy":"_construct");
                    else if(ver>=110 && method!=Method::Add)
                        routine="ios_base"+std::to_string(ver)+(method==Method::Init?"_init":method==Method::Destroy?"_destroy":"_cleanup");
                    list.push_back({dll.name,win32?x86:x64,std::move(routine),method,
                        unsigned(!win32 || stat)+unsigned(method==Method::Copy),win32,stat});
                };
                add(Method::Default,"??0ios_base@std@@IAE@XZ","??0ios_base@std@@IEAA@XZ");
                if(ver<=100)add(Method::Copy,"??0ios_base@std@@QAE@ABV01@@Z","??0ios_base@std@@QEAA@AEBV01@@Z");
                add(Method::Destroy,"??1ios_base@std@@UAE@XZ","??1ios_base@std@@UEAA@XZ");
                add(Method::Init,"?_Init@ios_base@std@@IAEXXZ","?_Init@ios_base@std@@IEAAXXZ");
                if(ver>=80){
                    add(Method::Cleanup,"?_Ios_base_dtor@ios_base@std@@CAXPAV12@@Z","?_Ios_base_dtor@ios_base@std@@CAXPEAV12@@Z",true);
                    add(Method::Add,"?_Addstd@ios_base@std@@SAXPAV12@@Z","?_Addstd@ios_base@std@@SAXPEAV12@@Z",true);
                }else add(Method::Add,ver==60?"?_Addstd@ios_base@std@@IAEXXZ":"?_Addstd@ios_base@std@@QAEXXZ","?_Addstd@ios_base@std@@IEAAXXZ");
            }
        }
        return list;
    }();return values;
}
inline bool family(std::string_view name){
    return name.starts_with("??0ios_base@") || name.starts_with("??1ios_base@") ||
        name.starts_with("?_Ios_base_dtor@ios_base@") || name.starts_with("?_Init@ios_base@") || name.starts_with("?_Addstd@ios_base@");
}
inline const Entry* find(std::string_view dll,std::string_view name,bool win32){
    if(family(name))for(const auto& e:entries())if(e.win32==win32 && e.dll==dll && e.symbol==name)return &e;
    return nullptr;
}
}
