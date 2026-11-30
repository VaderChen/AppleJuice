#pragma once
#include "x64arm/registry.hpp"
#include "x64arm/unicode.hpp"

namespace x64arm {
// 每份沙箱登錄資料只安裝一次，舊沙箱可補裝，使用者解除註冊後也不會在重啟時復原。
inline constexpr auto category_install_key=u"\x0002\\software\\applejuice\\system components";
inline bool category_manager_provisioned(const RegistryState& state) {
    const auto it=state.keys.find(category_install_key);
    return it!=state.keys.end() && it->second.contains(u"comcat");
}
inline void provision_category_manager(RegistryState& state) {
    const auto ensure_key=[&](const std::u16string& path) {
        for (auto end=path.find(u'\\');end!=path.npos;end=path.find(u'\\',end+1))
            state.keys.try_emplace(path.substr(0,end));
        state.keys.try_emplace(path);
    };
    const auto put=[&](const std::u16string& key,const std::u16string& name,RegistryValue value) {
        const auto size=value.bytes.size();
        if(state.keys.at(key).try_emplace(name,std::move(value)).second){state.bytes+=size;++state.values;}
    };
    const std::u16string suffix=u"\\clsid\\{0002e005-0000-0000-c000-000000000046}\\inprocserver32";
    for (const auto view:{RegistryView::Native64,RegistryView::Wow32}) {
        const auto key=registry_view_path(std::u16string(1,0)+suffix,view);
        const auto machine=registry_view_path(u"\x0002\\software\\classes"+suffix,view);
        if (state.keys.contains(key) || state.keys.contains(machine)) continue;
        ensure_key(key);
        put(key,u"",{1,utf16_bytes(u"comcat.dll"),{}});
        put(key,u"threadingmodel",{1,utf16_bytes(u"Both"),u"ThreadingModel"});
    }
    ensure_key(category_install_key);
    put(category_install_key,u"comcat",{4,{1,0,0,0},{}});
}
}
