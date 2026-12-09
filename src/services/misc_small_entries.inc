// 零散的小入口（netapi32、user32、setupapi）。包含於 invoke_compatibility 開頭。
if((service.family=="netapi32.dll" && (service.symbol.starts_with("DsEnumerateDomainTrusts") || service.symbol.starts_with("DsGetDcOpen") || service.symbol=="Netbios")) ||
   (service.family=="user32.dll" && (service.symbol=="LockWorkStation" || service.symbol.starts_with("SendIMEMessageEx") || service.symbol=="SetProcessLaunchForegroundPolicy" || service.symbol=="GetAppCompatFlags2")) ||
   (service.family=="setupapi.dll" && service.symbol=="SetupDiGetClassRegistryPropertyW")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol.starts_with("DsEnumerateDomainTrusts")){
            // (ServerName, Flags, PDS_DOMAIN_TRUSTS*, PULONG DomainCount)：工作群組電腦沒有網域與信任關係（與 DsGetDcName 相同回 ERROR_NO_SUCH_DOMAIN）。
            if(!arg(2) || !arg(3))return finish(87);if(!(static_cast<std::uint32_t>(arg(1))&0x3fU) || (static_cast<std::uint32_t>(arg(1))&~0x3fU))return finish(1004); // ERROR_INVALID_FLAGS
            memory.store(GuestAddress{arg(2)},bits,0);memory.store(GuestAddress{arg(3)},32,0);return finish(1355);
        }
        if(symbol.starts_with("DsGetDcOpen")){
            // (DnsName, OptionFlags, SiteName, DomainGuid, DnsForestName, DcFlags, RetGetDcContext)
            if(!arg(0) || !arg(6))return finish(87);memory.store(GuestAddress{arg(6)},bits,0);return finish(1355);
        }
        if(symbol=="Netbios"){
            // (PNCB)：沒有任何 NetBIOS 傳輸（LANA）。NCBENUM 0x37 回空的 LANA_ENUM；其餘命令回 NRC_BRIDGE 0x23（LANA 編號無效）。
            if(!arg(0))return finish(0x23);
            const auto ncb=arg(0);const auto command=static_cast<std::uint8_t>(memory.load(GuestAddress{ncb},8))&0x7fU;
            const auto buffer=memory.load(GuestAddress{ncb+unit},bits);const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{ncb+2*unit},16));
            const unsigned completion=x86_?49U:65U; // ncb_cmd_cplt
            std::uint8_t result=0x23;
            if(command==0x37){if(!buffer || !length)result=0x01;else{memory.store(GuestAddress{buffer},8,0);result=0;}} // NRC_BUFLEN
            memory.store(GuestAddress{ncb+1},8,result);memory.store(GuestAddress{ncb+completion},8,result);return finish(result);
        }
        // LockWorkStation()：沙盒沒有登入桌面可鎖定。
        if(symbol=="LockWorkStation"){last_error_=50;return finish(0);}
        // SendIMEMessageEx(hWnd, lParam＝IMESTRUCT 的全域 handle)：Windows 3.1 的 IME 介面；沒有相容層 IME 視窗，回 0（未處理）。
        if(symbol.starts_with("SendIMEMessageEx"))return finish(0);
        // SetProcessLaunchForegroundPolicy(pid, flags)：前景啟動權由視窗管理統一處理，接受設定。
        if(symbol=="SetProcessLaunchForegroundPolicy")return finish(1);
        if(symbol=="GetAppCompatFlags2")return finish(0); // (hTask)：沒有套用任何相容性旗標
        // SetupDiGetClassRegistryPropertyW(ClassGuid, Property, PropertyRegDataType, PropertyBuffer, PropertyBufferSize, RequiredSize, MachineName, Reserved)
        // 轉 CM_Get_Class_Registry_PropertyW（CM_CRP_*＝SPCRP_*＋1），錯誤碼換成 Win32。
        if(!arg(0) || arg(7)){last_error_=87;return finish(0);}
        if(arg(6) && !read_utf16(memory,GuestAddress{arg(6)},260).empty()){last_error_=1210;return finish(0);} // ERROR_INVALID_COMPUTERNAME
        const auto cell=allocate_heap(memory,4);if(!cell){last_error_=8;return finish(0);}
        memory.store(GuestAddress{cell},32,arg(3)?static_cast<std::uint32_t>(arg(4)):0U);
        const auto status=static_cast<std::uint32_t>(nested_service(state,memory,"cfgmgr32.dll","CM_Get_Class_Registry_PropertyW",{arg(0),static_cast<std::uint32_t>(arg(1))+1U,arg(2),arg(3),cell,0,0}));
        const auto needed=static_cast<std::uint32_t>(memory.load(GuestAddress{cell},32));(void)free_heap(memory,cell,state);
        if(arg(5) && (!status || status==0x1a))memory.store(GuestAddress{arg(5)},32,needed);
        if(!status)return finish(1);
        last_error_=status==0x1a?122U:status==0x25?13U:status==0x33?5U:status==0x02?8U:87U; // CR_BUFFER_SMALL／CR_NO_SUCH_VALUE／CR_ACCESS_DENIED／CR_OUT_OF_MEMORY
        return finish(0);
    }catch(const MemoryFault&){if(symbol=="Netbios")return finish(0x23);if(service.family=="netapi32.dll")return finish(87);last_error_=998;return finish(0);}
}
// ws2_32 的提供者與命名空間管理（ws2spi.h）。Winsock 目錄由引擎固定提供，不能安裝或移除提供者。
if(service.family=="ws2_32.dll" && (service.symbol.starts_with("WSC") || service.symbol=="WSAGetQOSByName" || service.symbol=="WSANSPIoctl" || service.symbol=="WPUCompleteOverlappedRequest")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t wsa_access=10013,wsa_fault=10014,wsa_invalid=10022,wsa_not_supported=10045,wsa_syscall_failure=10107,wsa_no_recovery=11003;
    // 以 lpErrno 回報的入口：失敗回 SOCKET_ERROR（−1）。
    const auto error_out=[&](std::uint64_t pointer,std::uint32_t code){try{if(pointer)memory.store(GuestAddress{pointer},32,code);}catch(const MemoryFault&){}return finish(code?0xffffffffU:0U);};
    const auto administrator=[&]{initialize_tokens();return elevated_administrator(runtime_.token_objects.at(effective_token_id()));};
    try{
        if(symbol=="WSCInstallProvider" || symbol=="WSCInstallProvider64_32"){
            // (lpProviderId, lpszProviderDllPath, lpProtocolInfoList, dwNumberOfEntries, lpErrno)
            if(!arg(0) || !arg(1) || !arg(2) || !static_cast<std::uint32_t>(arg(3)))return error_out(arg(4),wsa_fault);
            return error_out(arg(4),administrator()?wsa_no_recovery:wsa_access);
        }
        if(symbol=="WSCDeinstallProvider"){ // (lpProviderId, lpErrno)：內建提供者不可移除，其他識別碼不在目錄中。
            if(!arg(0))return error_out(arg(1),wsa_fault);return error_out(arg(1),administrator()?wsa_invalid:wsa_access);
        }
        if(symbol=="WSCGetProviderInfo"){
            // (lpProviderId, InfoType, Info, InfoSize*, Flags, lpErrno)：ProviderInfoLspCategories 0 → DWORD；基礎提供者沒有 LSP 類別。
            if(!arg(0) || !arg(3))return error_out(arg(5),wsa_fault);if(static_cast<std::uint32_t>(arg(1))!=0 || static_cast<std::uint32_t>(arg(4)))return error_out(arg(5),wsa_invalid);
            const auto capacity=memory.load(GuestAddress{arg(3)},static_cast<std::uint8_t>(x86_?32:64));memory.store(GuestAddress{arg(3)},static_cast<std::uint8_t>(x86_?32:64),4);
            if(!arg(2) || capacity<4)return error_out(arg(5),wsa_fault);
            memory.store(GuestAddress{arg(2)},32,0);return error_out(arg(5),0);
        }
        if(symbol=="WSCEnableNSProvider"){
            // (lpProviderId, fEnable)：直接回錯誤碼。內建的 Tcpip 命名空間｛22059D40-7E9E-11CF-AE5A-00AA00A7112B｝固定啟用。
            if(!arg(0))return finish(wsa_fault);if(!administrator())return finish(wsa_access);
            static constexpr std::array<std::uint8_t,16> tcpip{0x40,0x9d,0x05,0x22,0x9e,0x7e,0xcf,0x11,0xae,0x5a,0x00,0xaa,0x00,0xa7,0x11,0x2b};
            std::array<std::uint8_t,16> id{};memory.read(GuestAddress{arg(0)},id);
            if(id!=tcpip)return finish(wsa_invalid);return finish(static_cast<std::uint32_t>(arg(1))?0U:wsa_syscall_failure);
        }
        if(symbol=="WSCInstallNameSpace"){ // (lpszIdentifier, lpszPathName, dwNameSpace, dwVersion, lpProviderId)：直接回錯誤碼。
            if(!arg(0) || !arg(1) || !arg(4))return finish(wsa_fault);return finish(administrator()?wsa_no_recovery:wsa_access);
        }
        if(symbol=="WSCUnInstallNameSpace"){if(!arg(0))return finish(wsa_fault);return finish(administrator()?wsa_invalid:wsa_access);}
        // WSAGetQOSByName(s, lpQOSName, lpQOS)：沒有具名的 QoS 範本。
        if(symbol=="WSAGetQOSByName"){last_error_=wsa_invalid;return finish(0);}
        // WSANSPIoctl(hLookup, dwControlCode, …)：內建命名空間不提供控制碼。
        if(symbol=="WSANSPIoctl"){last_error_=arg(0)?wsa_not_supported:6U;return finish(0xffffffffU);}
        // WPUCompleteOverlappedRequest(s, lpOverlapped, dwError, cbTransferred, lpErrno)：只適用 WPUCreateSocketHandle 建立的通訊端（分層提供者），沙盒沒有。
        return error_out(arg(4),wsa_invalid);
    }catch(const MemoryFault&){last_error_=wsa_fault;return finish(0xffffffffU);}
}
// kernel32 的主控台與雜項。
if(service.family=="kernel32.dll" && (service.symbol.starts_with("CommConfigDialog") || service.symbol=="SetConsoleIcon" || service.symbol=="SetConsoleKeyShortcuts" || service.symbol=="GetHandleContext" ||
   service.symbol=="SetHandleContext" || service.symbol=="LoadAppInitDlls" || service.symbol=="SetCPGlobal" || service.symbol=="SetCachedSigningLevel" || service.symbol=="RegisterWaitForInputIdle")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(symbol.starts_with("CommConfigDialog")){
        // (lpszName, hWnd, LPCOMMCONFIG)：沒有設定對話框；裝置存在時保留呼叫端傳入的設定並回 TRUE（等同未更動即確定），不存在時沿用查詢預設組態的錯誤。
        if(!arg(0) || !arg(2)){last_error_=87;return finish(0);}
        const auto size=allocate_heap(memory,4),scratch=allocate_heap(memory,1024);
        if(!size || !scratch){if(size)(void)free_heap(memory,size,state);if(scratch)(void)free_heap(memory,scratch,state);last_error_=8;return finish(0);}
        memory.store(GuestAddress{size},32,1024);
        const auto known=nested_service(state,memory,"kernel32.dll",symbol.ends_with('W')?"GetDefaultCommConfigW":"GetDefaultCommConfigA",{arg(0),scratch,size});
        (void)free_heap(memory,size,state);(void)free_heap(memory,scratch,state);return finish(known?1U:0U);
    }
    // 沙盒的主控台視窗沒有可換的圖示，也不保留任何系統快速鍵：接受設定。
    if(symbol=="SetConsoleIcon" || symbol=="SetConsoleKeyShortcuts")return finish(1);
    // handle 內容（僅 Windows 嵌入式版本提供）。
    if(symbol=="GetHandleContext" || symbol=="SetHandleContext"){last_error_=120;return finish(0);}
    // AppInit_DLLs 在沙盒不載入；user32 的輸入閒置等待不經由 kernel32 的登記函式。
    if(symbol=="LoadAppInitDlls" || symbol=="RegisterWaitForInputIdle")return finish(0);
    // SetCPGlobal(cp)：回傳目前的 ANSI 碼頁；碼頁由程序資訊決定，不在執行期間改動。
    if(symbol=="SetCPGlobal")return finish(nested_service(state,memory,"kernel32.dll","GetACP",{}));
    // SetCachedSigningLevel(SourceFiles, SourceFileCount, Flags, TargetFile)：沒有程式碼完整性快取。
    last_error_=50;return finish(0);
}
// secur32 名稱轉換、pdh 記錄檔資料來源、shcore 功能分階段（feature staging）。
if((service.family=="secur32.dll" && (service.symbol.starts_with("GetComputerObjectName") || service.symbol.starts_with("TranslateName"))) ||
   (service.family=="pdh.dll" && (service.symbol.starts_with("PdhBindInputDataSource") || service.symbol.starts_with("PdhGetLogFileType"))) ||
   (service.family=="shcore.dll" && (service.symbol=="GetFeatureEnabledState" || service.symbol=="RecordFeatureUsage" || service.symbol=="SubscribeFeatureStateChangeNotification"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol.starts_with("GetComputerObjectName")){
            // (NameFormat, lpNameBuffer, nSize*)：電腦未加入網域，沒有目錄物件名稱。
            if(!arg(2)){last_error_=87;return finish(0);}memory.check(GuestAddress{arg(2)},4,Access::Write);
            last_error_=static_cast<std::uint32_t>(arg(0))==0?87U:1351U;return finish(0); // ERROR_CANT_ACCESS_DOMAIN_INFO
        }
        if(symbol.starts_with("TranslateName")){
            // (lpAccountName, AccountNameFormat, DesiredNameFormat, lpTranslatedName, nSize*)：轉換需要目錄服務。
            if(!arg(0) || !arg(4)){last_error_=87;return finish(0);}memory.check(GuestAddress{arg(4)},4,Access::Write);
            last_error_=1355;return finish(0); // ERROR_NO_SUCH_DOMAIN
        }
        if(service.family=="pdh.dll"){
            constexpr std::uint32_t pdh_invalid_argument=0xc0000bbdU,pdh_file_not_found=0xc0000bd1U,pdh_unknown_log_format=0xc0000bd6U;
            const bool wide=symbol.ends_with('W');const bool bind=symbol.starts_with("PdhBind");const auto path=arg(bind?1:0),out=arg(bind?0:1);
            if(!out)return finish(pdh_invalid_argument);memory.check(GuestAddress{out},bind?(x86_?4U:8U):4U,Access::Write);
            // PdhBindInputDataSource(phDataSource, LogFileNameList)：清單為 NULL 表示即時資料來源（H_REALTIME_DATASOURCE＝NULL）。
            if(bind && !path){memory.store(GuestAddress{out},bits,0);return finish(0);}
            if(!path)return finish(pdh_invalid_argument);
            // 引擎沒有效能記錄檔（.blg／.csv／.tsv）讀取器：檔案不存在回找不到，存在回格式無法辨識。
            const auto attributes=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll",wide?"GetFileAttributesW":"GetFileAttributesA",{path}));
            if(bind)memory.store(GuestAddress{out},bits,0);else memory.store(GuestAddress{out},32,0); // PDH_LOG_TYPE_UNDEFINED
            return finish(attributes==0xffffffffU?pdh_file_not_found:pdh_unknown_log_format);
        }
        // GetFeatureEnabledState(featureId, changeTime) → FEATURE_ENABLED_STATE_DEFAULT（0）：沒有功能設定存放區的覆寫。
        if(symbol=="GetFeatureEnabledState")return finish(0);
        if(symbol=="RecordFeatureUsage")return finish(0); // void：不收集使用紀錄
        // SubscribeFeatureStateChangeNotification(subscription*, callback, context)：void；功能狀態不會改變，回呼不會被呼叫。
        if(arg(0))memory.store(GuestAddress{arg(0)},bits,0);
        return finish(0);
    }catch(const MemoryFault&){if(service.family=="pdh.dll")return finish(0xc0000bbdU);last_error_=998;return finish(0);}
}
// advapi32 的開機狀態、服務位元與 Windows 3.1 移轉；user32 的觸控命中測試登記。
if((service.family=="advapi32.dll" && (service.symbol=="NotifyBootConfigStatus" || service.symbol=="SetServiceBits" || service.symbol=="QueryWindows31FilesMigration" ||
    service.symbol=="SynchronizeWindows31FilesAndWindowsNTRegistry" || service.symbol=="LsaSetSecret")) || (service.family=="user32.dll" && service.symbol=="RegisterTouchHitTestingWindow")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(symbol=="NotifyBootConfigStatus"){
        // (BOOL BootAcceptable)：只有系統管理員可回報；沙盒沒有「上次已知良好」組態要切換，接受即可。
        initialize_tokens();if(!elevated_administrator(runtime_.token_objects.at(effective_token_id()))){last_error_=5;return finish(0);}
        return finish(1);
    }
    if(symbol=="SetServiceBits"){
        // (hServiceStatus, dwServiceBits, bSetBitsOn, bUpdateImmediately)：位元供 LAN Manager 伺服器宣告使用；沙盒沒有該宣告，檢查參數後接受。
        if(!arg(0)){last_error_=6;return finish(0);}if(!static_cast<std::uint32_t>(arg(1))){last_error_=87;return finish(0);}
        return finish(1);
    }
    // 沒有 Windows 3.1 的 .ini／.grp 檔可移轉：查詢回 FALSE、同步回 0。
    if(symbol=="QueryWindows31FilesMigration" || symbol=="SynchronizeWindows31FilesAndWindowsNTRegistry")return finish(0);
    // LsaSetSecret(SecretHandle, CurrentValue, OldValue)：引擎不提供 LsaOpenSecret／LsaCreateSecret，不會有有效的 secret handle。
    if(symbol=="LsaSetSecret")return finish(0xc0000008U);
    // RegisterTouchHitTestingWindow(hwnd, value 0～2)：沒有觸控數位板，不會送出 WM_TOUCHHITTESTING；視窗有效即接受登記。
    if(static_cast<std::uint32_t>(arg(1))>2){last_error_=87;return finish(0);}
    if(!nested_service(state,memory,"user32.dll","IsWindow",{arg(0)})){last_error_=1400;return finish(0);}
    return finish(1);
}
// clusapi（容錯移轉叢集）、fwpuclnt（Windows 篩選平台）、mprapi（路由及遠端存取管理）：沙盒沒有這些服務，回報「未安裝／服務無法連線」。
if(service.family=="clusapi.dll" || service.family=="fwpuclnt.dll" || service.family=="mprapi.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t invalid_handle=6,invalid_parameter=87,server_unavailable=1722,not_registered=1753;
    try{
        if(symbol=="GetNodeClusterState"){
            // (lpszNodeName, DWORD* pdwClusterState)：ClusterStateNotInstalled（0）。只支援本機。
            if(!arg(1))return finish(invalid_parameter);memory.store(GuestAddress{arg(1)},32,0);return finish(0);
        }
        if(symbol=="OpenCluster"){last_error_=server_unavailable;return finish(0);}
        if(symbol=="ClusterOpenEnum"){last_error_=invalid_handle;return finish(0);}
        if(symbol=="CloseCluster"){last_error_=invalid_handle;return finish(0);}
        if(symbol=="ClusterCloseEnum" || symbol=="ClusterEnum" || symbol=="GetClusterInformation")return finish(invalid_handle);
        if(symbol=="FwpmEngineOpen0"){
            // (serverName, authnService, authIdentity, session, HANDLE* engineHandle)：基礎篩選引擎服務不存在。
            if(!arg(4))return finish(invalid_parameter);memory.store(GuestAddress{arg(4)},bits,0);return finish(not_registered);
        }
        if(symbol=="FwpmFreeMemory0"){if(arg(0))memory.store(GuestAddress{arg(0)},bits,0);return finish(0);} // void (void** p)：沒有配置過任何區塊
        if(service.family=="fwpuclnt.dll")return finish(invalid_handle); // 其餘入口都需要引擎 handle
        if(symbol=="MprAdminIsServiceRunning")return finish(0);
        if(symbol=="MprConfigServerConnect"){
            // (lpwsServerName, HANDLE* phMprConfig)
            if(!arg(1))return finish(invalid_parameter);memory.store(GuestAddress{arg(1)},bits,0);return finish(server_unavailable);
        }
        // MprAdminGetErrorString(dwError, LPWSTR* lplpwsErrorString)：沒有路由服務的訊息資源。
        if(!arg(1))return finish(invalid_parameter);memory.store(GuestAddress{arg(1)},bits,0);return finish(317); // ERROR_MR_MID_NOT_FOUND
    }catch(const MemoryFault&){return finish(invalid_parameter);}
}
// 裝置與服務類的零散入口：藍牙配對、Wi-Fi 軟體基地台、驅動程式安裝、流量控制、虛擬磁碟、單一登入認證、WinSNMP 啟動。
if((service.family=="bluetoothapis.dll" && (service.symbol=="BluetoothAuthenticateDeviceEx" || service.symbol=="BluetoothRegisterForAuthenticationEx" || service.symbol=="BluetoothRemoveDevice" ||
     service.symbol=="BluetoothSendAuthenticationResponseEx" || service.symbol=="BluetoothUnregisterAuthentication")) ||
   (service.family=="wlanapi.dll" && service.symbol.starts_with("WlanHostedNetworkQuery")) ||
   (service.family=="newdev.dll" && (service.symbol=="InstallNewDevice" || service.symbol=="InstallSelectedDriver" || service.symbol.starts_with("UpdateDriverForPlugAndPlayDevices"))) ||
   service.family=="traffic.dll" || service.family=="virtdisk.dll" ||
   (service.family=="credui.dll" && (service.symbol=="CredUIInitControls" || service.symbol.starts_with("CredUIReadSSOCred") || service.symbol.starts_with("CredUIStoreSSOCred"))) ||
   (service.family=="wsnmp32.dll" && (service.symbol=="SnmpStartup" || service.symbol=="SnmpCleanup" || service.symbol=="SnmpOpen" || service.symbol=="SnmpSetTranslateMode" || service.symbol=="SnmpSetRetransmitMode"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto d=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
    static std::mutex guard;static std::map<const WindowsServices*,std::set<std::uint64_t>> registrations;
    try{
        if(service.family=="bluetoothapis.dll"){
            // 配對由宿主系統處理，沙盒不代理驗證流程：登記的回呼不會被呼叫，沒有待回應的驗證要求。
            if(symbol=="BluetoothRegisterForAuthenticationEx"){
                // (const BLUETOOTH_DEVICE_INFO*, HBLUETOOTH_AUTHENTICATION_REGISTRATION* out, callback, param)
                if(!arg(1) || !arg(2))return finish(87);memory.check(GuestAddress{arg(1)},x86_?4U:8U,Access::Write);
                const auto handle=allocate_heap(memory,8);if(!handle)return finish(8);
                {const std::lock_guard lock(guard);registrations[this].insert(handle);}
                memory.store(GuestAddress{arg(1)},bits,handle);return finish(0);
            }
            if(symbol=="BluetoothUnregisterAuthentication"){
                bool known=false;{const std::lock_guard lock(guard);known=registrations[this].erase(arg(0))!=0;}
                if(!known){last_error_=6;return finish(0);}(void)free_heap(memory,arg(0),state);return finish(1);
            }
            if(symbol=="BluetoothAuthenticateDeviceEx")return finish(arg(2)?50U:87U); // (hwnd, hRadio, device*, oob*, requirement)
            if(!arg(symbol=="BluetoothRemoveDevice"?0:1))return finish(87);
            return finish(1168); // ERROR_NOT_FOUND：沒有記住的裝置／沒有待回應的要求
        }
        if(service.family=="wlanapi.dll"){
            // 軟體基地台（hosted network）：Query*(hClientHandle, …, pvReserved 最後一個參數必須為 NULL)。宿主無線網路卡不提供此功能。
            if(!arg(0))return finish(6);return finish(50);
        }
        if(service.family=="newdev.dll"){
            // 只處理需要安裝精靈或依硬體識別碼更新的入口（沒有精靈介面、沒有相符的裝置執行個體）；DiInstallDriver／DiUninstall* 由 windows_driver_packages.inc 的既有實作處理。
            constexpr std::uint32_t no_such_devinst=0xe000020bU;
            if(symbol.starts_with("UpdateDriverForPlugAndPlayDevices")){ // (hwnd, HardwareId, FullInfPath, InstallFlags, BOOL* reboot)
                if(!arg(1) || !arg(2)){last_error_=87;return finish(0);}if(arg(4))memory.store(GuestAddress{arg(4)},32,0);
                last_error_=no_such_devinst;return finish(0);
            }
            if(symbol=="InstallSelectedDriver"){if(arg(4))memory.store(GuestAddress{arg(4)},32,0);last_error_=arg(1)?no_such_devinst:6U;return finish(0);}
            if(arg(2))memory.store(GuestAddress{arg(2)},32,0);last_error_=1223;return finish(0); // InstallNewDevice(hwnd, ClassGuid, reboot*)：ERROR_CANCELLED
        }
        if(service.family=="traffic.dll"){
            // TcRegisterClient(version, ctx, handlers, HANDLE* out)：沒有 QoS 封包排程器。
            if(symbol=="TcRegisterClient"){if(!arg(2) || !arg(3))return finish(87);memory.store(GuestAddress{arg(3)},bits,0);return finish(1060);}
            return finish(6);
        }
        if(service.family=="virtdisk.dll"){
            if(symbol=="OpenVirtualDisk"){ // (VIRTUAL_STORAGE_TYPE*, Path, AccessMask, Flags, Parameters, HANDLE* out)：沒有 VHD／ISO 掛接驅動程式。
                if(!arg(0) || !arg(1) || !arg(5))return finish(87);memory.store(GuestAddress{arg(5)},bits,0);return finish(50);
            }
            if(symbol=="DetachVirtualDisk")return finish(6);
            // GetStorageDependencyInformation(ObjectHandle, Flags, InfoSize, STORAGE_DEPENDENCY_INFO*｛Version, NumberEntries, …｝, SizeUsed*)：一般磁碟區沒有相依的虛擬磁碟。
            if(!arg(0) || arg(0)==~0ULL || d(0)==0xffffffffU)return finish(6);if(!arg(3) || d(2)<8)return finish(87);
            const auto version=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)},32));if(version!=1 && version!=2)return finish(87);
            memory.store(GuestAddress{arg(3)+4},32,0);if(arg(4))memory.store(GuestAddress{arg(4)},32,8);return finish(0);
        }
        if(service.family=="credui.dll"){
            if(symbol=="CredUIInitControls")return finish(1);
            // 沒有單一登入（SSO）認證存放區。Read(pszRealm, PWSTR* ppszUsername)；Store(pszRealm, pszUsername, pszPassword, bPersist)。
            if(symbol.starts_with("CredUIReadSSOCred")){if(!arg(1))return finish(87);memory.store(GuestAddress{arg(1)},bits,0);return finish(1168);}
            return finish(arg(1)?1312U:87U); // ERROR_NO_SUCH_LOGON_SESSION
        }
        // WinSNMP：SNMPAPI_SUCCESS 1、SNMPAPI_FAILURE 0。只提供程式庫啟動與模式設定；訊息傳送入口尚未提供。
        if(symbol=="SnmpStartup"){
            // (major*, minor*, level*, translateMode*, retransmitMode*) → 2.0、SNMPAPI_V2_SUPPORT（2）、SNMPAPI_UNTRANSLATED_V1（1）、SNMPAPI_ON（1）
            static constexpr std::array<std::uint32_t,5> values{2,0,2,1,1};
            for(unsigned i=0;i<5;++i)if(!arg(i))return finish(0);
            for(unsigned i=0;i<5;++i)memory.store(GuestAddress{arg(i)},32,values[i]);return finish(1);
        }
        if(symbol=="SnmpCleanup")return finish(1);
        if(symbol=="SnmpSetTranslateMode")return finish(d(0)<=2?1U:0U);
        if(symbol=="SnmpSetRetransmitMode")return finish(d(0)<=1?1U:0U);
        return finish(0); // SnmpOpen(hWnd, wMsg)：沒有可用的工作階段傳輸，回 SNMPAPI_FAILURE
    }catch(const MemoryFault&){return finish(service.family=="wsnmp32.dll" || service.family=="newdev.dll"?0U:87U);}
}
// setupapi 的裝置／類別／驅動程式安裝與驅動程式存放區；shell32 的控制台快取。
// 沙盒的裝置樹由引擎提供、唯讀：不接受客體安裝驅動程式、建立或移除裝置介面。檢查參數後回 ERROR_ACCESS_DENIED；存放區查詢回找不到。
if((service.family=="setupapi.dll" && (service.symbol.starts_with("DriverStore") || service.symbol.starts_with("SetupDiInstall") || service.symbol=="SetupDiRegisterCoDeviceInstallers" ||
     service.symbol=="SetupDiRemoveDeviceInterface" || service.symbol.starts_with("SetupDiCreateDeviceInterface") || service.symbol=="SetupDiDeleteDeviceInterfaceRegKey")) ||
   (service.family=="shell32.dll" && service.symbol.starts_with("Control_FillCache_RunDLL"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    // Control_FillCache_RunDLL(hWnd, hModule, w, x)：沒有控制台項目快取要預先填入。
    if(service.family=="shell32.dll")return finish(0);
    if(symbol.starts_with("DriverStore")){
        // 回傳 HRESULT。Add(inf, 4 個保留／選項, 輸出路徑, 長度*)；Delete(inf, …)；Find(inf, …, 輸出路徑, 長度*, …)。
        if(!arg(0))return finish(0x80070057U);
        return finish(symbol.starts_with("DriverStoreAdd")?0x80070005U:0x80070490U);
    }
    const bool handle_first=!symbol.starts_with("SetupDiInstallClass");
    if(handle_first && (!arg(0) || arg(0)==~0ULL || static_cast<std::uint32_t>(arg(0))==0xffffffffU)){last_error_=6;return finish(0);}
    if(symbol.starts_with("SetupDiInstallClass")){if(!arg(1)){last_error_=87;return finish(0);}} // (hwndParent, InfFileName, Flags, FileQueue)
    else if(symbol=="SetupDiRemoveDeviceInterface" || symbol=="SetupDiDeleteDeviceInterfaceRegKey" || symbol.starts_with("SetupDiCreateDeviceInterfaceRegKey")){
        if(!arg(1)){last_error_=87;return finish(0);}
        if(symbol.starts_with("SetupDiCreateDeviceInterfaceRegKey")){last_error_=5;return finish(x86_?0xffffffffULL:~0ULL);} // 失敗回 INVALID_HANDLE_VALUE
    }else if(symbol.starts_with("SetupDiCreateDeviceInterface")){if(!arg(1) || !arg(2)){last_error_=87;return finish(0);}} // (set, devinfo, classGuid, refString, flags, out)
    (void)bits;last_error_=5;return finish(0);
}
// mapi32 的 Simple MAPI 與 CMC：沙盒沒有安裝郵件用戶端，也沒有郵件設定檔。
// 沒有工作階段可登入（MAPI_E_LOGIN_FAILURE 3）；帶工作階段的呼叫回 MAPI_E_INVALID_SESSION（19）。限制：尚未把寄信轉交宿主的郵件程式。
if(service.family=="mapi32.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol=="FGetComponentPath")return finish(0); // (szComponent, szQualifier, szDllPath, cchBufferSize, fInstall)：沒有已安裝的 MAPI 元件
        if(symbol=="cmc_query_configuration")return finish(5); // CMC_E_FAILURE
        if(symbol=="MAPILogon"){ // (ulUIParam, lpszProfileName, lpszPassword, flFlags, ulReserved, LPLHANDLE)
            if(arg(5))memory.store(GuestAddress{arg(5)},static_cast<std::uint8_t>(x86_?32:64),0);return finish(3);
        }
        if(symbol=="MAPISendDocuments")return finish(3); // (ulUIParam, lpszDelimChar, lpszFilePaths, lpszFileNames, ulReserved)
        // 其餘第一個參數都是 LHANDLE lhSession：0 表示要隱含登入。
        return finish(arg(0)?19U:3U);
    }catch(const MemoryFault&){return finish(2);} // MAPI_E_FAILURE
}
// ntdll 的堆積區塊使用者值與旗標：RtlSetUserValueHeap、RtlGetUserInfoHeap、RtlSetUserFlagsHeap（回傳 BOOLEAN）。
// 值存在宿主端的表（以堆積與區塊位址為索引），不佔用區塊標頭。限制：區塊釋放時不會清掉紀錄，位址被重新配置後在再次設定前會讀到舊值。
if(service.family=="ntdll.dll" && (service.symbol=="RtlSetUserValueHeap" || service.symbol=="RtlGetUserInfoHeap" || service.symbol=="RtlSetUserFlagsHeap")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    struct UserInfo{std::uint64_t value{};std::uint32_t flags{};};
    static std::mutex guard;static std::map<const WindowsServices*,std::map<std::pair<std::uint64_t,std::uint64_t>,UserInfo>> tables;
    // (HeapHandle, Flags, BaseAddress, …)：區塊必須是這個堆積的有效配置。
    if(!arg(0) || !arg(2))return finish(0);
    const auto size=nested_service(state,memory,"kernel32.dll","HeapSize",{arg(0),0,arg(2)});
    if((size&(x86_?0xffffffffULL:~0ULL))==(x86_?0xffffffffULL:~0ULL))return finish(0);
    try{
        const std::lock_guard lock(guard);auto& table=tables[this];const std::pair<std::uint64_t,std::uint64_t> key{arg(0),arg(2)};
        if(symbol=="RtlSetUserValueHeap"){table[key].value=arg(3);return finish(1);} // (…, PVOID UserValue)
        if(symbol=="RtlSetUserFlagsHeap"){
            // (…, ULONG UserFlagsReset, ULONG UserFlagsSet)：只接受 HEAP_SETTABLE_USER_FLAGS（0xE00）範圍。
            const auto clear=static_cast<std::uint32_t>(arg(3)),set=static_cast<std::uint32_t>(arg(4));if((clear|set)&~0xe00U)return finish(0);
            auto& info=table[key];info.flags=(info.flags&~clear)|set;return finish(1);
        }
        // RtlGetUserInfoHeap(…, PVOID* UserValue, PULONG UserFlags)
        const auto found=table.find(key);const UserInfo info=found==table.end()?UserInfo{}:found->second;
        if(arg(3))memory.store(GuestAddress{arg(3)},bits,info.value);
        if(arg(4))memory.store(GuestAddress{arg(4)},32,info.flags);
        return finish(1);
    }catch(const MemoryFault&){return finish(0);}
}
// crypt32：CryptFindCertificateKeyProvInfo(pCert, dwFlags, pvReserved)。
// 憑證已有金鑰提供者資訊屬性（CERT_KEY_PROV_INFO_PROP_ID 2）時回 TRUE。限制：沒有該屬性時不會列舉金鑰容器比對公開金鑰，直接回 NTE_NO_KEY。
if(service.family=="crypt32.dll" && service.symbol=="CryptFindCertificateKeyProvInfo"){
    const WindowsCall arg(state,memory,service);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!arg(0) || arg(2) || (static_cast<std::uint32_t>(arg(1))&~0x7U)){last_error_=0x80070057U;return finish(0);}
    const auto size=allocate_heap(memory,4);if(!size){last_error_=8;return finish(0);}
    memory.store(GuestAddress{size},32,0);
    const auto present=nested_service(state,memory,"crypt32.dll","CertGetCertificateContextProperty",{arg(0),2,0,size});
    (void)free_heap(memory,size,state);
    if(!present){last_error_=0x8009000dU;return finish(0);}
    return finish(1);
}
// 軟體授權用戶端（slc.dll／sppc.dll，slpublic.h）與 winsta 的主控台通知。
// 沙盒沒有軟體保護服務與授權原則存放區：可以開關工作階段，查詢原則值一律回 SL_E_VALUE_NOT_FOUND，授權狀態清單是空的。
if(service.family=="slc.dll" || service.family=="sppc.dll" || service.family=="winsta.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t invalid_argument=0x80070057U,value_not_found=0xc004f012U;
    static std::mutex guard;static std::map<const WindowsServices*,std::set<std::uint64_t>> sessions;
    try{
        if(service.family=="winsta.dll"){
            // WinStationRegisterConsoleNotification(hServer, hwnd, flags)／UnRegister(hServer, hwnd)：與 WTSRegisterSessionNotificationEx 相同。
            const bool add=symbol=="WinStationRegisterConsoleNotification";
            return finish(add?nested_service(state,memory,"wtsapi32.dll","WTSRegisterSessionNotificationEx",{arg(0),arg(1),arg(2)})
                             :nested_service(state,memory,"wtsapi32.dll","WTSUnRegisterSessionNotificationEx",{arg(0),arg(1)}));
        }
        if(symbol=="SLOpen"){ // (HSLC* phSLC)
            if(!arg(0))return finish(invalid_argument);memory.check(GuestAddress{arg(0)},x86_?4U:8U,Access::Write);
            const auto handle=allocate_heap(memory,8);if(!handle)return finish(0x8007000eU);
            {const std::lock_guard lock(guard);sessions[this].insert(handle);}
            memory.store(GuestAddress{arg(0)},bits,handle);return finish(0);
        }
        const auto known=[&](std::uint64_t handle){const std::lock_guard lock(guard);return sessions[this].contains(handle);};
        if(symbol=="SLClose"){
            bool erased=false;{const std::lock_guard lock(guard);erased=sessions[this].erase(arg(0))!=0;}
            if(!erased)return finish(0x80070006U);(void)free_heap(memory,arg(0),state);return finish(0);
        }
        if(symbol=="SLGetLicensingStatusInformation"){
            // (hSLC, pAppID, pProductSkuId, pwszRightName, UINT* pnStatusCount, SL_LICENSING_STATUS** ppLicensingStatus)
            if(!arg(4) || !arg(5))return finish(invalid_argument);if(!known(arg(0)))return finish(0x80070006U);
            memory.store(GuestAddress{arg(4)},32,0);memory.store(GuestAddress{arg(5)},bits,0);return finish(0);
        }
        if(symbol=="SLPersistApplicationPolicies")return finish(arg(0)?0U:invalid_argument); // (pAppId, pProductSkuId, dwFlags)：沒有原則可保存
        if(symbol=="SLGetWindowsInformationDWORD"){ // (pwszValueName, DWORD* pdwValue)
            if(!arg(0) || !arg(1))return finish(invalid_argument);memory.store(GuestAddress{arg(1)},32,0);return finish(value_not_found);
        }
        // SLGetWindowsInformation(pwszValueName, SLDATATYPE* peDataType, UINT* pcbValue, PBYTE* ppbValue)
        if(!arg(0) || !arg(2) || !arg(3))return finish(invalid_argument);
        if(arg(1))memory.store(GuestAddress{arg(1)},32,0);memory.store(GuestAddress{arg(2)},32,0);memory.store(GuestAddress{arg(3)},bits,0);return finish(value_not_found);
    }catch(const MemoryFault&){return finish(invalid_argument);}
}
// winspool.drv 的效能計數器介面與 StartDocDlg；compstui 的共用屬性頁。
if((service.family=="winspool.drv" && (service.symbol=="PerfOpen" || service.symbol=="PerfClose" || service.symbol=="PerfCollect" || service.symbol.starts_with("StartDocDlg"))) || service.family=="compstui.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);const unsigned unit=x86_?4U:8U;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        // 效能擴充 DLL 介面：列印多工緩衝處理器沒有發布計數器物件，收集結果是 0 個物件、0 位元組（緩衝區指標不前進）。
        if(symbol=="PerfOpen" || symbol=="PerfClose")return finish(0);
        if(symbol=="PerfCollect"){ // (lpValueName, LPVOID* lppData, LPDWORD lpcbTotalBytes, LPDWORD lpNumObjectTypes)
            if(arg(2))memory.store(GuestAddress{arg(2)},32,0);if(arg(3))memory.store(GuestAddress{arg(3)},32,0);return finish(0);
        }
        if(symbol.starts_with("StartDocDlg")){
            // (hPrinter, DOCINFO*｛cbSize, lpszDocName, lpszOutput, …｝) → NULL 表示不需要詢問輸出檔名；輸出指定為 "FILE:" 時需要檔名對話框，
            // 沙盒沒有這個對話框：回 (LPWSTR)-1（視同使用者取消）並設 ERROR_CANCELLED。
            if(!arg(1))return finish(0);
            const auto output=memory.load(GuestAddress{arg(1)+2*unit},bits);if(!output)return finish(0);
            auto text=symbol.ends_with('W')?utf16_to_utf8(read_utf16(memory,GuestAddress{output},16)):read_ansi(memory,output,16);
            for(auto& c:text)if(c>='a' && c<='z')c=static_cast<char>(c-32);
            if(text!="FILE:")return finish(0);
            last_error_=1223;return finish(x86_?0xffffffffULL:~0ULL);
        }
        // compstui：SetCPSUIUserData(hDlg, CPSUIUserData)／GetCPSUIUserData(hDlg) 把一個值附在屬性頁對話框上。
        static std::mutex guard;static std::map<std::pair<const WindowsServices*,std::uint64_t>,std::uint64_t> user_data;
        if(symbol=="SetCPSUIUserData"){
            if(!nested_service(state,memory,"user32.dll","IsWindow",{arg(0)}))return finish(0);
            const std::lock_guard lock(guard);user_data[{this,arg(0)&0xffffffffULL}]=arg(1);return finish(1);
        }
        if(symbol=="GetCPSUIUserData"){const std::lock_guard lock(guard);const auto found=user_data.find({this,arg(0)&0xffffffffULL});return finish(found==user_data.end()?0:found->second);}
        // CommonPropertySheetUIA／W(hWndOwner, pfnPropSheetUI, lParam, LPDWORD pResult)：沙盒沒有共用印表機屬性頁介面，回 ERR_CPSUI_GETLASTERROR（−1）。
        if(arg(3))memory.store(GuestAddress{arg(3)},32,0);
        last_error_=120;return finish(0xffffffffU);
    }catch(const MemoryFault&){last_error_=998;return finish(0);}
}
// ninput.dll 的互動內容（interactioncontext.h）：建立、銷毀、屬性、互動組態、輸出回呼。
// 限制：沒有觸控／手寫筆指標來源，也沒有手勢辨識器；緩衝與處理指標封包、慣性、狀態查詢未提供（未登錄）。各互動的預設啟用旗標以 0 起算。
// ntdsapi.dll：電腦未加入網域，沒有可繫結的目錄服務。
if(service.family=="ninput.dll" || service.family=="ntdsapi.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto d=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
    try{
        if(service.family=="ntdsapi.dll"){
            constexpr std::uint32_t no_such_domain=1355;
            if(symbol.starts_with("DsBind")){ // (DomainControllerName, DnsDomainName, HANDLE* phDS)
                if(!arg(2))return finish(87);memory.store(GuestAddress{arg(2)},bits,0);return finish(no_such_domain);
            }
            if(symbol.starts_with("DsCrackNames")){ // (hDS, flags, formatOffered, formatDesired, cNames, rpNames, PDS_NAME_RESULT* ppResult)
                if(!arg(6) || !arg(5) || !d(4))return finish(87);memory.store(GuestAddress{arg(6)},bits,0);return finish(arg(0)?6U:no_such_domain);
            }
            return finish(no_such_domain); // DsServerRegisterSpn(Operation, ServiceClass, UserObjectDN)
        }
        constexpr std::uint32_t invalid_argument=0x80070057U,bad_handle=0x80070006U,bad_pointer=0x80004003U;
        struct Context{std::array<std::uint32_t,4> properties{0,0,1,1};std::array<std::uint32_t,7> enabled{};std::uint64_t callback{},data{};}; // 屬性 1 量測單位、2 介面回饋（開）、3 篩選指標（開）
        static std::mutex guard;static std::map<const WindowsServices*,std::map<std::uint64_t,Context>> tables;
        const std::lock_guard lock(guard);auto& table=tables[this];
        if(symbol=="CreateInteractionContext"){ // (HINTERACTIONCONTEXT*)
            if(!arg(0))return finish(bad_pointer);memory.check(GuestAddress{arg(0)},x86_?4U:8U,Access::Write);
            const auto handle=allocate_heap(memory,8);if(!handle)return finish(0x8007000eU);
            table.emplace(handle,Context{});memory.store(GuestAddress{arg(0)},bits,handle);return finish(0);
        }
        const auto found=table.find(arg(0));if(found==table.end())return finish(bad_handle);auto& context=found->second;
        if(symbol=="DestroyInteractionContext"){table.erase(found);(void)free_heap(memory,arg(0),state);return finish(0);}
        if(symbol=="SetPropertyInteractionContext"){ // (handle, property 1～3, value)：三個屬性的值都是 0 或 1
            if(d(1)<1 || d(1)>3 || d(2)>1)return finish(invalid_argument);context.properties[d(1)]=d(2);return finish(0);
        }
        if(symbol=="GetPropertyInteractionContext"){ // (handle, property, UINT32* value)
            if(!arg(2))return finish(bad_pointer);if(d(1)<1 || d(1)>3)return finish(invalid_argument);
            memory.store(GuestAddress{arg(2)},32,context.properties[d(1)]);return finish(0);
        }
        if(symbol=="RegisterOutputCallbackInteractionContext"){ // (handle, callback, clientData)：沒有指標輸入，回呼不會被呼叫
            context.callback=arg(1);context.data=arg(2);return finish(0);
        }
        // Set／GetInteractionConfigurationInteractionContext(handle, count, INTERACTION_CONTEXT_CONFIGURATION*｛interactionId 1～6, enable｝)
        const auto count=d(1);if(!count || count>64)return finish(invalid_argument);if(!arg(2))return finish(bad_pointer);
        const bool setting=symbol.starts_with("Set");
        for(std::uint32_t i=0;i<count;++i){const auto id=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)+std::uint64_t{i}*8},32));if(id<1 || id>6)return finish(invalid_argument);}
        for(std::uint32_t i=0;i<count;++i){
            const auto at=arg(2)+std::uint64_t{i}*8;const auto id=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));
            if(setting)context.enabled[id]=static_cast<std::uint32_t>(memory.load(GuestAddress{at+4},32));else memory.store(GuestAddress{at+4},32,context.enabled[id]);
        }
        return finish(0);
    }catch(const MemoryFault&){return finish(service.family=="ntdsapi.dll"?87U:0x80004003U);}
}
// fusion（組件快取路徑）、msctf（輸入範圍）、query（索引服務）、schannel（工作階段快取）、propsys（結構描述重新整理）。
if((service.family=="fusion.dll" && (service.symbol=="GetCachePath" || service.symbol=="InitializeFusion" || service.symbol=="ClearDownloadCache")) ||
   (service.family=="msctf.dll" && (service.symbol=="SetInputScope" || service.symbol=="SetInputScopes" || service.symbol=="TF_InitMlngInfo" || service.symbol=="TF_InvalidAssemblyListCacheIfExist")) ||
   (service.family=="query.dll" && (service.symbol=="CIState" || service.symbol=="LoadIFilter" || service.symbol.starts_with("LocateCatalogs"))) ||
   (service.family=="schannel.dll" && service.symbol.starts_with("SslEmptyCache")) || (service.family=="propsys.dll" && service.symbol=="PSRefreshPropertySchema")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto d=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
    constexpr std::uint32_t invalid_argument=0x80070057U;
    try{
        if(symbol=="GetCachePath"){
            // (ASM_CACHE_FLAGS, LPWSTR pwzCachePath, PDWORD pcchPath)：ZAP 1、GAC 2、DOWNLOAD 4、ROOT 8、ROOT_EX 0x80。
            // 只提供路徑字串；沙盒沒有安裝 .NET Framework 時這些目錄可能不存在。下載快取（每位使用者）未提供。
            if(!arg(2))return finish(invalid_argument);const auto flags=d(0);
            const char16_t* tail=flags==2 || flags==8?u"\\assembly":flags==0x80?u"\\Microsoft.NET\\assembly":flags==1?u"\\assembly\\NativeImages_v2.0.50727_32":nullptr;
            if(!tail)return finish(invalid_argument);
            const auto scratch=allocate_heap(memory,520);if(!scratch)return finish(0x8007000eU);
            const auto length=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetWindowsDirectoryW",{scratch,260}));
            auto path=length && length<260?read_utf16(memory,GuestAddress{scratch},260):std::u16string(u"C:\\Windows");(void)free_heap(memory,scratch,state);
            path+=tail;if(flags==1 && !x86_)path.replace(path.size()-2,2,u"64");
            const auto needed=static_cast<std::uint32_t>(path.size()+1),capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));
            memory.store(GuestAddress{arg(2)},32,needed);
            if(!arg(1) || capacity<needed)return finish(0x8007007aU);
            memory.write(GuestAddress{arg(1)},utf16_bytes(path));return finish(0);
        }
        if(symbol=="InitializeFusion" || symbol=="ClearDownloadCache")return finish(0); // 不需初始化；沒有下載快取可清
        if(service.family=="msctf.dll"){
            // SetInputScope(hwnd, InputScope)／SetInputScopes(hwnd, pInputScopes, cInputScopes, ppszPhraseList, cPhrases, pszRegExp, pszSRGS)：
            // 把輸入範圍提示記在視窗上。限制：宿主輸入法目前不讀這個提示，片語清單與規則運算式不保存。
            static std::mutex guard;static std::map<std::pair<const WindowsServices*,std::uint32_t>,std::vector<std::uint32_t>> scopes;
            if(symbol=="TF_InitMlngInfo")return finish(1);
            if(symbol=="TF_InvalidAssemblyListCacheIfExist")return finish(0); // void
            if(!nested_service(state,memory,"user32.dll","IsWindow",{arg(0)}))return finish(invalid_argument);
            std::vector<std::uint32_t> values;
            if(symbol=="SetInputScope")values.push_back(d(1));
            else{const auto count=d(2);if(count>64 || (count && !arg(1)))return finish(invalid_argument);for(std::uint32_t i=0;i<count;++i)values.push_back(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+std::uint64_t{i}*4},32)));}
            const std::lock_guard lock(guard);scopes[{this,d(0)}]=std::move(values);return finish(0);
        }
        if(service.family=="query.dll"){
            // 沙盒沒有索引服務（cisvc）與內容篩選器登錄。
            if(symbol=="CIState")return finish(0x80070426U); // (pwcsCat, pwcsMachine, CI_STATE*)：ERROR_SERVICE_NOT_ACTIVE
            if(symbol=="LoadIFilter"){if(!arg(0) || !arg(2))return finish(invalid_argument);memory.store(GuestAddress{arg(2)},bits,0);return finish(0x80004005U);} // (pwcsPath, pUnkOuter, void** ppIUnk)
            // LocateCatalogs(pwszScope, iBmk, pwszMachine, pccMachine, pwszCat, pccCat)：沒有涵蓋該範圍的目錄 → S_FALSE
            if(!arg(0))return finish(invalid_argument);return finish(1);
        }
        if(service.family=="schannel.dll")return finish(1); // SslEmptyCache(pszTargetName, dwFlags)：TLS 工作階段不跨連線快取，沒有項目要清除
        return finish(0); // PSRefreshPropertySchema()：屬性結構描述是內建的，不需重新載入
    }catch(const MemoryFault&){return finish(invalid_argument);}
}
// hlink：HlinkIsShortcut、HlinkTranslateURL、HlinkGetSpecialReference；cryptdlg：GetFriendlyNameOfCertA／W。
if((service.family=="hlink.dll" && (service.symbol=="HlinkIsShortcut" || service.symbol=="HlinkTranslateURL" || service.symbol=="HlinkGetSpecialReference")) ||
   (service.family=="cryptdlg.dll" && service.symbol.starts_with("GetFriendlyNameOfCert"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t invalid_argument=0x80070057U,bad_pointer=0x80004003U,out_of_memory=0x8007000eU;
    const auto task_string=[&](const std::u16string& text)->std::uint64_t{
        const auto bytes=utf16_bytes(text);const auto copy=nested_service(state,memory,"ole32.dll","CoTaskMemAlloc",{bytes.size()});
        if(copy)memory.write(GuestAddress{copy},bytes);return copy;};
    try{
        if(service.family=="cryptdlg.dll"){
            // (PCCERT_CONTEXT, pch, cch) → CertGetNameString 的易記顯示名稱（CERT_NAME_FRIENDLY_DISPLAY_TYPE 5）。
            return finish(nested_service(state,memory,"crypt32.dll",symbol.ends_with('W')?"CertGetNameStringW":"CertGetNameStringA",{arg(0),5,0,0,arg(1),arg(2)&0xffffffffULL}));
        }
        if(symbol=="HlinkIsShortcut"){
            // (LPCWSTR pwzFileName)：副檔名是 .url 回 S_OK，否則 S_FALSE。
            if(!arg(0))return finish(invalid_argument);auto name=read_utf16(memory,GuestAddress{arg(0)},2048);
            if(name.size()<4)return finish(1);auto tail=name.substr(name.size()-4);for(auto& c:tail)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
            return finish(tail==u".url"?0U:1U);
        }
        if(symbol=="HlinkTranslateURL"){
            // (pwzURL, grfFlags, LPWSTR* ppwzTranslatedURL)：沒有需要改寫的 URL 形式，回傳以 CoTaskMemAlloc 配置的副本。
            if(!arg(2))return finish(bad_pointer);memory.store(GuestAddress{arg(2)},bits,0);if(!arg(0))return finish(invalid_argument);
            const auto copy=task_string(read_utf16(memory,GuestAddress{arg(0)},8192));if(!copy)return finish(out_of_memory);
            memory.store(GuestAddress{arg(2)},bits,copy);return finish(0);
        }
        // HlinkGetSpecialReference(uReference, LPWSTR* ppwzReference)：HLSR_HOME 0、HLSR_SEARCHPAGE 1 讀 HKCU\Software\Microsoft\Internet Explorer\Main 的
        // "Start Page"／"Search Page"；HLSR_HISTORYFOLDER 2 未提供。
        if(!arg(1))return finish(bad_pointer);memory.store(GuestAddress{arg(1)},bits,0);
        const auto reference=static_cast<std::uint32_t>(arg(0));if(reference>2)return finish(invalid_argument);if(reference==2)return finish(0x80004001U);
        const auto key=utf16_bytes(u"Software\\Microsoft\\Internet Explorer\\Main"),value=utf16_bytes(reference==0?u"Start Page":u"Search Page");
        constexpr std::size_t capacity=4096;
        const auto scratch=allocate_heap(memory,key.size()+value.size()+capacity+8);if(!scratch)return finish(out_of_memory);
        const auto value_at=scratch+key.size(),size_at=value_at+value.size(),data_at=size_at+8;
        memory.write(GuestAddress{scratch},key);memory.write(GuestAddress{value_at},value);memory.store(GuestAddress{size_at},32,capacity);
        const auto status=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegGetValueW",{x86_?0x80000001ULL:0xffffffff80000001ULL,scratch,value_at,2,0,data_at,size_at}));
        std::u16string text;if(!status)text=read_utf16(memory,GuestAddress{data_at},capacity/2);
        (void)free_heap(memory,scratch,state);
        if(status)return finish(0x80070000U|(status&0xffffU));
        const auto copy=task_string(text);if(!copy)return finish(out_of_memory);
        memory.store(GuestAddress{arg(1)},bits,copy);return finish(0);
    }catch(const MemoryFault&){return finish(invalid_argument);}
}
// ieframe／shdocvw 的網路工作階段計數與登錄輔助；inetcomm 的相容模式。
if(((service.family=="ieframe.dll" || service.family=="shdocvw.dll") && service.symbol=="SetQueryNetSessionCount") ||
   (service.family=="ieframe.dll" && (service.symbol=="IEGetWriteableHKCU" || service.symbol=="IERefreshElevationPolicy")) || (service.family=="inetcomm.dll" && service.symbol=="MimeOleSetCompatMode")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(symbol=="SetQueryNetSessionCount"){
        // (SESSION_QUERY 0／SESSION_INCREMENT 1／SESSION_DECREMENT 2) → 目前的瀏覽工作階段數。計數只在本程序內（真實系統是整個登入工作階段共用）。
        static std::mutex guard;static std::map<const WindowsServices*,std::int32_t> counts;
        const std::lock_guard lock(guard);auto& count=counts[this];const auto operation=static_cast<std::uint32_t>(arg(0));
        if(operation==1)++count;else if(operation==2 && count>0)--count;
        return finish(static_cast<std::uint32_t>(count));
    }
    if(symbol=="IEGetWriteableHKCU"){
        // (HKEY* phKey)：沒有受保護模式，直接開啟目前使用者的登錄根機碼（呼叫端以 RegCloseKey 關閉）。
        if(!arg(0))return finish(0x80070057U);
        const auto status=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegOpenCurrentUser",{0xf003fULL,arg(0)}));
        return finish(status?0x80070000U|(status&0xffffU):0U);
    }
    // IERefreshElevationPolicy()：沒有提升權限原則快取。MimeOleSetCompatMode(dwMode)：相容旗標沒有對應的行為差異，接受。
    return finish(0);
}
// mstask：NetrJobEnum(ServerName, LPAT_ENUM_CONTAINER｛EntriesRead, Buffer｝, PrefMaxLen, TotalEntries*, ResumeHandle*)。
// AT 排程服務已移除，與 NetScheduleJobEnum 相同回 ERROR_NOT_SUPPORTED；輸出先歸零。其餘三個 NetrJob* 以別名轉到 NetScheduleJob*。
if(service.family=="mstask.dll" && service.symbol=="NetrJobEnum"){
    const WindowsCall arg(state,memory,service);const unsigned unit=x86_?4U:8U;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(!arg(1) || !arg(3))return finish(87);
        memory.store(GuestAddress{arg(1)},32,0);memory.store(GuestAddress{arg(1)+unit},static_cast<std::uint8_t>(unit*8),0);memory.store(GuestAddress{arg(3)},32,0);
        return finish(50);
    }catch(const MemoryFault&){return finish(87);}
}
