#pragma once
#include "msvcp_iostream_lifetime.hpp"
#include <map>

namespace x64arm::msvcp_stream_number {
struct Overload {
    std::string_view code;
    unsigned slot; // VC7 的 num_get／num_put 虛擬槽號。
    bool wide_stack()const{return slot>=2 && slot<=5 && code!="M";}
};
inline constexpr Overload output_types[]{
    {"F",7},{"G",6},{"H",7},{"I",6},{"J",7},{"K",6},{"_J",5},{"_K",4},
    {"M",3},{"N",3},{"O",2},{"_N",8},{"",1}
};
inline constexpr Overload input_types[]{
    {"F",8},{"G",10},{"H",8},{"I",9},{"J",8},{"K",7},{"_J",6},{"_K",5},{"",1},
    {"M",4},{"N",3},{"O",2},{"_N",11}
};
struct Entry {
    const msvcp_iostream::Entry* type;
    const Overload* overload;
    bool win32;
    std::string name,id,prefix;
    bool input()const{return type->owner==msvcp_iostream::Owner::Input;}
};
inline const auto& entries(){
    static const auto list=[]{
        std::vector<Entry> out;
        for(const auto& e:msvcp_iostream::entries()){
            const bool input=e.owner==msvcp_iostream::Owner::Input;
            if(e.owner==msvcp_iostream::Owner::Both || (!input && e.version>110))continue;
            const std::string unit(msvcp_basic_ios::units[e.kind]);
            const auto id=std::string(input?"?id@?$num_get@":"?id@?$num_put@")+unit+(input?"V?$istreambuf_iterator@":"V?$ostreambuf_iterator@")+unit+"U?$char_traits@"+unit+"@std@@@std@@@std@@2V0locale@2@A";
            for(bool x86:{true,false}){
                if(!x86 && (e.version==70 || e.version==71))continue;
                const auto scope=msvcp_iostream::scope(e.owner,e.kind)+(x86?"QAE":"QEAA");
                const auto start=(input?"??5":"??6")+scope+(x86?"AAV01@":"AEAV01@");
                if(input){
                    for(const auto& o:input_types){
                        const auto argument=o.slot==1?(x86?"PAX":"PEAX"):o.code;
                        out.push_back({&e,&o,x86,start+(x86?"AA":"AEA")+std::string(argument)+"@Z",id,"?ipfx@"+scope+"_N_N@Z"});
                    }
                    continue;
                }
                for(const auto& o:output_types){
                    const auto argument=o.slot==1?(x86?"PBX":"PEBX"):o.code;
                    out.push_back({&e,&o,x86,start+std::string(argument)+"@Z",id,"?opfx@"+scope+"_NXZ"});
                }
            }
        }
        return out;
    }();
    return list;
}
inline const Entry* find(std::string_view dll,std::string_view name,bool win32){
    if(!name.starts_with("??6?$basic_ostream@") && !name.starts_with("??5?$basic_istream@"))return nullptr;
    using Key=std::pair<std::string_view,std::string_view>;
    static const auto index=[]{
        std::array<std::map<Key,const Entry*>,2> by_arch;
        for(const auto& entry:entries())by_arch[entry.win32].emplace(Key{entry.type->dll,entry.name},&entry);
        return by_arch;
    }();
    const auto& names=index[win32];
    const auto it=names.find({dll,name});
    return it==names.end()?nullptr:it->second;
}
}
