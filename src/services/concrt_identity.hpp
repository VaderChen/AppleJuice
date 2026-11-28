#pragma once
#include <string_view>

namespace x64arm::concrt_identity {
using std::string_view;
enum class Operation { construct, construct_id, next_async };
struct Export {
    Operation operation;
    string_view win32,win64;
    string_view name(bool x86) const {return x86?win32:win64;}
};
inline constexpr Export constructors[]{
    {Operation::construct,"??0_Runtime_object@details@Concurrency@@QAE@XZ","??0_Runtime_object@details@Concurrency@@QEAA@XZ"},
    {Operation::construct_id,"??0_Runtime_object@details@Concurrency@@QAE@H@Z","??0_Runtime_object@details@Concurrency@@QEAA@H@Z"}
};
inline constexpr string_view async11="?_GetNextAsyncId@details@Concurrency@@YAIXZ";
inline constexpr string_view async12="?GetNextAsyncId@platform@details@Concurrency@@YAIXZ";
struct Provider {
    string_view dll;
    bool objects;
    string_view async,init,init_id,increment;
    string_view routine(Operation op) const {
        if(op==Operation::construct)return init;
        return op==Operation::construct_id?init_id:increment;
    }
};
inline constexpr Provider providers[]{
    {"msvcp100.dll",true,{},"object100","object_id100",{}},
    {"msvcp110.dll",true,async11,"object110","object_id110","async110"},
    {"msvcp120.dll",true,async12,"object120","object_id120","async120"},
    {"concrt140.dll",true,{},"object140","object_id140",{}},
    {"msvcp140.dll",false,async12,{},{ },"async140"}
};
inline constexpr string_view owner(string_view dll){
    if(dll=="msvcp120_app.dll")return "msvcp120.dll";
    if(dll=="msvcp_win.dll")return "msvcp140.dll";
    return dll;
}
inline bool family(string_view name){
    return name.starts_with("??0_Runtime_object@details@Concurrency@@") || name==async11 || name==async12;
}
inline string_view routine(string_view dll,string_view name,bool x86){
    for(const auto& p:providers)if(p.dll==owner(dll)){
        if(name==p.async && !name.empty())return p.increment;
        if(p.objects)for(const auto& e:constructors)if(name==e.name(x86))return p.routine(e.operation);
    }
    return {};
}
}
