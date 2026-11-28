#pragma once
#include "msvcp_basic_ios_exports.hpp"
#include "msvcp_ostream_manip.hpp"

namespace x64arm::msvcp_istream_get {
enum class Method {Get,Reference,Peek,Array,Line,Buffer,Putback,Unget,Read,Readsome,ReadSafe,ReadsomeSafe,Ignore};
struct Entry {
    std::string_view dll;
    std::string name,widen,flush,buffer_member,nested_read;
    Method method;
    unsigned kind,args,wide;
    bool win32;
    bool readsome()const{return method==Method::Readsome || method==Method::ReadsomeSafe;}
    bool block_read()const{return method==Method::Read || method==Method::ReadSafe || readsome();}
    bool bounded()const{return method==Method::ReadSafe || method==Method::ReadsomeSafe;}
    bool backs_up()const{return method==Method::Putback || method==Method::Unget;}
    bool array()const{return method==Method::Array || method==Method::Line;}
    bool scalar()const{return method==Method::Get || method==Method::Peek;}
};
inline bool family(std::string_view n){
    return n.starts_with("?get@?$basic_istream@") || n.starts_with("?getline@?$basic_istream@") || n.starts_with("?peek@?$basic_istream@") || n.starts_with("?ignore@?$basic_istream@")
        || n.starts_with("?putback@?$basic_istream@") || n.starts_with("?unget@?$basic_istream@")
        || n.starts_with("?read@?$basic_istream@") || n.starts_with("?readsome@?$basic_istream@")
        || n.starts_with("?_Read_s@?$basic_istream@") || n.starts_with("?_Readsome_s@?$basic_istream@");
}
inline const auto& entries(){
    static const auto symbols=[]{
        std::vector<Entry> out;
        for(const auto& dll:msvcp_lockit::modules){
            if(dll.managed || dll.name=="msvcp120_app.dll" || dll.name=="msvcp_win.dll")continue;
            for(bool win32:{true,false}){
                if(!win32 && (dll.version==70 || dll.version==71))continue;
                for(unsigned k=0;k<msvcp_basic_ios::count(dll.version);++k){
                    const std::string unit(msvcp_basic_ios::units[k]),traits=unit+"U?$char_traits@"+unit+"@std@@@";
                    const std::string owner="@?$basic_istream@"+traits+"std@@"+(win32?"QAE":"QEAA");
                    const auto integer=owner+(k?"G":"H")+"XZ";
                    const std::string ref=win32?"AAV":"AEAV";
                    const auto member=owner+ref+"12@";
                    const auto buf=member+ref+"?$basic_streambuf@"+traits+"2@";
                    const auto array=member+(win32?"PA":"PEA")+unit+(win32 && dll.version<100?"H":"_J");
                    const auto& flush=msvcp_ostream_manip::member(k,msvcp_ostream_manip::FlushMember);
                    const auto add=[&](Method m,std::string name,unsigned args,bool use_widen=false,std::string buffer_member={},std::string nested_read={}){
                        unsigned wide=0;
                        if(win32 && dll.version>=100){
                            if(m==Method::Ignore)wide=1U;
                            if(m==Method::Array || m==Method::Line || m==Method::Read || m==Method::Readsome)wide=2U;
                        }
                        out.push_back({dll.name,std::move(name),use_widen?msvcp_basic_ios::name(msvcp_basic_ios::Method::Widen,k,win32):"",
                            std::string(win32?flush.x86:flush.x64),std::move(buffer_member),std::move(nested_read),m,k,args+unsigned(!win32),wide,win32});
                    };
                    const std::string buffer_owner="@?$basic_streambuf@"+traits+"std@@"+(win32?"QAE":"QEAA")+(k?"G":"H");
                    const std::string size=win32?"I":"_K",count=win32 && dll.version<100?"H":"_J";
                    const auto pointer=(win32?"PA":"PEA")+unit;
                    const auto buffer="@?$basic_streambuf@"+traits+"std@@"+(win32?"QAE":"QEAA")+count;
                    const bool secure=dll.version==80 || dll.version==90;
                    const auto transfer=secure?"?_Sgetn_s"+buffer+pointer+size+count+"@Z":"?sgetn"+buffer+pointer+count+"@Z";
                    const auto available="?in_avail"+buffer+"XZ";
                    const auto read="?read"+member+pointer+count+"@Z";
                    add(Method::Read,read,2,false,transfer);
                    add(Method::Readsome,"?readsome"+owner+count+pointer+count+"@Z",2,false,available,read);
                    if(secure){
                        const auto args=pointer+size+count+"@Z";
                        const auto bounded="?_Read_s"+member+args;
                        add(Method::ReadSafe,bounded,3,false,transfer);
                        add(Method::ReadsomeSafe,"?_Readsome_s"+owner+count+args,3,false,available,bounded);
                    }
                    add(Method::Ignore,"?ignore"+member+count+(k?"G":"H")+"@Z",2);
                    add(Method::Unget,"?unget"+member+"XZ",0,false,"?sungetc"+buffer_owner+"XZ");
                    add(Method::Putback,"?putback"+member+unit+"@Z",1,false,"?sputbackc"+buffer_owner+unit+"@Z");
                    add(Method::Peek,"?peek"+integer,0);
                    add(Method::Get,"?get"+integer,0);
                    add(Method::Reference,"?get"+member+(win32?"AA":"AEA")+unit+"@Z",1);
                    for(bool implicit:{true,false}){
                        const auto end=implicit?"@Z":unit+"@Z";
                        add(Method::Buffer,"?get"+buf+end,implicit?1:2,implicit);
                        add(Method::Array,"?get"+array+end,implicit?2:3,implicit);
                        add(Method::Line,"?getline"+array+end,implicit?2:3,implicit);
                    }
                }
            }
        }
        return out;
    }();
    return symbols;
}
inline const Entry* find(std::string_view dll,std::string_view name,bool win32){
    if(family(name))for(const auto& e:entries())if(e.win32==win32 && e.dll==dll && e.name==name)return &e;
    return nullptr;
}
}
