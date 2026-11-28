#pragma once
#include "msvcp_stringbuf.hpp"
#include "msvcp_stringbuf_tables.hpp"
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::msvcp_stringbuf {
struct Entry{
    std::string dll,name,native;
    Owner owner;
    Method method;
    unsigned version,width,arguments;
    bool win32;
};
inline const std::vector<Entry>& entries(){
    static const auto result=[]{
        std::vector<Entry> list;
        for(unsigned version:{60U,70U,71U,80U,90U})for(bool win32:{true,false}){
            if(!win32 && (version==70 || version==71))continue;
            for(const std::string code:{"D","G","_W"}){
                if(version==60 && code=="_W")continue;
                const std::string traits=code+"U?$char_traits@"+code+"@std@@V?$allocator@"+code+"@2@@";
                const std::string self=win32?"QAE":"QEAA",view=win32?"QBE":"QEBA",prot=win32?"IAE":"IEAA";
                unsigned index=0;
                for(const auto* cls:{"stringbuf","ostringstream","istringstream","stringstream"}){
                    const auto owner=static_cast<Owner>(index++);
                    const auto dll="msvcp"+std::to_string(version)+".dll";
                    const auto scope=std::string("@?$basic_")+cls+"@"+traits+"std@@";
                    const std::string buffer="?$basic_stringbuf@"+traits+"2@XZ";
                    const auto string="?$basic_string@"+traits+"2@";
                    const auto prefix="sbuf_"+std::to_string(static_cast<unsigned>(owner));
                    const auto add=[&](Method method,std::string symbol,std::string abi,unsigned args,std::string native={}){
                        list.push_back({dll,"?"+symbol+scope+abi,native,owner,method,version,code=="D"?1U:2U,args+unsigned(!win32),win32});
                    };
                    const auto lifetime=[&](Method method,std::string stem,std::string abi,unsigned args=0){
                        list.push_back({dll,stem+scope.substr(1)+abi,{},owner,method,version,code=="D"?1U:2U,args+unsigned(!win32),win32});
                    };
                    lifetime(Method::Destroy,"??1",win32?"UAE@XZ":"UEAA@XZ");
                    if(owner!=Owner::Buffer)lifetime(Method::DestroyVirtual,"??_D",self+"XXZ");
                    if(owner!=Owner::Buffer)add(Method::Buffer,"rdbuf",view+(win32?"PAV":"PEAV")+buffer,0,prefix+"_ptr");
                    add(Method::Get,"str",view+"?AV"+string+"XZ",1,prefix+(version==60?"_cow":"_sso")+(code=="D"?"_d":"_w"));
                    add(Method::Set,"str",self+(win32?"XABV":"XAEBV")+string+"@Z",1);
                    const unsigned virtual_base=owner!=Owner::Buffer;
                    lifetime(Method::ConstructMode,"??0",self+"@H@Z",1+virtual_base);
                    lifetime(Method::ConstructString,"??0",self+"@"+(win32?"ABV":"AEBV")+"?$basic_string@"+traits+"1@H@Z",2+virtual_base);
                    lifetime(Method::ConstructDefault,"??_F",self+"XXZ");
                    if(owner==Owner::Buffer){
                        const std::string virt=win32?"MAE":"MEAA",int_type=code=="D"?"H":"G";
                        const auto variant=std::to_string(version==60?60:version==70?70:90)+(code=="D"?"d":"w");
                        add(Method::Overflow,"overflow",virt+int_type+int_type+"@Z",1,"sbuf_over"+variant);
                        add(Method::Putback,"pbackfail",virt+int_type+int_type+"@Z",1,"sbuf_back"+variant);
                        add(Method::Underflow,"underflow",virt+int_type+"XZ",0,"sbuf_under"+variant);
                        const auto position=virt+"?AV?$fpos@H@2@";
                        add(Method::Seekoff,"seekoff",position+(win32?"J":"_J")+(version==60?"W4seekdir@ios_base@2@H":"HH")+"@Z",4,"sbuf_seek"+variant);
                        add(Method::Seekpos,"seekpos",position+"V32@H@Z",win32?8U:3U,"sbuf_pos"+variant);
                        add(Method::Tidy,"_Tidy",prot+"XXZ",0);
                        add(Method::Init,"_Init",prot+(win32?"XPB":"XPEB")+code+(win32?"IH@Z":"_KH@Z"),3);
                        add(Method::Mode,version==60?"_Mode":"_Getstate",std::string(win32?"AAE":"AEAA")+"HH@Z",1,
                            std::string("sbuf_mode")+std::to_string(version<71?60:version==71?71:90));
                    }
                }
            }
        }
        return list;
    }();return result;
}
inline bool family(std::string_view name){
    if(name.ends_with("BV01@@Z"))return false;
    if(name.starts_with("??_F?$basic_") || name.starts_with("??0?$basic_") || name.starts_with("??1?$basic_") || name.starts_with("??_D?$basic_")){
        const auto type=name.substr(name.find("?$basic_")+8);
        return type.starts_with("stringbuf@") || type.starts_with("istringstream@") ||
               type.starts_with("ostringstream@") || type.starts_with("stringstream@");
    }
    if(name.starts_with("?str@?$basic_") || name.starts_with("?rdbuf@?$basic_"))
        return name.find("stringstream@")!=name.npos || name.starts_with("?str@?$basic_stringbuf@");
    if(name.starts_with("?overflow@?$basic_stringbuf@") || name.starts_with("?underflow@?$basic_stringbuf@") ||
       name.starts_with("?pbackfail@?$basic_stringbuf@") || name.starts_with("?seekoff@?$basic_stringbuf@") ||
       name.starts_with("?seekpos@?$basic_stringbuf@"))return true;
    return name.starts_with("?_Init@?$basic_stringbuf@") || name.starts_with("?_Tidy@?$basic_stringbuf@") ||
           name.starts_with("?_Mode@?$basic_stringbuf@") || name.starts_with("?_Getstate@?$basic_stringbuf@");
}
inline const Entry* find(std::string_view dll,std::string_view symbol,bool win32){
    if(!family(symbol))return nullptr;
    for(const auto& e:entries())if(e.win32==win32 && e.dll==dll && e.name==symbol)return &e;
    return nullptr;
}
}
