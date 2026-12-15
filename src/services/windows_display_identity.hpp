#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include "x64arm/registry.hpp"
#include "x64arm/unicode.hpp"

namespace x64arm::display_identity {
// 已轉小寫的 "\\.\displayN" → N（1 起算）；格式不符回 0。
inline std::uint64_t device_index(std::u16string_view name){
    constexpr std::u16string_view prefix=u"\\\\.\\display";
    if(!name.starts_with(prefix) || name.size()==prefix.size() || name.size()>prefix.size()+3)return 0;
    std::uint64_t value=0;
    for(const auto c:name.substr(prefix.size())){if(c<u'0' || c>u'9')return 0;value=value*10+(c-u'0');}
    return value;
}
// 顯示配接器列在 PCI 列舉器下：程式常以 SetupDiGetClassDevs(…, L"PCI", …) 找顯示卡，再以 DXGI 描述比對硬體 ID。
// 廠商碼就是 DXGI 回報的 Apple，不冒充其他廠商。User32、SetupAPI、CM 與 DXGI 共用此身分。
inline constexpr std::u16string_view instance=u"PCI\\VEN_106B&DEV_0000&SUBSYS_00000000&REV_00\\0&0&0000";
// 顯示配接器的裝置介面路徑；devnode 與 EnumDisplayDevices 的 EDD_GET_DEVICE_INTERFACE_NAME 共用。
inline constexpr std::u16string_view adapter_interface_path=u"\\\\?\\PCI#VEN_106B&DEV_0000&SUBSYS_00000000&REV_00#0&0&0000#{1ca05180-a699-450a-9a0c-de4fbe3ddd89}";
// 同一 devnode 的 GUID_DEVINTERFACE_DISPLAY_ADAPTER 別名（devnode 的 interface_aliases）；DisplayConfig 的 adapterDevicePath 回報此路徑，
// D3DKMTOpenAdapterFromDeviceName 兩種路徑都接受。
inline constexpr std::u16string_view adapter_display_interface_path=u"\\\\?\\PCI#VEN_106B&DEV_0000&SUBSYS_00000000&REV_00#0&0&0000#{5b45201d-f2f2-4f3b-85bb-30ff1f953599}";
inline constexpr std::u16string_view class_name=u"{4d36e968-e325-11ce-bfc1-08002be10318}";
inline constexpr std::array<std::uint8_t,16> class_guid{0x68,0xe9,0x36,0x4d,0x25,0xe3,0xce,0x11,0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18};
inline constexpr std::u16string_view provider=u"x64arm Metal";
inline constexpr std::u16string_view version=u"0.1.0.0";
inline constexpr std::u16string_view date=u"10-06-2026";
// DriverDateData：與 date 相同日期（UTC 午夜）的 FILETIME。
inline constexpr std::uint64_t date_filetime=UINT64_C(0x01dd5525a1578000);
inline constexpr std::uint64_t version_number=UINT64_C(1)<<32;
// DXGI、DXCore 與 D3D12 使用相同的虛擬配接器 LUID。
inline constexpr std::uint64_t adapter_luid=0x78363461;
// HKLM\SOFTWARE\Microsoft\DirectX 下的配接器子鍵名稱（Windows 為每個配接器配一個 GUID）；固定值讓各程序看到同一鍵。
inline constexpr std::u16string_view directx_adapter_key=u"{78363461-6a1e-4b3a-9f1d-1c6d3e4b0001}";
// 沿用 D3D9 已公開的第一個輸出識別碼。各 DirectDraw 輸出的 Data1 使用同一基底和穩定的 DISPLAY 序號。
inline constexpr std::array<std::uint8_t,16> directdraw_identifier(std::uint32_t display_number) {
    std::array<std::uint8_t,16> guid{0,0,0,0,0xd4,0x64,0x6d,0x42,0xae,0x8d,0xad,0x01,0x47,0xf4,0x27,0x5c};
    const auto data1=0x81bdcbcaU+(display_number-1);
    for(unsigned i=0;i<4;++i)guid[i]=static_cast<std::uint8_t>(data1>>(8*i));
    return guid;
}
inline constexpr std::uint32_t vendor_id=0x106b;
// 實際回報的驅動版本（DXGI CheckInterfaceSupport、DXCore、D3DKMT 與 DirectX 登錄的 64 位元數值，四段各 16 位元）。
// 預設是本引擎的版本；改報廠商時一併由個別程式設定（gpu_driver_version，X64ARM_GPU_DRIVER_VERSION="a.b.c.d"）指定，
// 因為程式的驅動問題清單同時比對廠商與版本（Chromium 對版本 8.17.12.6973 以下的 NVIDIA 驅動停用 D3D11）。
inline std::uint64_t reported_version_number() noexcept {
    static const std::uint64_t value=[] {
        const auto* text=std::getenv("X64ARM_GPU_DRIVER_VERSION");if(!text || !*text)return version_number;
        std::uint64_t result=0;unsigned parts=0;
        for(const char* at=text;;){
            char* end=nullptr;const auto part=std::strtoul(at,&end,10);
            if(end==at || part>0xffffUL)return version_number;
            result=(result<<16)|part;++parts;
            if(!*end)break;
            if(*end!='.' || parts==4)return version_number;
            at=end+1;
        }
        return parts==4?result:version_number;
    }();
    return value;
}
// 實際回報的廠商編號：預設就是 Apple。只有程式依廠商編號關閉必要功能、影響正常運作時，才由個別程式設定
//（cli/program_compatibility.hpp 的 gpu_vendor，經 X64ARM_GPU_VENDOR_ID 傳入；明確設定環境變數時以設定為準）改報。
// 影響 DXGI／DXCore／D3D9／D3DKMT／DxDiag 的數值欄位；配接器名稱、驅動資訊與 PnP 硬體 ID 不變。
inline std::uint32_t reported_vendor_id() noexcept {
    static const std::uint32_t value=[] {
        const auto* text=std::getenv("X64ARM_GPU_VENDOR_ID");if(!text || !*text)return vendor_id;
        char* end=nullptr;const auto parsed=std::strtoul(text,&end,0);
        return (end && !*end && parsed && parsed<=0xffffUL)?static_cast<std::uint32_t>(parsed):vendor_id;
    }();
    return value;
}
inline constexpr std::u16string_view vendor_name=u"Apple";
// DXGI_ADAPTER_DESC 的 DeviceId、SubSysId、Revision 均為 0（配接器描述零初始化）。
// 程式常以描述組成 PnP 硬體 ID，再經 SetupAPI 找到裝置節點與驅動鍵，因此第一個硬體 ID 與執行個體前綴依相同數值組成。
inline constexpr std::u16string_view adapter_hardware_id=u"PCI\\VEN_106B&DEV_0000&SUBSYS_00000000&REV_00";
inline constexpr std::u16string_view adapter_name=u"Apple Metal / VideoToolbox 共用圖形裝置";
inline constexpr std::string_view adapter_name_utf8="Apple Metal / VideoToolbox 共用圖形裝置";

// SetupAPI 與 KMT 的驅動登錄視圖共用資料，不各自產生不同的驅動版本或硬體身分。
inline std::vector<std::pair<std::u16string,RegistryValue>> driver_registry_values(std::u16string_view description,std::uint64_t shared_memory){
    std::vector<std::pair<std::u16string,RegistryValue>> result;
    const auto add=[&](std::u16string name,std::vector<std::uint8_t> bytes,std::uint32_t type){RegistryValue value;value.type=type;value.display_name=name;value.bytes=std::move(bytes);result.emplace_back(std::move(name),std::move(value));};
    const auto text=[&](const char16_t* name,std::u16string_view value){add(name,utf16_bytes(value),1);};
    text(u"DriverVersion",version);text(u"DriverDate",date);text(u"ProviderName",provider);text(u"DriverDesc",description);
    auto id=std::u16string(adapter_hardware_id);for(auto& c:id)c=unicode_case_unit(c,false);text(u"MatchingDeviceId",id);
    std::vector<std::uint8_t> date_bytes(8),memory_bytes(8);
    for(unsigned i=0;i<8;++i){date_bytes[i]=static_cast<std::uint8_t>(date_filetime>>(8*i));memory_bytes[i]=static_cast<std::uint8_t>(shared_memory>>(8*i));}
    add(u"DriverDateData",std::move(date_bytes),3);add(u"HardwareInformation.qwMemorySize",std::move(memory_bytes),11);
    const auto binary_text=[&](const char16_t* name,std::u16string_view value){auto bytes=utf16_bytes(value);bytes.resize(bytes.size()+2);add(name,std::move(bytes),3);};
    binary_text(u"HardwareInformation.AdapterString",adapter_name);binary_text(u"HardwareInformation.ChipType",description);
    binary_text(u"HardwareInformation.DacType",u"Integrated RAMDAC");binary_text(u"HardwareInformation.BiosString",u"");
    return result;
}

inline bool parallel_graphics_descriptions() noexcept {
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_PARALLEL_GRAPHICS_DESCRIPTIONS");
        return !value || std::string_view(value)!="0";
    }();
    return enabled;
}
inline constexpr std::size_t adapter_description_size(std::string_view symbol,bool x86) noexcept {
    if(symbol=="AdapterGetDesc")return x86?292U:304U;
    if(symbol=="AdapterGetDesc1")return x86?296U:312U;
    if(symbol=="AdapterGetDesc2" || symbol=="AdapterGetDesc3")return x86?304U:320U;
    return 0;
}
inline constexpr std::array<std::uint8_t,320> adapter_description(bool x86,std::uint64_t shared_memory) noexcept {
    std::array<std::uint8_t,320> result{};
    for(std::size_t i=0;i<adapter_name.size();++i){
        result[i*2]=static_cast<std::uint8_t>(adapter_name[i]);
        result[i*2+1]=static_cast<std::uint8_t>(adapter_name[i]>>8);
    }
    const auto word=[&](std::size_t at,std::uint32_t value){
        for(unsigned i=0;i<4;++i)result[at+i]=static_cast<std::uint8_t>(value>>(8*i));
    };
    // SIZE_T 依客體架構排列。UMA 沒有獨立顯存，搶占粒度為 DMA buffer 邊界。
    word(256,vendor_id);
    word(x86?280:288,static_cast<std::uint32_t>(x86?std::min<std::uint64_t>(shared_memory,UINT32_MAX):shared_memory));
    if(!x86)word(292,static_cast<std::uint32_t>(shared_memory>>32));
    word(x86?284:296,static_cast<std::uint32_t>(adapter_luid));
    word(x86?288:300,static_cast<std::uint32_t>(adapter_luid>>32));
    return result;
}

