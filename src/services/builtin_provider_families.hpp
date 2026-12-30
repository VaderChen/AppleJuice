#pragma once
#include <array>
#include <cstdlib>
#include <string_view>

namespace x64arm::detail {
// 整個模組共用同一個 HMODULE，包含完整路徑、名稱與序號匯入。
// 與下方只共用部分匯出實作、仍保有各自 PE 映像的版本家族分開。
inline constexpr std::string_view xaudio_redist="xaudio2_9redist.dll";
inline std::string_view builtin_module_redirect(std::string_view name){
    if(name!=xaudio_redist)return name;
    // 預設由宿主混音。關閉時交回一般搜尋流程載入應用程式自帶的 DLL。
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_BUILTIN_XAUDIO_REDIST");
        return !value || std::string_view(value)!="0";
    }();
    return enabled?"xaudio2_9.dll":name;
}

// 應用程式自帶的升頻元件（FidelityFX、XeSS）：D3D12 升頻改由內建的硬體實作承接，不執行自帶版本的通用運算著色器。
// 回傳承接的內建模組名稱，不攔截時為空。畫面生成專用的元件（framegeneration、libxess_fg）與 D3D11 版不在此列，匯出維持原樣。
inline std::string_view builtin_upscaler_override(std::string_view name){
    const bool fidelityfx=name=="amd_fidelityfx_loader_dx12.dll" || name=="amd_fidelityfx_upscaler_dx12.dll" || name=="amd_fidelityfx_dx12.dll";
    if(!fidelityfx && name!="libxess.dll")return {};
    // X64ARM_BUILTIN_UPSCALER=0 沿用自帶版本，供對照。
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_BUILTIN_UPSCALER");
        return !value || std::string_view(value)!="0";
    }();
    return !enabled?std::string_view{}:fidelityfx?"amd_fidelityfx_loader_dx12.dll":"libxess.dll";
}

// D3DX9 的版本 DLL 共用已實作的匯出 ABI；不載入系統目錄的可再散布二進位。
// 只辨識正式的兩位數 SDK 版本，其他名稱仍交既有載入規則。
constexpr std::string_view builtin_provider_family(std::string_view name){
    if(name.size()==12 && name.starts_with("d3dx9_") && name.ends_with(".dll") &&
       name[6]>='0' && name[6]<='9' && name[7]>='0' && name[7]<='9'){
        const auto version=(name[6]-'0')*10+(name[7]-'0');
        if(version>=24 && version<=43)return "d3dx9_43.dll";
    }
    // FidelityFX API 的三個 DLL（載入器、升頻提供者、3.1.0～3.1.3 的單一 DLL）匯出同一組五個函式，共用內建實作。
    if(name=="amd_fidelityfx_upscaler_dx12.dll" || name=="amd_fidelityfx_dx12.dll")return "amd_fidelityfx_loader_dx12.dll";
    // VC8（msvcp80）與 VC9（msvcp90）的 STL 物件版面相同：basic_string 為 allocator（補齊到指標大小）、16-byte SSO、size、capacity，
    // iostream／locale 物件也相同；兩版共有的匯出名稱（含完整參數型別的修飾名）共用 VC9 實作。只在 VC8 出現的修飾名（如單參數 _Getcat）
    // 與 VC9 名稱不同，不會誤配。VC10 起 allocator 位置改變，不在此列。
    if(name=="msvcp80.dll")return "msvcp90.dll";
    return name;
}
// ImageHlp 的符號／堆疊家族轉送 DbgHelp；憑證等本身的服務仍留在 ImageHlp。
constexpr std::string_view builtin_provider_export_family(std::string_view family,std::string_view symbol){
    // 帶 rethrow 參數的串流成員必須派送至該 DLL 的 terminate 處理函式。
    if(family=="msvcp80.dll" && symbol.ends_with("XH_N@Z") &&
       (symbol.starts_with("?clear@") || symbol.starts_with("?setstate@")) &&
       (symbol.find("@ios_base@std@@")!=symbol.npos || symbol.find("@?$basic_ios@")!=symbol.npos))return family;
    // UV 圖集從 D3DX9_25 加入；_24 沒有這組匯出。
    if(family=="d3dx9_24.dll" && symbol.starts_with("D3DXUVAtlas"))return family;
    // IMT 四種訊號來源從 D3DX9_26 開始提供。
    if((family=="d3dx9_24.dll" || family=="d3dx9_25.dll") && symbol.starts_with("D3DXComputeIMTFrom"))return family;
    // VC10～VC12 把 ConcRT 匯出放在 msvcr100／110／120，並行容器基底放在 msvcp100／110／120；同名匯出的物件版面與 concrt140 相同。
    if((family=="msvcr100.dll" || family=="msvcr110.dll" || family=="msvcr120.dll" || family=="msvcp100.dll" || family=="msvcp110.dll" || family=="msvcp120.dll") &&
       symbol.find("@Concurrency@@")!=symbol.npos && symbol.find("@platform@details@Concurrency@@")==symbol.npos)return "concrt140.dll";
    // Concurrency::details::platform（執行緒識別碼等）在 VC14 移到 msvcp140，不屬 concrt140；由各自的別名對應。
    if(family=="imagehlp.dll"){
        constexpr std::array shared{"EnumerateLoadedModules","EnumerateLoadedModules64",
            "FindDebugInfoFile","FindDebugInfoFileEx","FindExecutableImage","FindExecutableImageEx","FindFileInPath","FindFileInSearchPath",
            "GetTimestampForLoadedLibrary","ImageDirectoryEntryToData","ImageDirectoryEntryToDataEx",
            "ImageNtHeader","ImageRvaToSection","ImageRvaToVa","ImagehlpApiVersion","ImagehlpApiVersionEx",
            "MakeSureDirectoryPathExists","SearchTreeForFile","StackWalk","StackWalk64","UnDecorateSymbolName"};
        if(symbol.starts_with("Sym"))return "dbghelp.dll";
        for(const auto name:shared)if(symbol==name)return "dbghelp.dll";
    }
    return builtin_provider_family(family);
}
static_assert(builtin_provider_family("d3dx9_29.dll")=="d3dx9_43.dll");
static_assert(builtin_provider_family("d3dx9_23.dll")=="d3dx9_23.dll");
static_assert(builtin_provider_family("msvcp80.dll")=="msvcp90.dll" && builtin_provider_family("msvcp100.dll")=="msvcp100.dll");
static_assert(builtin_provider_export_family("imagehlp.dll","ImageAddCertificate")=="imagehlp.dll");
static_assert(builtin_provider_export_family("msvcr120.dll","?GetCurrentThreadId@platform@details@Concurrency@@YAJXZ")=="msvcr120.dll");
}
