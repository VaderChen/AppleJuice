#pragma once
#include <cstdint>
#include <iterator>
#include <string_view>

namespace x64arm::concrt_exception {
using std::string_view;
enum class Kind : unsigned {
#define CONCRT_EXCEPTION(kind,scope,versions,parent,sig) kind,
#include "concrt_exception_types.inc"
#undef CONCRT_EXCEPTION
};
enum Version : unsigned { Vc10=1,Vc11And12=2,Vc14=4,All=7,Legacy=3,Since11=6,Legacy11=2 };
enum Signature { Plain,Hresult };
struct Class {
    string_view scope;
    Version versions;
    Signature signature;
    string_view win32[2],win64[2];
    string_view name(bool x86,bool message) const {return x86?win32[message]:win64[message];}
};
#define CONCRT_NAMES_Plain(s) {"??0" s "@@QAE@XZ","??0" s "@@QAE@PBD@Z"},{"??0" s "@@QEAA@XZ","??0" s "@@QEAA@PEBD@Z"}
#define CONCRT_NAMES_Hresult(s) {"??0" s "@@QAE@J@Z","??0" s "@@QAE@PBDJ@Z"},{"??0" s "@@QEAA@J@Z","??0" s "@@QEAA@PEBDJ@Z"}
inline constexpr Class classes[]{
#define CONCRT_EXCEPTION(kind,scope,versions,parent,sig) {scope,versions,sig,CONCRT_NAMES_##sig(scope)},
#include "concrt_exception_types.inc"
#undef CONCRT_EXCEPTION
};
#undef CONCRT_NAMES_Plain
#undef CONCRT_NAMES_Hresult
struct Provider {string_view dll;Version version;};
inline constexpr Provider providers[]={{"msvcr100.dll",Vc10},{"msvcr110.dll",Vc11And12},{"msvcr120.dll",Vc11And12},
                                        {"msvcr120_app.dll",Vc11And12},{"concrt140.dll",Vc14}};
inline bool provides(const Class& type,string_view dll){
    for(const auto& provider:providers)if(provider.dll==dll)return (type.versions&provider.version)!=0;
    return false;
}
inline const Class* find(string_view name){
    if(!name.starts_with("??0"))return nullptr;
    const auto end=name.find("@@",3);
    if(end==name.npos)return nullptr;
    const auto scope=name.substr(3,end-3);
    if(!scope.ends_with("@Concurrency"))return nullptr;
    for(const auto& type:classes)if(type.scope==scope)return &type;
    return nullptr;
}
inline string_view owner(const Class& type){
    if(type.versions&Vc14)return "concrt140.dll";
    return type.versions==Vc10?"msvcr100.dll":"msvcr120.dll";
}
std::uint64_t constructor(std::uint64_t image_base,const Class&);
bool constructor_address(std::uint64_t image_base,std::uint64_t address);
}
