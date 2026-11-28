#pragma once
#include "msvcp_basic_ios_exports.hpp"
#include "msvcp_ostream_manip.hpp"

namespace x64arm::msvcp_istream_manip {
enum class Method {Whitespace, EndLine, EndString, Flush, MemberFlush, MemberPut, MemberWrite, MemberSync, InputPrefix, InputSuffix, OutputPrefix, OutputSuffix, ExtractBuffer, InsertBuffer};
struct Entry {
    std::string_view dll;
    std::string name, flush, classify, body;
    Method method;
    unsigned unit;
    bool win32;
    std::string buffer_member{};
    std::string resident{};
    bool transfer()const{return method==Method::ExtractBuffer || method==Method::InsertBuffer;}
    bool member()const{return method!=Method::Whitespace && method!=Method::EndLine && method!=Method::EndString && method!=Method::Flush;}
    bool output_function()const{return !member() && method!=Method::Whitespace;}
};
inline const auto& entries(){
    static const auto symbols=[]{
        std::vector<Entry> out;
        for(const auto& dll:msvcp_lockit::modules){
            if(dll.managed || dll.name=="msvcp120_app.dll" || dll.name=="msvcp_win.dll")continue;
            const unsigned ver=dll.version;
            for(bool win32:{true,false}){
                if(!win32 && (ver==70 || ver==71))continue;
                for(unsigned k=0;k<msvcp_basic_ios::count(ver);++k){
                    const auto name=[&](msvcp_ostream_manip::Operation op){
                        const auto& e=msvcp_ostream_manip::member(k,op);
                        return std::string(win32?e.x86:e.x64);
                    };
                    const auto flush=name(msvcp_ostream_manip::FlushMember);
                    out.push_back({dll.name,flush,flush,{},{},Method::MemberFlush,k,win32});
                    out.push_back({dll.name,name(msvcp_ostream_manip::PutMember),flush,{},{},Method::MemberPut,k,win32});
                    const std::string unit(msvcp_basic_ios::units[k]),access=win32?"QAE":"QEAA";
                    const auto traits=unit+"U?$char_traits@"+unit+"@std@@@std@@"+access;
                    const std::string count=win32 && ver<100?"H":"_J";
                    const auto block=(win32?"PB":"PEB")+unit+count+"@Z";
                    const auto write="?write@?$basic_ostream@"+traits+(win32?"AAV12@":"AEAV12@")+block;
                    out.push_back({dll.name,write,flush,{},{},Method::MemberWrite,k,win32,"?sputn@?$basic_streambuf@"+traits+count+block});
                    out.push_back({dll.name,"?sync@?$basic_istream@"+traits+"HXZ",flush,{},{},Method::MemberSync,k,win32,
                        "?pubsync@?$basic_streambuf@"+traits+"HXZ"});
                    const std::string ref=win32?"AAV":"AEAV";
                    for(const bool input:{false,true}){
                        const auto owner=std::string(input?"?$basic_istream@":"?$basic_ostream@")+traits;
                        const auto symbol=(input?"??5":"??6")+owner+ref+"01@"+(win32?"PAV":"PEAV")+
                            "?$basic_streambuf@"+unit+"U?$char_traits@"+unit+"@std@@@1@@Z";
                        const auto prefix=(input?"?ipfx@":"?opfx@")+owner+(input?"_N_N@Z":"_NXZ");
                        out.push_back({dll.name,symbol,flush,{},{},input?Method::ExtractBuffer:Method::InsertBuffer,k,win32,prefix});
                    }
                    const auto classify="?is@?$ctype@"+unit+"@std@@"+(win32?"QBE":"QEBA")+"_NF"+unit+"@Z";
                    const unsigned layout=ver==71?70:ver==80?90:ver>=110?110:ver;
                    const auto consume="ws_consume"+std::to_string(layout)+(k?"w":"d");
                    const auto profile=std::to_string(ver)+"_"+std::to_string(k);
                    for(const auto prefix:{"ipfx","_Ipfx"}){
                        if(ver==60 && prefix[0]=='_')continue;
                        out.push_back({dll.name,"?"+std::string(prefix)+"@?$basic_istream@"+traits+"_N_N@Z",flush,classify,consume,Method::InputPrefix,k,win32,{},"prefix_in"+profile});
                    }
                    out.push_back({dll.name,"?isfx@?$basic_istream@"+traits+"XXZ",flush,{},{},Method::InputSuffix,k,win32,{},"prefix_done"});
                    out.push_back({dll.name,"?opfx@?$basic_ostream@"+traits+"_NXZ",flush,{},{},Method::OutputPrefix,k,win32,{},"prefix_out"+profile});
                    for(const auto suffix:{"osfx","_Osfx"}){
                        if(ver==60 && suffix[0]=='_')continue;
                        out.push_back({dll.name,"?"+std::string(suffix)+"@?$basic_ostream@"+traits+"XXZ",flush,{},{},Method::OutputSuffix,k,win32,{},"prefix_sync"+profile});
                    }
                    if(ver<=110){
                        const auto suffix=std::to_string(ver)+"_"+std::to_string(k);
                        out.push_back({dll.name,name(msvcp_ostream_manip::EndLine),flush,{},"output_endl"+suffix,Method::EndLine,k,win32});
                        out.push_back({dll.name,name(msvcp_ostream_manip::EndString),flush,{},"output_ends"+suffix,Method::EndString,k,win32});
                        out.push_back({dll.name,name(msvcp_ostream_manip::Flush),flush,{},"output_flush"+suffix,Method::Flush,k,win32});
                    }
                    if(ver<=120){
                        const auto symbol="?ws@std@@YA"+ref+"?$basic_istream@"+unit+"U?$char_traits@"+unit+"@std@@@1@"+ref+"21@@Z";
                        out.push_back({dll.name,symbol,flush,classify,consume,Method::Whitespace,k,win32});
                    }
                }
            }
        }
        return out;
    }();
    return symbols;
}
inline const Entry* find(std::string_view dll,std::string_view name,bool win32){
    const bool transfer=(name.starts_with("??5?$basic_istream@") || name.starts_with("??6?$basic_ostream@")) && name.find("V?$basic_streambuf@")!=name.npos;
    if(transfer || name.starts_with("?ipfx@") || name.starts_with("?_Ipfx@") || name.starts_with("?isfx@") || name.starts_with("?opfx@") || name.starts_with("?osfx@") || name.starts_with("?_Osfx@") || name.starts_with("?ws@std@@") || name.starts_with("?flush@") || name.starts_with("?write@?$basic_ostream@") || name.starts_with("?sync@?$basic_istream@") || name.starts_with("?put@?$basic_ostream@") || name.starts_with("?endl@std@@") || name.starts_with("?ends@std@@"))
        for(const auto& e:entries())if(e.dll==dll && e.win32==win32 && e.name==name)return &e;
    return nullptr;
}
}
