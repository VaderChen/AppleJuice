#pragma once
#include "msvcp_streambuf_position_exports.hpp"
#include "msvcp_streambuf_vtables.hpp"

namespace x64arm::msvcp_streambuf {
inline const auto& lifetime_bindings(){
    static const auto bindings=[]{
        std::map<MemberKey,MemberBinding> out;
        for(unsigned ver:{60U,70U,71U,80U,90U,100U,110U,120U,140U})for(bool x86:{true,false}){
            if(!x86 && (ver==70 || ver==71))continue;
            const std::string pub=x86?"QAE":"QEAA",prot=x86?"IAE":"IEAA",virt=x86?"UAE":"UEAA";
            const std::string ref=x86?"ABV":"AEBV",mut=x86?"AAV":"AEAV";
            for(const auto code:unit_codes){
                if(ver==60 && code=="_W")continue;
                const std::string unit(code),stem="?$basic_streambuf@"+unit+"U?$char_traits@"+unit+"@std@@@std@@";
                const auto add=[&](std::string prefix,const std::string& abi,unsigned params,std::string routine={}){
                    out.emplace(MemberKey{ver,prefix+stem+abi},MemberBinding{std::move(routine),params+unsigned(!x86),0,x86});
                };
                const auto resident=[&](const char* method){
                    return ver<110?std::string{}:"stream_buffer"+std::to_string(ver)+(code=="D"?"_0_":code=="G"?"_1_":"_2_")+method;
                };
                add("??0",prot+"@XZ",0,resident("construct"));
                add("??0",prot+"@W4_Uninitialized@1@@Z",1);
                add("??1",virt+"@XZ",0,resident("destroy"));
                if(ver==60 || ver>=100){
                    const auto access=ver==60?pub:prot;
                    add("??0",access+"@"+ref+"01@@Z",1);
                    add("??4",access+mut+"01@"+ref+"01@@Z",1);
                }
                if(ver>=100)add("?swap@",prot+"X"+mut+"12@@Z",1,ver>=110?"guest_stream_swap":"");
                add("?getloc@",(ver==60?pub:x86?"QBE":"QEBA")+std::string("?AVlocale@2@XZ"),1,
                    ver>=110?(ver>=140?"guest_stream_getloc14":"guest_stream_getloc12"):"");
                add("?pubimbue@",pub+"?AVlocale@2@"+ref+"32@@Z",2);
                add("?imbue@",std::string(x86?"MAE":"MEAA")+"X"+ref+"locale@2@@Z",1,"guest_stream_base_imbue");
                if(ver>=70)for(const auto method:{"?_Lock@","?_Unlock@"})
                    add(method,(ver>=100?virt:pub)+"XXZ",0,ver>=110?"guest_stream_base_lock":"");
            }
        }
        return out;
    }();return bindings;
}
struct VectorDelete {std::string_view dll;unsigned unit;bool x86;};
inline const auto& vector_deletes(){
    static const auto entries=[]{
        std::map<std::string,VectorDelete,std::less<>> out;
        for(const auto dll:table_providers)for(bool x86:{true,false}){
            const auto ver=msvcp_detail::stream_version(dll);
            if(!x86 && (ver==70 || ver==71))continue;
            for(unsigned i=0;i<own_table_symbols(dll).size();++i)
                out.emplace(std::to_string(ver)+std::string(unit_codes[i])+(x86?"_32":"_64"),VectorDelete{dll,i,x86});
        }
        return out;
    }();return entries;
}
inline constexpr std::string_view delete_family="internal-msvcp-streambuf-delete";
}
