#pragma once
#include "x64arm/registry.hpp"
#include "x64arm/unicode.hpp"
#include "windows_display_identity.hpp"
#include <cstdint>
#include <string>

namespace x64arm {
// HKLM\SOFTWARE\Microsoft\DirectX\{配接器 GUID}：Windows 的圖形核心為每個顯示配接器維護的描述（LUID、廠商／裝置、驅動版本、
// 記憶體與支援的功能層級）。程式常列舉這些子鍵、以 AdapterLuid 對回 DXGI 配接器，再讀 DriverVersion（REG_QWORD），
// 不必依廠商 SDK 取得驅動版本；缺少時版本維持「未知」，有些程式會走進只為已知廠商準備的路徑。
// 數值全部取自 DXGI 的同一份配接器描述，兩邊不會不一致。只有配接器子鍵是每次重建的產生鍵（不寫入登錄檔）；
// SOFTWARE、Microsoft、DirectX 等上層鍵是一般持久鍵（與 vc_runtime_registry 相同理由）。
inline void refresh_directx_registry(RegistryState& registry,std::uint64_t shared_memory){
    auto description=display_identity::adapter_description(false,shared_memory);
    display_identity::apply_dedicated_video_memory(description,false,shared_memory);
    const auto field=[&](std::size_t at,unsigned bytes){std::uint64_t value=0;for(unsigned i=0;i<bytes;++i)value|=std::uint64_t{description[at+i]}<<(8*i);return value;};
    const std::u16string root(1,2);
    const auto key=[&](const std::u16string& path,std::u16string display,bool generated=false){
        if(registry.keys.try_emplace(path).second && generated){registry.generated_keys.insert(path);registry.volatile_keys.insert(path);}
        registry.display_names.try_emplace(path,std::move(display));
    };
    const auto put=[&](const std::u16string& leaf,std::u16string name,RegistryValue value){
        auto lower=name;for(auto& c:lower)if(c>=u'A' && c<=u'Z')c+=32;
        auto& values=registry.keys.at(leaf);const auto found=values.find(lower);
        if(found==values.end())++registry.values;else registry.bytes-=found->second.bytes.size();
        registry.bytes+=value.bytes.size();value.display_name=std::move(name);values[lower]=std::move(value);
    };
    const auto number=[&](const std::u16string& leaf,const char16_t* name,std::uint64_t value,bool qword){
        std::vector<std::uint8_t> bytes(qword?8:4);for(std::size_t i=0;i<bytes.size();++i)bytes[i]=static_cast<std::uint8_t>(value>>(i*8));
        put(leaf,name,{qword?11U:4U,std::move(bytes),{}});
    };
    auto folded_key=std::u16string(display_identity::directx_adapter_key);for(auto& c:folded_key)if(c>=u'A' && c<=u'Z')c+=32;
    for(const bool wow64:{false,true}){
        std::u16string path=root;
        key(path+=u"\\software",u"SOFTWARE");
        if(wow64)key(path+=u"\\wow6432node",u"WOW6432Node");
        key(path+=u"\\microsoft",u"Microsoft");
        key(path+=u"\\directx",u"DirectX");
        key(path+=u"\\"+folded_key,std::u16string(display_identity::directx_adapter_key),true);
        put(path,u"Description",{1,utf16_bytes(display_identity::adapter_name),{}});
        // x64 DXGI_ADAPTER_DESC 版面：VendorId 256、DeviceId 260、SubSysId 264、Revision 268、
        // DedicatedVideoMemory 272、DedicatedSystemMemory 280、SharedSystemMemory 288、AdapterLuid 296。
        number(path,u"VendorId",field(256,4),false);number(path,u"DeviceId",field(260,4),false);
        number(path,u"SubSysId",field(264,4),false);number(path,u"RevisionId",field(268,4),false);
        number(path,u"DedicatedVideoMemory",field(272,8),true);number(path,u"DedicatedSystemMemory",field(280,8),true);
        number(path,u"SharedSystemMemory",field(288,8),true);number(path,u"AdapterLuid",field(296,8),true);
        // 與 SetupAPI／KMT 驅動鍵的 DriverVersion 字串同一版本（a.b.c.d 依 16 位元分段組成 QWORD）。
        number(path,u"DriverVersion",display_identity::reported_version_number(),true);
        // 與 D3D11CreateDevice（最高 11_0、最低 10_0）及 D3D12CreateDevice（最高 12_1）實際接受的層級一致。
        number(path,u"MinFeatureLevel",0xa000,false);number(path,u"MaxD3D11FeatureLevel",0xb000,false);
        number(path,u"MaxD3D12FeatureLevel",0xc100,false);
    }
}
}
