#pragma once
#include "msvcp_ios_word_exports.hpp"
#include "msvcp_standard_outputs.hpp"

namespace x64arm::msvcp_standard_init {
inline constexpr std::string_view narrow_count="?_Init_cnt@Init@ios_base@std@@0HA";
enum class Op {Construct,StaticConstruct,Destroy,StaticDestroy,Assign,Counter};
struct Entry {
    unsigned version,kind;
    bool win32;
    Op op;
    std::string name,routine;
    bool is_static()const{return op==Op::StaticConstruct || op==Op::StaticDestroy || op==Op::Counter;}
    unsigned stack_args()const{return op==Op::Counter?0U:unsigned(!win32 || is_static())+unsigned(op==Op::Assign);}
};
constexpr bool provider(unsigned version){return version>=60 && version<=110;}
constexpr bool family(unsigned version,std::string_view name){
    return (name.starts_with("??0") || name.starts_with("??4") ||
            (provider(version) && (name.starts_with("??1") || name.starts_with("?_Init_dtor@"))) || name.starts_with("?_Init_ctor@") || name.starts_with("?_Init_cnt_func@")) &&
        (name.find("Init@ios_base@std@@")!=name.npos || name.find("_Winit@std@@")!=name.npos ||
         name.find("_UShinit@std@@")!=name.npos);
}
inline const auto& entries(){
    static const auto all=[]{
        std::vector<Entry> result;
        for(const auto ver:msvcp_ios_words::versions)if(provider(ver))for(bool win32:{true,false}){
            if(!win32 && (ver==70 || ver==71))continue;
            for(unsigned kind=0;kind<3;++kind){
                if(ver==60 && kind==1)continue;
                const std::string owner=kind==0?"Init@ios_base@std@@":kind==1?"_UShinit@std@@":"_Winit@std@@";
                const auto stem="standard_init"+std::to_string(ver)+"_";
                result.push_back({ver,kind,win32,Op::Construct,"??0"+owner+(win32?"QAE@XZ":"QEAA@XZ"),stem+std::to_string(kind)});
                result.push_back({ver,kind,win32,Op::Destroy,"??1"+owner+(win32?"QAE@XZ":"QEAA@XZ"),{}});
                const auto suffix=kind?(win32?"QAEAAV01@ABV01@@Z":"QEAAAEAV01@AEBV01@@Z"):
                    (win32?"QAEAAV012@ABV012@@Z":"QEAAAEAV012@AEBV012@@Z");
                result.push_back({ver,kind,win32,Op::Assign,"??4"+owner+suffix,"standard_init_assign"});
                if(!kind && ver>=80){
                    result.push_back({ver,kind,win32,Op::StaticDestroy,"?_Init_dtor@"+owner+(win32?"CAXPAV123@@Z":"CAXPEAV123@@Z"),{}});
                    result.push_back({ver,kind,win32,Op::Counter,"?_Init_cnt_func@"+owner+(win32?"CAAAHXZ":"CAAEAHXZ"),stem+"count"});
                    result.push_back({ver,kind,win32,Op::StaticConstruct,"?_Init_ctor@"+owner+(win32?"CAXPAV123@@Z":"CAXPEAV123@@Z"),stem+"ctor"});
                }
            }
        }
        return result;
    }();
    return all;
}
inline const Entry* find(unsigned version,std::string_view name,bool win32){
    if(provider(version) && family(version,name))for(const auto& entry:entries())
        if(entry.version==version && entry.win32==win32 && entry.name==name)return &entry;
    return nullptr;
}
}
