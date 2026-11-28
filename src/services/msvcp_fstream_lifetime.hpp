#pragma once
#include "msvcp_filebuf_lifetime.hpp"
#include "msvcp_fstream_vbtables.hpp"

namespace x64arm::msvcp_fstream {
enum class LifetimeOp {Empty,Borrow,Copy,Assign,Path,WidePath,Destroy,Complete};
struct Entry {
    const msvcp_filebuf::Init* profile;
    Owner owner;
    LifetimeOp op;
    std::string name;
    unsigned args;
};
inline constexpr std::string_view owners[]{"","ofstream","ifstream","fstream"};
inline std::string scope(Owner owner,const msvcp_filebuf::Init& e){
    return "?$basic_"+std::string(owners[static_cast<unsigned>(owner)])+"@"+e.traits+"std@@";
}
inline const auto& entries(){
    static const auto result=[]{
        std::vector<Entry> out;
        for(const auto& e:msvcp_filebuf::initializers())for(auto owner:{Owner::Output,Owner::Input,Owner::Both}){
            const auto type=scope(owner,e);
            const std::string abi=e.win32?"QAE":"QEAA",path=e.win32?"PB":"PEB";
            const auto add=[&](LifetimeOp op,std::string name,unsigned args){
                out.push_back({&e,owner,op,std::move(name),args+unsigned(!e.win32)});
            };
            add(LifetimeOp::Empty,"??0"+type+abi+"@XZ",1);
            if(e.version>=71)add(LifetimeOp::Borrow,"??0"+type+abi+(e.win32?"@PAU":"@PEAU")+"_iobuf@@@Z",2);
            for(const std::string unit:{"D","G","_W"}){
                if(e.version<80 && unit!="D")continue;
                add(unit=="D"?LifetimeOp::Path:LifetimeOp::WidePath,"??0"+type+abi+"@"+path+unit+(e.version>=71?"HH@Z":"H@Z"),e.version>=71?4:3);
            }
            if(e.version==60){
                const std::string ref=e.win32?"ABV01@@Z":"AEBV01@@Z";
                add(LifetimeOp::Copy,"??0"+type+abi+"@"+ref,2);
                add(LifetimeOp::Assign,"??4"+type+abi+(e.win32?"AAV01@":"AEAV01@")+ref,1);
            }
            add(LifetimeOp::Destroy,"??1"+type+(e.win32?"UAE@XZ":"UEAA@XZ"),0);
            add(LifetimeOp::Complete,"??_D"+type+abi+"XXZ",0);
        }
        return out;
    }();return result;
}
inline bool family(std::string_view symbol){
    if(!symbol.starts_with("??"))return false;
    const auto pos=symbol.find("?$basic_");
    if(pos!=3 && pos!=4)return false;
    const auto type=symbol.substr(pos+8);
    return type.starts_with("ifstream@") || type.starts_with("ofstream@") || type.starts_with("fstream@");
}
inline const Entry* find(std::string_view dll,std::string_view name,bool win32){
    if(family(name))for(const auto& e:entries())
        if(e.profile->win32==win32 && e.profile->dll==dll && e.name==name)return &e;
    return nullptr;
}
inline bool resident(const Entry& e){return e.op==LifetimeOp::Destroy || e.op==LifetimeOp::Assign;}
inline std::string routine(const Entry& e){
    const auto prefix=e.op==LifetimeOp::Destroy?"fs_unbase"+std::to_string(e.profile->version):
        "fs_assign"+std::to_string(static_cast<unsigned>(e.owner));
    return prefix+"_"+std::to_string(e.profile->kind);
}
inline std::span<const std::string> tables(std::string_view dll){
    if(msvcp_filebuf::tables(dll).empty())return {};
    static const auto result=[]{
        std::array<std::vector<std::string>,2> groups;
        for(const auto& e:entries())if(e.op==LifetimeOp::Empty && e.profile->win32 &&
            (e.profile->version==60 || e.profile->version==90)){
            auto& group=groups[e.profile->version!=60];
            const unsigned units=msvcp_stringbuf::unit_count(e.profile->version);
            group.resize(3*units);
            group[(static_cast<unsigned>(e.owner)-1)*units+e.profile->kind]="??_7"+scope(e.owner,*e.profile)+"6B@";
        }
        return groups;
    }();return result[dll!="msvcp60.dll"];
}
inline unsigned table_offset(unsigned index,unsigned p){return msvcp_stringbuf::table_offset(15+index,p);}
inline constexpr std::string_view deleters[]{"internal-msvcp-fstream-delete32","internal-msvcp-fstream-delete64"};
}