// WARP（IDXGIFactory2+::EnumWarpAdapter）：Windows 8 以後永遠存在的軟體配接器，有程式假設一定拿得到（3DMark Time Spy 不檢查失敗）。
// 依 Windows 的身分回報（Microsoft Basic Render Driver、廠商 0x1414、裝置 0x8C、DXGI_ADAPTER_FLAG_SOFTWARE），LUID 與硬體配接器不同；
// 沒有另一套軟體光柵器，在它上面建立的裝置仍由同一個 Metal 裝置執行。沒有顯示輸出。
inline constexpr std::uint64_t warp_adapter_luid=0x78363462;
inline constexpr std::u16string_view warp_adapter_name=u"Microsoft Basic Render Driver";
// 對照用（預設關閉）：X64ARM_DXGI_DEDICATED_VIDEO_MEMORY=1 時把同一份受管理的 GPU 額度也填入 DedicatedVideoMemory。
// 統一記憶體沒有獨立顯存，預設維持 0；有些程式只依 DedicatedVideoMemory 決定資源池大小，用這個開關確認行為是否由此而來。
inline void apply_dedicated_video_memory(std::array<std::uint8_t,320>& description,bool x86,std::uint64_t limit) noexcept {
    // 硬體配接器描述的共同後處理：VendorId 依 reported_vendor_id()。
    if(const auto vendor=reported_vendor_id();vendor!=vendor_id)for(unsigned i=0;i<4;++i)description[256+i]=static_cast<std::uint8_t>(vendor>>(8*i));
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_DXGI_DEDICATED_VIDEO_MEMORY");return value && std::string_view(value)=="1";}();
    if(!enabled)return;
    const auto value=x86?std::min<std::uint64_t>(limit,UINT32_MAX):limit;
    for(unsigned i=0;i<(x86?4U:8U);++i)description[272+i]=static_cast<std::uint8_t>(value>>(8*i));
}
inline constexpr std::array<std::uint8_t,320> warp_adapter_description(bool x86,std::uint64_t shared_memory) noexcept {
    std::array<std::uint8_t,320> result{};
    for(std::size_t i=0;i<warp_adapter_name.size();++i){result[i*2]=static_cast<std::uint8_t>(warp_adapter_name[i]);result[i*2+1]=static_cast<std::uint8_t>(warp_adapter_name[i]>>8);}
    const auto word=[&](std::size_t at,std::uint32_t value){for(unsigned i=0;i<4;++i)result[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
    word(256,0x1414);word(260,0x8c);
    word(x86?280:288,static_cast<std::uint32_t>(x86?std::min<std::uint64_t>(shared_memory,UINT32_MAX):shared_memory));
    if(!x86)word(292,static_cast<std::uint32_t>(shared_memory>>32));
    word(x86?284:296,static_cast<std::uint32_t>(warp_adapter_luid));word(x86?288:300,static_cast<std::uint32_t>(warp_adapter_luid>>32));
    word(x86?292:304,2); // DXGI_ADAPTER_FLAG_SOFTWARE（DESC1 起）
    return result;
}

// 監視器：GUID_DEVCLASS_MONITOR 與 GUID_DEVINTERFACE_MONITOR。User32、SetupAPI 與 CM 共用下列身分。
inline constexpr std::u16string_view monitor_class_name=u"{4d36e96e-e325-11ce-bfc1-08002be10318}";
inline constexpr std::array<std::uint8_t,16> monitor_class_guid{0x6e,0xe9,0x36,0x4d,0x25,0xe3,0xce,0x11,0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18};
inline constexpr std::array<std::uint8_t,16> monitor_interface_guid{0x5f,0x7b,0xf0,0xe6,0x97,0xee,0x90,0x4a,0xb0,0x76,0x33,0xf5,0x7b,0xf4,0xea,0xa7};
inline constexpr std::u16string_view monitor_name=u"x64arm Virtual Monitor";
// 以下的 number 為 1 起算的顯示器序號，與 \\.\DISPLAYn 相同。
inline std::u16string monitor_digits(std::uint32_t value,std::uint32_t base,std::size_t minimum){
    std::u16string text;
    do{const auto digit=value%base;text.insert(text.begin(),static_cast<char16_t>(digit<10?u'0'+digit:u'A'+digit-10));value/=base;}while(value || text.size()<minimum);
    return text;
}
// 製造商碼 XMA 為相容層自用，不冒充真實廠商；格式與 PnP 硬體 ID 相同（三字母加四位十六進位）。
inline std::u16string monitor_hardware_id(std::uint32_t number){return u"XMA"+monitor_digits(number,16,4);}
inline std::u16string monitor_instance(std::uint32_t number){return u"DISPLAY\\"+monitor_hardware_id(number)+u"\\1&0&UID"+monitor_digits(number,10,1);}
// 驅動鍵位於 Control\Class\{類別}\000n；EnumDisplayDevices 的 DeviceID 與 DeviceKey 指向同一個編號。
inline std::u16string monitor_driver_instance(std::uint32_t number){return monitor_digits(number,10,4);}
inline std::u16string monitor_device_id(std::uint32_t number){return u"MONITOR\\"+monitor_hardware_id(number)+u"\\"+std::u16string(monitor_class_name)+u"\\"+monitor_driver_instance(number);}
inline std::u16string monitor_device_key(std::uint32_t number){return u"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Class\\"+std::u16string(monitor_class_name)+u"\\"+monitor_driver_instance(number);}
inline std::u16string monitor_interface_path(std::uint32_t number){return u"\\\\?\\DISPLAY#"+monitor_hardware_id(number)+u"#1&0&UID"+monitor_digits(number,10,1)+u"#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}";}
// 上述執行個體與介面路徑的共同前綴（已摺疊為小寫），判斷呼叫是否指向監視器時使用。
inline constexpr std::u16string_view monitor_instance_prefix=u"display\\";
inline constexpr std::u16string_view monitor_interface_prefix=u"\\\\?\\display#";
// 虛擬顯示器使用 CVT-RB 的最短 460 微秒遮沒期，至少保留 14 行。
constexpr std::uint32_t vertical_blank_lines(std::uint32_t height,std::uint32_t rate){
    const auto active=1000000U-460U*std::clamp(rate,1U,500U);
    return std::max(14U,static_cast<std::uint32_t>((std::uint64_t{1000000U-active}*height+active-1)/active));
}
// EDID 1.4 基本區塊。第 54 位元組起的 DTD 為偏好時序，寬高即顯示器尺寸；遮沒區間依 CVT-RB（水平 160、最短垂直遮沒 460 微秒）。
// DTD 的寬高欄只有 12 位元，超過 4095 時等比減半；像素時脈欄上限 655.35 MHz，超過時截在上限，推得的更新率因而偏低。
// 實體尺寸未知（與 GetDeviceCaps(HORZSIZE)＝0 一致），依 EDID 規格填 0 表示未定義，不編造尺寸。
constexpr std::array<std::uint8_t,128> monitor_edid(std::uint32_t number,std::uint32_t width,std::uint32_t height,std::uint32_t refresh){
    std::array<std::uint8_t,128> edid{};
    const auto put=[&edid](std::size_t at,std::uint64_t value){edid[at]=static_cast<std::uint8_t>(value);};
    constexpr std::array<std::uint8_t,8> signature{0x00,0xff,0xff,0xff,0xff,0xff,0xff,0x00};
    // sRGB 原色與 D65 白點的 10 位元座標編碼，與第 24 位元組的 sRGB 預設旗標一致。
    constexpr std::array<std::uint8_t,10> chromaticity{0xee,0x91,0xa3,0x54,0x4c,0x99,0x26,0x0f,0x50,0x54};
    constexpr std::array<std::uint8_t,13> label{'x','6','4','a','r','m',0x0a,0x20,0x20,0x20,0x20,0x20,0x20};
    std::copy(signature.begin(),signature.end(),edid.begin());
    // XMA 每字母 5 位元（A＝1），大端序；產品碼與序號依顯示器序號區分多台。
    put(8,0x61);put(9,0xa1);put(10,number);put(11,number>>8);
    for(std::size_t at=0;at<4;++at)put(12+at,number>>(8*at));
    // 製造週未指定；製造年與 display_identity::date 相同（2026－1990）。版本 1.4。
    put(17,2026-1990);put(18,1);put(19,4);
    // 數位輸入、每色 8 位元、介面未定義；gamma 2.2；RGB 4:4:4、sRGB 預設、偏好時序含原生格式。
    put(20,0xa0);put(23,120);put(24,0x06);
    std::copy(chromaticity.begin(),chromaticity.end(),edid.begin()+25);
    for(std::size_t at=38;at<54;++at)put(at,1); // 標準時序全部未使用。
    while(width>4095 || height>4095){width=(width+1)/2;height=(height+1)/2;}
    const std::uint32_t rate=std::clamp<std::uint32_t>(refresh?refresh:60,1,500);
    constexpr std::uint32_t hblank=160,hfront=48,hsync=32,vfront=3,vsync=5;
    const auto vblank=vertical_blank_lines(height,rate);
    const std::uint64_t clock=std::clamp<std::uint64_t>((std::uint64_t{width+hblank}*(height+vblank)*rate+5000)/10000,1,65535);
    constexpr std::size_t dtd=54;
    put(dtd,clock);put(dtd+1,clock>>8);
    put(dtd+2,width);put(dtd+3,hblank);put(dtd+4,((width>>8)<<4)|(hblank>>8));
    put(dtd+5,height);put(dtd+6,vblank);put(dtd+7,((height>>8)<<4)|(vblank>>8));
    put(dtd+8,hfront);put(dtd+9,hsync);put(dtd+10,(vfront<<4)|vsync);
    put(dtd+17,0x1a); // 非交錯、數位分離同步、水平正極性、垂直負極性。
    // 監視器名稱描述子；其餘兩個描述子為 dummy（標記 0x10）。
    put(75,0xfc);std::copy(label.begin(),label.end(),edid.begin()+77);
    put(93,0x10);put(111,0x10);
    std::uint32_t sum=0;for(std::size_t at=0;at<127;++at)sum+=edid[at];
    put(127,0U-sum);
    return edid;
}
}
