#pragma once
#include <algorithm>
#include <iterator>
#include <utility>
#include <string_view>

namespace x64arm {
// 名稱空間以家族、層級與主版本為鍵。相同鍵的修訂版共用宿主，選用合約可無宿主。
struct WindowsApiSetContract {
    std::string_view key, host;
    unsigned revision, flags;
    std::string_view importer{}, alternative{};
};
inline constexpr WindowsApiSetContract windows_api_set_contracts[]{
#include "windows_api_set_contracts.inc"
};

constexpr bool windows_api_set_name(std::string_view name){
    return name.starts_with("api-") || name.starts_with("ext-");
}
constexpr const WindowsApiSetContract* windows_api_set_contract(std::string_view name){
    if(!windows_api_set_name(name) || !name.ends_with(".dll"))return nullptr;
    name.remove_suffix(4);
    const auto dash=name.rfind('-');
    if(dash==name.npos || dash+1==name.size())return nullptr;
    for(const auto digit:name.substr(dash+1))if(digit<'0' || digit>'9')return nullptr;
    const auto key=name.substr(0,dash);
    const auto end=std::end(windows_api_set_contracts);
    const auto found=std::lower_bound(std::begin(windows_api_set_contracts),end,key,
        [](const WindowsApiSetContract& entry,std::string_view wanted){return entry.key<wanted;});
    return found!=end && found->key==key?found:nullptr;
}
// 合約名稱（小寫、含 .dll）去掉版本尾碼後的家族名；不是 "<名>-l<數>-<數>-<數>.dll" 形式時回傳原名。
constexpr std::string_view windows_api_set_family(std::string_view name){
    if(!name.ends_with(".dll"))return name;
    auto stem=name.substr(0,name.size()-4);
    for(int part=0;part<3;++part){
        const auto dash=stem.rfind('-');if(dash==stem.npos || dash+1==stem.size())return name;
        const auto digits=stem.substr(dash+1);
        const bool last=part==2;const auto body=last?digits.substr(1):digits;
        if(last && digits.front()!='l')return name;
        if(body.empty())return name;
        for(const auto c:body)if(c<'0' || c>'9')return name;
        stem=stem.substr(0,dash);
    }
    return stem;
}
constexpr std::string_view windows_api_set_provider(const WindowsApiSetContract& contract,std::string_view importer={}){
    const auto host=!importer.empty() && importer==contract.importer?contract.alternative:contract.host;
    const auto key=contract.key;
    // 專案把部分系統 DLL 拆成幾個服務。例外只套用在對應的原宿主，保留同族其他層級。
    if((host=="kernelbase.dll" || host=="ntdll.dll") && key.starts_with("api-ms-win-core-crt-l"))return "msvcrt.dll";
    if(host=="gdi32full.dll")return "gdi32.dll";
    if(host=="winmmbase.dll")return "winmm.dll";
    if(host=="kernelbase.dll"){
        if(key.starts_with("api-ms-win-security-activedirectoryclient-l"))return "ntdsapi.dll";
        if(key.starts_with("api-ms-win-core-registry-l") || key.starts_with("api-ms-win-core-localregistry-l") ||
           key.starts_with("api-ms-win-security-") || key.starts_with("api-ms-win-eventing-") ||
           key.starts_with("api-ms-win-service-") || key.starts_with("api-ms-win-downlevel-advapi32-l"))return "advapi32.dll";
        if(key.starts_with("api-ms-win-core-version-l") || key.starts_with("api-ms-win-core-versionansi-l") ||
           key.starts_with("api-ms-win-downlevel-version-l"))return "version.dll";
        if(key.starts_with("api-ms-win-core-path-l"))return "pathcch.dll";
        if(key.starts_with("api-ms-win-core-shlwapi-") || key.starts_with("api-ms-win-core-url-l") ||
           key.starts_with("api-ms-win-downlevel-shlwapi-l"))return "shlwapi.dll";
        if(key.starts_with("api-ms-win-core-commandlinetoargv-l") || key.starts_with("api-ms-win-shell-shellcom-l"))return "shell32.dll";
        if(key.starts_with("api-ms-win-downlevel-user32-l"))return "user32.dll";
        if(key.starts_with("api-ms-win-downlevel-normaliz-l"))return "normaliz.dll";
        return "kernel32.dll";
    }
    if(host=="kernel32.dll" && key.starts_with("api-ms-win-mm-time-l"))return "winmm.dll";
    if(host=="combase.dll" && (key.starts_with("api-ms-win-core-com-l") ||
       key.starts_with("api-ms-win-core-com-private-l") || key.starts_with("api-ms-win-core-com-midlproxystub-l") ||
       key.starts_with("api-ms-win-downlevel-ole32-l")))return "ole32.dll";
    if(host=="shcore.dll" && key.starts_with("api-ms-win-downlevel-shell32-l"))return "shell32.dll";
    if(host=="kernel.appcore.dll" && key.starts_with("api-ms-win-appmodel-runtime-l"))return "kernel32.dll";
    if(host=="sechost.dll" && (key.starts_with("api-ms-win-service-") ||
       key.starts_with("api-ms-win-downlevel-advapi32-l")))return "advapi32.dll";
    return host;
}
constexpr std::string_view windows_api_set_host(std::string_view name,std::string_view importer={}){
    if(name=="kernelbase.dll")return "kernel32.dll";
    // VC++ 執行階段的 Store 版名稱（*_app.dll）與桌面版匯出相同，轉到同一份內建實作。
    constexpr std::pair<std::string_view,std::string_view> store_runtimes[]{
        {"vcruntime140_app.dll","vcruntime140.dll"},{"vcruntime140_1_app.dll","vcruntime140_1.dll"},{"msvcp140_app.dll","msvcp140.dll"},
        {"msvcp140_1_app.dll","msvcp140_1.dll"},{"msvcp140_2_app.dll","msvcp140_2.dll"},{"msvcp140_atomic_wait_app.dll","msvcp140_atomic_wait.dll"},
        {"msvcp140_codecvt_ids_app.dll","msvcp140_codecvt_ids.dll"},{"concrt140_app.dll","concrt140.dll"}};
    for(const auto& [store,desktop]:store_runtimes)if(name==store)return desktop;
    const auto* contract=windows_api_set_contract(name);
    if(!contract)return name;
    const auto host=windows_api_set_provider(*contract,importer);
    return host.empty()?name:host;
}
// 模組層（HMODULE、匯出表、PEB 模組串列）的宿主。kernelbase.dll 與 kernel32.dll 共用函式實作，但和 Windows 一樣是兩個模組：
// 有程式會走訪 PEB 串列找它，或比對兩者的基址與匯出表。
constexpr std::string_view windows_module_host(std::string_view name){return name=="kernelbase.dll"?name:windows_api_set_host(name);}
// 家族拆解的編譯期契約：版本尾碼、kernelbase 拆解、前綴子合約與未列出合約。
static_assert(windows_api_set_family("api-ms-win-core-registry-l1-1-0.dll")=="api-ms-win-core-registry");
static_assert(windows_api_set_family("ucrtbase.dll")=="ucrtbase.dll");
static_assert(windows_api_set_host("api-ms-win-core-registry-l1-1-0.dll")=="advapi32.dll");
static_assert(windows_api_set_host("api-ms-win-core-version-l1-1-1.dll")=="version.dll");
static_assert(windows_api_set_host("api-ms-win-core-com-l1-1-0.dll")=="ole32.dll");
static_assert(windows_api_set_host("api-ms-win-core-winrt-string-l1-1-0.dll")=="combase.dll");
static_assert(windows_api_set_host("api-ms-win-security-lsalookup-ansi-l2-1-0.dll")=="advapi32.dll");
static_assert(windows_api_set_host("api-ms-win-core-synch-l1-2-0.dll")=="kernel32.dll");
static_assert(windows_api_set_host("api-ms-win-mm-time-l1-1-0.dll")=="winmm.dll");
static_assert(windows_api_set_host("api-ms-win-gaming-tcui-l1-1-4.dll")=="gamingtcui.dll");
static_assert(windows_api_set_host("ext-ms-win-ntuser-powermanagement-l1-1-0.dll")=="user32.dll");
static_assert(windows_api_set_host("ext-ms-win-wer-reporting-l1-1-0.dll")=="wer.dll");
static_assert(windows_api_set_host("api-ms-win-crt-runtime-l1-1-0.dll")=="ucrtbase.dll");
static_assert(windows_api_set_host("api-ms-win-crt-private-l1-1-0.dll")=="ucrtbase.dll");
static_assert(windows_api_set_host("api-ms-win-crt-unknown-l1-1-0.dll")=="api-ms-win-crt-unknown-l1-1-0.dll");
static_assert(windows_api_set_host("ext-ms-win-dxcore-l1-1-0.dll")=="dxcore.dll");
static_assert(windows_api_set_host("ext-ms-win-dx-d3dkmt-dxcore-l1-1-3.dll")=="dxcore.dll");
static_assert(windows_api_set_host("ext-ms-win-dx-d3dkmt-gdi-l1-1-0.dll")=="gdi32.dll");
static_assert(windows_api_set_host("ext-ms-win-dx-unknown-l1-1-0.dll")=="ext-ms-win-dx-unknown-l1-1-0.dll");
static_assert(windows_api_set_host("vcruntime140_app.dll")=="vcruntime140.dll" && windows_api_set_host("msvcp140_app.dll")=="msvcp140.dll");
static_assert(windows_api_set_host("api-ms-win-core-apiquery-l1-1-99.dll")=="ntdll.dll");
static_assert(windows_api_set_host("api-ms-win-core-apiquery-l2-1-0.dll")=="kernel32.dll");
static_assert(windows_api_set_host("api-ms-win-core-com-l2-1-0.dll")=="coml2.dll");
static_assert(windows_api_set_host("api-ms-win-core-file-fromapp-l1-1-0.dll")=="windows.storage.onecore.dll");
static_assert(windows_api_set_host("ext-ms-win-kernel32-errorhandling-l1-1-0.dll","kernel32.dll")=="faultrep.dll");
static_assert(windows_api_set_contract("ext-ms-mf-pal-l2-1-0.dll")->host.empty());
static_assert(!windows_api_set_contract("api-ms-win-core-apiquery-l1-3-0.dll"));
static_assert(!windows_api_set_contract("api-ms-win-core-apiquery-l1-1-.dll"));
}
