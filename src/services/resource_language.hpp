#pragma once

#include "windows_locale_data.hpp"

namespace x64arm {
// 在沒有指定具體語言時，資源查詢與模組訊息使用相同的執行緒、程序與預設語言順序。
template<class Probe,class Languages>
std::uint64_t preferred_resource_language(Probe probe,const Languages* thread,const Languages& process) {
    std::uint64_t result=probe(0);
    const auto localized=[&](int id){
        if(!result) result=probe(id);
        if(!result) result=probe(id&0x3ff);
    };
    const auto preferred=[&](const Languages& tags){
        for(const auto& tag:tags){
            if(result)break;
            if(const auto locale=windows_crt_locale(tag)) localized(static_cast<std::uint16_t>(locale->lcid));
        }
    };
    if(thread) preferred(*thread);
    preferred(process);
    localized(0x409);
    return result?result:probe(-1);
}
}
