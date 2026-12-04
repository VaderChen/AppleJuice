#pragma once
#include "pe_signature.hpp"
#include <charconv>

namespace x64arm {
// 讀取兩種 CERT_STRONG_SIGN_PARA 版面。呼叫端提供讀取客體記憶體與轉換錯誤的方式。
template<class Load, class Ansi, class Wide, class Require>
StrongSignaturePolicy read_strong_signature_policy(std::uint64_t pointer,unsigned unit,
                                                    Load load,Ansi ansi,Wide wide,Require require){
    require(pointer && load(pointer,0,32)>=8+unit);
    const auto choice=load(pointer,4,32);
    const auto info=load(pointer,8,unit*8);
    require(info!=0);
    StrongSignaturePolicy policy;
    if(choice==2){
        const auto oid=ansi(info);
        require(oid=="1.3.6.1.4.1.311.72.1.1" || oid=="1.3.6.1.4.1.311.72.2.1");
        for(const auto* algorithm:{"RSA","ECDSA"}){
            for(const auto* hash:{"SHA256","SHA384","SHA512"})policy.signature_hashes.emplace_back(algorithm,hash);
            if(oid=="1.3.6.1.4.1.311.72.2.1")policy.signature_hashes.emplace_back(algorithm,"SHA1");
        }
        policy.key_lengths={{"RSA",2047},{"ECDSA",256}};
        policy.revocation_flags=3;
        return policy;
    }
    require(choice==1);
    policy.revocation_flags=static_cast<std::uint32_t>(load(info,0,32));
    require(!(policy.revocation_flags&~3U));
    const auto pairs=[&](unsigned offset,const auto& accept){
        const auto string=load(info,offset,unit*8);
        require(string!=0);
        const auto value=wide(string);
        require(!value.empty() && value.size()<=8192);
        std::size_t start=0;
        while(start<value.size()){
            const auto delimiter=value.find(';',start);
            const auto end=delimiter==value.npos?value.size():delimiter;
            const auto item=std::string_view(value).substr(start,end-start);
            const auto slash=item.find('/');
            require(slash!=item.npos && slash && slash+1<item.size());
            const auto algorithm=item.substr(0,slash);
            require(algorithm=="RSA" || algorithm=="ECDSA" || algorithm=="DSA");
            accept(algorithm,item.substr(slash+1));
            if(delimiter==value.npos)break;
            start=delimiter+1;
            require(start<value.size());
        }
    };
    pairs(unit,[&](auto algorithm,auto hash){
        require(hash=="MD5" || hash=="SHA1" || hash=="SHA256" || hash=="SHA384" || hash=="SHA512");
        policy.signature_hashes.emplace_back(algorithm,hash);
    });
    pairs(2*unit,[&](auto algorithm,auto text){
        std::uint32_t minimum{};
        const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),minimum);
        require(error==std::errc{} && end==text.data()+text.size() && minimum);
        policy.key_lengths.emplace_back(algorithm,minimum);
    });
    return policy;
}
}
