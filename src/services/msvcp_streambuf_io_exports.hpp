#pragma once
#include "msvcp_streambuf_lifetime_exports.hpp"
#include "msvcp_ios_access_exports.hpp"
#include "msvcp_ios_transfer_exports.hpp"
#include "builtin_export_forwarders.hpp"
#include <array>
#include <set>

namespace x64arm::msvcp_streambuf {
inline const auto& io_bindings(){
    static const auto bindings=[]{
        std::map<MemberKey,MemberBinding> out;
        for(unsigned ver:{60U,70U,71U,80U,90U,100U,110U,120U,140U})for(bool x86:{true,false}){
            if(!x86 && (ver==70 || ver==71))continue;
            const bool wide=!x86 || ver>=100;
            const unsigned profile=ver==71?70U:ver==80?90U:ver>=110?110U:ver;
            const std::string pub=x86?"QAE":"QEAA",base=x86?"MAE":"MEAA";
            const std::string count=wide?"_J":"H",size=x86?"I":"_K",ptr=x86?"P":"PE";
            for(std::string unit:{"D","G","_W"}){
                if(ver==60 && unit=="_W")continue;
                const bool narrow=unit=="D";
                const std::string integer=narrow?"H":"G",width=narrow?"d":"w";
                const std::string stem="@?$basic_streambuf@"+unit+"U?$char_traits@"+unit+"@std@@@std@@";
                const auto family="guest_io"+std::to_string(profile)+width+"_";
                const auto add=[&](const char* method,const std::string& abi,const std::string& routine,unsigned args=0,unsigned mask=0){
                    out.emplace(MemberKey{ver,"?"+std::string(method)+stem+abi},MemberBinding{routine,args+unsigned(!x86),x86 && wide?mask:0U,x86});
                };
                for(const auto method:{"sgetc","sbumpc","snextc","sungetc"})
                    add(method,pub+integer+"XZ",family+method);
                for(const auto method:{"sputc","sputbackc"})
                    add(method,pub+integer+unit+"@Z",family+method,1);
                add("stossc",pub+"XXZ",family+"stossc");
                add("in_avail",pub+count+"XZ",family+"in_avail");
                add("uflow",base+integer+"XZ",family+"uflow");
                add("underflow",base+integer+"XZ","guest_io_empty_"+width);
                for(const auto method:{"overflow","pbackfail"})
                    add(method,base+integer+integer+"@Z","guest_io_reject_"+width,1);
                const bool wide_show=wide && ver!=60;
                add("showmanyc",base+(wide_show?"_JXZ":"HXZ"),wide_show?"guest_io_show64":"guest_io_show32");
                for(const auto method:{"sgetn","xsgetn","sputn","xsputn"}){
                    const bool output=std::string_view(method).ends_with("putn");
                    add(method,(method[0]=='x'?base:pub)+count+ptr+(output?"B":"A")+unit+count+"@Z",family+method,2,2);
                }
                if(ver==80 || ver==90){
                    const auto args=count+ptr+"A"+unit+size+count+"@Z";
                    add("_Sgetn_s",pub+args,family+"get_safe",3);
                    add("_Xsgetn_s",base+args,family+"read_safe",3);
                }
            }
        }
        return out;
    }();
    return bindings;
}

// 串流成員共用逐版索引。以修飾名取回所有版本，先擋下不屬於該架構或 DLL 的別名。
inline auto member_groups(){
    return std::array{&position_bindings(),&io_bindings(),&lifetime_bindings(),&ios_access_bindings(),&ios_transfer_bindings()};
}
inline bool is_stream_member(std::string_view symbol){
    return symbol.find("?$basic_streambuf@")!=symbol.npos || symbol.find("@?$basic_ios@")!=symbol.npos ||
           symbol.find("ios_base@std@@")!=symbol.npos || symbol.starts_with("?gcount@?$basic_istream@") ||
           symbol.starts_with("?swap@?$basic_") || symbol.starts_with("??4?$basic_");
}
inline const auto* member_variants(std::string_view symbol){
    using Versions=std::map<unsigned,const MemberBinding*>;
    static const auto index=[]{
        std::unordered_map<std::string_view,Versions> names;
        for(const auto* group:member_groups())
            for(const auto& [key,entry]:*group)names[key.second].emplace(key.first,&entry);
        return names;
    }();
    const auto it=index.find(symbol);
    return it!=index.end()?&it->second:nullptr;
}
inline const MemberBinding* member_binding(unsigned ver,std::string_view symbol){
    if(!ver || !is_stream_member(symbol))return nullptr;
    const auto* variants=member_variants(symbol);
    if(!variants)return nullptr;
    const auto it=variants->find(ver);
    return it!=variants->end()?it->second:nullptr;
}
inline bool wrong_member_abi(unsigned ver,std::string_view symbol,bool x86){
    if(!ver || !is_stream_member(symbol))return false;
    const auto* variants=member_variants(symbol);
    if(!variants)return false;
    const auto it=variants->find(ver);
    return it==variants->end() || it->second->x86!=x86;
}
inline auto add_member_descriptors(std::vector<WindowsServiceDescriptor>& all){
    for(const auto dll:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp110.dll"}){
        const auto ver=msvcp_detail::stream_version(dll);
        for(const auto* group:{&position_bindings(),&io_bindings()})
            for(const auto& [key,entry]:*group)if(key.first==ver)
                all.push_back({dll,key.second,entry.parameters,entry.wide_arguments});
    }
    // 先保留既有提供者，其餘建構、語系與鎖的版別宣告直接接上共用實作。
    std::set<std::pair<std::string_view,std::string_view>> seen;
    for(auto& item:all){
        seen.emplace(item.family,item.symbol);
        // 舊表將 Win32 的 64 位 streamsize 記作兩個槽；新版描述用一個寬引數交給 WindowsCall。
        if(item.symbol.find("@ios_base@std@@")!=item.symbol.npos){
            const auto* entry=member_binding(msvcp_detail::stream_version(item.family),item.symbol);
            if(entry && entry->wide_arguments){
                item.arguments=entry->parameters;
                item.wide_arguments=entry->wide_arguments;
            }
        }
    }
    const auto add_remaining=[&](std::string_view dll){
        const auto ver=msvcp_detail::stream_version(dll);
        const auto forwarders=detail::builtin_forwarders(dll);
        for(const auto* group:{&lifetime_bindings(),&ios_access_bindings(),&ios_transfer_bindings()})for(const auto& [key,entry]:*group){
            if(key.first!=ver || seen.contains({dll,key.second}))continue;
            if(std::ranges::any_of(forwarders,[&](const auto& f){return !f.destination(key.second,entry.x86).empty();}))continue;
            seen.emplace(dll,key.second);
            all.push_back({dll,key.second,entry.parameters,entry.wide_arguments});
        }
    };
    for(const auto dll:table_providers)add_remaining(dll);
    for(const auto dll:{"msvcp80.dll","msvcp120_app.dll","msvcp_win.dll"})add_remaining(dll);
    for(const auto& [label,entry]:vector_deletes()){
        seen.emplace(delete_family,label);
        all.push_back({delete_family,label,entry.x86?1U:2U});
    }
    return seen;
}
}
