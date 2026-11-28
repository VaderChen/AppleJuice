#pragma once
#include "msvcp_stream_abi.hpp"
#include <string>
#include <unordered_map>
#include <vector>

namespace x64arm::msvcp_streambuf {
enum class Op { GetFirst,GetNext,GetEnd,PutFirst,PutNext,PutEnd,GetBump,PutBump,SetGet,SetPut,
                SetPutNext,GetDec,GetInc,GetPreInc,PutInc,GetAvailable,PutAvailable,Reset,Bind };
struct Binding {
    std::string name;
    Op op;
    const char* routine;
    unsigned width,parameters;
    bool x86,wchar,wide_count;
};
inline const std::vector<Binding>& bindings(){
    static const auto entries=[]{
        std::vector<Binding> out;
        for(bool x86:{true,false})for(std::string t:{"D","G","_W"}){
            const auto stem="@?$basic_streambuf@"+t+"U?$char_traits@"+t+"@std@@@std@@";
            const std::string m=x86?"IAE":"IEAA",k=x86?"IBE":"IEBA",ptr=(x86?"PA":"PEA")+t;
            const auto add=[&](const char* symbol,Op op,const char* routine,const std::string& abi,unsigned args=0,bool wide=false){
                out.push_back({"?"+std::string(symbol)+stem+abi,op,routine,t=="D"?1U:2U,args,x86,t=="_W",wide});
            };
            add("eback",Op::GetFirst,"eback",k+ptr+"XZ");add("gptr",Op::GetNext,"gptr",k+ptr+"XZ");
            add("egptr",Op::GetEnd,"egptr",k+ptr+"XZ");add("pbase",Op::PutFirst,"pbase",k+ptr+"XZ");
            add("pptr",Op::PutNext,"pptr",k+ptr+"XZ");add("epptr",Op::PutEnd,"epptr",k+ptr+"XZ");
            add("gbump",Op::GetBump,"gbump",m+"XH@Z",1);add("pbump",Op::PutBump,"pbump",m+"XH@Z",1);
            add("setg",Op::SetGet,"setg",m+"X"+ptr+"00@Z",3);
            add("setp",Op::SetPut,"setp",m+"X"+ptr+"0@Z",2);
            add("setp",Op::SetPutNext,"setp_next",m+"X"+ptr+"00@Z",3);
            add("_Gndec",Op::GetDec,"get_dec",m+ptr+"XZ");add("_Gninc",Op::GetInc,"get_inc",m+ptr+"XZ");
            add("_Gnpreinc",Op::GetPreInc,"get_preinc",m+ptr+"XZ");add("_Pninc",Op::PutInc,"put_inc",m+ptr+"XZ");
            for(bool wide:{false,true}){
                if(!x86 && !wide)continue;
                const auto abi=k+(wide?"_JXZ":"HXZ");
                add("_Gnavail",Op::GetAvailable,wide?"get_avail64":"get_avail32",abi,0,wide);
                add("_Pnavail",Op::PutAvailable,wide?"put_avail64":"put_avail32",abi,0,wide);
            }
            add("_Init",Op::Reset,"reset",m+"XXZ");
            add("_Init",Op::Bind,"bind",m+"X"+(x86?"PA":"PEA")+ptr+"0"+(x86?"PAH":"PEAH")+"001@Z",6);
        }
        return out;
    }();
    return entries;
}
inline const Binding* binding(std::string_view symbol){
    if(symbol.find("@?$basic_streambuf@")==symbol.npos)return nullptr;
    static const auto index=[]{
        std::unordered_map<std::string_view,const Binding*> names;
        for(const auto& entry:bindings())names.emplace(entry.name,&entry);
        return names;
    }();
    const auto it=index.find(symbol);
    return it==index.end()?nullptr:it->second;
}
inline bool supports(const Binding& entry,unsigned ver,bool x86){
    if(!ver || entry.x86!=x86 || (!x86 && (ver==70 || ver==71)) || (ver==60 && entry.wchar))return false;
    if(entry.op==Op::GetAvailable || entry.op==Op::PutAvailable)return ver>=80 && entry.wide_count==(!x86 || ver>=100);
    return entry.op!=Op::GetPreInc || ver>=80;
}
inline std::string native_name(const Binding& entry,unsigned ver){
    return std::string(has_lock(ver)?"guest_locked_buf_":"guest_buf_")+(entry.width==1?"D_":"W_")+entry.routine;
}
inline void add_descriptors(std::vector<WindowsServiceDescriptor>& all){
    // 其他提供者已有相同成員的 ABI 描述，使用相同語義與版本化常駐入口。
    for(const auto dll:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp110.dll"})
        for(const auto& entry:bindings())if(supports(entry,msvcp_detail::stream_version(dll),entry.x86))
            all.push_back({dll,entry.name,entry.parameters+(entry.x86?0U:1U)});
}
}
