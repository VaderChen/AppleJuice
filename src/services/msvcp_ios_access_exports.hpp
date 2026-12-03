#pragma once
#include "msvcp_streambuf_position_exports.hpp"

namespace x64arm::msvcp_streambuf {
inline const auto& ios_access_bindings(){
    using msvcp_ios::Accessor;
    static const auto bindings=[]{
        std::map<MemberKey,MemberBinding> out;
        for(unsigned version:{60U,70U,71U,80U,90U,100U,110U,120U,140U})for(bool x86:{true,false}){
            if(!x86 && (version==70 || version==71))continue;
            const std::string member=x86?"QAE":"QEAA",constant=x86?"QBE":"QEBA",pointer=x86?"PAV":"PEAV";
            const unsigned profile=version<71?60U:x86 && version<100?90U:100U;
            const auto prefix="guest_ios"+std::to_string(profile)+"_";
            const auto add=[&](std::string name,const std::string& routine,Accessor op,unsigned parameters=0,unsigned wide=0){
                out.emplace(MemberKey{version,std::move(name)},MemberBinding{prefix+routine,parameters+unsigned(!x86),wide,x86,op});
            };
            const auto base="@ios_base@std@@"+constant;
            const auto mut="@ios_base@std@@"+member;
            using msvcp_ios::Change;
            const auto change=[&](std::string name,std::string suffix,Change op,unsigned args,bool rethrow=false){
                // 帶 rethrow 參數的入口可能在 catch 之外呼叫該版 CRT 的 terminate。
                const auto profile_version=rethrow?version:msvcp_ios::state_profile(version);
                const auto routine="guest_iostate"+std::to_string(profile_version)+"_"+suffix;
                out.emplace(MemberKey{version,std::move(name)},MemberBinding{routine,args+unsigned(!x86),0,x86,{},op});
            };
            const auto state_members=[&](const std::string& owner,bool stream){
                const auto declared=owner+member+"X";
                for(bool merge:{false,true}){
                    const auto op=stream?(merge?Change::SetStream:Change::ClearStream):(merge?Change::SetBase:Change::ClearBase);
                    const std::string method=merge?"?setstate":"?clear";
                    const std::string name=(stream?"stream_":"base_")+std::string(merge?"set":"clear");
                    change(method+declared+"H_N@Z",name+"_rethrow",op,2,true);
                    change(method+declared+(version==60?"F@Z":"I@Z"),name,op,1);
                    if(!stream && version>=70)change(method+declared+"H@Z",name,op,1);
                }
            };
            state_members("@ios_base@std@@",false);
            change("?exceptions"+mut+"XH@Z","exceptions",Change::Exceptions,1);
            change("?exceptions"+mut+(version==60?"XF@Z":"XI@Z"),"exceptions",Change::Exceptions,1);
            add("?flags"+base+"HXZ","flags",Accessor::Flags);
            add("?flags"+mut+"HH@Z","exchange_flags",Accessor::ExchangeFlags,1);
            add("?setf"+mut+"HH@Z","or_flags",Accessor::OrFlags,1);
            add("?setf"+mut+"HHH@Z","mask_flags",Accessor::MaskFlags,2);
            add("?unsetf"+mut+"XH@Z","unset_flags",Accessor::UnsetFlags,1);
            const std::string count=x86 && version<100?"H":"_J";
            const auto wide=static_cast<unsigned>(x86 && version>=100);
            add("?width"+base+count+"XZ","width",Accessor::Width);
            add("?precision"+base+count+"XZ","precision",Accessor::Precision);
            add("?width"+mut+count+count+"@Z","exchange_width",Accessor::ExchangeWidth,1,wide);
            add("?precision"+mut+count+(version==60?"H":count)+"@Z","exchange_precision",Accessor::ExchangePrecision,1,wide);
            add("?rdstate"+base+"HXZ","state",Accessor::State);
            add("?exceptions"+base+"HXZ","exceptions",Accessor::Exceptions);
            add("?good"+base+"_NXZ","good",Accessor::Good);
            add("?eof"+base+"_NXZ","eof",Accessor::Eof);
            add("?fail"+base+"_NXZ","fail",Accessor::Fail);
            add("?bad"+base+"_NXZ","bad",Accessor::Bad);
            add("??7ios_base@std@@"+constant+"_NXZ","fail",Accessor::Fail);
            const bool as_bool=version>=120;
            add("??Bios_base@std@@"+constant+(as_bool?"_NXZ":x86?"PAXXZ":"PEAXXZ"),
                as_bool?"valid":"valid_pointer",as_bool?Accessor::Valid:Accessor::ValidPointer);
            for(const std::string unit:{"D","G","_W"}){
                if(version==60 && unit=="_W")continue;
                const auto traits=unit+"U?$char_traits@"+unit+"@std@@@";
                const auto input="?gcount@?$basic_istream@"+traits+"std@@"+constant+count+"XZ";
                out.emplace(MemberKey{version,input},MemberBinding{
                    x86 && version>=100?"guest_stream_count64":"guest_stream_count",unsigned(!x86),0,x86,Accessor::InputCount});
                const auto stem="@?$basic_ios@"+traits+"std@@";
                const auto buffer=pointer+"?$basic_streambuf@"+traits+"2@";
                const auto tie=pointer+"?$basic_ostream@"+traits+"2@";
                state_members(stem,true);
                change("?rdbuf"+stem+member+buffer+pointer+"32@@Z","buffer",Change::Buffer,1);
                add("?rdbuf"+stem+constant+buffer+"XZ","buffer",Accessor::Buffer);
                if(version>=100)add("?set_rdbuf"+stem+member+"X"+buffer+"@Z","set_buffer",Accessor::SetBuffer,1);
                add("?tie"+stem+constant+tie+"XZ","tie",Accessor::Tie);
                add("?tie"+stem+member+tie+pointer+"32@@Z","exchange_tie",Accessor::ExchangeTie,1);
                const std::string width=unit=="D"?"8":"16";
                add("?fill"+stem+constant+unit+"XZ","fill"+width,Accessor::Fill);
                add("?fill"+stem+member+unit+unit+"@Z","exchange_fill"+width,Accessor::ExchangeFill,1);
            }
        }
        return out;
    }();
    return bindings;
}
}
