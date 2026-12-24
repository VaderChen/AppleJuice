// 此檔於 x64arm namespace 內引入。只有登錄 raw I/O 尚未完成時才查詢，
// 不放入正常服務熱路徑，也不讀取客體參數或修改服務／客體狀態。
std::span<const WindowsServiceDescriptor> print_dialog_service_descriptors();
std::span<const WindowsServiceDescriptor> icm_service_descriptors();
namespace {
bool registry_dependent_service(const WindowsServiceDescriptor& service) {
    const auto family=service.family,name=service.symbol;
    const auto one_of=[](std::string_view value,std::initializer_list<std::string_view> names) {
        for(const auto candidate:names)if(value==candidate)return true;
        return false;
    };
    const auto contains=[&](std::span<const WindowsServiceDescriptor> descriptors) {
        for(const auto& candidate:descriptors) {
            if(candidate.family!=family)continue;
            if(candidate.symbol==name)return true;
            // 靜態匯入及動態解析可能保留 Zw 名稱；與相同 Nt provider 共用資格。
            if(family=="ntdll.dll" && name.starts_with("Zw") && candidate.symbol.starts_with("Nt") &&
               name.substr(2)==candidate.symbol.substr(2))return true;
        }
        return false;
    };

    // 串流供給、完成事件與既有 MMCSS 優先權操作不可因登錄 I/O 暫停。
    // 一般 COM 啟用另於下方分類；它在選擇內建音訊工廠前仍會查詢登錄。
    if(family=="mmdevapi.dll" || family=="dsound.dll")
        return one_of(name,{"DllRegisterServer","DllUnregisterServer"});
    if(family=="cryptnet.dll" && one_of(name,{"DllRegisterServer","DllUnregisterServer"}))return true;
    if(family=="crypt32.dll" && one_of(name,{"CryptRegisterDefaultOIDFunction","CryptUnregisterDefaultOIDFunction"}))return true;
    if(family=="internal-wasapi" || family=="audioses.dll" || family=="internal-dsound")return false;
    // 既有 MMCSS 工作的優先權調整與還原只改執行緒狀態；設定工作、查詢回應度及
    // AvRt 執行緒排序群組都會讀取 Multimedia\SystemProfile。
    if(family=="avrt.dll")return !one_of(name,{"AvRevertMmThreadCharacteristics","AvSetMmThreadPriority"});
    // 自我登錄入口一律寫入登錄，不論所屬家族。
    if(one_of(name,{"DllRegisterServer","DllUnregisterServer","DllInstall"}))return true;
    if(family=="winmm.dll")return name.starts_with("PlaySound") || name.starts_with("sndPlaySound");

    // 包含 Win32／NT 登錄、SHGetValue／SHDeleteKey 及依 guest service handle
    // 決定是否交易的服務控制 API，不以匯出名稱前綴取代實際 descriptor 家族。
    if(contains(registry_service_descriptors()) || contains(service_control_descriptors()))return true;
    if((family=="ktmw32.dll" && (name=="CommitTransaction" || name=="CommitTransactionAsync")) ||
       (family=="ntdll.dll" && (name=="NtCommitTransaction" || name=="ZwCommitTransaction")))return true;
    // 列印記憶體與字串操作只存取客體堆或呼叫端的緩衝區。
    if(family=="spoolss.dll" && (name.ends_with("SplMem") || name.ends_with("SplStr") || name=="PackStrings"))return false;
    // 列印表單與 DEVMODE 共用登錄；不能在另一筆非同步交易尚未發布時讀寫快照。
    if(contains(printing_service_descriptors()) || contains(print_dialog_service_descriptors()) ||
       contains(property_page_service_descriptors()))return true;
    // 色彩描述檔的關聯與預設值、輸入法使用者字典都存放在登錄。
    if(contains(icm_service_descriptors()))return true;
    if(family=="imm32.dll" && name.find("RegisterWord")!=std::string_view::npos)return true;
    // imagehlp 的映像編輯經 CreateFile／CloseHandle 開關檔案，與下方 kernel32 同名入口有相同的 handle 契約。
    if(family=="imagehlp.dll")return true;
    if(family=="gdi32.dll" && one_of(name,{"CreateDCA","CreateDCW","CreateICA","CreateICW"}))return true;
    // 轉接器資訊的 KMTQAITYPE_QUERYREGISTRY 與功能開關讀取驅動程式登錄。
    if((family=="gdi32.dll" || family=="win32u.dll") && one_of(name,{"D3DKMTQueryAdapterInfo","NtGdiDdDDIQueryAdapterInfo",
        "D3DKMTIsFeatureEnabled","NtDxgkIsFeatureEnabled"}))return true;
    // Winsock 目錄（WSC*）、服務類型對照與提供者變更通知都讀寫目錄登錄。
    if((family=="ws2_32.dll" || family=="wsock32.dll" || family=="mswsock.dll") &&
       (name.starts_with("WSC") || name.starts_with("GetTypeByName") || name.starts_with("GetNameByType") ||
        name.starts_with("WSAEnumProtocols") || name=="WSAProviderConfigChange"))return true;

    if(name=="SetTimeZoneInformation" || name=="RtlSetTimeZoneInformation")return true;
    const bool kernel=family=="kernel32.dll" || family=="kernelbase.dll";
    if(kernel) {
        // NLS 的使用者覆寫共用 HKCU\Control Panel\International；讀取與寫入
        // 都必須等目前交易發布，不能借用另一個客體保留中的 RegistryIoScope。
        if(one_of(name,{"GetLocaleInfoA","GetLocaleInfoW","GetLocaleInfoEx","SetLocaleInfoA","SetLocaleInfoW",
            "GetCalendarInfoA","GetCalendarInfoW","GetCalendarInfoEx",
            "GetNumberFormatA","GetNumberFormatW","GetNumberFormatEx",
            "GetCurrencyFormatA","GetCurrencyFormatW","GetCurrencyFormatEx",
            "GetDateFormatA","GetDateFormatW","GetDateFormatEx",
            "GetTimeFormatA","GetTimeFormatW","GetTimeFormatEx"}))return true;
        // 曆法列舉共用同一份使用者覆寫；登錄配額與套件相依性也直接讀取 store。
        if(name.starts_with("EnumCalendarInfo") || name=="Internal_EnumCalendarInfo" || name=="GetSystemRegistryQuota" ||
           name.find("PackageDependency")!=std::string_view::npos)return true;
        // pending 交易保留 C++ 呼叫堆疊；其間不可銷毀、暫停或改寫該堆疊所屬
        // 執行緒，也不可讓整份 RegistryState 回滾覆蓋其他呼叫的 handle 變動。
        if(one_of(name,{"ExitProcess","TerminateProcess","ExitThread","TerminateThread",
            "FreeLibraryAndExitThread","SuspendThread","Wow64SuspendThread","ResumeThread",
            "GetThreadContext","SetThreadContext","Wow64GetThreadContext","Wow64SetThreadContext",
            "CreateThread","CreateRemoteThread","CreateRemoteThreadEx","TerminateJobObject",
            "SetInformationJobObject","AssignProcessToJobObject","ContinueDebugEvent","DebugBreakProcess","DbgUiIssueRemoteBreakin",
            "DebugActiveProcess","DebugActiveProcessStop","WaitForDebugEvent","WaitForDebugEventEx","DebugSetProcessKillOnExit",
            "CloseHandle","DuplicateHandle","SetHandleInformation","GetHandleInformation",
            "CompareObjectHandles","GetProcessHandleCount","FatalAppExitA","FatalAppExitW",
            "CreateFileA","CreateFileW","CreateFile2","SearchPathA","SearchPathW",
            "CreateProcessA","CreateProcessW","CreateProcessAsUserA","CreateProcessAsUserW","WinExec"}))return true;
        // 切換／刪除 fiber 也會移交或清理 callback 框架；純查詢仍可運作。
        if(contains(fiber_service_descriptors()) && name!="IsThreadAFiber")return true;
    }
    if(family=="ntdll.dll") {
        // Native VM 共用的錯誤分類會透過 object_type 查詢登錄 handle；NtCreateKey
        // 提交前已建立暫存 handle，連失敗結果也必須等交易完成才判定型別。
        // 此 catalog 的 NT 入口僅涵蓋程序記憶體，不包含一般事件與音訊服務。
        if(contains(memory_service_descriptors()))return true;
        const auto native=name.starts_with("Nt") || name.starts_with("Zw")?name.substr(2):std::string_view{};
        if(one_of(native,{"Close","DuplicateObject","QueryObject","SetInformationObject","CompareObjects",
            "QueryMutant","QueryAttributesFile","QueryFullAttributesFile",
            "QueryInformationProcess","QueryInformationThread","QuerySystemInformation",
            "SetInformationProcess","SetInformationThread","TerminateProcess","TerminateThread",
            "SuspendProcess","ResumeProcess","SuspendThread","ResumeThread","GetContextThread","SetContextThread",
            "CreateThread","CreateThreadEx","CreateUserProcess","TerminateJobObject","SetInformationJobObject",
            "AssignProcessToJobObject","CreateFile","OpenFile","QuerySecurityObject","SetSecurityObject",
            "Continue","RaiseException","CreateDebugObject","DebugActiveProcess","RemoveProcessDebug","WaitForDebugEvent",
            "DebugContinue","SetInformationDebugObject"}))return true;
        // debug object 的型別判定同樣經過 object_type。
        if(name.starts_with("DbgUi") && name!="DbgUiRemoteBreakin")return true;
        if(one_of(name,{"RtlExitUserProcess","RtlExitUserThread","RtlExitUserProcessWithStatus",
            "RtlRestoreContext","RtlUnwind","RtlUnwindEx","RtlRaiseException","RtlFailFast"}))return true;
    }
    if((family=="crt" || crt_exit_exports::provider(family)) && one_of(name,{"exit","_exit","_Exit","quick_exit","abort","terminate","_terminate",
        "_cexit","_c_exit","_endthread","_endthreadex","_beginthread","_beginthreadex",
        "__crtTerminateProcess","_invoke_watson","_invalid_parameter_noinfo_noreturn"}))return true;
    if((crt_exit_exports::provider(family) || family=="crtdll.dll") &&
       one_of(name,{"_amsg_exit","_assert","_wassert"}))return true;
    // 建立子程序的共用繼承檢查也會查詢 handle 型別；CRT spawn／exec／system
    // 直接進入此流程，必須在建立暫存參數之前等待。既有子程序的 _cwait 不受影響。
    if(family=="crt" && name!="_cwait" && contains(process_service_descriptors()))return true;
    if(family=="advapi32.dll" && name.starts_with("CreateProcess") && contains(process_service_descriptors()))return true;
    if((family=="advapi32.dll" && (name.starts_with("InitiateSystemShutdown") || name.starts_with("InitiateShutdown"))) ||
       (family=="user32.dll" && name=="ExitWindowsEx"))return true;

    if(family=="advapi32.dll" && (one_of(name,{"ImpersonateAnonymousToken","GetSecurityInfo","SetSecurityInfo",
        "GetKernelObjectSecurity","SetKernelObjectSecurity"}) || name.starts_with("GetNamedSecurityInfo") ||
        name.starts_with("SetNamedSecurityInfo")))return true;

    // SetupAPI／CM 的共用入口會先更新 devnode；USB CreateFile 的間接更新已列於上方。
    if((family=="setupapi.dll" || family=="cfgmgr32.dll") &&
       (name.starts_with("CM_") || name.starts_with("SetupDi") || name.starts_with("SetupGetInf") ||
        name.starts_with("SetupCopyOEMInf") || name.starts_with("SetupUninstallOEMInf")))return true;
    if(family=="newdev.dll")return true;
    if(family=="advpack.dll" && (name.starts_with("OpenINFEngine") ||
       one_of(name,{"TranslateInfString","TranslateInfStringA","TranslateInfStringW"})))return true;
    if(family=="mf.dll" && one_of(name,{"MFGetSupportedSchemes","MFGetSupportedMimeTypes"}))return true;
    if(family=="internal-mf" && one_of(name,{"O_CreateObjectFromURL","O_BeginCreateObjectFromURL",
        "O_CreateObjectFromByteStream","O_BeginCreateObjectFromByteStream"}))return true;
    if(family=="user32.dll" && name.starts_with("RegisterDeviceNotification"))return true;

    if((family=="ole32.dll" || family=="combase.dll") && one_of(name,{"CoCreateInstance","CoCreateInstanceEx","CoGetClassObject",
        "ProgIDFromCLSID","CLSIDFromProgID","CLSIDFromString","RoGetActivationFactory","RoActivateInstance"}))return true;
    if(family=="shlwapi.dll" && one_of(name,{"#236","#244","#343","#344","WhichPlatform","SHRestricted"}))return true;
    if(family=="internal-shell-guid" && (name=="GUIDFromStringA" || name=="GUIDFromStringW"))return true;
    if(family=="internal-com-rot" && name=="Register")return true;
    // 外部型別參照會惰性查詢 TypeLib 登錄，包含 COM metadata 與 Invoke。
    // 釋放、引用計數及 QueryInterface 不讀 registry，毋須因 raw I/O 暫停。
    if(contains(type_library_service_descriptors()) && !one_of(name,{"QueryInterface","AddRef","Release"}) &&
       !name.starts_with("Release"))return true;
    if(family=="internal-dwrite" && name=="Factory.GetEudcFontCollection")return true;
    if(family=="windowscodecs.dll" && one_of(name,{"WICMatchMetadataContent","DllRegisterServer","DllUnregisterServer"}))return true;
    if((family=="dinput.dll" || family=="dinput8.dll" || family=="avifil32.dll" ||
        family=="dxdiagn.dll" || family=="comdlg32.dll") &&
       one_of(name,{"DllRegisterServer","DllUnregisterServer"}))return true;
    if(family=="internal-dinput" && one_of(name,{"BuildActionMap","SetActionMap","ConfigureDevices","EnumDevicesBySemantics"}))return true;

    if(family=="shlwapi.dll" && name.starts_with("AssocQueryString"))return true;
    if(family=="shell32.dll" && (name.starts_with("ShellExecute") || name.starts_with("FindExecutable")))return true;
    if(family=="shell32.dll" && one_of(name,{"Int64ToString","LargeIntegerToString","AddCommasW"}))return true;
    if(family=="internal-shell-env" || family=="internal-shell-version")return true;
    if(family=="internal-automation-nls")return true;
    if(family=="oleaut32.dll" && (name.ends_with("FromStr") || name.starts_with("VarBstrFrom") ||
       name.starts_with("VarFormat") || one_of(name,{"GetVarConversionLocaleSetting","SetVarConversionLocaleSetting",
       "VarParseNumFromStr","VariantChangeType","VariantChangeTypeEx","VarCmp",
       "VarAdd","VarSub","VarMul","VarDiv","VarIdiv","VarMod","VarNeg","VarNot","VarAnd","VarOr","VarXor"})))return true;
    if(family=="userenv.dll" && (name.starts_with("GetProfilesDirectory") || name.starts_with("GetDefaultUserProfileDirectory") ||
        name.starts_with("GetAllUsersProfileDirectory") || name.starts_with("GetUserProfileDirectory") ||
        name.starts_with("ExpandEnvironmentStringsForUser") || one_of(name,{"CreateEnvironmentBlock",
        "CreateAppContainerProfile","DeleteAppContainerProfile","GetAppContainerFolderPath"})))return true;

    // WinINet 的發送／接收完成路徑也會更新 URL cache；不能只分類名稱含 UrlCache 者。
    // WinHTTP 本身不使用此持久快取，只保留會載入 proxy 設定的入口。
    if(family=="wininet.dll" && contains(http_service_descriptors()))return true;
    if(family=="winhttp.dll" && one_of(name,{"WinHttpOpen","WinHttpSetOption","WinHttpGetDefaultProxyConfiguration",
        "WinHttpSetDefaultProxyConfiguration","WinHttpGetIEProxyConfigForCurrentUser","WinHttpReadProxySettings",
        "WinHttpWriteProxySettings","WinHttpGetProxySettingsVersion"}))return true;
    if(family=="ws2_32.dll" && (name.starts_with("WSASetService") || name.starts_with("WSALookupServiceBegin")))return true;
    if(family=="shell32.dll" && name=="SHValidateUNC")return true;
    if(family=="mpr.dll" && (name.starts_with("WNetRestoreConnection") || name.starts_with("WNetOpenEnum") || name.starts_with("WNetAddConnection") || name.starts_with("WNetUseConnection") ||
        name.starts_with("WNetGetConnection") || name.starts_with("WNetGetUniversalName") || name.starts_with("WNetCancelConnection2")))return true;
    if((family=="wevtapi.dll" && name=="EvtQuery") || (family=="advapi32.dll" &&
       (name.starts_with("OpenEventLog") || name.starts_with("RegisterEventSource"))))return true;
    if(family=="internal-url-security" && one_of(name,{"MapUrlToZone","GetSecurityId","ProcessUrlAction"}))return true;

    // 以下是上方沒有逐一列出的入口。核心 OS、執行階段、繪圖、音訊與輸入家族
    // 已在上方列出會查詢登錄的入口，其餘入口維持可執行，不因私有 I/O 暫停。
    const auto family_prefix=[&](std::initializer_list<std::string_view> prefixes) {
        for(const auto prefix:prefixes)if(family.starts_with(prefix))return true;
        return false;
    };
    if(kernel || crt_exit_exports::provider(family) ||
       one_of(family,{"crt","crtdll.dll","ntdll.dll","user32.dll","gdi32.dll","win32u.dll","ws2_32.dll","wsock32.dll","mswsock.dll",
           "winmm.dll","shlwapi.dll","dinput.dll","dinput8.dll","windows.gaming.input.dll","hid.dll","psapi.dll","version.dll",
           "dbghelp.dll","dbgcore.dll","imagehlp.dll","imm32.dll","usp10.dll","msimg32.dll","glu32.dll","opengl32.dll","vulkan-1.dll",
           "opencl.dll","dxgi.dll","d2d1.dll","dcomp.dll","dwrite.dll","directml.dll","dxcore.dll","libxess.dll",
           "amd_fidelityfx_loader_dx12.dll","zlib1.dll","normaliz.dll","pathcch.dll",
           // 引擎自有的宿主服務 DLL 只處理宿主資源（語音合成、封包檔），不讀客體登錄。
           "applejuice-speech-host.dll","applejuice-pcap-host.dll"}) ||
       family_prefix({"d3d","xinput","xaudio2_","x3daudio","xapofx","msvcr","msvcp","vcruntime","vcomp","concrt","ucrtbase","icu",
           "internal-d3d","internal-dxgi","internal-dxcore","internal-opencl","internal-kmt","internal-dwrite","internal-xaudio",
           "internal-winmm","internal-dinput","internal-msvcp","internal-concrt","internal-nt-","internal-file-apc",
           "internal-apc-dispatch","internal-interlocked64","internal-threadpool","internal-thread-ref","internal-console",
           "internal-wsock","internal-rtl-byteswap","internal-icu","internal-winrt-error","internal-restricted-error"}))return false;
    // COM／Automation 的記憶體、字串與初始化入口不讀類別登錄；其餘入口（TreatAs、
    // PSClsid、OleReg* 等）經 class_registry_value 查詢 HKCR。
    if((family=="ole32.dll" || family=="combase.dll") &&
       (name.starts_with("CoTaskMem") || name.starts_with("Windows") || name.starts_with("PropVariant") ||
        name.starts_with("CoInitialize") || name.starts_with("CoUninitialize") || name.starts_with("RoInitialize") ||
        name.starts_with("RoUninitialize") || name.starts_with("CoWaitForMultiple") ||
        one_of(name,{"CoCreateGuid","StringFromGUID2","CoGetMalloc","CoGetCurrentProcess","CoGetApartmentType"})))return false;
    if(family=="oleaut32.dll" && (name.starts_with("Sys") || name.starts_with("SafeArray") || name.starts_with("Variant")))return false;
    // 其他家族（加密、憑證、網路設定、電源、主題、殼層、媒體等）的實作常在服務內部
    // 查詢登錄設定，預設等待目前交易發布。等待只多一次私有 I/O；若放行，服務會在中途
    // 借用另一個客體保留中的 RegistryIoScope（重入即終止程序），或在同程序內再取同一把檔案鎖。
    // callback_return、背景 poll、初始化／析構不具有本函式的 API descriptor，
    // 必須由呼叫端另行延後其登錄存取；不能藉由封鎖一般事件／音訊服務替代。
    return true;
}
}
