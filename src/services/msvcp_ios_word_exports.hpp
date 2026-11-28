#pragma once
#include "msvcp_lockit_exports.hpp"
#include <array>
#include <vector>

namespace x64arm::msvcp_ios_words {
inline constexpr std::string_view index="?_Index@ios_base@std@@0HA";
enum class Method {Find,Integer,Pointer,Register,Call,Tidy,Allocate,Index};
struct Symbol {Method method;std::string_view stem,win32,win64,routine;unsigned arguments;};
inline constexpr Symbol symbols[]{
    {Method::Find,"?_Findarr","AAEAAU_Iosarray@12@H@Z","AEAAAEAU_Iosarray@12@H@Z","find",1},
    {Method::Integer,"?iword","QAEAAJH@Z","QEAAAEAJH@Z","integer",1},
    {Method::Pointer,"?pword","QAEAAPAXH@Z","QEAAAEAPEAXH@Z","pointer",1},
    {Method::Register,"?register_callback","QAEXP6AXW4event@12@AAV12@H@ZH@Z","QEAAXP6AXW4event@12@AEAV12@H@ZH@Z","register",2},
    {Method::Call,"?_Callfns","AAEXW4event@12@@Z","AEAAXW4event@12@@Z","call",1},
    {Method::Tidy,"?_Tidy","AAEXXZ","AEAAXXZ","tidy",0},
    {Method::Allocate,"?xalloc","SAHXZ","SAHXZ","allocate",0},
    {Method::Index,"?_Index_func","CAAAHXZ","CAAEAHXZ","index",0}
};
inline constexpr std::array<unsigned,9> versions{60,70,71,80,90,100,110,120,140};
struct Entry {std::string name,routine;unsigned version,args;Method method;bool win32,cdecl;};
inline const auto& entries(){
    static const auto list=[]{
        std::vector<Entry> out;
        for(unsigned ver:versions)for(bool win32:{true,false}){
            if(!win32 && (ver==70 || ver==71))continue;
            for(const auto& item:symbols){
                const bool index_fn=item.method==Method::Index,stat=index_fn || item.method==Method::Allocate;
                if(index_fn && ver!=80 && ver!=90)continue;
                const bool stack_this=win32 && item.method==Method::Tidy && (ver==80 || ver==90);
                const auto suffix=stack_this?"AAAXXZ":win32?item.win32:item.win64;
                auto name=std::string(item.stem)+"@ios_base@std@@"+std::string(suffix);
                unsigned profile=stat?ver:ver<71?60U:ver<100?90U:100U;
                auto routine="ios_words"+std::to_string(profile)+"_"+std::string(item.routine)+(stack_this?"_cdecl":"");
                out.push_back({std::move(name),std::move(routine),ver,item.arguments+unsigned(!stat && (!win32 || stack_this)),item.method,win32,stat || stack_this});
            }
        }
        return out;
    }();return list;
}
inline bool family(std::string_view name){
    const auto scope=name.find("@ios_base@std@@");
    if(scope==name.npos)return false;
    for(const auto& item:symbols)if(item.stem==name.substr(0,scope))return true;
    return false;
}
inline const Entry* find(unsigned ver,std::string_view name,bool win32){
    if(!ver || !family(name))return nullptr;
    for(const auto& e:entries())if(e.version==ver && e.win32==win32 && e.name==name)return &e;
    return nullptr;
}
}
