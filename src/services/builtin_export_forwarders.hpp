#pragma once
#include <algorithm>
#include "msvcp_standard_outputs.hpp"
#include "msvcp_position_cells.hpp"
#include "msvcp_fiopen.hpp"

#include "builtin_crt_forwarded_exports.hpp"
#include "builtin_numbered_exports.hpp"
#include "msvcp_locimp_facet.hpp"
#include "msvcp_classic_locale.hpp"

namespace x64arm::detail {

#include "builtin_d3dx10_forwarded_names.inc"
#include "builtin_unicows_forwarded_names.inc"
#include "builtin_updspapi_forwarded_names.inc"
#include "builtin_mscat32_forwarded_names.inc"
#include "builtin_comctl_string_forwarded_names.inc"

// WMI 的傳統事件追蹤入口與 Advapi32 共用 logger、提供者、消費者及客體回呼。
inline constexpr ForwardedExportName wmi_trace_names[]{
    {"CloseTrace",3},
    {"ControlTraceA",3},
    {"ControlTraceW",3},
    {"CreateTraceInstanceId",3},
    {"EnableTrace",3},
    {"GetTraceEnableFlags",3},
    {"GetTraceEnableLevel",3},
    {"GetTraceLoggerHandle",3},
    {"OpenTraceA",3},
    {"OpenTraceW",3},
    {"ProcessTrace",3},
    {"QueryAllTracesA",3},
    {"QueryAllTracesW",3},
    {"RegisterTraceGuidsA",3},
    {"RegisterTraceGuidsW",3},
    {"RemoveTraceCallback",3},
    {"SetTraceCallback",3},
    {"StartTraceA",3},
    {"StartTraceW",3},
    {"TraceEvent",3},
    {"TraceEventInstance",3},
    {"UnregisterTraceGuids",3},
};
inline constexpr ForwardedExports wmi_trace_forwarders[]{
    {"wmi.dll","advapi32.dll",wmi_trace_names}
};

// URLMon 的私有序號沿用 Propsys 的公開屬性轉換。
inline constexpr ForwardedExportName urlmon_property_names[]{
    {"#328",3,"VariantCompare"},{"#329",3,"VariantToGUID"},{"#331",3,"InitPropVariantFromBuffer"},
    {"#335",3,"InitVariantFromBuffer"},{"#350",3,"PropVariantToGUID"},{"#362",3,"InitVariantFromGUIDAsString"},
    {"#363",3,"InitVariantFromResource"},{"#387",3,"VariantToUInt32WithDefault"}
};
inline constexpr ForwardedExports urlmon_property_forwarders[]{
    {"urlmon.dll","propsys.dll",urlmon_property_names}
};

// CryptDll 的 MD5 與 Advapi32 共用呼叫端提供的摘要狀態。
inline constexpr ForwardedExportName cryptdll_digest_names[]{
    {"MD5Final",3},{"MD5Init",3},{"MD5Update",3}
};
inline constexpr ForwardedExports cryptdll_forwarders[]{
    {"cryptdll.dll","advapi32.dll",cryptdll_digest_names}
};

inline constexpr ForwardedExportName rich_edit_text_iids[]{
    {"IID_ITextHost",3},{"IID_ITextHost2",3},{"IID_ITextServices",3}
};
inline constexpr ForwardedExports rich_edit_forwarders[]{
    {"msftedit.dll","riched20.dll",rich_edit_text_iids}
};

// coremessaging.dll 的 CreateDispatcherQueueController 與 Windows.System.DispatcherQueue 共用 WinRT 系統客體的佇列實作。
inline constexpr ForwardedExportName coremessaging_names[]{{"CreateDispatcherQueueController",3}};
inline constexpr ForwardedExports coremessaging_forwarders[]{
    {"coremessaging.dll","applejuice-winrt-system.dll",coremessaging_names}
};
// d3d11.dll 把 DXGI 裝置／表面包成 WinRT 物件的入口，由 WinRT 系統客體提供。
inline constexpr ForwardedExportName d3d11_winrt_names[]{
    {"CreateDirect3D11DeviceFromDXGIDevice",3},{"CreateDirect3D11SurfaceFromDXGISurface",3}
};
inline constexpr ForwardedExports d3d11_winrt_forwarders[]{
    {"d3d11.dll","applejuice-winrt-system.dll",d3d11_winrt_names}
};

// VC14 主 DLL 原有的 char16_t／char32_t + char 相容名稱，與 codecvt 輔助 DLL 共用同一份可寫 id。
inline constexpr ForwardedExportName codecvt_char_ids[]{
    {"?id@?$codecvt@_SDU_Mbstatet@@@std@@2V0locale@2@A",3},
    {"?id@?$codecvt@_UDU_Mbstatet@@@std@@2V0locale@2@A",3}
};
// 混合模式 CRT 依版本轉回原生 DLL，共用相同的 facet 識別碼、鎖及物件。
inline constexpr ForwardedExportName managed_attachment_names[]{
    {"?_Nomemory@std@@YAXXZ",3},
    {msvcp_position_cells::bad_offset.getter32,1},{msvcp_position_cells::bad_offset.getter64,2},
    {msvcp_position_cells::position_zero.getter32,1},{msvcp_position_cells::position_zero.getter64,2},
    {msvcp_standard_outputs::sync_getter(true),1},{msvcp_standard_outputs::sync_getter(false),2},
    {"?_Init_cnt_func@Init@ios_base@std@@CAAAHXZ",1},{"?_Init_cnt_func@Init@ios_base@std@@CAAEAHXZ",2},
    {"?_Init_ctor@Init@ios_base@std@@CAXPAV123@@Z",1},{"?_Init_ctor@Init@ios_base@std@@CAXPEAV123@@Z",2},
    {"?_Init_dtor@Init@ios_base@std@@CAXPAV123@@Z",1},{"?_Init_dtor@Init@ios_base@std@@CAXPEAV123@@Z",2},
    {"?_Ios_base_dtor@ios_base@std@@CAXPAV12@@Z",1},{"?_Ios_base_dtor@ios_base@std@@CAXPEAV12@@Z",2},
    {"?_Addstd@ios_base@std@@SAXPAV12@@Z",1},{"?_Addstd@ios_base@std@@SAXPEAV12@@Z",2},
    {"?_Index_func@ios_base@std@@CAAAHXZ",1},{"?_Index_func@ios_base@std@@CAAEAHXZ",2},
#define FACET_ID(tag,scope) {"?_Id_func@?$" scope "@std@@SAAAVid@locale@2@XZ",1}, \
                             {"?_Id_func@?$" scope "@std@@SAAEAVid@locale@2@XZ",2},
#include "msvcp_legacy_facet_ids.inc"
#undef FACET_ID
    {msvcp_locimp::attachments[1].win32,1},{msvcp_locimp::attachments[1].win64,2}};
inline constexpr auto managed_facet_names=[]{
    constexpr auto count=[]{
        std::size_t n=std::size(managed_attachment_names)+2*(msvcp_standard_outputs::outputs.size()+std::size(msvcp_fiopen::shared));
        for(const auto& e:msvcp_classic::entries)if(e.managed)n+=e.win32==e.win64?1:2;
        return n;
    }();
    std::array<ForwardedExportName,count> names{};
    auto at=std::copy(std::begin(managed_attachment_names),std::end(managed_attachment_names),names.begin());
    for(const auto& entry:msvcp_fiopen::shared){
        *at++={entry.win32,1};
        *at++={entry.win64,2};
    }
    for(const auto& stream:msvcp_standard_outputs::outputs){
        *at++={stream.getter32,1};
        *at++={stream.getter64,2};
    }
    for(const auto& e:msvcp_classic::entries)if(e.managed){
        *at++={e.win32,e.win32==e.win64?3U:1U};
        if(e.win32!=e.win64)*at++={e.win64,2U};
    }
    std::ranges::sort(names,{},&ForwardedExportName::name);
    return names;
}();
inline constexpr ForwardedExportName managed_copy_body[]{
    {msvcp_classic::copy_body.win32,1},{msvcp_classic::copy_body.win64,2}};
inline constexpr ForwardedExportName managed_conversion[]{
    {"?_Mbrtowc@@YAHPAGPBDIPAHPBU_Cvtvec@@@Z",1,"_Mbrtowc"},
    {"?_Mbrtowc@@YAHPA_WPBDIPAHPBU_Cvtvec@@@Z",1,"_Mbrtowc"},
    {"?_Mbrtowc@@YAHPEAGPEBD_KPEAHPEBU_Cvtvec@@@Z",2,"_Mbrtowc"},
    {"?_Mbrtowc@@YAHPEA_WPEBD_KPEAHPEBU_Cvtvec@@@Z",2,"_Mbrtowc"},
    {"?_Wcrtomb@@YAHPADGPAHPBU_Cvtvec@@@Z",1,"_Wcrtomb"},
    {"?_Wcrtomb@@YAHPAD_WPAHPBU_Cvtvec@@@Z",1,"_Wcrtomb"},
    {"?_Wcrtomb@@YAHPEADGPEAHPEBU_Cvtvec@@@Z",2,"_Wcrtomb"},
    {"?_Wcrtomb@@YAHPEAD_WPEAHPEBU_Cvtvec@@@Z",2,"_Wcrtomb"},
    {"?__Wcrtomb_lk@@YAHPAD_WPAHPBU_Cvtvec@@@Z",1,"__Wcrtomb_lk"},
    {"?__Wcrtomb_lk@@YAHPEAD_WPEAHPEBU_Cvtvec@@@Z",2,"__Wcrtomb_lk"},
};
inline constexpr ForwardedExportName managed_ctype[]{
    {"?_Getwctype@@YAFGPBU_Ctypevec@@@Z",1,"_Getwctype"},
    {"?_Getwctype@@YAFGPEBU_Ctypevec@@@Z",2,"_Getwctype"},
    {"?_Getwctype@@YAF_WPBU_Ctypevec@@@Z",1,"_Getwctype"},
    {"?_Getwctype@@YAF_WPEBU_Ctypevec@@@Z",2,"_Getwctype"},
    {"?_Getwctypes@@YAPBGPBG0PAFPBU_Ctypevec@@@Z",1,"_Getwctypes"},
    {"?_Getwctypes@@YAPB_WPB_W0PAFPBU_Ctypevec@@@Z",1,"_Getwctypes"},
    {"?_Getwctypes@@YAPEBGPEBG0PEAFPEBU_Ctypevec@@@Z",2,"_Getwctypes"},
    {"?_Getwctypes@@YAPEB_WPEB_W0PEAFPEBU_Ctypevec@@@Z",2,"_Getwctypes"},
    {"?_Tolower@@YAHHPBU_Ctypevec@@@Z",1,"_Tolower"},
    {"?_Tolower@@YAHHPEBU_Ctypevec@@@Z",2,"_Tolower"},
    {"?_Toupper@@YAHHPBU_Ctypevec@@@Z",1,"_Toupper"},
    {"?_Toupper@@YAHHPEBU_Ctypevec@@@Z",2,"_Toupper"},
    {"?_Towlower@@YAGGPBU_Ctypevec@@@Z",1,"_Towlower"},
    {"?_Towlower@@YAGGPEBU_Ctypevec@@@Z",2,"_Towlower"},
    {"?_Towlower@@YA_W_WPBU_Ctypevec@@@Z",1,"_Towlower"},
    {"?_Towlower@@YA_W_WPEBU_Ctypevec@@@Z",2,"_Towlower"},
    {"?_Towupper@@YAGGPBU_Ctypevec@@@Z",1,"_Towupper"},
    {"?_Towupper@@YAGGPEBU_Ctypevec@@@Z",2,"_Towupper"},
    {"?_Towupper@@YA_W_WPBU_Ctypevec@@@Z",1,"_Towupper"},
    {"?_Towupper@@YA_W_WPEBU_Ctypevec@@@Z",2,"_Towupper"},
};
inline constexpr ForwardedExportName managed_collation[]{
    {"?_Strcoll@@YAHPBD000PBU_Collvec@@@Z",1,"_Strcoll"},
    {"?_Strcoll@@YAHPEBD000PEBU_Collvec@@@Z",2,"_Strcoll"},
    {"?_Strxfrm@@YAIPAD0PBD1PBU_Collvec@@@Z",1,"_Strxfrm"},
    {"?_Strxfrm@@YA_KPEAD0PEBD1PEBU_Collvec@@@Z",2,"_Strxfrm"},
    {"?_Wcscoll@@YAHPBG000PBU_Collvec@@@Z",1,"_Wcscoll"},
    {"?_Wcscoll@@YAHPB_W000PBU_Collvec@@@Z",1,"_Wcscoll"},
    {"?_Wcscoll@@YAHPEBG000PEBU_Collvec@@@Z",2,"_Wcscoll"},
    {"?_Wcscoll@@YAHPEB_W000PEBU_Collvec@@@Z",2,"_Wcscoll"},
    {"?_Wcsxfrm@@YAIPAG0PBG1PBU_Collvec@@@Z",1,"_Wcsxfrm"},
    {"?_Wcsxfrm@@YAIPA_W0PB_W1PBU_Collvec@@@Z",1,"_Wcsxfrm"},
    {"?_Wcsxfrm@@YA_KPEAG0PEBG1PEBU_Collvec@@@Z",2,"_Wcsxfrm"},
    {"?_Wcsxfrm@@YA_KPEA_W0PEB_W1PEBU_Collvec@@@Z",2,"_Wcsxfrm"},
};
// VC8 混合模式的浮點輔助函式以 cdecl 進入同版原生 STL。
// Windows 的 long double 與 double 同寬；保留各自的修飾名稱及指標 ABI。
inline constexpr ForwardedExportName managed_xmath[]{
    {"?_Cosh@@YANNN@Z",3,"_Cosh"},
    {"?_Exp@@YAFPANNF@Z",1,"_Exp"},
    {"?_Exp@@YAFPEANNF@Z",2,"_Exp"},
    {"?_FCosh@@YAMMM@Z",3,"_FCosh"},
    {"?_FExp@@YAFPAMMF@Z",1,"_FExp"},
    {"?_FExp@@YAFPEAMMF@Z",2,"_FExp"},
    {"?_FSinh@@YAMMM@Z",3,"_FSinh"},
    {"?_LCosh@@YAOOO@Z",3,"_LCosh"},
    {"?_LExp@@YAFPAOOF@Z",1,"_LExp"},
    {"?_LExp@@YAFPEAOOF@Z",2,"_LExp"},
    {"?_LSinh@@YAOOO@Z",3,"_LSinh"},
    {"?_Sinh@@YANNN@Z",3,"_Sinh"},
};
inline constexpr ForwardedExportName managed_wide_properties[]{{"towctrans",3},{"wctrans",3},{"wctype",3}};
inline constexpr ForwardedExportName managed_uncaught[]{{"?_uncaught_exception_m@std@@YA_NXZ",3,"__uncaught_exception"}};
inline constexpr ForwardedExports managed_facet_forwarders[]{
    {"msvcm80.dll","msvcr80.dll",managed_uncaught},
    {"msvcm80.dll","msvcp80.dll",managed_wide_properties},
    {"msvcm80.dll","msvcp80.dll",managed_xmath},
    {"msvcm80.dll","msvcp80.dll",managed_ctype},
    {"msvcm80.dll","msvcp80.dll",managed_conversion},
    {"msvcm80.dll","msvcp80.dll",managed_collation},
    {"msvcm80.dll","msvcp80.dll",managed_copy_body},
    {"msvcm80.dll","msvcp80.dll",managed_facet_names},
    {"msvcm90.dll","msvcr90.dll",managed_uncaught},
    {"msvcm90.dll","msvcp90.dll",managed_wide_properties},
    {"msvcm90.dll","msvcp90.dll",managed_conversion},{"msvcm90.dll","msvcp90.dll",managed_facet_names}};
inline constexpr ForwardedExports codecvt_id_forwarders[]{
    {"msvcp140.dll","msvcp140_codecvt_ids.dll",codecvt_char_ids}
};
inline constexpr auto olepro_object_names=[]{
    std::array<ForwardedExportName,std::size(olepro_objects)> names{};
    for(std::size_t i=0;i<names.size();++i)names[i]={olepro_objects[i].name,3};
    return names;
}();
inline constexpr ForwardedExports olepro_forwarders[]{
    {"olepro32.dll","oleaut32.dll",olepro_object_names}
};

// 套件目錄、配置的緩衝區與認證 handle 在 SSPI 各匯入模組間共用。
inline constexpr ForwardedExportName sspi_package_credentials[]{
    {"AcquireCredentialsHandleA",3},{"AcquireCredentialsHandleW",3},
    {"EnumerateSecurityPackagesA",3},{"EnumerateSecurityPackagesW",3},
    {"FreeContextBuffer",3},{"FreeCredentialsHandle",3},
    {"InitSecurityInterfaceA",3},{"InitSecurityInterfaceW",3},
    {"QuerySecurityPackageInfoA",3},{"QuerySecurityPackageInfoW",3}
};
inline constexpr ForwardedExportName sspi_credential_attributes[]{
    {"ChangeAccountPasswordA",3},{"ChangeAccountPasswordW",3},{"QueryCredentialsAttributesA",3},{"QueryCredentialsAttributesW",3},
    {"SetCredentialsAttributesA",3},{"SetCredentialsAttributesW",3}
};
// 安全性內容的模擬／簽章與套件管理、內容匯出入；schannel 只轉送前者。
inline constexpr ForwardedExportName sspi_context_tokens[]{
    {"ImpersonateSecurityContext",3},{"MakeSignature",3},{"RevertSecurityContext",3},{"VerifySignature",3}
};
inline constexpr ForwardedExportName sspi_package_admin[]{
    {"AddSecurityPackageA",3},{"AddSecurityPackageW",3},{"DeleteSecurityPackageA",3},{"DeleteSecurityPackageW",3},
    {"ExportSecurityContext",3},{"ImportSecurityContextA",3},{"ImportSecurityContextW",3},{"QuerySecurityContextToken",3}
};
inline constexpr ForwardedExports sspi_credential_forwarders[]{
    {"schannel.dll","secur32.dll",sspi_package_credentials},
    {"schannel.dll","secur32.dll",sspi_context_tokens},
    {"security.dll","secur32.dll",sspi_package_credentials},
    {"security.dll","secur32.dll",sspi_credential_attributes},
    {"security.dll","secur32.dll",sspi_context_tokens},
    {"security.dll","secur32.dll",sspi_package_admin},
    {"sspicli.dll","secur32.dll",sspi_package_credentials},
    {"sspicli.dll","secur32.dll",sspi_credential_attributes}
};

// VC8～VC12 共用相同的 cdecl 契約。鎖與臨界區段使用客體持有的物件，計時使用程序的 QPC 時鐘。
inline constexpr auto vcomp_shared_names=[]{
    auto names=std::to_array<ForwardedExportName>({
#define VCOMP(name,args,wide) {#name,3},
#include "vcomp_atomic_exports.inc"
#include "vcomp_reduction_exports.inc"
#include "vcomp_critsect_exports.inc"
#include "vcomp_lock_exports.inc"
#undef VCOMP
        {"omp_get_wtime",3},{"omp_get_wtick",3},
    });
    std::ranges::sort(names,{},&ForwardedExportName::name);
    return names;
}();
inline constexpr ForwardedExports vcomp_legacy_forwarders[]{
    {"vcomp.dll","vcomp140.dll",vcomp_shared_names},
    {"vcomp100.dll","vcomp140.dll",vcomp_shared_names},
    {"vcomp110.dll","vcomp140.dll",vcomp_shared_names},
    {"vcomp120.dll","vcomp140.dll",vcomp_shared_names},
    {"vcomp90.dll","vcomp140.dll",vcomp_shared_names}
};
static_assert(std::ranges::is_sorted(vcomp_shared_names,{},&ForwardedExportName::name));
static_assert(std::ranges::is_sorted(vcomp_legacy_forwarders,{},&ForwardedExports::source));

// 這些舊 Shell 入口只以序號公開。PE 與匯入解析共用同一組目的函式。
inline constexpr ForwardedExportName shell_dialog_forwarders[]{
    {"#108",3,"MessageBoxIndirectW"},{"#340",3,"MessageBoxW"}
};
inline constexpr ForwardedExportName shell_gdi_forwarders[]{
    {"#304",3,"CreateMetaFileW"},{"#543",3,"CreateColorSpaceW"}
};
inline constexpr ForwardedExportName shell_process_forwarders[]{{"#369",3,"CreateProcessW"}};
inline constexpr ForwardedExportName shell_message_box_ordinals[]{
    {"#182",3,"ShellMessageBoxW"},{"#183",3,"ShellMessageBoxA"}
};
// 預設資料夾檢視（DefView）與搜尋子選單在 Shell Link 客體元件中實作；序號與名稱都轉送。
inline constexpr ForwardedExportName shell_view_names[]{
    {"#149",3,"SHFind_InitMenuPopup"},{"#174",3,"SHCreateShellFolderViewEx"},{"#256",3,"SHCreateShellFolderView"},
    {"#73",3,"SHShellFolderView_Message"},{"SHCreateShellFolderView",3},{"SHCreateShellFolderViewEx",3},
    {"SHFind_InitMenuPopup",3},{"SHShellFolderView_Message",3}
};
// Windows.Storage 的 Shell 入口共用 Shell32 的權杖、原則、圖示快取與檔案總管狀態。
inline constexpr ForwardedExportName storage_shell_names[]{
    {"#100",3,"SHRestricted"},{"#680",3,"IsUserAnAdmin"},{"IsUserAnAdmin",3},
    {"SHAssocEnumHandlers",3},{"SHAssocEnumHandlersForProtocolByApplication",3},{"SHCreateAssociationRegistration",3},
    {"SHFindFiles",3},{"SHGetStockIconInfo",3},{"SHHandleUpdateImage",3},
    {"SHOpenFolderAndSelectItems",3},{"SHResolveLibrary",3},{"SHRestricted",3},{"SHSetLocalizedName",3},
    {"SHSetTemporaryPropertyForItem",3},{"SHUpdateImageA",3},{"SHUpdateImageW",3},
    {"ShellExecuteA",3},{"ShellExecuteExW",3},{"ShellExecuteW",3}
};
inline constexpr ForwardedExports shell_forwarders[]{
    {"shell32.dll","applejuice-shell-link.dll",shell_view_names},
    {"shell32.dll","shlwapi.dll",shell_message_box_ordinals},
    {"shlwapi.dll","user32.dll",shell_dialog_forwarders},
    {"shlwapi.dll","gdi32.dll",shell_gdi_forwarders},
    {"shlwapi.dll","kernel32.dll",shell_process_forwarders},
    {"windows.storage.dll","shell32.dll",storage_shell_names}
};
static_assert(std::ranges::is_sorted(shell_dialog_forwarders,{},&ForwardedExportName::name));
static_assert(std::ranges::is_sorted(shell_gdi_forwarders,{},&ForwardedExportName::name));
static_assert(std::ranges::is_sorted(storage_shell_names,{},&ForwardedExportName::name));
static_assert(std::ranges::is_sorted(shell_forwarders,{},&ForwardedExports::source));

// 計數字串沿用 RTL 的客體欄位配置及呼叫慣例。NdisInitializeString 複製
// 並配置 Unicode 緩衝區，另外兩個 Init 入口只建立指向來源的描述元。
inline constexpr ForwardedExportName ndis_string_names[]{
    {"NdisCompareAnsiString",3,"RtlCompareString"},
    {"NdisCompareUnicodeString",3,"RtlCompareUnicodeString"},
    {"NdisEqualString",3,"RtlEqualUnicodeString"},
    {"NdisInitAnsiString",3,"RtlInitString"},
    {"NdisInitUnicodeString",3,"RtlInitUnicodeString"},
    {"NdisInitializeString",3,"RtlCreateUnicodeStringFromAsciiz"}
};
static_assert(std::ranges::is_sorted(ndis_string_names,{},&ForwardedExportName::name));
inline constexpr ForwardedExportName netp_rtl_names[]{
    {"NetpDeleteSecurityObject",3,"RtlDeleteSecurityObject"},
    {"NetpInitOemString",3,"RtlInitAnsiString"}
};
inline constexpr ForwardedExportName win32s_status_names[]{
    {"#30",1,"RtlNtStatusToDosError"},{"_RtlNtStatusToDosError",1,"RtlNtStatusToDosError"}
};
inline constexpr ForwardedExportName pcap_error_names[]{{"pcap_strerror",3,"strerror"}};
inline constexpr ForwardedExportName pcap_catalog_names[]{
#define PCAP_EXPORT(name) {#name,3},
#include "pcap_catalog_exports.inc"
#undef PCAP_EXPORT
};
static_assert(std::ranges::is_sorted(pcap_catalog_names,{},&ForwardedExportName::name));
inline constexpr ForwardedExportName sdb_codec_names[]{
#define SDB_CODEC(name,bytes) {#name,3},
#include "sdb_codec_exports.inc"
#undef SDB_CODEC
};
static_assert(std::ranges::is_sorted(sdb_codec_names,{},&ForwardedExportName::name));
inline constexpr ForwardedExports driver_string_forwarders[]{
    {"apphelp.dll","applejuice-sdb-codec.dll",sdb_codec_names},
    {"ndis.sys","ntdll.dll",ndis_string_names},
    {"netapi32.dll","ntdll.dll",netp_rtl_names},
    {"w32skrnl.dll","ntdll.dll",win32s_status_names},
    {"wpcap.dll","applejuice-pcap.dll",pcap_catalog_names},
    {"wpcap.dll","msvcrt.dll",pcap_error_names}
};
static_assert(std::ranges::is_sorted(netp_rtl_names,{},&ForwardedExportName::name));
static_assert(std::ranges::is_sorted(driver_string_forwarders,{},&ForwardedExports::source));

inline constexpr ForwardedExportName server_query_names[]{
    {"NetFileEnum",3},{"NetRemoteTOD",3},{"NetServerDiskEnum",3},{"NetServerGetInfo",3},{"NetSessionEnum",3},
    {"NetShareAdd",3},{"NetShareDel",3},{"NetShareDelEx",3},{"NetShareEnum",3},{"NetShareGetInfo",3}
};
static_assert(std::ranges::is_sorted(server_query_names,{},&ForwardedExportName::name));
inline constexpr ForwardedExportName domain_role_names[]{
    {"DsRoleFreeMemory",3},{"DsRoleGetPrimaryDomainInformation",3}
};
inline constexpr ForwardedExportName net_buffer_names[]{
    {"NetApiBufferAllocate",3},{"NetApiBufferFree",3},{"NetApiBufferReallocate",3},
    {"NetApiBufferSize",3},{"NetapipBufferAllocate",3}
};
inline constexpr ForwardedExportName workstation_query_names[]{
    {"NetAddAlternateComputerName",3},{"NetEnumerateComputerNames",3},{"NetGetJoinInformation",3},{"NetGetJoinableOUs",3},{"NetJoinDomain",3},
    {"NetRemoveAlternateComputerName",3},{"NetRenameMachineInDomain",3},{"NetSetPrimaryComputerName",3},{"NetUnjoinDomain",3},{"NetUseAdd",3},
    {"NetUseDel",3},{"NetUseEnum",3},{"NetUseGetInfo",3},{"NetValidateName",3},{"NetWkstaGetInfo",3},
    {"NetWkstaSetInfo",3},{"NetWkstaTransportAdd",3},{"NetWkstaTransportDel",3},{"NetWkstaTransportEnum",3},{"NetWkstaUserEnum",3},
    {"NetWkstaUserGetInfo",3},{"NetWkstaUserSetInfo",3}
};
static_assert(std::ranges::is_sorted(workstation_query_names,{},&ForwardedExportName::name));
// 這些入口共用同一個客體配置器及虛擬電腦的網域狀態。
inline constexpr ForwardedExports net_management_forwarders[]{
    {"dsrole.dll","netapi32.dll",domain_role_names},
    {"netutils.dll","netapi32.dll",net_buffer_names},
    {"srvcli.dll","netapi32.dll",server_query_names},
    {"wkscli.dll","netapi32.dll",workstation_query_names}
};
static_assert(std::ranges::is_sorted(domain_role_names,{},&ForwardedExportName::name));
static_assert(std::ranges::is_sorted(net_buffer_names,{},&ForwardedExportName::name));
static_assert(std::ranges::is_sorted(net_management_forwarders,{},&ForwardedExports::source));
inline constexpr ForwardedExportName icmp_query_names[]{
    {"IcmpCloseHandle",3},{"IcmpCreateFile",3},{"IcmpParseReplies",3},{"IcmpSendEcho",3},{"IcmpSendEcho2",3}
};
static_assert(std::ranges::is_sorted(icmp_query_names,{},&ForwardedExportName::name));
inline constexpr ForwardedExports icmp_query_forwarders[]{{"icmp.dll","iphlpapi.dll",icmp_query_names}};
// 兩代核心 CNG 模組共用既有密碼服務與控制代碼。開啟提供者及列舉實作
// 須辨識核心模式，因此由 cng.sys 承接，ksecdd.sys 再轉送至同一入口。
inline constexpr ForwardedExportName kernel_cng_shared_names[]{
    {"BCryptCloseAlgorithmProvider",3},
    {"BCryptCreateHash",3},
    {"BCryptDecrypt",3},
    {"BCryptDeriveKey",3},
    {"BCryptDeriveKeyCapi",3},
    {"BCryptDeriveKeyPBKDF2",3},
    {"BCryptDestroyHash",3},
    {"BCryptDestroyKey",3},
    {"BCryptDestroySecret",3},
    {"BCryptDuplicateHash",3},
    {"BCryptDuplicateKey",3},
    {"BCryptEncrypt",3},
    {"BCryptEnumAlgorithms",3},
    {"BCryptExportKey",3},
    {"BCryptFinalizeKeyPair",3},
    {"BCryptFinishHash",3},
    {"BCryptFreeBuffer",3},
    {"BCryptGenRandom",3},
    {"BCryptGenerateKeyPair",3},
    {"BCryptGenerateSymmetricKey",3},
    {"BCryptGetFipsAlgorithmMode",3},
    {"BCryptGetProperty",3},
    {"BCryptHashData",3},
    {"BCryptImportKey",3},
    {"BCryptImportKeyPair",3},
    {"BCryptKeyDerivation",3},
    {"BCryptResolveProviders",3},
    {"BCryptSecretAgreement",3},
    {"BCryptSetProperty",3},
    {"BCryptSignHash",3},
    {"BCryptVerifySignature",3},
};
static_assert(std::ranges::is_sorted(kernel_cng_shared_names,{},&ForwardedExportName::name));
inline constexpr ForwardedExportName kernel_cng_modern_names[]{
    {"BCryptAddContextFunctionProvider",3},
    {"BCryptCreateMultiHash",3},
    {"BCryptHash",3},
    {"BCryptProcessMultiOperations",3},
    {"BCryptRegisterProvider",3},
    {"BCryptUnregisterProvider",3},
};
static_assert(std::ranges::is_sorted(kernel_cng_modern_names,{},&ForwardedExportName::name));
inline constexpr ForwardedExportName kernel_cng_provider_names[]{
    {"BCryptEnumProviders",3},{"BCryptOpenAlgorithmProvider",3}
};
inline constexpr ForwardedExports kernel_cng_forwarders[]{
    {"cng.sys","bcrypt.dll",kernel_cng_shared_names},
    {"cng.sys","bcrypt.dll",kernel_cng_modern_names},
    {"ksecdd.sys","bcrypt.dll",kernel_cng_shared_names},
    {"ksecdd.sys","cng.sys",kernel_cng_provider_names}
};
inline constexpr ForwardedExportName kernel_rtl_shared[]{
    {"ExQueryDepthSList",2,"RtlQueryDepthSList"},
    {"ExpInterlockedFlushSList",2,"RtlInterlockedFlushSList"},
    {"ExpInterlockedPopEntrySList",2,"RtlInterlockedPopEntrySList"},
    {"ExpInterlockedPushEntrySList",2,"RtlInterlockedPushEntrySList"},
    {"NlsAnsiCodePage",3},{"NlsMbCodePageTag",3},{"NlsMbOemCodePageTag",3}
};
inline constexpr ForwardedExportName executive_list_names[]{
#define EXECUTIVE_LIST_API(name,mask) {#name,mask},
#define EXECUTIVE_LIST_DATA(name,mask) {#name,mask},
#include "executive_list_exports.inc"
#undef EXECUTIVE_LIST_API
#undef EXECUTIVE_LIST_DATA
};
inline constexpr ForwardedExportName rtl_dos_name[]{{"RtlGenerate8dot3Name",3}};
inline constexpr ForwardedExports executive_forwarders[]{
    {"ntdll.dll","applejuice-executive.dll",rtl_dos_name},
    {"ntoskrnl.exe","ntdll.dll",kernel_rtl_shared},
    {"ntoskrnl.exe","applejuice-executive.dll",executive_list_names}
};
inline constexpr auto mapi_packed_names=[]{
    auto names=std::to_array<ForwardedExportName>({
        // 這八個在 x86 另有未修飾名稱與序號；x64 的未修飾名稱由下方巨集一併產生。
        {"GetTnefStreamCodepage",1},{"#154",3,"GetTnefStreamCodepage"},
        {"OpenTnefStream",1},{"#150",3,"OpenTnefStream"},
        {"OpenTnefStreamEx",1},{"#152",3,"OpenTnefStreamEx"},
        {"RTFSync",1},{"#184",3,"RTFSync"},
        {"MAPIInitialize",1},{"#20",3,"MAPIInitialize"},
        {"MAPIUninitialize",1},{"#22",3,"MAPIUninitialize"},
        {"OpenStreamOnFile",1},{"#148",3,"OpenStreamOnFile"},
        {"WrapCompressedRTFStream",1},{"#186",3,"WrapCompressedRTFStream"},
// x86 匯出「名稱@位元組數」，x64 匯出未修飾名稱（x64 匯入庫與 MAPI 載入器的形式）；序號兩者相同。
#define MAPI_PACKED(name,bytes,ordinal) {#name "@" #bytes,3,#name},{#name,2,#name},{"#" #ordinal,3,#name},
#include "mapi_packed_exports.inc"
#undef MAPI_PACKED
    });
    std::ranges::sort(names,{},&ForwardedExportName::name);
    return names;
}();
inline constexpr ForwardedExports mapi_packed_forwarders[]{
    {"mapi32.dll","applejuice-mapi-props.dll",mapi_packed_names},
    {"mapistub.dll","applejuice-mapi-props.dll",mapi_packed_names}
};
inline constexpr ForwardedExportName cm_range_names[]{
    {"CM_Add_Range",3},
    {"CM_Create_Range_List",3},
    {"CM_Delete_Range",3},
    {"CM_Dup_Range_List",3},
    {"CM_Find_Range",3},
    {"CM_First_Range",3},
    {"CM_Free_Range_List",3},
    {"CM_Intersect_Range_List",3},
    {"CM_Invert_Range_List",3},
    {"CM_Merge_Range_List",3},
    {"CM_Next_Range",3},
    {"CM_Test_Range_Available",3},
};
inline constexpr ForwardedExports cm_range_forwarders[]{
    {"cfgmgr32.dll","applejuice-cm-range.dll",cm_range_names},
    {"setupapi.dll","cfgmgr32.dll",cm_range_names}
};
// 數值 3 同時選取 x86 與 x64，呼叫參數由客體 PE 的 ABI 定義。
inline constexpr ForwardedExportName ddraw_clipper_names[]{{"DirectDrawCreate",3},{"DirectDrawCreateClipper",3},
    {"DirectDrawCreateEx",3},{"DllCanUnloadNow",3},{"DllGetClassObject",3},{"GetSurfaceFromDC",3}};
inline constexpr ForwardedExportName ddrawex_factory_names[]{
    {"DllCanUnloadNow",3,"DDrawExDllCanUnloadNow"},{"DllGetClassObject",3,"DDrawExDllGetClassObject"}
};
inline constexpr ForwardedExports ddraw_clipper_forwarders[]{
    {"ddraw.dll","applejuice-ddraw.dll",ddraw_clipper_names},{"ddrawex.dll","applejuice-ddraw.dll",ddrawex_factory_names}
};
inline constexpr ForwardedExportName winrt_signature_names[]{
    {"RoFreeParameterizedTypeExtra",3},{"RoGetParameterizedTypeInstanceIID",3},{"RoParameterizedTypeExtraGetTypeSignature",3}
};
inline constexpr ForwardedExportName winrt_type_names[]{{"RoParseTypeName",3}};
inline constexpr ForwardedExportName winrt_stream_names[]{
    {"CreateRandomAccessStreamOnFile",3},{"CreateRandomAccessStreamOverStream",3},{"CreateStreamOverRandomAccessStream",3}
};
inline constexpr ForwardedExports winrt_metadata_forwarders[]{
    {"combase.dll","applejuice-winrt-foundation.dll",winrt_signature_names},
    {"shcore.dll","applejuice-winrt-streams.dll",winrt_stream_names},
    {"wintypes.dll","applejuice-winrt-foundation.dll",winrt_type_names}
};
inline constexpr ForwardedExportName quartz_volume_names[]{{"AmpFactorToDB",3},{"DBToAmpFactor",3}};
inline constexpr ForwardedExportName cabinet_version_names[]{
    {"#1",3,"GetDllVersion"},{"#2",3,"DllGetVersion"},{"DllGetVersion",3},{"GetDllVersion",3}
};
inline constexpr ForwardedExports quartz_forwarders[]{{"quartz.dll","applejuice-quartz-volume.dll",quartz_volume_names}};
inline constexpr ForwardedExports cabinet_version_forwarders[]{{"cabinet.dll","applejuice-cabinet-version.dll",cabinet_version_names}};
inline constexpr ForwardedExportName winhttp_com_names[]{
    {"DllCanUnloadNow",3},{"DllGetClassObject",3},{"DllRegisterServer",3},{"DllUnregisterServer",3}
};
inline constexpr ForwardedExports winhttp_com_forwarders[]{{"winhttp.dll","applejuice-winhttp-request.dll",winhttp_com_names}};
inline constexpr ForwardedExportName d2d_device_names[]{
    {"D2D1CreateDevice",3},{"D2D1CreateDeviceContext",3},{"D2D1CreateFactory",3}
};
inline constexpr ForwardedExports d2d_device_forwarders[]{{"d2d1.dll","applejuice-d2d-device.dll",d2d_device_names}};
inline constexpr ForwardedExportName dcomp_device_names[]{
    {"DCompositionAttachMouseDragToHwnd",3},{"DCompositionAttachMouseWheelToHwnd",3},
    {"DCompositionCreateDevice",3},{"DCompositionCreateDevice2",3},{"DCompositionCreateDevice3",3},{"DllCanUnloadNow",3}
};
inline constexpr ForwardedExports dcomp_device_forwarders[]{{"dcomp.dll","applejuice-dcomp-device.dll",dcomp_device_names}};
inline constexpr ForwardedExportName mf_readwrite_names[]{
    {"DllCanUnloadNow",3},{"DllGetClassObject",3},{"DllRegisterServer",3},{"DllUnregisterServer",3},
    {"MFCreateSinkWriterFromMediaSink",3}
};
inline constexpr ForwardedExports mf_readwrite_forwarders[]{{"mfreadwrite.dll","applejuice-mf-readwrite.dll",mf_readwrite_names}};
inline constexpr ForwardedExportName mf_presentation_clock_names[]{{"MFCreatePresentationClock",3}};
inline constexpr ForwardedExportName mf_sample_copier_names[]{{"MFCreateSampleCopierMFT",3}};
inline constexpr ForwardedExportName mf_media_sink_names[]{
    {"MFCreate3GPMediaSink",3},{"MFCreateAC3MediaSink",3},{"MFCreateADTSMediaSink",3},{"MFCreateASFMediaSink",3},{"MFCreateASFStreamingMediaSink",3},
    {"MFCreateFMPEG4MediaSink",3},{"MFCreateMP3MediaSink",3},{"MFCreateMPEG4MediaSink",3},
    {"MFCreateTranscodeSinkActivate",3},{"MFCreateTranscodeTopology",3}
};
inline constexpr ForwardedExportName mf_topology_names[]{
    {"MFCreateAggregateSource",3},{"MFCreatePMPMediaSession",3},{"MFCreatePMPServer",3},{"MFCreateProxyLocator",3},
    {"MFCreateRemoteDesktopPlugin",3},{"MFCreateSequencerSegmentOffset",3},{"MFCreateSequencerSource",3},
    {"MFCreateStandardQualityManager",3},{"MFCreateTopoLoader",3},{"MFGetTopoNodeCurrentType",3},
    {"MFReadSequencerSegmentOffset",3},{"MFRequireProtectedEnvironment",3}
};
inline constexpr ForwardedExportName mf_wire_names[]{
    {"CopyPropVariant",3},{"CreatePropVariant",3},{"DestroyPropVariant",3},
    {"MFBeginGetHostByName",3},{"MFCompareSockaddrAddresses",3},{"MFCreateMemoryStream",3},
    {"MFCreateSocket",3},{"MFCreateSocketListener",3},{"MFCreateUdpSockets",3},
    {"MFDeserializeEvent",3},{"MFDeserializePresentationDescriptor",3},
    {"MFEndGetHostByName",3},{"MFFreeAdaptersAddresses",3},{"MFGetAdaptersAddresses",3},
    {"MFGetConfigurationDWORD",3},{"MFGetConfigurationPolicy",3},{"MFGetConfigurationStore",3},
    {"MFGetConfigurationString",3},{"MFGetNumericNameFromSockaddr",3},{"MFGetSockaddrFromNumericName",3},
    {"MFSerializeEvent",3},{"MFSerializePresentationDescriptor",3},
    {"MFSetSockaddrAny",3}
};
inline constexpr ForwardedExportName mf_audio_renderer_names[]{{"MFCreateAudioRenderer",3}};
inline constexpr ForwardedExportName mf_video_renderer_names[]{{"MFCreateVideoRenderer",3}};
inline constexpr ForwardedExportName evr_video_names[]{
    {"MFCreateVideoMixer",3},{"MFCreateVideoMixerAndPresenter",3},{"MFCreateVideoPresenter",3}
};
inline constexpr ForwardedExportName mf_source_plugin_names[]{
    {"MFCreateASFByteStreamPlugin",3},{"MFCreateFileSchemePlugin",3},{"MFCreateHttpSchemePlugin",3},
    {"MFCreateLPCMByteStreamPlugin",3},{"MFCreateMP3ByteStreamPlugin",3},{"MFCreateNetSchemePlugin",3},
    {"MFCreateSecureHttpSchemePlugin",3},{"MFCreateUrlmonSchemePlugin",3}
};
// Windows 編碼器 MFT 的 COM 伺服器（CLSID 登錄於 system_registry_defaults.hpp），類別工廠在 applejuice-mf-audio-sink.dll。
inline constexpr ForwardedExportName mf_encoder_server_names[]{{"DllCanUnloadNow",3},{"DllGetClassObject",3}};
inline constexpr ForwardedExports mf_encoder_server_forwarders[]{
    {"mfaacenc.dll","applejuice-mf-audio-sink.dll",mf_encoder_server_names},
    {"mfh264enc.dll","applejuice-mf-audio-sink.dll",mf_encoder_server_names},
    {"wmadmoe.dll","applejuice-mf-audio-sink.dll",mf_encoder_server_names},
    {"wmvencod.dll","applejuice-mf-audio-sink.dll",mf_encoder_server_names}
};
inline constexpr ForwardedExports mf_forwarders[]{
    {"evr.dll","applejuice-mf-video-renderer.dll",evr_video_names},
    {"mf.dll","applejuice-mf-presentation-clock.dll",mf_presentation_clock_names},
    {"mf.dll","applejuice-mf-sample-copier.dll",mf_sample_copier_names},
    {"mf.dll","applejuice-mf-audio-sink.dll",mf_media_sink_names},
    {"mf.dll","applejuice-mf-audio-renderer.dll",mf_audio_renderer_names},
    {"mf.dll","applejuice-mf-video-renderer.dll",mf_video_renderer_names},
    {"mf.dll","applejuice-mf-topology.dll",mf_topology_names},
    {"mf.dll","applejuice-mf-source-plugins.dll",mf_source_plugin_names},
    {"mfplat.dll","applejuice-mf-topology.dll",mf_wire_names}
};

inline constexpr ForwardedExportName ndr_full_pointer_names[]{
#define NDR_FULL_POINTER(name,bytes) {#name,3},
#include "ndr_full_pointer_exports.inc"
#undef NDR_FULL_POINTER
};
static_assert(std::ranges::is_sorted(ndr_full_pointer_names,{},&ForwardedExportName::name));
inline constexpr ForwardedExportName ndr_value_names[]{
#define NDR_VALUE(name,bytes) {#name,3},
#include "ndr_value_exports.inc"
#undef NDR_VALUE
};
static_assert(std::ranges::is_sorted(ndr_value_names,{},&ForwardedExportName::name));
inline constexpr ForwardedExportName ndr_cdecl_names[]{
#define NDR_CDECL(name) {#name,3},
#include "ndr_cdecl_exports.inc"
#undef NDR_CDECL
};
static_assert(std::ranges::is_sorted(ndr_cdecl_names,{},&ForwardedExportName::name));
inline constexpr ForwardedExportName ndr_ole_names[]{
    {"NdrOleAllocate",3,"CoTaskMemAlloc"},{"NdrOleFree",3,"CoTaskMemFree"}
};
inline constexpr ForwardedExports ndr_forwarders[]{
    {"rpcrt4.dll","applejuice-ndr.dll",ndr_full_pointer_names},
    {"rpcrt4.dll","applejuice-ndr.dll",ndr_value_names},
    {"rpcrt4.dll","applejuice-ndr.dll",ndr_cdecl_names},
    {"rpcrt4.dll","ole32.dll",ndr_ole_names}
};

// OLE 1 的伺服器程式庫與用戶端共用同程序的登錄表：olesvr32 的名稱與序號都指向 olecli32 客體映像的 NONAME 序號
// （100＋olesvr32 的序號）。olecli32 客體只有 x86。
inline constexpr ForwardedExportName ole1_server_names[]{
    {"#10",1,"#110"},{"#11",1,"#111"},{"#12",1,"#112"},{"#2",1,"#102"},{"#3",1,"#103"},{"#4",1,"#104"},{"#5",1,"#105"},
    {"#6",1,"#106"},{"#7",1,"#107"},{"#8",1,"#108"},{"#9",1,"#109"},
    {"OleBlockServer",1,"#104"},{"OleQueryServerVersion",1,"#112"},{"OleRegisterServer",1,"#102"},{"OleRegisterServerDoc",1,"#106"},
    {"OleRenameServerDoc",1,"#108"},{"OleRevertServerDoc",1,"#109"},{"OleRevokeObject",1,"#111"},{"OleRevokeServer",1,"#103"},
    {"OleRevokeServerDoc",1,"#107"},{"OleSavedServerDoc",1,"#110"},{"OleUnblockServer",1,"#105"}
};
static_assert(std::ranges::is_sorted(ole1_server_names,{},&ForwardedExportName::name));
inline constexpr ForwardedExports ole1_server_forwarders[]{{"olesvr32.dll","olecli32.dll",ole1_server_names}};

inline constexpr std::span<const ForwardedExports> builtin_forwarder_tables[]{ole1_server_forwarders,ndr_forwarders,quartz_forwarders,cabinet_version_forwarders,winhttp_com_forwarders,d2d_device_forwarders,dcomp_device_forwarders,mf_readwrite_forwarders,mf_forwarders,mf_encoder_server_forwarders,winrt_metadata_forwarders,odbc_cursor::forwarders,cm_range_forwarders,ddraw_clipper_forwarders,executive_forwarders,mapi_packed_forwarders,driver_string_forwarders,kernel_cng_forwarders,icmp_query_forwarders,net_management_forwarders,shell_forwarders,d3dx10_forwarders,crt_forwarders,wmi_trace_forwarders,urlmon_property_forwarders,managed_facet_forwarders,codecvt_id_forwarders,unicows_forwarders,updspapi_forwarders,mscat32_forwarders,cryptdll_forwarders,comctl_string_forwarders,rich_edit_forwarders,coremessaging_forwarders,d3d11_winrt_forwarders,olepro_forwarders,sspi_credential_forwarders,vcomp_legacy_forwarders,wsock32_exports::forwarders};

inline std::span<const ForwardedExports> builtin_forwarders(std::string_view source){
    for(const auto table:builtin_forwarder_tables){
        const auto range=std::ranges::equal_range(table,source,{},&ForwardedExports::source);
        if(!range.empty())return {range.begin(),range.end()};
    }
    return {};
}

}
