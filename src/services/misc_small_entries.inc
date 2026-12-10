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
        if(symbol=="WSCWriteNameSpaceOrder"){
            // (LPGUID lpProviderId 陣列, DWORD dwNumberOfEntries)：回傳錯誤碼。命名空間提供者的順序由引擎固定，不能重排。
            if(!arg(0) || !static_cast<std::uint32_t>(arg(1)))return finish(wsa_fault);
            return finish(administrator()?wsa_no_recovery:wsa_access);
        }
        if(symbol=="WSCUpdateProvider"){ // 與 WSCInstallProvider 相同的引數；目錄固定，不能更新提供者。
            if(!arg(0) || !arg(1) || !arg(2) || !static_cast<std::uint32_t>(arg(3)))return error_out(arg(4),wsa_fault);
            return error_out(arg(4),administrator()?wsa_no_recovery:wsa_access);
        }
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
        if(service.family=="clusapi.dll"){
            // 其餘叢集入口（引數個數依公開標頭 clusapi.h）：沒有叢集服務，任何叢集、節點、群組、資源、網路、登錄機碼、列舉或通知 handle 都不可能存在。
            // 回傳 handle／BOOL 的入口回 NULL／FALSE 並設 ERROR_INVALID_HANDLE；回傳狀態列舉的入口回「未知」（-1）；其餘回錯誤碼。
            static constexpr std::string_view zero_results[]{"CanResourceBeDependent","CloseClusterGroup","CloseClusterNetInterface","CloseClusterNetwork","CloseClusterNode","CloseClusterNotifyPort","CloseClusterResource","ClusterGroupOpenEnum","ClusterNetworkOpenEnum","ClusterNodeOpenEnum","ClusterResourceOpenEnum","ClusterResourceTypeOpenEnum","CreateClusterGroup","CreateClusterNotifyPort","CreateClusterResource","GetClusterFromGroup","GetClusterFromNetInterface","GetClusterFromNetwork","GetClusterFromNode","GetClusterFromResource","GetClusterGroupKey","GetClusterKey","GetClusterNetInterfaceKey","GetClusterNetworkKey","GetClusterNodeKey","GetClusterResourceKey","GetClusterResourceNetworkName","GetClusterResourceTypeKey","OpenClusterGroup","OpenClusterNetInterface","OpenClusterNetwork","OpenClusterNode","OpenClusterResource"};
            static constexpr std::string_view state_results[]{"GetClusterGroupState","GetClusterNetInterfaceState","GetClusterNetworkState","GetClusterNodeState","GetClusterResourceState"};
            if(symbol=="RestoreClusterDatabase" || symbol=="SetClusterServiceAccountPassword")return finish(server_unavailable); // 以名稱指定叢集：連不到叢集服務
            if(std::find(std::begin(zero_results),std::end(zero_results),symbol)!=std::end(zero_results)){last_error_=invalid_handle;return finish(0);}
            if(std::find(std::begin(state_results),std::end(state_results),symbol)!=std::end(state_results)){last_error_=invalid_handle;return finish(0xffffffffU);}
            return finish(invalid_handle);
        }
        if(symbol=="FwpmEngineOpen0"){
            // (serverName, authnService, authIdentity, session, HANDLE* engineHandle)：基礎篩選引擎服務不存在。
            if(!arg(4))return finish(invalid_parameter);memory.store(GuestAddress{arg(4)},bits,0);return finish(not_registered);
        }
        if(symbol=="FwpmFreeMemory0"){if(arg(0))memory.store(GuestAddress{arg(0)},bits,0);return finish(0);} // void (void** p)：沒有配置過任何區塊
        if(symbol=="FwpmGetAppIdFromFileName0"){if(arg(1))memory.store(GuestAddress{arg(1)},bits,0);return finish(arg(0) && arg(1)?50U:invalid_parameter);} // (檔名, FWP_BYTE_BLOB**)：不提供 NT 裝置路徑形式的應用程式識別碼
        if(service.family=="fwpuclnt.dll")return finish(invalid_handle); // 其餘入口都需要引擎 handle
        if(symbol.starts_with("MprInfo")){
            // 路由資訊區塊（rtinfo.h 的 RTR_INFO_BLOCK_HEADER｛Version, Size, TocEntriesCount, RTR_TOC_ENTRY[]｛InfoType, InfoSize, Count, Offset｝｝）：
            // 純資料操作，不需要路由服務。每次修改產生新的區塊（客體堆積，MprInfoDelete 釋放），資料以 8 位元組對齊接在目錄之後。
            struct Entry{std::uint32_t type,size,count;std::vector<std::uint8_t> data;};
            constexpr std::uint32_t not_found=1168,already_exists=183,no_memory=8;
            const auto parse=[&](std::uint64_t header,std::uint32_t& version,std::vector<Entry>& entries)->bool{
                if(!header)return false;version=static_cast<std::uint32_t>(memory.load(GuestAddress{header},32));
                const auto total=static_cast<std::uint32_t>(memory.load(GuestAddress{header+4},32)),count=static_cast<std::uint32_t>(memory.load(GuestAddress{header+8},32));
                if(count>4096 || total<12U+count*16U || total>(64U<<20))return false;
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=header+12+std::uint64_t{i}*16;Entry entry{static_cast<std::uint32_t>(memory.load(GuestAddress{at},32)),static_cast<std::uint32_t>(memory.load(GuestAddress{at+4},32)),static_cast<std::uint32_t>(memory.load(GuestAddress{at+8},32)),{}};
                    const auto offset=static_cast<std::uint32_t>(memory.load(GuestAddress{at+12},32));const auto bytes=std::uint64_t{entry.size}*entry.count;
                    if(bytes>total || offset>total-bytes)return false;entry.data.resize(bytes);if(bytes)memory.read(GuestAddress{header+offset},entry.data);entries.push_back(std::move(entry));
                }
                return true;};
            const auto build=[&](std::uint32_t version,const std::vector<Entry>& entries,std::uint64_t output)->std::uint32_t{
                std::size_t total=12+entries.size()*16;total=(total+7)&~std::size_t{7};const auto data_start=total;for(const auto& entry:entries)total+=(entry.data.size()+7)&~std::size_t{7};
                if(total>(64U<<20))return no_memory;const auto block=allocate_heap(memory,total);if(!block)return no_memory;
                memory.fill(GuestAddress{block},0,total);memory.store(GuestAddress{block},32,version);memory.store(GuestAddress{block+4},32,total);memory.store(GuestAddress{block+8},32,entries.size());
                auto offset=data_start;
                for(std::size_t i=0;i<entries.size();++i){
                    const auto at=block+12+i*16;memory.store(GuestAddress{at},32,entries[i].type);memory.store(GuestAddress{at+4},32,entries[i].size);memory.store(GuestAddress{at+8},32,entries[i].count);memory.store(GuestAddress{at+12},32,offset);
                    if(!entries[i].data.empty())memory.write(GuestAddress{block+offset},entries[i].data);offset+=(entries[i].data.size()+7)&~std::size_t{7};
                }
                memory.store(GuestAddress{output},bits,block);return 0;};
            if(symbol=="MprInfoCreate"){if(!arg(1))return finish(invalid_parameter);return finish(build(static_cast<std::uint32_t>(arg(0)),{},arg(1)));} // (version, header**)
            if(symbol=="MprInfoDelete"){if(!arg(0))return finish(invalid_parameter);(void)free_heap(memory,arg(0),state);return finish(0);}
            std::uint32_t version=0;std::vector<Entry> entries;if(!parse(arg(0),version,entries))return finish(invalid_parameter);
            if(symbol=="MprInfoBlockQuerySize")return finish(memory.load(GuestAddress{arg(0)+4},32)); // 回傳區塊大小
            const auto type=static_cast<std::uint32_t>(arg(1));const auto found=std::find_if(entries.begin(),entries.end(),[&](const Entry& entry){return entry.type==type;});
            if(symbol=="MprInfoBlockFind"){
                // (header, type, DWORD* itemSize, DWORD* itemCount, BYTE** data)：三個輸出都可為 NULL；資料指標指向區塊內部。
                if(found==entries.end())return finish(not_found);const auto index=static_cast<std::uint64_t>(found-entries.begin());
                if(arg(2))memory.store(GuestAddress{arg(2)},32,found->size);if(arg(3))memory.store(GuestAddress{arg(3)},32,found->count);
                if(arg(4))memory.store(GuestAddress{arg(4)},bits,arg(0)+memory.load(GuestAddress{arg(0)+12+index*16+12},32));
                return finish(0);
            }
            if(symbol=="MprInfoRemoveAll" || symbol=="MprInfoDuplicate"){ // (header, newHeader**)
                if(!arg(1))return finish(invalid_parameter);if(symbol=="MprInfoRemoveAll")entries.clear();return finish(build(version,entries,arg(1)));
            }
            if(symbol=="MprInfoBlockRemove"){ // (header, type, newHeader**)
                if(!arg(2))return finish(invalid_parameter);if(found==entries.end())return finish(not_found);entries.erase(found);return finish(build(version,entries,arg(2)));
            }
            // MprInfoBlockAdd／MprInfoBlockSet(header, type, itemSize, itemCount, data, newHeader**)
            const bool add=symbol=="MprInfoBlockAdd";const auto size=static_cast<std::uint32_t>(arg(2)),count=static_cast<std::uint32_t>(arg(3));const auto bytes=std::uint64_t{size}*count;
            if(!arg(5) || bytes>(16U<<20) || (bytes && !arg(4)))return finish(invalid_parameter);
            if(add?found!=entries.end():found==entries.end())return finish(add?already_exists:not_found);
            Entry entry{type,size,count,std::vector<std::uint8_t>(bytes)};if(bytes)memory.read(GuestAddress{arg(4)},entry.data);
            if(add)entries.push_back(std::move(entry));else *found=std::move(entry);
            return finish(build(version,entries,arg(5)));
        }
        if(service.family=="mprapi.dll" && symbol!="MprAdminIsServiceRunning" && symbol!="MprConfigServerConnect" && symbol!="MprAdminGetErrorString"){
            // 其餘路由管理入口（引數個數依公開標頭 mprapi.h）：沒有路由及遠端存取服務，不可能有任何伺服器、設定或 MIB handle。
            if(symbol=="MprAdminServerConnect" || symbol=="MprAdminMIBServerConnect"){if(!arg(1))return finish(invalid_parameter);memory.store(GuestAddress{arg(1)},bits,0);return finish(server_unavailable);}
            if(symbol.ends_with("BufferFree"))return finish(0); // 沒有配置過任何緩衝區
            return finish(invalid_handle);
        }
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
     service.symbol=="BluetoothSendAuthenticationResponseEx" || service.symbol=="BluetoothUnregisterAuthentication" ||
     service.symbol=="BluetoothRegisterForAuthentication" || service.symbol=="BluetoothSendAuthenticationResponse" || service.symbol=="BluetoothUpdateDeviceRecord" ||
     service.symbol=="BluetoothSetServiceState" || service.symbol=="BluetoothEnumerateInstalledServices" || service.symbol=="BluetoothIsVersionAvailable" ||
     service.symbol=="BluetoothSetLocalServiceInfo" || service.symbol=="BluetoothGATTBeginReliableWrite")) ||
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
            if(symbol=="BluetoothRegisterForAuthenticationEx" || symbol=="BluetoothRegisterForAuthentication"){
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
            if(symbol=="BluetoothIsVersionAvailable"){const auto major=static_cast<std::uint8_t>(arg(0)),minor=static_cast<std::uint8_t>(arg(1));return finish(major<2U || (major==2U && minor<=1U)?1U:0U);} // 提供到 2.1 版介面
            if(symbol=="BluetoothSetLocalServiceInfo")return finish(arg(1) && arg(3)?50U:87U); // (hRadio, GUID*, instance, info*)：不能在宿主建立本機藍牙服務
            if(symbol=="BluetoothGATTBeginReliableWrite")return finish(arg(0) && arg(1)?0x80070032U:0x80070057U); // (hDevice, context*, flags)：不提供可靠寫入交易
            if(symbol=="BluetoothUpdateDeviceRecord")return finish(arg(0)?1168U:87U); // (device*)：沒有記住的裝置
            if(symbol=="BluetoothEnumerateInstalledServices" && !arg(2))return finish(87); // (hRadio, device*, DWORD* count, GUID*)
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
            if(symbol=="CreateVirtualDisk"){ // (…九個引數，最後一個是 HANDLE* out)：沒有 VHD 驅動程式，不能建立虛擬磁碟
                if(!arg(0) || !arg(1) || !arg(8))return finish(87);memory.store(GuestAddress{arg(8)},bits,0);return finish(50);
            }
            if(symbol!="GetStorageDependencyInformation")return finish(6); // 其餘入口（引數個數依公開標頭 virtdisk.h）都需要虛擬磁碟 handle，而它不可能存在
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
                const unsigned out=symbol.starts_with("DsBindWithCred")?3U:symbol.starts_with("DsBindWithSpn")?4U:2U; // WithCred 多一個認證、WithSpn 再多一個 SPN
                if(!arg(out))return finish(87);memory.store(GuestAddress{arg(out)},bits,0);return finish(no_such_domain);
            }
            // 繫結永遠失敗，所以沒有發出過目錄服務 handle，也沒有配置過任何結果緩衝。引數個數依公開標頭 ntdsapi.h。
            if(symbol.starts_with("DsUnBind")){if(!arg(0))return finish(87);return finish(memory.load(GuestAddress{arg(0)},bits)?6U:0U);} // (HANDLE* phDS)
            if(symbol.starts_with("DsFree") || symbol=="DsReplicaFreeInfo")return finish(0); // 釋放函式：沒有可釋放的緩衝（無回傳值）
            if(symbol.starts_with("DsList") || symbol.starts_with("DsReplica") || symbol.starts_with("DsRemoveDs") || symbol.starts_with("DsMapSchemaGuids") || symbol.starts_with("DsGetDomainControllerInfo") ||
               symbol.starts_with("DsWriteAccountSpn") || symbol.starts_with("DsAddSidHistory") || symbol.starts_with("DsInheritSecurityIdentity"))return finish(arg(0)?6U:87U); // 第一個引數是目錄服務 handle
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
// mpr：連線對話框與連線屬性。沙盒沒有「連線網路磁碟機」介面。
if(service.family=="mpr.dll" && (service.symbol.starts_with("WNetConnectionDialog1") || service.symbol.starts_with("WNetDisconnectDialog") || service.symbol.starts_with("WNetSetConnection"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t cancelled=0xffffffffU; // 文件：使用者取消對話框時回 −1
    try{
        if(symbol.starts_with("WNetSetConnection")){
            // (lpName, dwProperty, pvValue)：內建的網路提供者沒有可設定的連線屬性。
            if(!arg(0) || !arg(2))return finish(87);return finish(50);
        }
        if(symbol=="WNetDisconnectDialog"){ // (hwnd, dwType)：RESOURCETYPE_DISK 1／PRINT 2
            const auto type=static_cast<std::uint32_t>(arg(1));if(type!=1 && type!=2)return finish(66);return finish(cancelled);
        }
        if(!arg(0))return finish(87);
        const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)},32));
        if(symbol.starts_with("WNetConnectionDialog1")){
            // CONNECTDLGSTRUCT｛cbStructure, hwndOwner, lpConnRes, dwFlags, dwDevNum｝：需要使用者在對話框選擇，視同取消。
            if(size<3*unit+8 || !memory.load(GuestAddress{arg(0)+2*unit},bits))return finish(87);
            return finish(cancelled);
        }
        // WNetDisconnectDialog1：DISCDLGSTRUCT｛cbStructure, hwndOwner, lpLocalName, lpRemoteName, dwFlags｝。不需要介面的部分照做：
        // 直接中斷指定的連線（DISC_UPDATE_PROFILE 1 → CONNECT_UPDATE_PROFILE）；有開啟中的檔案時原本會詢問，這裡不強制中斷並回傳該錯誤。
        if(size<4*unit+4)return finish(87);
        const auto local=memory.load(GuestAddress{arg(0)+2*unit},bits),remote=memory.load(GuestAddress{arg(0)+3*unit},bits);
        const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+4*unit},32));
        if(!local && !remote)return finish(87);
        return finish(nested_service(state,memory,"mpr.dll",symbol.ends_with('W')?"WNetCancelConnection2W":"WNetCancelConnection2A",{local?local:remote,flags&1U,0})&0xffffffffULL);
    }catch(const MemoryFault&){return finish(87);}
}
// ctl3d32.dll：16 位元時代的立體控制項外觀程式庫。Win32（NT 4 起）的控制項本身就是立體外觀，這個 DLL 在系統上只保留介面、不做子類別化：
// 版本回 2.31，登錄與子類別化回 FALSE（沒有做任何事），色彩與設定變更通知接受，視窗程序轉給預設視窗程序。
if(service.family=="ctl3d32.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(symbol=="Ctl3dGetVer")return finish(0x0231);
    if(symbol=="Ctl3dAutoSubclass" || symbol=="Ctl3dAutoSubclassEx" || symbol=="Ctl3dColorChange" || symbol=="Ctl3dUnregister")return finish(1);
    // 五個控制項視窗程序：程式庫不做子類別化，被直接設成視窗程序時交給預設視窗程序（ANSI）。
    // *WndProc3d 以別名直接指到 user32 的 DefWindowProcA（視窗程序會回呼客體，不能在這裡巢狀呼叫）。
    return finish(0); // Ctl3dEnabled、Ctl3dRegister、Ctl3dSubclass*、Ctl3dUnsubclassCtl、Ctl3dIsAutoSubclass、Ctl3dUnAutoSubclass、Ctl3dCtlColor(Ex)（NULL 筆刷）、Ctl3dDlgFramePaint、Ctl3dDlgProc、Ctl3dWinIniChange
}
// wintrust：內建信任提供者與 SIP 的註冊入口。Authenticode／目錄驗證與主體介面由引擎內建、不經登錄的提供者表，所以註冊與取消註冊沒有要寫入的東西，回 S_OK。
// 不寫入 Providers\\Trust 的階段函式名稱：那些階段函式（SoftpubLoadMessage 等）尚未以獨立匯出提供，寫入會讓 WintrustLoadFunctionPointers 取得空指標。
if(service.family=="wintrust.dll" && (service.symbol=="SoftpubDllRegisterServer" || service.symbol=="SoftpubDllUnregisterServer" || service.symbol=="mscat32DllRegisterServer" ||
   service.symbol=="mscat32DllUnregisterServer" || service.symbol=="mssip32DllRegisterServer" || service.symbol=="mssip32DllUnregisterServer")){
    const WindowsCall arg(state,memory,service);arg.return_to(state,0);return std::nullopt;
}
// combase：RoReportUnhandledError(IRestrictedErrorInfo*)、RoGetServerActivatableClasses(HSTRING serverName, HSTRING** activatableClassIds, DWORD* count)。
// 沒有附加的偵錯工具可接收未處理錯誤的回報；沙盒沒有以封裝資訊清單登錄的跨程序 WinRT 伺服器。
if(service.family=="combase.dll" && (service.symbol=="RoReportUnhandledError" || service.symbol=="RoGetServerActivatableClasses")){
    const WindowsCall arg(state,memory,service);const unsigned unit=x86_?4U:8U;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(service.symbol=="RoReportUnhandledError")return finish(arg(0)?0U:0x80070057U);
        if(!arg(1) || !arg(2))return finish(0x80070057U);
        memory.check(GuestAddress{arg(1)},unit,Access::Write);memory.check(GuestAddress{arg(2)},4,Access::Write);
        memory.store(GuestAddress{arg(1)},static_cast<std::uint8_t>(unit*8),0);memory.store(GuestAddress{arg(2)},32,0);
        return finish(0x80040154U); // REGDB_E_CLASSNOTREG：找不到這個伺服器名稱
    }catch(const MemoryFault&){return finish(0x80004003U);}
}
// win32u：NtGdiSetLayout(hdc, wox, layout)。wox 是呼叫端預先算好的視窗原點修正（−1 表示不指定）；版面與原點由 gdi32 的 SetLayout 一併處理。
if(service.family=="win32u.dll" && service.symbol=="NtGdiSetLayout"){
    const WindowsCall arg(state,memory,service);arg.return_to(state,nested_service(state,memory,"gdi32.dll","SetLayout",{arg(0),arg(2)&0xffffffffULL})&0xffffffffULL);return std::nullopt;
}
// fltlib（檔案系統迷你篩選器管理員）、wldp（Windows 鎖定原則）、wnaspi32（ASPI SCSI 層）、ctapi32（晶片卡終端機）：沙盒沒有這些裝置或核心元件，回報實際狀態。
if(service.family=="fltlib.dll" || service.family=="wldp.dll" || service.family=="wnaspi32.dll" || service.family=="ctapi32.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(service.family=="fltlib.dll"){
            // 沒有篩選器管理員：沒有已載入的迷你篩選器，也沒有通訊埠；載入／卸載需要 SeLoadDriverPrivilege（10），具備時仍找不到篩選器服務。
            if(symbol=="FilterFindClose")return finish(arg(0)?0x80070006U:0x80070057U); // 沒有發過搜尋 handle
            if(symbol=="FilterFindFirst"){
                if(!arg(3) || !arg(4))return finish(0x80070057U);
                memory.store(GuestAddress{arg(3)},32,0);memory.store(GuestAddress{arg(4)},bits,x86_?0xffffffffULL:~0ULL);return finish(0x80070103U); // ERROR_NO_MORE_ITEMS
            }
            if(symbol=="FilterConnectCommunicationPort"){
                if(!arg(0) || !arg(5))return finish(0x80070057U);
                memory.store(GuestAddress{arg(5)},bits,x86_?0xffffffffULL:~0ULL);return finish(0x80070002U); // 找不到這個通訊埠
            }
            if(symbol!="FilterLoad" && symbol!="FilterUnload"){
                // 其餘入口（引數個數依公開標頭 fltuser.h）：沒有篩選器、執行個體、磁碟區掛接點或通訊埠。
                const auto invalid=x86_?0xffffffffULL:~0ULL;
                if(symbol=="FilterVolumeFindFirst"){if(!arg(3) || !arg(4))return finish(0x80070057U);memory.store(GuestAddress{arg(3)},32,0);memory.store(GuestAddress{arg(4)},bits,invalid);return finish(0x80070103U);} // 沒有掛接篩選器的磁碟區
                if(symbol=="FilterVolumeInstanceFindFirst" || symbol=="FilterInstanceFindFirst"){
                    if(!arg(0) || !arg(4) || !arg(5))return finish(0x80070057U);memory.store(GuestAddress{arg(4)},32,0);memory.store(GuestAddress{arg(5)},bits,invalid);
                    return finish(symbol=="FilterInstanceFindFirst"?0x801f0013U:0x80070103U); // 找不到篩選器／磁碟區上沒有執行個體
                }
                if(symbol=="FilterCreate"){if(!arg(0) || !arg(1))return finish(0x80070057U);memory.store(GuestAddress{arg(1)},bits,invalid);return finish(0x801f0013U);}
                if(symbol=="FilterAttach" || symbol=="FilterAttachAtAltitude" || symbol=="FilterDetach" || symbol=="FilterInstanceCreate")return finish(arg(0) && arg(1)?0x801f0013U:0x80070057U);
                if(symbol=="FilterGetDosName")return finish(arg(0) && arg(1)?0x801f0014U:0x80070057U); // ERROR_FLT_VOLUME_NOT_FOUND
                return finish(0x80070006U); // 需要篩選器、執行個體、搜尋或通訊埠 handle
            }
            if(!arg(0))return finish(0x80070057U);
            initialize_tokens();
            return finish(runtime_.token_objects.at(effective_token_id()).has_privilege(10,true)?0x801f0013U:0x80070522U); // ERROR_FLT_FILTER_NOT_FOUND／ERROR_PRIVILEGE_NOT_HELD
        }
        if(service.family=="wldp.dll"){
            // 沒有啟用 Device Guard／S 模式：未鎖定、沒有鎖定原則、沒有動態程式碼原則。
            if(symbol=="WldpGetLockdownPolicy"){ // (WLDP_HOST_INFORMATION*, DWORD* lockdownState, flags)
                if(!arg(1))return finish(0x80070057U);memory.store(GuestAddress{arg(1)},32,0);return finish(0);
            }
            if(!arg(0))return finish(0x80070057U);
            memory.store(GuestAddress{arg(0)},32,0);return finish(0); // WLDP_WINDOWS_LOCKDOWN_MODE_UNLOCKED／FALSE
        }
        if(service.family=="wnaspi32.dll"){
            // 沒有 SCSI 主機介面卡。SRB：BYTE SRB_Cmd, SRB_Status, SRB_HaId, SRB_Flags。
            if(symbol=="GetASPI32SupportInfo")return finish(0xe800U); // HIBYTE＝SS_NO_ADAPTERS、LOBYTE＝介面卡數 0
            if(symbol=="GetASPI32DLLVersion")return finish(1);
            if(symbol=="SendASPI32Command"){
                if(!arg(0))return finish(0x80U); // SS_INVALID_CMD
                memory.store(GuestAddress{arg(0)+1},8,0x81);return finish(0x81U); // SS_INVALID_HA
            }
            return finish(0); // GetASPI32Buffer／FreeASPI32Buffer／TranslateASPI32Address：FALSE
        }
        // ctapi32：沒有讀卡機。CT_init／CT_data／CT_close 回 ERR_CT（−8，終端機錯誤）；回傳型別為 char。
        return finish(0xfffffff8U);
    }catch(const MemoryFault&){return finish(service.family=="wnaspi32.dll"?0U:service.family=="ctapi32.dll"?0xffffffffU:0x80004003U);}
}
// authz：資源管理員與用戶端內容。內容以一個模擬 token 表示，存取檢查交給 advapi32 的 AccessCheck（同一套 DACL 評估）。
// 限制：不支援物件型別清單、額外的安全描述元、稽核與動態群組回呼；AuthzInitializeContextFromSid 只接受目前使用者的 SID（沒有帳戶資料庫可展開其他 SID 的群組）。
if(service.family=="authz.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto fail=[&](std::uint32_t error){last_error_=error;return finish(0);};
    struct AuthzState{std::set<std::uint64_t> managers;std::map<std::uint64_t,std::uint64_t> contexts;};
    static std::mutex authz_mutex;static std::map<const WindowsServices*,AuthzState> authz_states;
    std::lock_guard authz_lock(authz_mutex);auto& authz=authz_states[this];
    const auto pseudo=x86_?0xffffffffULL:~0ULL; // GetCurrentProcess()
    try{
        if(symbol=="AuthzInitializeResourceManager"){ // (flags, accessCheck, computeGroups, freeGroups, name, AUTHZ_RESOURCE_MANAGER_HANDLE*)
            if(!arg(5))return fail(87);memory.check(GuestAddress{arg(5)},unit,Access::Write);
            const auto handle=allocate_heap(memory,16);if(!handle)return fail(8);
            authz.managers.insert(handle);memory.store(GuestAddress{arg(5)},bits,handle);return finish(1);
        }
        if(symbol=="AuthzFreeResourceManager"){
            if(!authz.managers.erase(arg(0)))return fail(6);(void)free_heap(memory,arg(0),state);return finish(1);
        }
        if(symbol=="AuthzFreeContext"){
            const auto found=authz.contexts.find(arg(0));if(found==authz.contexts.end())return fail(6);
            (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{found->second});(void)free_heap(memory,arg(0),state);authz.contexts.erase(found);return finish(1);
        }
        if(symbol=="AuthzInitializeContextFromToken" || symbol=="AuthzInitializeContextFromSid"){
            // (flags, token 或 SID, hRM, LARGE_INTEGER* expiration, LUID identifier, dynamicGroupArgs, AUTHZ_CLIENT_CONTEXT_HANDLE*)
            if(!arg(1) || !arg(6) || !authz.managers.contains(arg(2)))return fail(87);
            memory.check(GuestAddress{arg(6)},unit,Access::Write);
            const auto cell=allocate_heap(memory,512);if(!cell)return fail(8);
            auto source=arg(1);bool opened=false;std::uint32_t error=0;
            if(symbol=="AuthzInitializeContextFromSid"){
                if(!nested_service(state,memory,"advapi32.dll","OpenProcessToken",{pseudo,0xaULL,cell}))error=last_error_?last_error_:5; // TOKEN_DUPLICATE|TOKEN_QUERY
                else{
                    source=memory.load(GuestAddress{cell},bits);opened=true;
                    if(!nested_service(state,memory,"advapi32.dll","GetTokenInformation",{source,1,cell+16,480,cell+8}))error=last_error_?last_error_:122;
                    else if(!nested_service(state,memory,"advapi32.dll","EqualSid",{arg(1),memory.load(GuestAddress{cell+16},bits)}))error=1332; // ERROR_NONE_MAPPED
                }
            }
            std::uint64_t token=0;
            if(!error){
                // TOKEN_QUERY|TOKEN_IMPERSONATE|TOKEN_DUPLICATE、SecurityImpersonation、TokenImpersonation
                if(!nested_service(state,memory,"advapi32.dll","DuplicateTokenEx",{source,0xeULL,0,2,2,cell}))error=last_error_?last_error_:5;
                else token=memory.load(GuestAddress{cell},bits);
            }
            if(opened)(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{source});
            (void)free_heap(memory,cell,state);
            if(error)return fail(error);
            const auto handle=allocate_heap(memory,16);if(!handle){(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{token});return fail(8);}
            authz.contexts[handle]=token;memory.store(GuestAddress{arg(6)},bits,handle);return finish(1);
        }
        if(symbol=="AuthzAccessCheck"){
            // (flags, hCtx, AUTHZ_ACCESS_REQUEST*｛DesiredAccess, PrincipalSelfSid, ObjectTypeList, ObjectTypeListLength, OptionalArguments｝, hAudit, PSD,
            //  OptionalSDs, count, AUTHZ_ACCESS_REPLY*｛ResultListLength, GrantedAccessMask*, SaclEvaluationResults*, Error*｝, AUTHZ_ACCESS_CHECK_RESULTS_HANDLE*)
            const auto found=authz.contexts.find(arg(1));if(found==authz.contexts.end())return fail(6);
            if(!arg(2) || !arg(4) || !arg(7))return fail(87);
            const auto desired=memory.load(GuestAddress{arg(2)},32);
            if(memory.load(GuestAddress{arg(2)+2*unit},bits) || (arg(5) && (arg(6)&0xffffffffULL)))return fail(50); // 物件型別清單／額外描述元
            const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(7)},32));
            const auto granted_out=memory.load(GuestAddress{arg(7)+unit},bits),error_out=memory.load(GuestAddress{arg(7)+3*unit},bits);
            if(count!=1 || !granted_out || !error_out)return fail(87);
            const auto cell=allocate_heap(memory,128);if(!cell)return fail(8);
            // cell：GENERIC_MAPPING（全 0，呼叫端應先對應泛用權限）、PRIVILEGE_SET 緩衝區 64、長度、授與遮罩、結果。
            for(unsigned at=0;at<128;at+=8)memory.store(GuestAddress{cell+at},64,0);
            memory.store(GuestAddress{cell+80},32,64);
            const auto checked=nested_service(state,memory,"advapi32.dll","AccessCheck",{arg(4),found->second,desired,cell,cell+16,cell+80,cell+88,cell+96});
            const auto failure=last_error_;const auto mask=memory.load(GuestAddress{cell+88},32);const bool allowed=memory.load(GuestAddress{cell+96},32)!=0;
            (void)free_heap(memory,cell,state);
            if(!checked)return fail(failure?failure:5);
            memory.store(GuestAddress{granted_out},32,allowed?mask:0);memory.store(GuestAddress{error_out},32,allowed?0:5);
            if(arg(8))memory.store(GuestAddress{arg(8)},bits,0);
            return finish(1);
        }
    }catch(const MemoryFault&){return fail(998);}
}
// httpapi（HTTP Server API）：沙盒沒有核心 HTTP 接聽器（http.sys）。工作階段、URL 群組與要求佇列的生命週期照做（佇列是可用 CloseHandle 關閉的真實 handle），
// 但 URL 無法登錄（等同沒有 URL 保留區的一般使用者：ERROR_ACCESS_DENIED），因此不會有連線與要求。回傳值都是 Win32 錯誤碼。
if(service.family=="httpapi.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    struct HttpServerState{std::uint64_t next{1};std::set<std::uint64_t> sessions;std::map<std::uint64_t,std::uint64_t> groups;};
    static std::mutex http_mutex;static std::map<const WindowsServices*,HttpServerState> http_states;
    std::lock_guard http_lock(http_mutex);auto& http=http_states[this];
    try{
        if(symbol=="HttpInitialize" || symbol=="HttpTerminate")return finish(0);
        if(symbol=="HttpCreateHttpHandle" || symbol=="HttpCreateRequestQueue"){
            const auto out=arg(symbol=="HttpCreateHttpHandle"?0:4);if(!out)return finish(87);memory.check(GuestAddress{out},unit,Access::Write);
            const auto handle=nested_service(state,memory,"kernel32.dll","CreateEventW",{0,1,0,0});if(!handle)return finish(last_error_?last_error_:8);
            memory.store(GuestAddress{out},bits,handle);return finish(0);
        }
        if(symbol=="HttpCloseRequestQueue")return finish(nested_service(state,memory,"kernel32.dll","CloseHandle",{arg(0)})?0U:6U);
        if(symbol=="HttpCreateServerSession"){
            if(!arg(1))return finish(87);memory.check(GuestAddress{arg(1)},8,Access::Write);
            const auto id=0xff00000000000000ULL|http.next++;http.sessions.insert(id);memory.store(GuestAddress{arg(1)},64,id);return finish(0);
        }
        if(symbol=="HttpCloseServerSession"){
            if(!http.sessions.erase(arg(0)))return finish(87);
            std::erase_if(http.groups,[&](const auto& row){return row.second==arg(0);});return finish(0);
        }
        if(symbol=="HttpCreateUrlGroup"){
            if(!arg(1) || !http.sessions.contains(arg(0)))return finish(87);memory.check(GuestAddress{arg(1)},8,Access::Write);
            const auto id=0xfe00000000000000ULL|http.next++;http.groups[id]=arg(0);memory.store(GuestAddress{arg(1)},64,id);return finish(0);
        }
        if(symbol=="HttpCloseUrlGroup")return finish(http.groups.erase(arg(0))?0U:87U);
        if(symbol=="HttpSetServerSessionProperty")return finish(http.sessions.contains(arg(0)) && arg(2)?0U:87U);
        if(symbol=="HttpSetUrlGroupProperty")return finish(http.groups.contains(arg(0)) && arg(2)?0U:87U);
        if(symbol=="HttpSetRequestQueueProperty")return finish(arg(0) && arg(2)?0U:87U);
        if(symbol=="HttpAddUrl")return finish(arg(0) && arg(1)?5U:87U);
        if(symbol=="HttpAddUrlToUrlGroup")return finish(http.groups.contains(arg(0)) && arg(1)?5U:87U);
        if(symbol=="HttpRemoveUrl")return finish(arg(0) && arg(1)?2U:87U);
        if(symbol=="HttpRemoveUrlFromUrlGroup")return finish(http.groups.contains(arg(0))?2U:87U);
        if(symbol=="HttpReceiveHttpRequest"){
            // (queue, RequestId, flags, buffer, length, bytesReturned, OVERLAPPED*)：指定既有要求時該連線不存在；等待新要求時永遠不會有（沒有已登錄的 URL）。
            if(!arg(0) || !arg(3))return finish(87);
            if(arg(1))return finish(1229); // ERROR_CONNECTION_INVALID
            return finish(arg(6)?997U:50U); // 非同步：ERROR_IO_PENDING（不會完成）；同步會永久阻塞，改回 ERROR_NOT_SUPPORTED
        }
        if(symbol=="HttpReceiveRequestEntityBody" || symbol=="HttpSendHttpResponse" || symbol=="HttpSendResponseEntityBody")return finish(arg(0)?1229U:87U);
        if(symbol=="HttpQueryServiceConfiguration")return finish(arg(7)?2U:87U); // 沒有任何 SSL／URL 保留區設定
        if(symbol=="HttpDeleteServiceConfiguration")return finish(arg(2)?2U:87U);
        if(symbol=="HttpSetServiceConfiguration")return finish(arg(2)?5U:87U);
    }catch(const MemoryFault&){return finish(998);}
}
// spoolss：列印路由器的狀態與模擬入口。路由器隨引擎內建、沒有獨立的啟動階段，也沒有 RPC 用戶端（呼叫一律來自本機）。
if(service.family=="spoolss.dll" && (service.symbol=="InitializeRouter" || service.symbol=="IsLocalCall" || service.symbol=="SplIsUpgrade" || service.symbol=="SpoolerHasInitialized" ||
   service.symbol=="WaitForSpoolerInitialization" || service.symbol=="ImpersonatePrinterClient" || service.symbol=="RevertToPrinterSelf")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(symbol=="SplIsUpgrade")return finish(0);
    if(symbol=="ImpersonatePrinterClient"){
        // (HANDLE token)：把 RevertToPrinterSelf 交回的 token 設回目前執行緒並關閉它。
        if(!arg(0)){last_error_=6;return finish(0);}
        if(!nested_service(state,memory,"advapi32.dll","SetThreadToken",{0,arg(0)}))return finish(0);
        (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{arg(0)});return finish(1);
    }
    if(symbol=="RevertToPrinterSelf"){
        // 取出目前執行緒的模擬 token（TOKEN_IMPERSONATE 4，以程序身分開啟）後還原為程序身分；沒有在模擬時回 NULL。
        const auto cell=allocate_heap(memory,unit);if(!cell){last_error_=8;return finish(0);}
        std::uint64_t token=0;
        if(nested_service(state,memory,"advapi32.dll","OpenThreadToken",{x86_?0xfffffffeULL:~1ULL,4,1,cell})){
            token=memory.load(GuestAddress{cell},static_cast<std::uint8_t>(unit*8));
            if(!nested_service(state,memory,"advapi32.dll","RevertToSelf",{})){(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{token});token=0;}
        }
        (void)free_heap(memory,cell,state);return finish(token);
    }
    return finish(1); // InitializeRouter、IsLocalCall、SpoolerHasInitialized、WaitForSpoolerInitialization
}
// apphelp：相容性檢查與每個程式的相容層設定（AppCompatFlags\\Layers）。沙盒沒有封鎖清單，檢查一律放行。
if(service.family=="apphelp.dll" && (service.symbol=="ApphelpCheckShellObject" || service.symbol=="ApphelpCheckInstallShieldPackage" || service.symbol=="ApphelpCheckMsiPackage" ||
   service.symbol=="SdbGetAppPatchDir" || service.symbol=="ShimFlushCache" || service.symbol=="SdbGetPermLayerKeys" || service.symbol=="SdbSetPermLayerKeys")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol=="ApphelpCheckShellObject"){ // (REFCLSID, BOOL shimIfNecessary, ULONGLONG* flags)：TRUE＝可以載入
            if(arg(2))memory.store(GuestAddress{arg(2)},64,0);return finish(1);
        }
        if(symbol=="ApphelpCheckInstallShieldPackage" || symbol=="ApphelpCheckMsiPackage" || symbol=="ShimFlushCache")return finish(1); // 沒有封鎖項目；沒有填充碼快取
        if(symbol=="SdbGetAppPatchDir"){ // (HSDB, LPWSTR path, DWORD cch)：〈Windows 目錄〉\AppPatch
            const auto capacity=static_cast<std::uint32_t>(arg(2));if(!arg(1) || !capacity)return finish(0x80070057U);
            const auto buffer=allocate_heap(memory,520);if(!buffer)return finish(0x8007000eU);
            const auto length=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetWindowsDirectoryW",{buffer,260}));
            auto path=length && length<260?read_utf16(memory,GuestAddress{buffer},260):std::u16string{};(void)free_heap(memory,buffer,state);
            if(path.empty())return finish(0x80004005U);
            if(path.back()!=u'\\')path.push_back(u'\\');path+=u"AppPatch";
            if(path.size()+1>capacity)return finish(0x8007007aU);
            memory.write(GuestAddress{arg(1)},utf16_bytes(path));return finish(0);
        }
        // SdbGetPermLayerKeys(path, buffer, DWORD* bytes, flags：GPLK_USER 1／GPLK_MACHINE 2)、SdbSetPermLayerKeys(path, layers, BOOL machine)
        constexpr std::u16string_view layers_key=u"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers";
        const auto key_bytes=utf16_bytes(layers_key);const auto key=allocate_heap(memory,key_bytes.size());if(!key){last_error_=8;return finish(0);}
        memory.write(GuestAddress{key},key_bytes);
        const auto root=[&](bool machine){return (x86_?0x80000000ULL:0xffffffff80000000ULL)|(machine?2U:1U);};
        std::uint64_t result=0;
        if(symbol=="SdbGetPermLayerKeys"){
            if(arg(0) && arg(2)){
                const auto flags=static_cast<std::uint32_t>(arg(3));std::uint32_t status=2;
                if(flags&1U)status=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegGetValueW",{root(false),key,arg(0),2,0,arg(1),arg(2)}));
                if(status && (flags&2U))status=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegGetValueW",{root(true),key,arg(0),2,0,arg(1),arg(2)}));
                result=status?0:1;if(status)last_error_=status;
            }else last_error_=87;
        }else if(arg(0)){
            const auto layers=arg(1)?read_utf16(memory,GuestAddress{arg(1)},4096):std::u16string{};
            const auto status=static_cast<std::uint32_t>(layers.empty()
                ?nested_service(state,memory,"advapi32.dll","RegDeleteKeyValueW",{root(arg(2)!=0),key,arg(0)})
                :nested_service(state,memory,"advapi32.dll","RegSetKeyValueW",{root(arg(2)!=0),key,arg(0),1,arg(1),(layers.size()+1)*2}));
            result=!status || (layers.empty() && status==2)?1:0;if(!result)last_error_=status;
        }else last_error_=87;
        (void)free_heap(memory,key,state);return finish(result);
    }catch(const MemoryFault&){return finish(0);}
}
// nddeapi（Network DDE 共用管理）：Windows Vista 起已不支援 Network DDE，DLL 仍在但所有函式回 NDDE_NOT_IMPLEMENTED（14）。
// 兩個回 BOOL 的名稱驗證函式回 FALSE。
if(service.family=="nddeapi.dll"){
    const WindowsCall arg(state,memory,service);arg.return_to(state,service.symbol.starts_with("NDdeIsValid")?0U:14U);return std::nullopt;
}
// crypt32：簽章與加密的組合函式，以既有的 CryptSignMessage／CryptEncryptMessage／CryptDecryptMessage／CryptVerifyMessageSignature 串接。
if(service.family=="crypt32.dll" && (service.symbol=="CryptSignAndEncryptMessage" || service.symbol=="CryptDecryptAndVerifyMessageSignature")){
    const WindowsCall arg(state,memory,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto fail=[&](std::uint32_t error){last_error_=error;return finish(0);};
    try{
        const auto cell=allocate_heap(memory,2*unit+8);if(!cell)return fail(8);
        std::uint64_t buffer=0,result=0;std::uint32_t error=0;
        if(service.symbol=="CryptSignAndEncryptMessage"){
            // (pSignPara, pEncryptPara, cRecipientCert, rgpRecipientCert, pbToBeSignedAndEncrypted, cb, pbSignedAndEncryptedBlob, pcb)：先產生含內容的簽章訊息，再把它加密。
            memory.store(GuestAddress{cell},bits,arg(4));memory.store(GuestAddress{cell+unit},32,arg(5)&0xffffffffULL);memory.store(GuestAddress{cell+unit+4},32,0);
            if(!(nested_service(state,memory,"crypt32.dll","CryptSignMessage",{arg(0),0,1,cell,cell+unit,0,cell+unit+4})&0xffffffffULL))error=last_error_?last_error_:87;
            const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{cell+unit+4},32));
            if(!error && !(buffer=allocate_heap(memory,size?size:1)))error=8;
            if(!error && !(nested_service(state,memory,"crypt32.dll","CryptSignMessage",{arg(0),0,1,cell,cell+unit,buffer,cell+unit+4})&0xffffffffULL))error=last_error_?last_error_:87;
            if(!error){
                result=nested_service(state,memory,"crypt32.dll","CryptEncryptMessage",{arg(1),arg(2),arg(3),buffer,memory.load(GuestAddress{cell+unit+4},32),arg(6),arg(7)})&0xffffffffULL;
                if(!result)error=last_error_;
            }
        }else{
            // (pDecryptPara, pVerifyPara, dwSignerIndex, pbEncryptedBlob, cb, pbDecrypted, pcbDecrypted, ppXchgCert, ppSignerCert)：解密後得到簽章訊息，再驗證並取出內容。
            memory.store(GuestAddress{cell},32,0);
            if(!(nested_service(state,memory,"crypt32.dll","CryptDecryptMessage",{arg(0),arg(3),arg(4),0,cell,0})&0xffffffffULL))error=last_error_?last_error_:87;
            const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{cell},32));
            if(!error && !(buffer=allocate_heap(memory,size?size:1)))error=8;
            if(!error && !(nested_service(state,memory,"crypt32.dll","CryptDecryptMessage",{arg(0),arg(3),arg(4),buffer,cell,arg(7)})&0xffffffffULL))error=last_error_?last_error_:87;
            if(!error){
                result=nested_service(state,memory,"crypt32.dll","CryptVerifyMessageSignature",{arg(1),arg(2),buffer,memory.load(GuestAddress{cell},32),arg(5),arg(6),arg(8)})&0xffffffffULL;
                if(!result)error=last_error_;
            }
        }
        if(buffer)(void)free_heap(memory,buffer,state);
        (void)free_heap(memory,cell,state);
        if(!result)return fail(error?error:87);
        return finish(1);
    }catch(const MemoryFault&){return fail(998);}
}
// kernel32／shell32：文件上已標為過時或不支援的入口。
if((service.family=="kernel32.dll" && (service.symbol=="SetTimerQueueTimer" || service.symbol=="SetMessageWaitingIndicator" || service.symbol=="CancelDeviceWakeupRequest")) ||
   (service.family=="shell32.dll" && service.symbol.starts_with("SHInvokePrinterCommand"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(symbol=="SetTimerQueueTimer"){
        // (TimerQueue, Callback, Parameter, DueTime, Period, BOOL PreferIo)：CreateTimerQueueTimer 的舊版包裝，回傳計時器 handle。
        const auto cell=allocate_heap(memory,unit);if(!cell){last_error_=8;return finish(0);}
        std::uint64_t timer=0;
        if(nested_service(state,memory,"kernel32.dll","CreateTimerQueueTimer",{cell,arg(0),arg(1),arg(2),arg(3)&0xffffffffULL,arg(4)&0xffffffffULL,(arg(5)&0xffffffffULL)?1ULL:0ULL}))
            timer=memory.load(GuestAddress{cell},static_cast<std::uint8_t>(unit*8));
        const auto error=last_error_;(void)free_heap(memory,cell,state);if(!timer)last_error_=error;return finish(timer);
    }
    if(symbol=="SetMessageWaitingIndicator"){last_error_=6;return finish(0);}   // 沒有語音信箱指示裝置：handle 無效
    if(symbol=="CancelDeviceWakeupRequest"){last_error_=120;return finish(0);}  // 文件：不支援
    // SHInvokePrinterCommand(hwnd, uAction, lpBuf1, lpBuf2, fModal)：沒有印表機資料夾與佇列檢視介面可開啟。
    last_error_=50;return finish(0);
}
// netapi32：DFS 管理、信任網域列舉、遠端電腦能力。沙盒是獨立工作站：沒有 DFS 命名空間，也沒有加入網域。
if(service.family=="netapi32.dll" && (service.symbol.starts_with("NetDfs") || service.symbol=="NetEnumerateTrustedDomains" || service.symbol=="NetRemoteComputerSupports")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t no_such_volume=2662; // NERR_DfsNoSuchVolume
    try{
        if(symbol=="NetEnumerateTrustedDomains"){ // (ServerName, LPWSTR* DomainNames)：NTSTATUS；不是網域成員
            if(!arg(1))return finish(0xc000000dU);memory.store(GuestAddress{arg(1)},bits,0);return finish(0xc00000bbU); // STATUS_NOT_SUPPORTED
        }
        if(symbol=="NetRemoteComputerSupports"){
            // (UncServerName, OptionsWanted, DWORD* OptionsSupported)：本機支援 SUPPORTS_REMOTE_ADMIN_PROTOCOL 2、RPC 4、SAM_PROTOCOL 8、UNICODE 0x10、LOCAL 0x20。
            if(!arg(2))return finish(87);
            const auto server=arg(0)?read_utf16(memory,GuestAddress{arg(0)},260):std::u16string{};
            if(!server.empty()){memory.store(GuestAddress{arg(2)},32,0);return finish(53);} // 沒有可連線的遠端電腦：ERROR_BAD_NETPATH
            memory.store(GuestAddress{arg(2)},32,static_cast<std::uint32_t>(arg(1))&0x3eU);return finish(0);
        }
        if(symbol=="NetDfsEnum"){ // (DfsName, Level, PrefMaxLen, LPBYTE* Buffer, DWORD* EntriesRead, DWORD* ResumeHandle)
            if(!arg(0) || !arg(3) || !arg(4))return finish(87);
            const auto level=static_cast<std::uint32_t>(arg(1));if(!(level>=1 && level<=6) && level!=8 && level!=9 && level!=200 && level!=300)return finish(124);
            memory.store(GuestAddress{arg(3)},bits,0);memory.store(GuestAddress{arg(4)},32,0);return finish(no_such_volume);
        }
        if(symbol=="NetDfsGetInfo"){ // (DfsEntryPath, ServerName, ShareName, Level, LPBYTE* Buffer)
            if(!arg(0) || !arg(4))return finish(87);memory.store(GuestAddress{arg(4)},bits,0);return finish(no_such_volume);
        }
        if(symbol=="NetDfsSetInfo")return finish(arg(0) && arg(4)?no_such_volume:87U); // (DfsEntryPath, ServerName, ShareName, Level, Buffer)
        if(symbol=="NetDfsAdd")return finish(arg(0) && arg(1) && arg(2)?no_such_volume:87U); // (DfsEntryPath, ServerName, ShareName, Comment, Flags)
        if(symbol=="NetDfsRemove")return finish(arg(0)?no_such_volume:87U); // (DfsEntryPath, ServerName, ShareName)
        if(symbol=="NetDfsMove")return finish(arg(0) && arg(1)?no_such_volume:87U); // (OldDfsEntryPath, NewDfsEntryPath, Flags)
    }catch(const MemoryFault&){return finish(87);}
}
// setupapi 的 pSetup* 輔助函式與已淘汰入口；user32 的 EndTask、GetMenuIndex。
if((service.family=="setupapi.dll" && (service.symbol=="pSetupStringFromGuid" || service.symbol=="pSetupGuidFromString" || service.symbol=="pSetupIsGuidNull" ||
        service.symbol=="pSetupMakeSurePathExists" || service.symbol=="SetupDiMoveDuplicateDevice")) ||
   (service.family=="user32.dll" && (service.symbol=="EndTask" || service.symbol=="GetMenuIndex"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol=="pSetupStringFromGuid"){ // (const GUID*, PWSTR, DWORD cch)：回傳錯誤碼；需要 39 個字元
            if(!arg(0) || !arg(1))return finish(87);
            return finish(nested_service(state,memory,"ole32.dll","StringFromGUID2",{arg(0),arg(1),arg(2)&0xffffffffULL})&0xffffffffULL?0U:122U);
        }
        if(symbol=="pSetupGuidFromString"){ // (PCWSTR, GUID*)：回傳錯誤碼
            if(!arg(0) || !arg(1))return finish(87);
            return finish(nested_service(state,memory,"ole32.dll","IIDFromString",{arg(0),arg(1)})&0x80000000ULL?1705U:0U); // RPC_S_INVALID_STRING_UUID
        }
        if(symbol=="pSetupIsGuidNull"){
            if(!arg(0))return finish(0);return finish(!memory.load(GuestAddress{arg(0)},64) && !memory.load(GuestAddress{arg(0)+8},64)?1U:0U);
        }
        if(symbol=="pSetupMakeSurePathExists"){ // (PCWSTR)：建立路徑上缺少的各層目錄，回傳錯誤碼
            if(!arg(0))return finish(87);
            const auto status=static_cast<std::uint32_t>(nested_service(state,memory,"shell32.dll","SHCreateDirectoryExW",{0,arg(0),0}));
            return finish(status==183 || status==80?0U:status); // 已存在視為成功
        }
        if(symbol=="SetupDiMoveDuplicateDevice"){last_error_=120;return finish(0);} // 文件：已淘汰、不再支援
        if(symbol=="EndTask"){
            // (hwnd, fShutDown, fForce)：要求視窗關閉。限制：只送 WM_CLOSE，不會在視窗沒有回應時強制結束它的程序。
            if(!nested_service(state,memory,"user32.dll","IsWindow",{arg(0)})){last_error_=1400;return finish(0);}
            return finish(nested_service(state,memory,"user32.dll","PostMessageW",{arg(0),0x10,0,0})?1U:0U);
        }
        // GetMenuIndex(hMenu, hSubMenu)：子功能表在功能表中的位置，找不到回 −1。
        const auto count=static_cast<std::int32_t>(nested_service(state,memory,"user32.dll","GetMenuItemCount",{arg(0)}));
        for(std::int32_t i=0;i<count;++i)if(nested_service(state,memory,"user32.dll","GetSubMenu",{arg(0),static_cast<std::uint64_t>(i)})==arg(1) && arg(1))return finish(static_cast<std::uint32_t>(i));
        return finish(0xffffffffU);
    }catch(const MemoryFault&){return finish(symbol=="pSetupIsGuidNull" || symbol=="EndTask"?0U:symbol=="GetMenuIndex"?0xffffffffU:87U);}
}
// rpcrt4：伺服器管理的設定入口與延伸錯誤資訊列舉。引擎沒有獨立的 RPC 伺服器執行緒池與連線閒置清理，也不產生延伸錯誤記錄。
if(service.family=="rpcrt4.dll" && (service.symbol=="RpcMgmtEnableIdleCleanup" || service.symbol=="RpcMgmtSetCancelTimeout" || service.symbol=="RpcMgmtSetServerStackSize" ||
   service.symbol=="RpcMgmtSetAuthorizationFn" || service.symbol=="RpcSsDontSerializeContext" || service.symbol.starts_with("RpcError"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t entry_not_found=1761; // RPC_S_ENTRY_NOT_FOUND：這個執行緒沒有延伸錯誤資訊
    try{
        if(symbol=="RpcErrorStartEnumeration"){ // (RPC_ERROR_ENUM_HANDLE*｛Signature, CurrentPos, Head｝)
            if(!arg(0))return finish(87);return finish(entry_not_found);
        }
        if(symbol=="RpcErrorGetNextRecord")return finish(arg(0) && arg(2)?entry_not_found:87U); // (EnumHandle, CopyStrings, RPC_EXTENDED_ERROR_INFO*)
        if(symbol=="RpcErrorEndEnumeration" || symbol=="RpcErrorResetEnumeration")return finish(arg(0)?0U:87U);
        if(symbol=="RpcErrorGetNumberOfRecords"){if(!arg(0) || !arg(1))return finish(87);memory.store(GuestAddress{arg(1)},32,0);return finish(0);}
        if(symbol=="RpcErrorClearInformation")return finish(0);
        if(symbol.starts_with("RpcError"))return finish(entry_not_found); // RpcErrorLoadErrorInfo／SaveErrorInfo／AddRecord：沒有可存取的記錄
        if(symbol=="RpcMgmtSetCancelTimeout" && static_cast<std::int32_t>(arg(0))<-1)return finish(87);
        return finish(0); // 設定被接受；沒有對應的執行緒池、取消逾時或管理授權回呼可套用
    }catch(const MemoryFault&){return finish(87);}
}
// mscoree：ND_* 記憶體存取輔助（實際功能）與 .NET Framework 執行階段繫結。
// 沙盒沒有安裝 .NET Framework 執行階段（CLR 載入延後處理），繫結與版本查詢一律回 CLR_E_SHIM_RUNTIMELOAD，輸出指標清為零。
if(service.family=="mscoree.dll" && (service.symbol.starts_with("ND_") || service.symbol.starts_with("CorBindTo") || service.symbol=="CLRCreateInstance" || service.symbol=="ClrCreateManagedInstance" ||
   service.symbol=="GetCORSystemDirectory" || service.symbol=="GetCORVersion" || service.symbol=="GetRequestedRuntimeVersion" || service.symbol=="GetRequestedRuntimeInfo" ||
   service.symbol=="GetVersionFromProcess" || service.symbol=="LoadLibraryShim" || service.symbol=="CorExitProcess" || service.symbol=="CoInitializeCor" || service.symbol=="CoEEShutDownCOM" ||
   service.symbol=="_CorImageUnloading")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t no_runtime=0x80131700U;
    try{
        if(symbol.starts_with("ND_")){
            const auto offset=static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(arg(1))));
            if(symbol=="ND_CopyObjDst" || symbol=="ND_CopyObjSrc"){
                // CopyObjDst(src, dst, offset, size)：寫到 dst＋offset；CopyObjSrc(src, offset, dst, size)：從 src＋offset 讀。
                const bool to_destination=symbol=="ND_CopyObjDst";const auto size=static_cast<std::uint32_t>(arg(3));if(size>output_limit)return finish(0);
                const auto from=to_destination?arg(0):arg(0)+offset;
                const auto to=to_destination?arg(1)+static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(arg(2)))):arg(2);
                std::vector<std::uint8_t> bytes(size);memory.read(GuestAddress{from},bytes);memory.write(GuestAddress{to},bytes);return finish(0);
            }
            const auto width=static_cast<std::uint8_t>(symbol.back()=='1'?8:symbol.back()=='2'?16:symbol.back()=='4'?32:64);const auto address=GuestAddress{arg(0)+offset};
            if(symbol[3]=='W'){memory.store(address,width,arg(2));return finish(0);}
            const auto value=memory.load(address,width);
            if(width==64){arg.return_to(state,value,true);return std::optional<std::uint32_t>{};}
            return finish(width==16?static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(value))):static_cast<std::uint32_t>(value)); // RI2 帶正負號、RU1 不帶
        }
        if(symbol=="CorExitProcess" || symbol=="CoEEShutDownCOM" || symbol=="_CorImageUnloading")return finish(0); // void：沒有載入的執行階段可通知
        if(symbol=="CoInitializeCor")return finish(0); // 已淘汰的入口，固定 S_OK
        const auto clear=[&](unsigned index,std::uint8_t width){if(arg(index))memory.store(GuestAddress{arg(index)},width,0);};
        if(symbol=="CLRCreateInstance" || symbol=="ClrCreateManagedInstance")clear(2,bits);
        else if(symbol=="CorBindToCurrentRuntime")clear(3,bits);
        else if(symbol=="CorBindToRuntimeEx")clear(5,bits);
        else if(symbol=="CorBindToRuntimeHost")clear(7,bits);
        else if(symbol=="LoadLibraryShim")clear(3,bits);
        else if(symbol=="GetCORSystemDirectory" || symbol=="GetCORVersion"){clear(2,32);if(arg(0) && static_cast<std::uint32_t>(arg(1)))memory.store(GuestAddress{arg(0)},16,0);}
        else if(symbol=="GetRequestedRuntimeVersion" || symbol=="GetVersionFromProcess"){clear(3,32);if(arg(1) && static_cast<std::uint32_t>(arg(2)))memory.store(GuestAddress{arg(1)},16,0);}
        else{clear(7,32);clear(10,32);} // GetRequestedRuntimeInfo(..., dir, dirCch, dirLen*, version, versionCch, versionLen*)
        return finish(no_runtime);
    }catch(const MemoryFault&){return finish(symbol.starts_with("ND_")?0U:0x80004003U);}
}
// win32u：可由 user32 既有實作承接的視窗系統呼叫。
if(service.family=="win32u.dll" && (service.symbol=="NtUserAlterWindowStyle" || service.symbol=="NtUserQueryWindow" ||
   service.symbol=="NtUserRegisterTouchPadCapable" || service.symbol=="NtUserEnableMouseInPointerForThread" || service.symbol=="NtUserModifyUserStartupInfoFlags")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol=="NtUserAlterWindowStyle"){ // (hwnd, mask, style)：只改 mask 指定的樣式位元，回傳是否成功
            const auto style=static_cast<std::uint32_t>(nested_service(state,memory,"user32.dll","GetWindowLongW",{arg(0),0xfffffff0ULL}));
            const auto mask=static_cast<std::uint32_t>(arg(1)),updated=(style&~mask)|(static_cast<std::uint32_t>(arg(2))&mask);
            if(updated!=style)(void)nested_service(state,memory,"user32.dll","SetWindowLongW",{arg(0),0xfffffff0ULL,updated});
            return finish(1);
        }
        if(symbol=="NtUserQueryWindow"){
            // (hwnd, 類別)：0 擁有者程序、1 擁有者執行緒。限制：其他類別（作用中／焦點視窗、是否停止回應等）回 0。
            const auto kind=static_cast<std::uint32_t>(arg(1));if(kind>1)return finish(0);
            const auto cell=allocate_heap(memory,8);if(!cell)return finish(0);memory.store(GuestAddress{cell},32,0);
            const auto thread=nested_service(state,memory,"user32.dll","GetWindowThreadProcessId",{arg(0),cell})&0xffffffffULL;
            const auto process=memory.load(GuestAddress{cell},32);(void)free_heap(memory,cell,state);return finish(kind?thread:process);
        }
        if(symbol=="NtUserModifyUserStartupInfoFlags")return finish(0); // void：沒有啟動游標回饋狀態可改
        return finish(1); // 觸控板能力登錄、執行緒層級的滑鼠轉指標：接受設定
    }catch(const MemoryFault&){return finish(0);}
}
// imagehlp：BindImage／BindImageEx 與 GetImageConfigInformation。
// 限制：繫結（把匯入位址預先寫進檔案）是載入最佳化，這裡確認映像存在後不改寫檔案，映像維持未繫結（載入器視為有效）；不呼叫狀態回呼。
if(service.family=="imagehlp.dll" && (service.symbol=="BindImage" || service.symbol=="BindImageEx" || service.symbol=="GetImageConfigInformation")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol!="GetImageConfigInformation"){
            const auto image=arg(symbol=="BindImageEx"?1U:0U);if(!image){last_error_=87;return finish(0);}
            if(static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetFileAttributesA",{image}))==0xffffffffU)return finish(0); // 錯誤碼由查詢設定
            return finish(1);
        }
        // (LOADED_IMAGE*｛ModuleName, hFile, MappedAddress, FileHeader…｝, IMAGE_LOAD_CONFIG_DIRECTORY*)：映像以檔案配置對映，RVA 經區段表換成檔案位移。
        if(!arg(0) || !arg(1)){last_error_=87;return finish(0);}
        const auto base=memory.load(GuestAddress{arg(0)+2*unit},bits),headers=memory.load(GuestAddress{arg(0)+3*unit},bits);if(!base || !headers){last_error_=87;return finish(0);}
        const auto magic=memory.load(GuestAddress{headers+24},16);if(magic!=0x10b && magic!=0x20b){last_error_=193;return finish(0);}
        const bool plus=magic==0x20b;const std::uint32_t limit=plus?0x70U:0x40U;
        const auto sections=static_cast<std::uint32_t>(memory.load(GuestAddress{headers+6},16)),optional=static_cast<std::uint32_t>(memory.load(GuestAddress{headers+20},16));
        if(memory.load(GuestAddress{headers+24+(plus?108U:92U)},32)<=10){last_error_=87;return finish(0);} // NumberOfRvaAndSizes
        const auto rva=memory.load(GuestAddress{headers+24+(plus?112U:96U)+80},32);if(!rva){last_error_=87;return finish(0);}
        std::uint64_t source=0;
        for(std::uint32_t i=0;i<sections && i<96;++i){
            const auto at=headers+24+optional+std::uint64_t{i}*40;const auto start=memory.load(GuestAddress{at+12},32),raw_size=memory.load(GuestAddress{at+16},32),raw=memory.load(GuestAddress{at+20},32);
            if(rva>=start && rva-start<raw_size){source=base+raw+(rva-start);break;}
        }
        if(!source){last_error_=87;return finish(0);}
        const auto size=static_cast<std::uint32_t>(std::min<std::uint64_t>(memory.load(GuestAddress{source},32),limit));
        std::vector<std::uint8_t> bytes(limit);if(size)memory.read(GuestAddress{source},std::span(bytes).first(size));
        memory.write(GuestAddress{arg(1)},bytes);return finish(1);
    }catch(const MemoryFault&){last_error_=998;return finish(0);}
}
// cabinet 的 Compression API（compressapi.h）：CreateCompressor／Compress／CreateDecompressor／Decompress 與資訊、重設、關閉。
// 限制：四種演算法（MSZIP 2、XPRESS 3、XPRESS_HUFF 4、LZMS 5）都以 deflate 編碼，容器為自有格式（標頭＋deflate 串流）：
// 沙盒內壓縮與解壓縮可來回，但不能解開 Windows 產生的資料，產生的資料 Windows 也不能解。COMPRESS_RAW 模式與自訂配置函式不支援。
if(service.family=="cabinet.dll" && (service.symbol=="CreateCompressor" || service.symbol=="CreateDecompressor" || service.symbol=="Compress" || service.symbol=="Decompress" ||
   service.symbol=="CloseCompressor" || service.symbol=="CloseDecompressor" || service.symbol=="ResetCompressor" || service.symbol=="ResetDecompressor" ||
   service.symbol=="SetCompressorInformation" || service.symbol=="QueryCompressorInformation" || service.symbol=="SetDecompressorInformation" || service.symbol=="QueryDecompressorInformation")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto failed=[&](std::uint32_t error){last_error_=error;return finish(0);};
    struct Codec{std::uint32_t algorithm{};bool decompressor{};std::uint32_t block_size{},level{};};
    static std::mutex codec_mutex;static std::map<std::pair<const WindowsServices*,std::uint64_t>,Codec> codecs;
    constexpr std::uint32_t magic=0xC0E5510AU;constexpr std::uint64_t size_limit=std::uint64_t{1}<<30,mask32=0xffffffffULL;
    const std::lock_guard codec_lock(codec_mutex);const bool decompressor=symbol.find("Decompress")!=symbol.npos;
    try{
        if(symbol.starts_with("Create")){
            const auto algorithm=static_cast<std::uint32_t>(arg(0));if(!arg(2))return failed(87);
            if(algorithm&0x20000000U)return failed(50); // COMPRESS_RAW
            if(algorithm<2 || algorithm>5)return failed(87);
            memory.check(GuestAddress{arg(2)},unit,Access::Write);const auto handle=allocate_heap(memory,16);if(!handle)return failed(8);
            codecs.emplace(std::pair{static_cast<const WindowsServices*>(this),handle},Codec{algorithm,decompressor,0,0});memory.store(GuestAddress{arg(2)},bits,handle);return finish(1);
        }
        const auto found=codecs.find(std::pair{static_cast<const WindowsServices*>(this),arg(0)});
        if(found==codecs.end() || found->second.decompressor!=decompressor)return failed(6);auto& codec=found->second;
        if(symbol.starts_with("Close")){codecs.erase(found);(void)free_heap(memory,arg(0),state);return finish(1);}
        if(symbol.starts_with("Reset"))return finish(1); // 緩衝區模式每次呼叫獨立，沒有跨呼叫狀態
        if(symbol.starts_with("Set") || symbol.starts_with("Query")){
            // (handle, COMPRESS_INFORMATION_CLASS：BLOCK_SIZE 1、LEVEL 2, data, SIZE_T size)，資料都是 DWORD。
            const auto kind=static_cast<std::uint32_t>(arg(1));if((kind!=1 && kind!=2) || !arg(2))return failed(87);
            if((arg(3)&(x86_?mask32:~0ULL))<4)return failed(122);
            auto& slot=kind==1?codec.block_size:codec.level;
            if(symbol.starts_with("Set"))slot=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));else memory.store(GuestAddress{arg(2)},32,slot);
            return finish(1);
        }
        const auto native=x86_?mask32:~0ULL;const auto input_size=arg(2)&native,output_size=arg(4)&native;
        if((!arg(1) && input_size) || input_size>size_limit)return failed(87);
        std::vector<std::uint8_t> input(static_cast<std::size_t>(input_size));if(input_size)memory.read(GuestAddress{arg(1)},input);
        const auto report=[&](std::uint64_t size){if(arg(5))memory.store(GuestAddress{arg(5)},bits,size);};
        if(!decompressor){
            // 容器：magic、演算法、原始長度（64 位元），之後是 deflate 串流。
            uLongf packed=compressBound(static_cast<uLong>(input.size()));std::vector<std::uint8_t> output(16+packed);
            if(compress2(output.data()+16,&packed,input.data(),static_cast<uLong>(input.size()),codec.level?9:Z_DEFAULT_COMPRESSION)!=Z_OK)return failed(8);
            output.resize(16+packed);const auto put=[&](std::size_t at,std::uint64_t value,unsigned length){for(unsigned i=0;i<length;++i)output[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
            put(0,magic,4);put(4,codec.algorithm,4);put(8,input.size(),8);report(output.size());
            if(!arg(3) || output_size<output.size())return failed(122);
            memory.write(GuestAddress{arg(3)},output);return finish(1);
        }
        const auto get=[&](std::size_t at,unsigned length){std::uint64_t value=0;for(unsigned i=0;i<length;++i)value|=std::uint64_t{input[at+i]}<<(8*i);return value;};
        if(input.size()<16 || get(0,4)!=magic || get(4,4)!=codec.algorithm)return failed(605); // ERROR_BAD_COMPRESSION_BUFFER
        const auto original=get(8,8);if(original>size_limit)return failed(605);report(original);
        if(output_size<original || (!arg(3) && original))return failed(122);
        std::vector<std::uint8_t> output(static_cast<std::size_t>(original));uLongf length=static_cast<uLongf>(output.size());Bytef empty=0;
        if(uncompress(output.empty()?&empty:output.data(),&length,input.data()+16,static_cast<uLong>(input.size()-16))!=Z_OK || length!=output.size())return failed(605);
        if(!output.empty())memory.write(GuestAddress{arg(3)},output);return finish(1);
    }catch(const MemoryFault&){return failed(998);}
}
// wow32（wownt32.h）：給 16 位元程式呼叫 32 位元 DLL 時使用的輔助函式。沙盒沒有 16 位元子系統（NTVDM）：
// 控制代碼轉換是純運算（實際功能）；16 位元位址、16 位元全域記憶體與回呼沒有對象，回 NULL／0／FALSE。
if(service.family=="wow32.dll" && service.symbol.starts_with("WOW")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol=="WOWHandle32")return finish(arg(0)&0xffffULL); // (WORD, WOW_HANDLE_TYPE)：零延伸成 32 位元控制代碼
        if(symbol=="WOWHandle16")return finish(arg(0)&0xffffULL); // (HANDLE, WOW_HANDLE_TYPE)：取低 16 位元
        if(symbol=="WOWGlobalAllocLock16" && arg(2))memory.store(GuestAddress{arg(2)},16,0);
        if(symbol=="WOWGlobalLockSize16" && arg(1))memory.store(GuestAddress{arg(1)},32,0);
        if(symbol=="WOWGlobalFree16" || symbol=="WOWGlobalUnlockFree16")return finish(arg(0)&0xffffULL); // 釋放失敗時回傳原控制代碼
        return finish(0);
    }catch(const MemoryFault&){return finish(0);}
}
// shlwapi 的序數入口：效能碼錶（StopWatch*）、工作項目與計時器包裝、機器資訊。
// 碼錶模式由登錄設定開啟，沙盒未開啟：模式為 0，各記錄入口不做事。
if(service.family=="shlwapi.dll" && (service.symbol.starts_with("StopWatch") || service.symbol=="SHQueueUserWorkItem" || service.symbol=="SHSetTimerQueueTimer" ||
   service.symbol=="SHGetMachineInfo" || service.symbol=="SHFlushSFCacheWrap")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol=="SHQueueUserWorkItem"){ // (callback, context, priority, tag, tagOut, module, flags)：排入執行緒池
            if(!arg(0))return finish(0);
            return finish(nested_service(state,memory,"kernel32.dll","QueueUserWorkItem",{arg(0),arg(1),arg(6)&0xffffffffULL})&0xffffffffULL?1U:0U);
        }
        if(symbol=="SHSetTimerQueueTimer"){ // (queue, callback, context, dueTime, period, module, flags)：回傳計時器控制代碼，失敗回 NULL
            const auto cell=allocate_heap(memory,8);if(!cell)return finish(0);memory.store(GuestAddress{cell},bits,0);
            const auto created=nested_service(state,memory,"kernel32.dll","CreateTimerQueueTimer",{cell,arg(0),arg(1),arg(2),arg(3)&0xffffffffULL,arg(4)&0xffffffffULL,arg(6)&0xffffffffULL})&0xffffffffULL;
            const auto timer=created?memory.load(GuestAddress{cell},bits):0;(void)free_heap(memory,cell,state);return finish(timer);
        }
        if(symbol=="SHGetMachineInfo"){
            // GMI_DOCKSTATE 0：不可接駁（0）；GMI_LAPTOP 1：有電池即視為筆記型電腦。
            if(static_cast<std::uint32_t>(arg(0))!=1)return finish(0);
            const auto status=allocate_heap(memory,12);if(!status)return finish(0);memory.fill(GuestAddress{status},0,12);
            const bool known=nested_service(state,memory,"kernel32.dll","GetSystemPowerStatus",{status})&0xffffffffULL;const auto battery=memory.load(GuestAddress{status+1},8);
            (void)free_heap(memory,status,state);return finish(known && !(battery&0x80) && battery!=0xff?1U:0U);
        }
        return finish(0); // 碼錶未開啟；SHFlushSFCacheWrap：沒有特殊資料夾快取
    }catch(const MemoryFault&){return finish(0);}
}
// loadperf（loadperf.h）：安裝／移除效能計數器名稱與說明字串；shell32 的 SHFlushSFCache。
// 沙盒的效能計數器名稱資料庫由引擎提供、唯讀，不接受客體登錄新的計數器：檢查參數後回 ERROR_ACCESS_DENIED。
if(service.family=="loadperf.dll" || (service.family=="shell32.dll" && service.symbol=="SHFlushSFCache")){
    const WindowsCall arg(state,memory,service);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(service.family=="shell32.dll")return finish(0); // void：特殊資料夾路徑每次查詢時解析，沒有快取要清
    return finish(arg(0)?5U:87U);
}
// combase：RoFailFastWithErrorContext(HRESULT) 與內部版本（hr, 堆疊框架數, 框架）：以快速失敗結束程序，不執行例外處理常式。
// 與 RaiseFailFastException 相同地以 STATUS_FAIL_FAST_EXCEPTION 作為服務的結束碼返回（該入口以結束碼結束分派，不能用巢狀呼叫）。
if(service.family=="combase.dll" && service.symbol.starts_with("RoFailFastWithErrorContext")){
    const WindowsCall arg(state,memory,service);const auto code=static_cast<std::uint32_t>(arg(0));
    std::ostringstream message;message<<"FailFast (RoFailFastWithErrorContext) HRESULT 0x"<<std::hex<<code<<"\n";
    const auto text=message.str();(void)write_standard_output(2,{reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});
    arg.return_to(state,0);return std::optional<std::uint32_t>{0xc0000602U};
}
// setupapi：裝置狀態變更、介面登錄、解除安裝與選取驅動程式的介面；延續上方「裝置樹唯讀」的作法。
// SetupDiChangeState／SetupDiUnremoveDevice 回 ERROR_ACCESS_DENIED；CM_Register／Unregister_Device_Interface*、CM_Uninstall_DevNode* 回 CR_ACCESS_DENIED。
// SetupDiSelectDevice／SelectOEMDrv／AskForOEMDisk 需要顯示選取或插入磁片的對話方塊；沒有這些介面，以使用者取消（ERROR_CANCELLED）返回。
// SetupSetPlatformPathOverride 保存平台路徑覆寫字串。限制：既有的 INF 來源路徑解析尚未套用這個覆寫。
if(service.family=="setupapi.dll" && (service.symbol=="SetupDiChangeState" || service.symbol=="SetupDiUnremoveDevice" || service.symbol=="SetupDiSelectDevice" || service.symbol=="SetupDiSelectOEMDrv" ||
   service.symbol=="SetupDiAskForOEMDisk" || service.symbol.starts_with("SetupSetPlatformPathOverride") || service.symbol.starts_with("CM_Register_Device_Interface") ||
   service.symbol.starts_with("CM_Unregister_Device_Interface") || service.symbol.starts_with("CM_Uninstall_DevNode"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol.starts_with("CM_")){
            if(symbol.starts_with("CM_Register") && (!arg(1) || !arg(3) || !arg(4)))return finish(3); // CR_INVALID_POINTER
            if(symbol.starts_with("CM_Unregister") && !arg(0))return finish(3);
            return finish(0x33); // CR_ACCESS_DENIED
        }
        if(symbol.starts_with("SetupSetPlatformPathOverride")){
            static std::mutex override_mutex;static std::map<const WindowsServices*,std::u16string> overrides;
            auto value=!arg(0)?std::u16string{}:symbol.back()=='W'?read_utf16(memory,GuestAddress{arg(0)},260):ansi_to_utf16(read_ansi(memory,arg(0),260));
            const std::lock_guard override_lock(override_mutex);if(value.empty())overrides.erase(this);else overrides[this]=std::move(value);return finish(1);
        }
        const bool selection=symbol=="SetupDiSelectDevice" || symbol=="SetupDiSelectOEMDrv" || symbol=="SetupDiAskForOEMDisk";
        if(!arg(symbol=="SetupDiSelectOEMDrv"?1U:0U)){last_error_=6;return finish(0);}
        last_error_=selection?1223U:5U;return finish(0);
    }catch(const MemoryFault&){last_error_=87;return finish(symbol.starts_with("CM_")?3U:0U);}
}
// setupapi：介面別名與類別屬性頁。
if(service.family=="setupapi.dll" && (service.symbol=="SetupDiGetDeviceInterfaceAlias" || service.symbol.starts_with("SetupDiGetClassDevPropertySheets"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol=="SetupDiGetDeviceInterfaceAlias"){
            // (set, interfaceData, aliasClassGuid, aliasInterfaceData)：引擎列舉的裝置介面沒有登錄其他類別的別名。
            if(!arg(0) || !arg(1) || !arg(2) || !arg(3)){last_error_=87;return finish(0);}
            last_error_=0xe0000225U;return finish(0); // ERROR_NO_SUCH_DEVICE_INTERFACE
        }
        if(symbol.starts_with("SetupDiGetClassDevPropertySheets")){
            // (set, data, PROPSHEETHEADER*, maxPages, required*, type)：沒有類別安裝程式或共同安裝程式提供屬性頁，加入 0 頁。
            if(!arg(0) || !arg(2)){last_error_=87;return finish(0);}
            if(arg(4))memory.store(GuestAddress{arg(4)},32,0);return finish(1);
        }
        last_error_=87;return finish(0);
    }catch(const MemoryFault&){last_error_=87;return finish(0);}
}
// oledlg OleUIUpdateLinks(lpOleUILinkCntr, hwndParent, lpszTitle, cLinks)：以 IOleUILinkContainer 逐一取得連結（GetNextLink，第 3 槽），
// 只更新自動更新的連結（GetLinkUpdateOptions 第 5 槽為 OLEUPDATE_ALWAYS＝1 者，UpdateLink(dwLink, FALSE, FALSE) 第 9 槽），全部成功才回 TRUE。
// 限制：不顯示進度對話方塊、不能取消，也不顯示個別錯誤訊息。
if(service.family=="oledlg.dll" && service.symbol.starts_with("OleUIUpdateLinks")){
    return nested_continuation(state,memory,"OleUIUpdateLinks",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto container=call(0);if(!container)co_return finish(0);
        std::uint64_t option=0;bool ok=true;
        try{
            const auto method=[&](unsigned index){return m.load(GuestAddress{m.load(GuestAddress{container},bits)+std::uint64_t{index}*unit},bits);};
            option=allocate_heap(m,4);if(!option)co_return finish(0);
            std::uint32_t link=0;
            for(unsigned guard=0;guard<65536;++guard){
                link=static_cast<std::uint32_t>(co_await service_callback::call_value(method(3),{container,link}));if(!link)break;
                m.store(GuestAddress{option},32,0);
                if(static_cast<std::uint32_t>(co_await service_callback::call_value(method(5),{container,link,option}))&0x80000000U){ok=false;continue;}
                if(m.load(GuestAddress{option},32)!=1U)continue;
                if(static_cast<std::uint32_t>(co_await service_callback::call_value(method(9),{container,link,0,0}))&0x80000000U)ok=false;
            }
        }catch(const MemoryFault&){ok=false;}
        if(option)(void)free_heap(m,option,s);
        co_return finish(ok?1U:0U);
    });
}
// oledlg 的 OLE 標準對話方塊（插入物件、選擇性貼上、編輯連結、變更圖示、轉換、物件內容、變更來源）與 OleUICanConvertOrActivateAs；
// avicap32 的 capGetDriverDescription。
// 限制：這七種對話方塊尚未實作（只有忙碌對話方塊有實作）。檢查結構後以使用者取消（OLEUI_CANCEL）返回，呼叫端不會得到選取結果。
// 沙盒沒有登錄可轉換的 OLE 類別對應，也沒有 Video for Windows 擷取驅動程式。
if((service.family=="oledlg.dll" && (service.symbol.starts_with("OleUIInsertObject") || service.symbol.starts_with("OleUIPasteSpecial") || service.symbol.starts_with("OleUIEditLinks") ||
     service.symbol.starts_with("OleUIChangeIcon") || service.symbol.starts_with("OleUIConvert") || service.symbol.starts_with("OleUIObjectProperties") ||
     service.symbol.starts_with("OleUIChangeSource") || service.symbol=="OleUICanConvertOrActivateAs")) ||
   (service.family=="avicap32.dll" && service.symbol.starts_with("capGetDriverDescription"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(service.family=="avicap32.dll")return finish(0); // (index, name, cbName, version, cbVersion)：這個索引沒有驅動程式
        if(symbol=="OleUICanConvertOrActivateAs")return finish(0); // (REFCLSID, fIsLinkedObject, wFormat)
        if(!arg(0))return finish(101); // OLEUI_ERR_STRUCTURENULL
        if(memory.load(GuestAddress{arg(0)},32)<4U+(x86_?4U:8U))return finish(102); // OLEUI_ERR_STRUCTUREINVALID
        return finish(2); // OLEUI_CANCEL
    }catch(const MemoryFault&){return finish(service.family=="avicap32.dll"?0U:102U);}
}
// msports 的 COM 連接埠資料庫（msports.h）：以位元圖記錄已被宣告的 COM 編號，存放在
// HKLM\SYSTEM\CurrentControlSet\Control\COM Name Arbiter 的 ComDB 值（REG_BINARY，每個連接埠一個位元，預設 256 個）。
// 限制：引擎自己提供的序列埠不會自動標記為使用中；資料庫只記錄經這組 API 宣告的編號。
if(service.family=="msports.dll" && service.symbol.starts_with("ComDB")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    static std::mutex database_mutex;static std::map<const WindowsServices*,std::set<std::uint64_t>> handles;
    constexpr std::uint32_t minimum_ports=256,maximum_ports=4096;
    try{
        const std::lock_guard database_lock(database_mutex);auto& open=handles[this];
        if(symbol=="ComDBOpen"){
            if(!arg(0))return finish(87);memory.check(GuestAddress{arg(0)},x86_?4U:8U,Access::Write);
            const auto handle=allocate_heap(memory,8);if(!handle)return finish(8);open.insert(handle);memory.store(GuestAddress{arg(0)},bits,handle);return finish(0);
        }
        if(!open.contains(arg(0)))return finish(87);
        if(symbol=="ComDBClose"){open.erase(arg(0));(void)free_heap(memory,arg(0),state);return finish(0);}
        // 讀寫登錄中的位元圖。
        const auto key_bytes=utf16_bytes(u"SYSTEM\\CurrentControlSet\\Control\\COM Name Arbiter"),value_bytes=utf16_bytes(u"ComDB");
        const auto block=allocate_heap(memory,key_bytes.size()+value_bytes.size()+8+maximum_ports/8);if(!block)return finish(8);
        const auto key=block,value=key+key_bytes.size(),size_at=value+value_bytes.size(),data=size_at+8;
        memory.write(GuestAddress{key},key_bytes);memory.write(GuestAddress{value},value_bytes);memory.store(GuestAddress{size_at},32,maximum_ports/8);
        const auto root=x86_?0x80000002ULL:0xffffffff80000002ULL;
        std::vector<std::uint8_t> bitmap(minimum_ports/8);
        if(!static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegGetValueW",{root,key,value,8,0,data,size_at}))){ // RRF_RT_REG_BINARY
            const auto stored=static_cast<std::uint32_t>(memory.load(GuestAddress{size_at},32));
            if(stored>=minimum_ports/8 && stored<=maximum_ports/8){bitmap.resize(stored);memory.read(GuestAddress{data},bitmap);}
        }
        const auto ports=static_cast<std::uint32_t>(bitmap.size()*8);
        const auto used=[&](std::uint32_t number){return (bitmap[(number-1)/8]>>((number-1)%8))&1U;};
        const auto save=[&]()->std::uint32_t{
            memory.write(GuestAddress{data},bitmap);
            const auto status=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegSetKeyValueW",{root,key,value,3,data,bitmap.size()}));return status?29U:0U;}; // ERROR_WRITE_FAULT → ERROR_CANTWRITE 以下統一回 29
        std::uint32_t result=0;
        if(symbol=="ComDBGetCurrentPortUsage"){
            // (hComDB, buffer, bufferSize, reportType：CDB_REPORT_BITS 0／CDB_REPORT_BYTES 1, maxPortsReported*)
            const auto size=static_cast<std::uint32_t>(arg(2)),type=static_cast<std::uint32_t>(arg(3));
            if(!arg(1)){if(!arg(4))result=87;else memory.store(GuestAddress{arg(4)},32,ports);}
            else if(type==0){
                const auto count=std::min<std::uint32_t>(size,ports/8);memory.write(GuestAddress{arg(1)},std::span(bitmap).first(count));if(arg(4))memory.store(GuestAddress{arg(4)},32,count*8);
            }else if(type==1){
                const auto count=std::min<std::uint32_t>(size,ports);for(std::uint32_t i=0;i<count;++i)memory.store(GuestAddress{arg(1)+i},8,used(i+1));if(arg(4))memory.store(GuestAddress{arg(4)},32,count);
            }else result=87;
        }else if(symbol=="ComDBClaimNextFreePort"){ // (hComDB, DWORD* comNumber)
            if(!arg(1))result=87;
            else{
                std::uint32_t number=0;for(std::uint32_t i=1;i<=ports;++i)if(!used(i)){number=i;break;}
                if(!number)result=1450; // 資料庫已滿；呼叫端可用 ComDBResizeDatabase 擴充
                else{bitmap[(number-1)/8]|=static_cast<std::uint8_t>(1U<<((number-1)%8));result=save();if(!result)memory.store(GuestAddress{arg(1)},32,number);}
            }
        }else if(symbol=="ComDBClaimPort"){ // (hComDB, comNumber, forceClaim, BOOL* forced)
            const auto number=static_cast<std::uint32_t>(arg(1));const bool force=static_cast<std::uint32_t>(arg(2))!=0;
            if(!number || number>ports)result=87;
            else if(used(number) && !force)result=32; // ERROR_SHARING_VIOLATION
            else{if(arg(3))memory.store(GuestAddress{arg(3)},32,used(number)?1U:0U);bitmap[(number-1)/8]|=static_cast<std::uint8_t>(1U<<((number-1)%8));result=save();}
        }else if(symbol=="ComDBReleasePort"){ // (hComDB, comNumber)
            const auto number=static_cast<std::uint32_t>(arg(1));
            if(!number || number>ports)result=87;else{bitmap[(number-1)/8]&=static_cast<std::uint8_t>(~(1U<<((number-1)%8)));result=save();}
        }else{ // ComDBResizeDatabase(hComDB, newSize)：只能放大，須為 1024 的倍數且不超過 4096
            const auto size=static_cast<std::uint32_t>(arg(1));
            if(size%1024 || size>maximum_ports || size<=ports)result=24; // ERROR_BAD_LENGTH
            else{bitmap.resize(size/8);result=save();}
        }
        (void)free_heap(memory,block,state);return finish(result);
    }catch(const MemoryFault&){return finish(87);}
}
// xolehlp（xolehlp.h，cdecl）：取得 MSDTC 交易管理員的介面。沙盒沒有分散式交易協調器服務，本機與遠端主機都連不到：
// 輸出指標清為 NULL，回 XACT_E_TMNOTAVAILABLE。
if(service.family=="xolehlp.dll" && service.symbol.starts_with("DtcGetTransactionManager")){
    const WindowsCall arg(state,memory,service);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto output=arg(service.arguments-1);if(!output)return finish(0x80070057U);
    try{memory.store(GuestAddress{output},static_cast<std::uint8_t>(x86_?32:64),0);}catch(const MemoryFault&){return finish(0x80004003U);}
    return finish(0x8004d01bU);
}
// 零散入口：iphlpapi 的路由器啟用、netapi32 的瀏覽器服務內部介面、msimg32 的 vSetDdrawflag、apphelp 的 SdbInitDatabase／SetPermLayerState。
if((service.family=="iphlpapi.dll" && (service.symbol=="EnableRouter" || service.symbol=="UnenableRouter")) ||
   (service.family=="netapi32.dll" && (service.symbol=="I_BrowserQueryEmulatedDomains" || service.symbol=="I_BrowserSetNetlogonState")) ||
   (service.family=="msimg32.dll" && service.symbol=="vSetDdrawflag") ||
   (service.family=="apphelp.dll" && (service.symbol=="SdbInitDatabase" || service.symbol=="SetPermLayerState"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        // 沙盒不能改變宿主的 IP 轉送設定：EnableRouter(HANDLE*, OVERLAPPED*)、UnenableRouter(OVERLAPPED*, DWORD* 啟用計數)。
        if(symbol=="EnableRouter"){if(arg(0))memory.store(GuestAddress{arg(0)},static_cast<std::uint8_t>(x86_?32:64),0);return finish(50);} // ERROR_NOT_SUPPORTED
        if(symbol=="UnenableRouter"){if(arg(1))memory.store(GuestAddress{arg(1)},32,0);return finish(50);}
        // 沒有電腦瀏覽器服務（與 NetServerEnum 的來源相同地缺席）。
        if(symbol=="I_BrowserQueryEmulatedDomains"){ // (server, BROWSER_EMULATED_DOMAIN**, DWORD* count)
            if(arg(1))memory.store(GuestAddress{arg(1)},static_cast<std::uint8_t>(x86_?32:64),0);if(arg(2))memory.store(GuestAddress{arg(2)},32,0);return finish(50);
        }
        if(symbol=="I_BrowserSetNetlogonState")return finish(50);
        if(symbol=="vSetDdrawflag")return finish(0); // void：標記行程使用 DirectDraw，msimg32 的繪製路徑不依它分支
        if(symbol=="SdbInitDatabase")return finish(0); // (flags, path)：沙盒沒有相容性修正資料庫（sysmain.sdb），回 NULL
        // SetPermLayerState(path, layer, flags, machine, enable)：在 AppCompatFlags\Layers 的字串中加入或移除一個相容性層。限制：不寫入 flags 對應的前置字元。
        if(!arg(0) || !arg(1))return finish(0);
        const auto layer=read_utf16(memory,GuestAddress{arg(1)},256);if(layer.empty() || layer.find(u' ')!=layer.npos)return finish(0);
        const bool machine=static_cast<std::uint32_t>(arg(3))!=0,enable=static_cast<std::uint32_t>(arg(4))!=0;
        const auto block=allocate_heap(memory,2052);if(!block)return finish(0);
        memory.store(GuestAddress{block},32,2048);memory.store(GuestAddress{block+4},16,0);
        (void)nested_service(state,memory,"apphelp.dll","SdbGetPermLayerKeys",{arg(0),block+4,block,machine?2U:1U});
        const auto current=read_utf16(memory,GuestAddress{block+4},1024);std::vector<std::u16string> layers;
        for(std::size_t at=0;at<current.size();){const auto end=current.find(u' ',at);auto item=current.substr(at,end==current.npos?current.npos:end-at);if(!item.empty() && item!=layer)layers.push_back(std::move(item));if(end==current.npos)break;at=end+1;}
        if(enable)layers.push_back(layer);
        std::u16string joined;for(const auto& item:layers){if(!joined.empty())joined.push_back(u' ');joined+=item;}
        std::uint64_t result=0;
        if(joined.size()<1000){
            memory.write(GuestAddress{block+4},utf16_bytes(joined));
            result=nested_service(state,memory,"apphelp.dll","SdbSetPermLayerKeys",{arg(0),joined.empty()?0:block+4,machine?1U:0U})&0xffffffffULL?1U:0U;
        }
        (void)free_heap(memory,block,state);return finish(result);
    }catch(const MemoryFault&){return finish(service.family=="apphelp.dll" || service.family=="msimg32.dll"?0U:87U);}
}
// dnsapi 的純函式：回應碼與狀態對應、記錄類型名稱、名稱階層比較。
if(service.family=="dnsapi.dll" && (service.symbol=="DnsIsStatusRcode" || service.symbol=="DnsMapRcodeToStatus" || service.symbol=="DnsRecordStringForType" ||
   service.symbol=="DnsRecordStringForWritableType" || service.symbol=="DnsRecordTypeForName" || service.symbol.starts_with("DnsNameCompareEx_"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    struct TypeName {std::uint16_t type;std::string_view name;};
    static constexpr TypeName type_names[]{{1,"A"},{2,"NS"},{3,"MD"},{4,"MF"},{5,"CNAME"},{6,"SOA"},{7,"MB"},{8,"MG"},{9,"MR"},{10,"NULL"},{11,"WKS"},{12,"PTR"},{13,"HINFO"},{14,"MINFO"},{15,"MX"},{16,"TXT"},
        {17,"RP"},{18,"AFSDB"},{19,"X25"},{20,"ISDN"},{21,"RT"},{22,"NSAP"},{23,"NSAPPTR"},{24,"SIG"},{25,"KEY"},{26,"PX"},{27,"GPOS"},{28,"AAAA"},{29,"LOC"},{30,"NXT"},{33,"SRV"},{34,"ATMA"},{35,"NAPTR"},
        {36,"KX"},{37,"CERT"},{38,"A6"},{39,"DNAME"},{41,"OPT"},{43,"DS"},{46,"RRSIG"},{47,"NSEC"},{48,"DNSKEY"},{49,"DHCID"},{249,"TKEY"},{250,"TSIG"},{251,"IXFR"},{252,"AXFR"},{253,"MAILB"},{254,"MAILA"},{255,"ALL"},
        {0xff01,"WINS"},{0xff02,"WINSR"}};
    try{
        // DNS_ERROR_RCODE_*＝9000＋回應碼（1～18）。
        if(symbol=="DnsIsStatusRcode"){const auto status=static_cast<std::uint32_t>(arg(0));return finish(status>9000U && status<=9018U?1U:0U);}
        if(symbol=="DnsMapRcodeToStatus"){const auto code=static_cast<std::uint8_t>(arg(0));return finish(code?9000U+code:0U);}
        if(symbol.starts_with("DnsRecordStringFor")){
            // (WORD 類型)：回傳常駐的 ANSI 名稱；不認得的類型回 NULL。WritableType 不含只用於查詢的類型（249 以上的標準類型）。
            const auto type=static_cast<std::uint16_t>(arg(0));if(symbol.ends_with("WritableType") && type>=249U && type<=255U)return finish(0);
            static std::mutex names_mutex;static std::map<std::pair<const WindowsServices*,std::uint16_t>,std::uint64_t> names;
            const std::lock_guard names_lock(names_mutex);
            if(const auto found=names.find({this,type});found!=names.end())return finish(found->second);
            for(const auto& item:type_names)if(item.type==type){
                const auto text=allocate_heap(memory,item.name.size()+1);if(!text)return finish(0);
                memory.write(GuestAddress{text},std::span(reinterpret_cast<const std::uint8_t*>(item.name.data()),item.name.size()));memory.store(GuestAddress{text+item.name.size()},8,0);
                names.emplace(std::pair{this,type},text);return finish(text);
            }
            return finish(0);
        }
        if(symbol=="DnsRecordTypeForName"){ // (PCHAR 名稱, INT 長度；0 表示以 NUL 結尾)：不分大小寫，不認得回 0
            if(!arg(0))return finish(0);auto name=read_ansi(memory,arg(0),32);const auto length=static_cast<std::uint32_t>(arg(1));if(length && length<name.size())name.resize(length);
            for(auto& ch:name)if(ch>='a' && ch<='z')ch=static_cast<char>(ch-'a'+'A');
            for(const auto& item:type_names)if(item.name==name)return finish(item.type);
            return finish(0);
        }
        // DnsNameCompareEx_*(左, 右, 保留)：0 不相等、1 相等、2 左為右的上層、3 右為左的上層、4 名稱無效。
        if(!arg(0) || !arg(1))return finish(4);
        const auto read=[&](std::uint64_t at){
            auto text=symbol.ends_with("_W")?utf16_to_utf8(read_utf16(memory,GuestAddress{at},256)):read_ansi(memory,at,1024);
            for(auto& ch:text)if(ch>='A' && ch<='Z')ch=static_cast<char>(ch-'A'+'a');
            if(!text.empty() && text.back()=='.')text.pop_back();return text;};
        const auto left=read(arg(0)),right=read(arg(1));
        if(left.empty() || right.empty() || left.size()>255 || right.size()>255 || left.find("..")!=left.npos || right.find("..")!=right.npos)return finish(left==right && left.empty()?1U:4U);
        if(left==right)return finish(1);
        const auto parent=[](const std::string& upper,const std::string& lower){return lower.size()>upper.size()+1 && lower.ends_with(upper) && lower[lower.size()-upper.size()-1]=='.';};
        return finish(parent(left,right)?2U:parent(right,left)?3U:0U);
    }catch(const MemoryFault&){return finish(symbol.starts_with("DnsNameCompareEx_")?4U:0U);}
}
// ktmw32 的交易管理員、資源管理員與登記（enlistment）：引擎提供交易物件本身（CreateTransaction／Commit／Rollback），
// 但沒有可還原的記錄檔式交易管理員，也不支援資源管理員參與兩階段提交。建立／開啟回 INVALID_HANDLE_VALUE 與 ERROR_NOT_SUPPORTED；
// 其餘入口需要的 handle 不可能存在，回 FALSE 與 ERROR_INVALID_HANDLE。引數個數依公開標頭 ktmw32.h。
if(service.family=="ktmw32.dll" && (service.symbol.ends_with("TransactionManager") || service.symbol.ends_with("ResourceManager") || service.symbol.ends_with("Enlistment") ||
   service.symbol.ends_with("Complete") || service.symbol=="OpenTransactionManagerById" || service.symbol=="GetEnlistmentId" || service.symbol=="GetTransactionManagerId" ||
   service.symbol.ends_with("EnlistmentRecoveryInformation") || service.symbol=="GetNotificationResourceManagerAsync" || service.symbol=="SetResourceManagerCompletionPort" || service.symbol=="SinglePhaseReject")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(symbol.starts_with("Create") || symbol.starts_with("Open")){last_error_=50;return finish(x86_?0xffffffffULL:~0ULL);}
    if(symbol=="RenameTransactionManager"){last_error_=50;return finish(0);}
    last_error_=6;return finish(0);
}
// rtutils.dll（路由與遠端存取的追蹤／事件記錄程式庫）。引數個數依公開標頭 rtutils.h。
// 追蹤：輸出由登錄 HKLM\\SOFTWARE\\Microsoft\\Tracing\\<名稱> 的 EnableFileTracing／EnableConsoleTracing 控制，預設都是關閉；
// 這裡固定為關閉狀態：登記取得識別碼，列印／傾印不產生輸出並回 0 個字元。限制：不讀取上述登錄值，無法開啟追蹤輸出。
// 事件記錄：RouterLogRegister／Deregister 與 RouterLogEvent／EventData／EventString 轉給事件記錄服務；
// 限制：EventString 不附加錯誤碼文字、Event 的錯誤碼不寫入資料；格式化的 Ex／ValistEx 與舊式 LogError／LogEvent 不寫入。
if(service.family=="rtutils.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const bool wide=symbol.ends_with("W");
    if(symbol.starts_with("TraceRegisterEx")){ // (callerName, flags) → 識別碼；失敗為 INVALID_TRACEID
        if(!arg(0)){last_error_=87;return finish(0xffffffffU);}
        static std::atomic<std::uint32_t> next{1};return finish(next.fetch_add(1)&0x7fffffffU);
    }
    if(symbol.starts_with("TraceDeregister"))return finish(static_cast<std::uint32_t>(arg(0))==0xffffffffU?87U:0U);
    if(symbol.starts_with("TraceGetConsole")){if(!arg(1))return finish(87);memory.store(GuestAddress{arg(1)},bits,0);return finish(0);} // 沒有追蹤主控台
    if(symbol.starts_with("Trace"))return finish(0); // Printf／Vprintf／Puts／Dump：追蹤關閉，輸出 0 個字元
    if(symbol.starts_with("RouterLogRegister"))return finish(nested_service(state,memory,"advapi32.dll",wide?"RegisterEventSourceW":"RegisterEventSourceA",{0,arg(0)}));
    if(symbol.starts_with("RouterLogDeregister")){if(arg(0))(void)nested_service(state,memory,"advapi32.dll","DeregisterEventSource",{arg(0)});return finish(0);}
    if(symbol=="RouterLogEventA" || symbol=="RouterLogEventW" || symbol.starts_with("RouterLogEventString") || symbol.starts_with("RouterLogEventData")){
        // (handle, 事件類型, 訊息識別碼, 字串數, 字串陣列, …)；EventData 的第 6、7 個引數是資料位元組數與資料。
        const bool data=symbol.starts_with("RouterLogEventData");
        if(arg(0))(void)nested_service(state,memory,"advapi32.dll",wide?"ReportEventW":"ReportEventA",{arg(0),arg(1)&0xffffU,0,arg(2)&0xffffffffU,0,arg(3)&0xffffU,data?arg(5)&0xffffffffU:0,arg(4),data?arg(6):0});
        return finish(0);
    }
    if(symbol.starts_with("RouterGetErrorString")){if(!arg(1))return finish(87);memory.store(GuestAddress{arg(1)},bits,0);return finish(317);} // 沒有路由錯誤訊息資源：ERROR_MR_MID_NOT_FOUND
    if(symbol=="MprSetupProtocolEnum"){if(!arg(1) || !arg(2))return finish(87);memory.store(GuestAddress{arg(1)},bits,0);memory.store(GuestAddress{arg(2)},32,0);return finish(0);} // 沒有安裝路由通訊協定
    return finish(0); // MprSetupProtocolFree、RouterAssert、RouterLogEventEx／ValistEx、LogError／LogEvent
}
