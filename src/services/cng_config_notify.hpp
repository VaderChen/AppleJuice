#pragma once
#include "x64arm/registry.hpp"
#include <string_view>

namespace x64arm::cng_notify {
// RegNotifyChangeKeyValue 不接受這個內部類別。它在同一輪排程更新後保留註冊。
inline constexpr std::uint32_t persistent=0x20000000U;
inline const std::u16string configuration=u"\x02\\system\\currentcontrolset\\control\\cryptography\\configuration";
inline const std::u16string providers=u"\x02\\system\\currentcontrolset\\control\\cryptography\\providers";
inline bool within(std::u16string_view path,std::u16string_view root){
    return path==root || (path.size()>root.size() && path[root.size()]==u'\\' && path.starts_with(root));
}
inline bool relevant(std::u16string_view path){
    return within(path,configuration) || within(path,providers) || within(configuration,path) || within(providers,path);
}
template<typename Runtime,typename Object> bool same_event(const Runtime& runtime,const Object& a,const Object& b){
    if(a.kind!=Object::Kind::Event || b.kind!=Object::Kind::Event)return false;
    const auto& first=runtime.wait_state(a);const auto& second=runtime.wait_state(b);
    return &first==&second || (first.shared_event && second.shared_event && first.shared_event->same_object(*second.shared_event));
}
inline std::uint64_t revision(const RegistryState& registry){
    const auto stamp=registry.modified_times.find(configuration);
    return stamp==registry.modified_times.end()?0:stamp->second;
}
template<typename Snapshot> Snapshot snapshot(const RegistryState& registry){
    Snapshot result;
    for(const auto* root:{&configuration,&providers}){
        if(const auto key=registry.keys.find(*root);key!=registry.keys.end())result[key->first].values=key->second;
        const auto prefix=*root+u"\\";
        for(auto it=registry.keys.lower_bound(prefix);it!=registry.keys.end() && it->first.starts_with(prefix);++it)
            result[it->first].values=it->second;
    }
    return result;
}
}
