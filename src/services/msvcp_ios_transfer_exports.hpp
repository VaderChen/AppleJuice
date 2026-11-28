#pragma once
#include "msvcp_streambuf_position_exports.hpp"

namespace x64arm::msvcp_streambuf {
inline const auto& ios_transfer_bindings(){
    using msvcp_ios::Transfer;
    static const auto bindings=[]{
        std::map<MemberKey,MemberBinding> out;
        using msvcp_ios::CopyFormat;
        for(unsigned ver:{60U,70U,71U,80U,90U,100U,110U,120U,140U})for(bool x86:{true,false}){
            if(!x86 && (ver==70 || ver==71))continue;
            const std::string self=x86?"QAEAAV":"QEAAAEAV",arg=x86?"ABV":"AEBV";
            const auto add=[&](const std::string& cls,CopyFormat op,const std::string& routine){
                const bool assign=op==CopyFormat::AssignBase || op==CopyFormat::AssignTyped;
                const std::string index=assign?"01":"12";
                auto symbol=(assign?"??4":"?copyfmt@")+cls+self+index+"@"+arg+index+"@@Z";
                out.emplace(MemberKey{ver,std::move(symbol)},MemberBinding{"ios_copy"+std::to_string(ver)+"_"+routine,x86?1U:2U,0,x86,{},{},{},op});
            };
            add("ios_base@std@@",CopyFormat::Base,"base");
            if(ver<=100)add("ios_base@std@@",CopyFormat::AssignBase,"assign");
            for(const std::string unit:{"D","G","_W"}){
                if(ver==60 && unit=="_W")continue;
                const auto cls="?$basic_ios@"+unit+"U?$char_traits@"+unit+"@std@@@std@@";
                const std::string suffix=unit=="D"?"byte":"wide";
                add(cls,CopyFormat::Typed,suffix);
                if(ver==60)add(cls,CopyFormat::AssignTyped,"assign_"+suffix);
            }
        }
        for(unsigned version:{100U,110U,120U,140U})for(bool x86:{true,false}){
            const std::string pub=x86?"QAE":"QEAA",prot=x86?"IAE":"IEAA";
            const std::string ref=x86?"AAV":"AEAV",rvalue=x86?"$$QAV":"$$QEAV";
            const auto add=[&](std::string name,std::string routine,Transfer op){
                out.emplace(MemberKey{version,std::move(name)},MemberBinding{"guest_ios_"+routine,x86?1U:2U,0,x86,{},{},op});
            };
            add("?swap@ios_base@std@@"+pub+"X"+ref+"12@@Z","swap_base",Transfer::BaseSwap);
            for(const std::string unit:{"D","G","_W"}){
                const std::string width=unit=="D"?"8":"16";
                const std::string tail="@"+unit+"U?$char_traits@"+unit+"@std@@@std@@";
                const auto ios="@?$basic_ios"+tail+pub+"X";
                add("?swap"+ios+ref+"12@@Z","swap_"+width,Transfer::IosSwap);
                add("?move"+ios+rvalue+"12@@Z","move_"+width,Transfer::IosMove);
                if(version>=110)add("?move"+ios+ref+"12@@Z","move_"+width,Transfer::IosMove);
                const auto access=version==100?pub:prot;
                for(const std::string stream:{"istream","ostream","iostream"}){
                    const auto owner="?$basic_"+stream+tail;
                    // basic_iostream 直接呼叫 basic_ios::swap，只有 basic_istream 會交換 gcount。
                    const bool input=stream=="istream";
                    const auto routine=(input?"swap_input_":"swap_stream_")+width;
                    const auto op=input?Transfer::InputSwap:Transfer::StreamSwap;
                    add("?swap@"+owner+access+"X"+ref+"12@@Z",routine,op);
                    add("??4"+owner+access+ref+"01@"+rvalue+"01@@Z",routine,op);
                }
            }
        }
        return out;
    }();
    return bindings;
}
}
