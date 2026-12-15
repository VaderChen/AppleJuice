#pragma once
#include "ddraw_classes.hpp"
#include "dpnaddr_classes.hpp"
#include "dpnathelp_classes.hpp"
#include "dplay_classes.hpp"
#include "dpnet_classes.hpp"
#include "dxfile_classes.hpp"
#include "font_embedding_policy.hpp"
#include "mf_readwrite_registration.h"
#include "oleacc_classes.hpp"
#include "quartz_classes.hpp"
#include "registry_direct_write.hpp"
#include "winhttp_com_registration.h"
#include "x64arm/windows_guid.hpp"

namespace x64arm {
// 元件各有自己的安裝紀錄，升級既有沙箱時只補新元件。解除註冊不清除安裝紀錄。
inline constexpr auto system_components_key=u"\x0002\\software\\applejuice\\system components";
inline bool component_provisioned(const RegistryState& state,const char16_t* name) {
    const auto it=state.keys.find(system_components_key);
    return it!=state.keys.end() && it->second.contains(name);
}
inline bool builtin_components_provisioned(const RegistryState& state) {
    return component_provisioned(state,u"comcat") && component_provisioned(state,u"quartz") &&
           component_provisioned(state,u"ddraw") && component_provisioned(state,u"ddrawex") &&
           component_provisioned(state,u"d3dxof") && component_provisioned(state,u"oleacc") &&
           component_provisioned(state,u"t2embed") && component_provisioned(state,u"winhttp") &&
           component_provisioned(state,u"mfreadwrite") && component_provisioned(state,u"dpnaddr") &&
           component_provisioned(state,u"dpnhupnp") && component_provisioned(state,u"dpnhpast") &&
           component_provisioned(state,u"dplayx") && component_provisioned(state,u"dpnet");
}
inline void provision_inproc_classes(RegistryState& state,const char16_t* component,
                                     std::span<const com_registry::ClassEntry> classes,std::u16string_view module) {
    if(component_provisioned(state,component))return;
    const auto ensure_key=[&](const std::u16string& path) {
        for (auto end=path.find(u'\\');end!=path.npos;end=path.find(u'\\',end+1))
            state.keys.try_emplace(path.substr(0,end));
        state.keys.try_emplace(path);
    };
    const auto put=[&](const std::u16string& key,const std::u16string& name,RegistryValue value) {
        const auto size=value.bytes.size();
        if(state.keys.at(key).try_emplace(name,std::move(value)).second){state.bytes+=size;++state.values;}
    };
    for(const auto& entry:classes){
        const auto suffix=u"\\clsid\\"+com_registry::format_guid(entry.id);
        for(const auto view:{RegistryView::Native64,RegistryView::Wow32}){
            const auto cls=registry_view_path(std::u16string(1,0)+suffix,view);
            const auto server=cls+u"\\inprocserver32";
            const auto machine=registry_view_path(u"\x0002\\software\\classes"+suffix,view)+u"\\inprocserver32";
            if(state.keys.contains(server) || state.keys.contains(machine))continue;
            ensure_key(server);
            if(!entry.name.empty())put(cls,u"",{1,utf16_bytes(entry.name),{}});
            put(server,u"",{1,utf16_bytes(module),{}});
            put(server,u"threadingmodel",{1,utf16_bytes(u"Both"),u"ThreadingModel"});
        }
    }
    ensure_key(system_components_key);
    put(system_components_key,component,{4,{1,0,0,0},{}});
}
inline void provision_builtin_components(RegistryState& state) {
    static constexpr com_registry::ClassEntry manager[]{{ole_standard_guid(0x0002e005),{}}};
    static constexpr com_registry::ClassEntry readwrite[]{{
        {0x0f,0xed,0xe2,0x48,0xc2,0x98,0x37,0x4a,0xbe,0xd5,0x16,0x63,0x12,0xdd,0xd8,0x3f},u"" MF_READWRITE_CLASS_NAME
    }};
    provision_inproc_classes(state,u"comcat",manager,u"comcat.dll");
    provision_inproc_classes(state,u"quartz",quartz::classes,quartz::server_path());
    provision_inproc_classes(state,u"ddraw",ddraw::classes,ddraw::server_path());
    provision_inproc_classes(state,u"ddrawex",ddraw::extended_classes,ddraw::extended_server_path());
    provision_inproc_classes(state,u"d3dxof",dxfile::classes,dxfile::server_path());
    provision_inproc_classes(state,u"oleacc",oleacc::classes,oleacc::server_path());
    provision_inproc_classes(state,u"dpnaddr",dpnaddr::classes,dpnaddr::server_path());
    provision_inproc_classes(state,u"dpnhupnp",dpnathelp::upnp_classes,dpnathelp::upnp_server_path());
    provision_inproc_classes(state,u"dpnhpast",dpnathelp::past_classes,dpnathelp::past_server_path());
    provision_inproc_classes(state,u"dplayx",dplay_classes::classes,dplay_classes::server_path());
    provision_inproc_classes(state,u"dpnet",dpnet_classes::classes,dpnet_classes::server_path());
    provision_inproc_classes(state,u"mfreadwrite",readwrite,u"" MF_READWRITE_SERVER);
    if(!component_provisioned(state,u"winhttp")){
        for(const auto view:{RegistryView::Native64,RegistryView::Wow32}){
            const auto put=[&](std::u16string_view suffix,std::u16string_view name,std::u16string_view value){
                const auto path=registry_view_path(std::u16string(1,0)+u"\\"+std::u16string(suffix),view);
                const auto machine=registry_view_path(u"\x0002\\software\\classes\\"+std::u16string(suffix),view);
                if(!registry_direct::find_value(state,registry_direct::folded(path),name) &&
                   !registry_direct::find_value(state,registry_direct::folded(machine),name))
                    registry_direct::put_value(state,path,name,1,utf16_bytes(value),0);
            };
#define WINHTTP_DEFAULT(path,name,value) put(u"" path,u"" name,u"" value);
            WINHTTP_COM_REGISTRATION(WINHTTP_DEFAULT)
#undef WINHTTP_DEFAULT
        }
        registry_direct::put_value(state,system_components_key,u"winhttp",4,{1,0,0,0},0);
    }
    if(component_provisioned(state,u"t2embed"))return;
    const auto path=std::u16string(u"\x0002\\")+font_embedding::registry_path;
    for(const auto view:{RegistryView::Native64,RegistryView::Wow32}){
        const auto key=registry_view_path(path,view);
        if(state.keys.contains(registry_direct::folded(key)))continue;
        for(const auto family:{u"Arial",u"Courier New",u"Times New Roman"})
            for(const auto style:{u"",u" Bold",u" Bold Italic",u" Italic"})
                registry_direct::put_value(state,key,std::u16string(family)+style,4,{0,0,0,0},0);
    }
    registry_direct::put_value(state,system_components_key,u"t2embed",4,{1,0,0,0},0);
}
}
