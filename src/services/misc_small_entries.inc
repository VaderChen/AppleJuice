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
// 觸控命中測試的鄰近評估（touch_hit_testing.hpp）：WM_TOUCHHITTESTING 處理常式用來評估控制項。純運算，與是否有觸控數位板無關。
// TOUCH_HIT_TESTING_INPUT（48 位元組）：pointerId、POINT point@4、RECT boundingBox@12、RECT nonOccludedBoundingBox@28、orientation@44；
// TOUCH_HIT_TESTING_PROXIMITY_EVALUATION（12 位元組）：UINT16 score@0、POINT adjustedPoint@4。x86／x64 相同（沒有指標欄位）。
if(service.family=="user32.dll" && (service.symbol=="EvaluateProximityToRect" || service.symbol=="EvaluateProximityToPolygon" ||
                                    service.symbol=="PackTouchHitTestingProximityEvaluation")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    namespace touch=touch_hit_testing;
    const auto i32=[&](std::uint64_t address){return static_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{address},32)));};
    const auto rect=[&](std::uint64_t address){return touch::Rect{i32(address),i32(address+4),i32(address+8),i32(address+12)};};
    const auto input_at=[&](std::uint64_t address){
        memory.check(GuestAddress{address},48,Access::Read);
        return touch::Input{{i32(address+4),i32(address+8)},touch::contact_area(rect(address+12),rect(address+28))};
    };
    try{
        if(symbol=="PackTouchHitTestingProximityEvaluation"){
            // (const TOUCH_HIT_TESTING_INPUT*, const TOUCH_HIT_TESTING_PROXIMITY_EVALUATION*) → LRESULT（打包格式見 touch_hit_testing::pack）。
            if(!arg(0) || !arg(1)){last_error_=87;return finish(0);}
            const auto input=input_at(arg(0));memory.check(GuestAddress{arg(1)},12,Access::Read);
            const touch::Evaluation evaluation{static_cast<std::uint16_t>(memory.load(GuestAddress{arg(1)},16)),{i32(arg(1)+4),i32(arg(1)+8)}};
            return finish(touch::pack(input,evaluation));
        }
        const bool polygon=symbol=="EvaluateProximityToPolygon";
        // EvaluateProximityToRect(const RECT*, input*, evaluation*)；EvaluateProximityToPolygon(UINT32 numVertices, const POINT*, input*, evaluation*)。
        const auto input_pointer=arg(polygon?2:1),output=arg(polygon?3:2);
        if(!arg(polygon?1:0) || !input_pointer || !output || (polygon && (static_cast<std::uint32_t>(arg(0))<3 || static_cast<std::uint32_t>(arg(0))>65536))){
            last_error_=87;return finish(0);
        }
        const auto input=input_at(input_pointer);touch::Evaluation evaluation;
        if(polygon){
            const auto count=static_cast<std::uint32_t>(arg(0));memory.check(GuestAddress{arg(1)},std::uint64_t{count}*8,Access::Read);
            std::vector<touch::Point> vertices(count);
            for(std::uint32_t i=0;i<count;++i)vertices[i]={i32(arg(1)+std::uint64_t{i}*8),i32(arg(1)+std::uint64_t{i}*8+4)};
            evaluation=touch::evaluate_polygon(vertices,input);
        }else {memory.check(GuestAddress{arg(0)},16,Access::Read);evaluation=touch::evaluate_rect(rect(arg(0)),input);}
        memory.check(GuestAddress{output},12,Access::Write);
        memory.store(GuestAddress{output},16,evaluation.score);memory.store(GuestAddress{output+2},16,0);
        memory.store(GuestAddress{output+4},32,static_cast<std::uint32_t>(evaluation.adjusted.x));memory.store(GuestAddress{output+8},32,static_cast<std::uint32_t>(evaluation.adjusted.y));
        return finish(1);
    }catch(const MemoryFault&){last_error_=998;return finish(0);}
    catch(const std::bad_alloc&){last_error_=8;return finish(0);}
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
        if(service.family=="fwpuclnt.dll" && symbol.starts_with("WSA")){
            // Winsock 安全通訊端擴充（mstcpip.h）：以 IPsec 原則保護通訊端需要基礎篩選引擎，沙盒沒有 IPsec，通訊端一律未受保護。
            // 失敗以 SOCKET_ERROR 回傳、錯誤碼放在 WSAGetLastError；無效通訊端為 WSAENOTSOCK。重疊參數不需要：結果都是同步完成。
            constexpr std::uint32_t socket_error=0xffffffffU,not_socket=10038,fault=10014,message_size=10040,not_supported=10045;
            const auto wsa_fail=[&](std::uint32_t code){last_error_=code;return finish(socket_error);};
            // WSARevertImpersonation()：等同 RevertToSelf，結束 WSAImpersonateSocketPeer 或其他方式的模擬。
            if(symbol=="WSARevertImpersonation")return nested_service(state,memory,"advapi32.dll","RevertToSelf",{})?finish(0):wsa_fail(10022);
            if(!runtime_.network.sockets.contains(arg(0)))return wsa_fail(not_socket);
            if(symbol=="WSAQuerySocketSecurity"){
                // (Socket, SOCKET_SECURITY_QUERY_TEMPLATE* 選用, ULONG, SOCKET_SECURITY_QUERY_INFO*, ULONG* InfoLen, Overlapped, Completion)：
                // 未受保護的通訊端回報 SecurityProtocol＝DEFAULT、Flags 0、沒有對端權杖（SOCKET_SECURITY_QUERY_INFO 24 位元組）。
                if(!arg(4))return wsa_fail(fault);
                try{
                    const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)},32));memory.store(GuestAddress{arg(4)},32,24);
                    if(!arg(3) || capacity<24)return wsa_fail(message_size);
                    memory.fill(GuestAddress{arg(3)},0,24);
                }catch(const MemoryFault&){return wsa_fail(fault);} // 無效指標同樣是 SOCKET_ERROR＋WSAEFAULT
                return finish(0);
            }
            // WSASetSocketSecurity(Socket, SOCKET_SECURITY_SETTINGS*, ULONG, Overlapped, Completion)、WSASetSocketPeerTargetName(Socket, SOCKET_PEER_TARGET_NAME*, ULONG, …)、
            // WSAImpersonateSocketPeer(Socket, sockaddr* PeerAddr, ULONG)：都需要 IPsec 保護或其驗證出的對端身分。
            if(symbol=="WSASetSocketPeerTargetName" && !arg(1))return wsa_fail(fault);
            return wsa_fail(not_supported);
        }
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
        if(service.family=="mprapi.dll" && (symbol.starts_with("MprAdminUser") || symbol.starts_with("RasAdminUser") || symbol.ends_with("DomainRasServer") ||
           symbol=="MprAdminGetPDCServer" || symbol=="MprAdminInterfaceGetCredentials" || symbol=="MprAdminInterfaceSetCredentials" ||
           symbol=="MprConfigServerInstall" || symbol.starts_with("MprSetupIpInIpInterfaceFriendlyName"))){
            // 不經路由服務 handle 的入口。電腦模型與 netapi32 相同：工作群組電腦 X64ARM（不屬於任何網域）、唯一的未提升本機帳號 user；
            // 沒有安裝路由及遠端存取服務（RemoteAccess），因此沒有路由介面、介面認證與 IP-in-IP 介面。遠端伺服器無法連線（RPC_S_SERVER_UNAVAILABLE）。
            constexpr std::uint32_t access_denied=5,invalid_level=124,no_such_interface=905,service_missing=1060,no_such_domain=1355,user_not_found=2221;
            const auto text=[&](std::uint64_t at){std::u16string value=at?read_utf16(memory,GuestAddress{at},1024):std::u16string{};
                for(auto& c:value)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return value;};
            const auto local=[&](std::uint64_t at){auto server=text(at);if(server.starts_with(u"\\\\"))server.erase(0,2);
                return server.empty() || server==u"." || server==u"localhost" || server==u"x64arm";};
            const auto administrator=[&]{initialize_tokens();return elevated_administrator(runtime_.token_objects.at(effective_token_id()));};
            if(symbol.starts_with("MprAdminUser") || symbol.starts_with("RasAdminUser")){
                // MprAdminUserGetInfo／SetInfo(lpszServer, lpszUser, dwLevel, lpbBuffer)、RasAdminUserGetInfo／SetInfo(lpszUserAccountServer, lpszUser, PRAS_USER_0)。
                // RAS_USER_0 {BYTE bfPrivilege; WCHAR wszPhoneNumber[129]}（260 位元組）、RAS_USER_1 再加 BYTE bfPrivilege2（偏移 260）。
                // 帳號沒有設定撥入權限：RASPRIV_NoCallback（不回撥、沒有 RASPRIV_DialinPrivilege）、RASPRIV2_DialinPolicy（交由網路原則決定）、沒有回撥號碼。
                // 修改帳號資料庫需要系統管理員（與 NetUserSetInfo 相同，回 ERROR_ACCESS_DENIED）。
                const bool legacy=symbol.starts_with("RasAdminUser"),set=symbol.ends_with("SetInfo");
                const auto level=legacy?0U:static_cast<std::uint32_t>(arg(2));const auto buffer=arg(legacy?2:3);
                if(!arg(1) || !buffer)return finish(invalid_parameter);
                if(level>1)return finish(invalid_level);
                if(!local(arg(0)))return finish(server_unavailable);
                const auto user=text(arg(1));if(user!=u"user" && user!=u"x64arm\\user" && user!=u".\\user")return finish(user_not_found);
                const unsigned size=level?262U:260U;
                if(set){
                    memory.check(GuestAddress{buffer},size,Access::Read);
                    const auto privilege=static_cast<std::uint8_t>(memory.load(GuestAddress{buffer},8));
                    if(privilege&~0x0fU || !(privilege&0x07U) || ((privilege&0x07U)&((privilege&0x07U)-1U)))return finish(invalid_parameter); // 回撥類型恰好一種
                    return finish(access_denied);
                }
                memory.check(GuestAddress{buffer},size,Access::Write);
                const std::vector<std::uint8_t> zero(size,0);memory.write(GuestAddress{buffer},zero);
                memory.store(GuestAddress{buffer},8,0x01);if(level)memory.store(GuestAddress{buffer+260},8,0x01);
                return finish(0);
            }
            if(symbol=="MprAdminIsDomainRasServer"){
                // (pszDomain, pszMachine, PBOOL pbIsRasServer)：電腦不屬於網域。
                if(!arg(2))return finish(invalid_parameter);memory.store(GuestAddress{arg(2)},32,0);
                return finish(no_such_domain);
            }
            if(symbol=="MprAdminEstablishDomainRasServer")return finish(no_such_domain); // (pszDomain, pszMachine, bEnable)
            if(symbol=="MprAdminGetPDCServer"){
                // (lpszDomain, lpszServer, lpszPDCServer)：兩者不可同時為 NULL。不屬於網域的伺服器自己保存使用者帳號資料庫（與 NetUserModalsGet level 1 的
                // UAS_ROLE_PRIMARY 相同），回傳伺服器本身的 UNC 名稱 \\X64ARM（緩衝區至少 UNCLEN+1 個 WCHAR）；指定其他網域時沒有該網域。
                if(!arg(2) || (!arg(0) && !arg(1)))return finish(invalid_parameter);
                if(arg(1) && !local(arg(1)))return finish(server_unavailable);
                if(arg(0)){const auto domain=text(arg(0));if(!domain.empty() && domain!=u"x64arm")return finish(no_such_domain);}
                memory.check(GuestAddress{arg(2)},18*2,Access::Write);
                memory.write(GuestAddress{arg(2)},utf16_bytes(u"\\\\X64ARM"));return finish(0);
            }
            if(symbol=="MprAdminInterfaceGetCredentials" || symbol=="MprAdminInterfaceSetCredentials"){
                // Get(lpwsServer, lpwsInterfaceName, lpwsUserName, lpwsPassword, lpwsDomainName)、Set(lpwsServer, lpwsInterfaceName, lpwsUserName, lpwsDomainName, lpwsPassword)：
                // 需要系統管理員；路由服務沒有安裝，沒有任何指名的請求撥號介面。
                if(!arg(1) || text(arg(1)).empty())return finish(invalid_parameter);
                if(symbol.ends_with("GetCredentials") && !arg(2) && !arg(3) && !arg(4))return finish(invalid_parameter);
                if(!local(arg(0)))return finish(server_unavailable);
                if(!administrator())return finish(access_denied);
                return finish(no_such_interface);
            }
            if(symbol=="MprConfigServerInstall"){
                // (dwLevel 必須為 0, pBuffer 必須為 NULL)：寫入路由服務的預設設定；需要系統管理員，服務沒有安裝。
                if(static_cast<std::uint32_t>(arg(0)) || arg(1))return finish(invalid_parameter);
                if(!administrator())return finish(access_denied);
                return finish(service_missing);
            }
            if(symbol=="MprSetupIpInIpInterfaceFriendlyNameFree"){
                // (lpBuffer)：Enum 配置的緩衝區；NULL 不做事。
                if(arg(0) && !free_heap(memory,arg(0),state))return finish(invalid_parameter);
                return finish(0);
            }
            if(symbol=="MprSetupIpInIpInterfaceFriendlyNameEnum"){
                // (pwszMachineName, LPBYTE* lplpBuffer, LPDWORD lpdwEntriesRead)：沒有 IP-in-IP 介面，回 0 筆、緩衝區 NULL。
                if(!arg(1) || !arg(2))return finish(invalid_parameter);
                if(!local(arg(0)))return finish(server_unavailable);
                memory.check(GuestAddress{arg(1)},bits/8U,Access::Write);memory.check(GuestAddress{arg(2)},4,Access::Write);
                memory.store(GuestAddress{arg(1)},bits,0);memory.store(GuestAddress{arg(2)},32,0);return finish(0);
            }
            // Create(pwszMachineName, PMPR_IPINIP_INTERFACE_0 {WCHAR wszFriendlyName[257]; GUID Guid})、Delete(pwszMachineName, GUID*)：需要系統管理員。
            // 建立需要路由服務（沒有安裝）；刪除時沒有該 GUID 的介面。
            const bool create=symbol.ends_with("Create");
            if(!arg(1))return finish(invalid_parameter);
            if(create){const auto name=read_utf16(memory,GuestAddress{arg(1)},257);if(name.empty())return finish(invalid_parameter);memory.check(GuestAddress{arg(1)},532,Access::Read);} // GUID 對齊到偏移 516
            else memory.check(GuestAddress{arg(1)},16,Access::Read);
            if(!local(arg(0)))return finish(server_unavailable);
            if(!administrator())return finish(access_denied);
            return finish(create?service_missing:no_such_interface);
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
    catch(const std::invalid_argument&){return finish(invalid_parameter);} // 名稱超過讀取上限（與 netapi32 相同）
}
// 裝置與服務類的零散入口：藍牙配對、Wi-Fi 軟體基地台、驅動程式安裝、流量控制、虛擬磁碟、單一登入認證、WinSNMP 啟動。
if((service.family=="bluetoothapis.dll" && (service.symbol=="BluetoothRegisterForAuthenticationEx" || service.symbol=="BluetoothRemoveDevice" ||
     service.symbol=="BluetoothSendAuthenticationResponseEx" || service.symbol=="BluetoothUnregisterAuthentication" ||
     service.symbol=="BluetoothRegisterForAuthentication" || service.symbol=="BluetoothSendAuthenticationResponse" || service.symbol=="BluetoothUpdateDeviceRecord" ||
     service.symbol=="BluetoothSetServiceState" || service.symbol=="BluetoothEnumerateInstalledServices" || service.symbol=="BluetoothIsVersionAvailable" ||
     service.symbol=="BluetoothSetLocalServiceInfo")) ||
   (service.family=="wlanapi.dll" && service.symbol.starts_with("WlanHostedNetworkQuery")) ||
   (service.family=="newdev.dll" && (service.symbol=="InstallNewDevice" || service.symbol=="InstallSelectedDriver" || service.symbol.starts_with("UpdateDriverForPlugAndPlayDevices"))) ||
   service.family=="traffic.dll" || service.family=="virtdisk.dll" || service.family=="sas.dll" ||
   (service.family=="credui.dll" && (service.symbol=="CredUIInitControls" || service.symbol.starts_with("CredUIReadSSOCred") || service.symbol.starts_with("CredUIStoreSSOCred")))){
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
            if(symbol=="BluetoothIsVersionAvailable"){const auto major=static_cast<std::uint8_t>(arg(0)),minor=static_cast<std::uint8_t>(arg(1));return finish(major<2U || (major==2U && minor<=1U)?1U:0U);} // 提供到 2.1 版介面
            if(symbol=="BluetoothSetLocalServiceInfo")return finish(arg(1) && arg(3)?50U:87U); // (hRadio, GUID*, instance, info*)：不能在宿主建立本機藍牙服務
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
        if(service.family=="sas.dll"){
            // SendSAS(BOOL AsUser)：沒有回傳值。軟體產生 SAS 需要本機原則允許（電腦設定＞系統管理範本＞Windows 元件＞Windows 登入選項＞
            // 停用或啟用軟體安全注意序列，SoftwareSASGeneration）；沙箱沒有設定這個原則，與 Windows 預設相同，不產生 SAS。
            // 沙箱也沒有 Winlogon 的安全桌面，沒有可切換的安全選項畫面。
            return finish(0);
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
        return finish(0);
    }catch(const MemoryFault&){return finish(service.family=="newdev.dll"?0U:87U);}
}
// setupapi 的裝置／類別／驅動程式安裝與驅動程式存放區；shell32 的控制台快取。
// 沙盒的裝置樹由引擎提供、唯讀：不接受客體安裝驅動程式、建立或移除裝置介面。檢查參數後回 ERROR_ACCESS_DENIED；存放區查詢回找不到。
if((service.family=="setupapi.dll" && (service.symbol.starts_with("DriverStore") || service.symbol.starts_with("SetupDiInstall") || service.symbol=="SetupDiRegisterCoDeviceInstallers" ||
     service.symbol=="SetupDiRemoveDeviceInterface" || service.symbol.starts_with("SetupDiCreateDeviceInterface"))) ||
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
    else if(symbol=="SetupDiRemoveDeviceInterface" || symbol.starts_with("SetupDiCreateDeviceInterfaceRegKey")){
        if(!arg(1)){last_error_=87;return finish(0);}
        if(symbol.starts_with("SetupDiCreateDeviceInterfaceRegKey")){last_error_=5;return finish(x86_?0xffffffffULL:~0ULL);} // 失敗回 INVALID_HANDLE_VALUE
    }else if(symbol.starts_with("SetupDiCreateDeviceInterface")){if(!arg(1) || !arg(2)){last_error_=87;return finish(0);}} // (set, devinfo, classGuid, refString, flags, out)
    (void)bits;last_error_=5;return finish(0);
}
// mapi32 的 Simple MAPI 與 CMC：沙盒沒有安裝郵件用戶端，也沒有郵件設定檔。
// 沒有工作階段可登入（MAPI_E_LOGIN_FAILURE 3）；帶工作階段的呼叫回 MAPI_E_INVALID_SESSION（19）。限制：尚未把寄信轉交宿主的郵件程式。
// CMC 與 Simple MAPI 共用同一個（不存在的）訊息服務：cmc_logon 與需要隱含登入的 cmc_send／cmc_send_documents 回 CMC_E_LOGON_FAILURE；
// cmc_look_up 也可隱含登入：session 0 帶 CMC_LOGON_UI_ALLOWED 回 CMC_E_LOGON_FAILURE，否則回 CMC_E_USER_NOT_LOGGED_ON。
// cmc_query_configuration 的 session 0 傳回實作的預設設定（字元集 CP1252、CRLF、沒有預設服務與使用者、沒有介面、CMC 1.00）。
// 其餘必須帶已登入工作階段的呼叫回 CMC_E_INVALID_SESSION_ID；cmc_free 的記憶體就是 MAPI 緩衝，以別名轉到 MAPIFreeBuffer。
// ScMAPIXFromCMC／ScMAPIXFromSMAPI 把既有工作階段轉成 Extended MAPI 工作階段；沒有任何工作階段，回 MAPI_E_INVALID_PARAMETER。
if(service.family=="mapi32.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol=="FGetComponentPath")return finish(0); // (szComponent, szQualifier, szDllPath, cchBufferSize, fInstall)：沒有已安裝的 MAPI 元件
        if(symbol.starts_with("cmc_")){
            constexpr std::uint32_t cmc_insufficient_memory=9,cmc_invalid_enum=11,cmc_invalid_parameter=16,cmc_invalid_session=17,cmc_logon_failure=19,
                cmc_unsupported_version=35,cmc_not_logged_on=37,cmc_logon_ui_allowed=0x02000000U;
            const auto pointer_bits=static_cast<std::uint8_t>(x86_?32:64);
            if(symbol=="cmc_query_configuration"){ // (session, item, reference, extensions)
                if(arg(0))return finish(cmc_invalid_session);
                const auto item=static_cast<std::int32_t>(arg(1));if(item<1 || item>12)return finish(cmc_invalid_enum);
                if(!arg(2))return finish(cmc_invalid_parameter);
                const GuestAddress reference{arg(2)};
                switch(item){
                case 1:{ // CMC_CONFIG_CHARACTER_SET：NULL 結尾的物件識別碼陣列，MAPI 緩衝（cmc_free 釋放）
                    constexpr std::string_view cp1252="1 2 840 113556 3 2 1252"; // CMC_CHAR_CP1252
                    const std::uint64_t unit=x86_?4U:8U,size=2*unit+cp1252.size()+1;
                    memory.store(reference,pointer_bits,0);
                    if(nested_service(state,memory,"internal-mapi-buffer","MAPIAllocateBuffer",{size,arg(2)})&0xffffffffU)return finish(cmc_insufficient_memory);
                    const auto block=memory.load(reference,pointer_bits);if(!block)return finish(cmc_insufficient_memory);
                    std::vector<std::uint8_t> text(cp1252.begin(),cp1252.end());text.push_back(0);
                    memory.store(GuestAddress{block},pointer_bits,block+2*unit);memory.store(GuestAddress{block+unit},pointer_bits,0);
                    memory.write(GuestAddress{block+2*unit},text);return finish(0);
                }
                case 3:case 4:memory.store(reference,pointer_bits,0);return finish(0); // DEFAULT_SERVICE／DEFAULT_USER：沒有預設值，寫入 NULL
                case 2:memory.store(reference,32,0);return finish(0);                // LINE_TERM：CMC_LINE_TERM_CRLF
                case 5:case 6:case 7:memory.store(reference,32,2);return finish(0);  // REQ_PASSWORD／SERVICE／USER：CMC_REQUIRED_OPT
                case 11:case 12:memory.store(reference,16,100);return finish(0);     // VER_IMPLEM／VER_SPEC：CMC 1.00
                default:memory.store(reference,16,0);return finish(0);               // UI_AVAIL、SUP_NOMKMSGREAD、SUP_COUNTED_STR：CMC_FALSE
                }
            }
            if(symbol=="cmc_logon"){ // (service, user, password, character_set, ui_id, caller_cmc_version, logon_flags, session*, extensions)
                if(!arg(7))return finish(cmc_invalid_parameter);memory.store(GuestAddress{arg(7)},32,0);
                if(static_cast<std::uint16_t>(arg(5))!=100)return finish(cmc_unsupported_version); // CMC_VERSION
                return finish(cmc_logon_failure);
            }
            if(symbol=="cmc_send"){if(!arg(1))return finish(cmc_invalid_parameter);return finish(arg(0)?cmc_invalid_session:cmc_logon_failure);} // (session, message, flags, ui_id, extensions)
            if(symbol=="cmc_send_documents")return finish(cmc_logon_failure); // 沒有工作階段參數，一律隱含登入
            // cmc_act_on／cmc_list／cmc_read／cmc_look_up／cmc_logoff 都需要已登入的工作階段；先清空輸出指標。
            if(symbol=="cmc_list" && arg(6))memory.store(GuestAddress{arg(6)},pointer_bits,0);
            if(symbol=="cmc_read" && arg(3))memory.store(GuestAddress{arg(3)},pointer_bits,0);
            if(symbol=="cmc_look_up" && arg(5))memory.store(GuestAddress{arg(5)},pointer_bits,0);
            if(symbol=="cmc_look_up" && !arg(0))return finish(static_cast<std::uint32_t>(arg(2))&cmc_logon_ui_allowed?cmc_logon_failure:cmc_not_logged_on); // (session, recipient_in, look_up_flags, ...)
            return finish(cmc_invalid_session);
        }
        if(symbol=="ScMAPIXFromCMC" || symbol=="ScMAPIXFromSMAPI"){ // (session, ulFlags, lpInterface, lppMAPISession)
            if(arg(3))memory.store(GuestAddress{arg(3)},static_cast<std::uint8_t>(x86_?32:64),0);return finish(0x80070057U);
        }
        if(symbol=="MAPILogon"){ // (ulUIParam, lpszProfileName, lpszPassword, flFlags, ulReserved, LPLHANDLE)
            if(arg(5))memory.store(GuestAddress{arg(5)},static_cast<std::uint8_t>(x86_?32:64),0);return finish(3);
        }
        if(symbol=="MAPISendDocuments")return finish(3); // (ulUIParam, lpszDelimChar, lpszFilePaths, lpszFileNames, ulReserved)
        // 其餘第一個參數都是 LHANDLE lhSession：0 表示要隱含登入。
        return finish(arg(0)?19U:3U);
    }catch(const MemoryFault&){
        // 無效指標：CMC 回 CMC_E_INVALID_PARAMETER（2 在 CMC 是 CMC_E_ATTACHMENT_NOT_FOUND）；ScMAPIXFrom* 回 MAPI_E_INVALID_PARAMETER（SCODE 必須為失敗值）；
        // Simple MAPI 回 MAPI_E_FAILURE。
        return finish(symbol.starts_with("cmc_")?16U:symbol.starts_with("ScMAPIXFrom")?0x80070057U:2U);
    }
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
// 正版資訊與 SAM 授權保存在登錄 HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\SoftwareProtectionPlatform 之下，依應用程式識別碼分子機碼：
// GenuineInformation\{AppId} 的具名值、SAMLicenses\{AppId} 的預設 REG_BINARY 值；讀寫經 advapi32 登錄函式，沿用其存取檢查（HKLM 寫入需要系統管理員）。
// SLDATATYPE 與登錄值類型相同（NONE 0、SZ 1、BINARY 3、DWORD 4、MULTI_SZ 7）；輸出緩衝以 LocalAlloc 配置，由呼叫端 LocalFree。
// SLIsGenuineLocal／SLIsGenuineLocalEx：沙盒的 Windows 應用程式識別碼視為正版（SL_GEN_STATE_IS_GENUINE），其他應用程式沒有授權（SL_GEN_STATE_INVALID_LICENSE）。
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
        const std::uint64_t machine=x86_?0x80000002ULL:0xffffffff80000002ULL; // HKEY_LOCAL_MACHINE
        const std::u16string platform=u"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\SoftwareProtectionPlatform\\";
        constexpr unsigned guid_order[]{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
        const auto app_text=[&](std::uint64_t at){
            std::array<std::uint8_t,16> id{};memory.read(GuestAddress{at},id);constexpr char16_t digits[]=u"0123456789abcdef";std::u16string text=u"{";
            for(unsigned i=0;i<16;++i){if(i==4 || i==6 || i==8 || i==10)text.push_back(u'-');text.push_back(digits[id[guid_order[i]]>>4]);text.push_back(digits[id[guid_order[i]]&15U]);}
            text.push_back(u'}');return text;};
        const auto hresult=[&](std::uint64_t error){const auto code=static_cast<std::uint32_t>(error);return code==2?value_not_found:code?0x80070000U|(code&0xffffU):0U;};
        // 讀取登錄值到 LocalAlloc 緩衝：先取大小再讀取；兩次之間被改寫（ERROR_MORE_DATA）時回傳該錯誤。
        const auto read_value=[&](const std::u16string& subkey,std::uint64_t name,std::uint64_t type_out,std::uint64_t size_out,std::uint64_t data_out)->std::uint32_t{
            GuestScratch scratch(*this,memory,state);const auto key=scratch.text(subkey);const auto cells=scratch.allocate(8);if(!key || !cells)return 0x8007000eU;
            memory.store(GuestAddress{cells},64,0);constexpr std::uint64_t any=0x1000ffffU; // RRF_RT_ANY｜RRF_NOEXPAND
            auto error=nested_service(state,memory,"advapi32.dll","RegGetValueW",{machine,key,name,any,cells,0,cells+4});if(error)return hresult(error);
            const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{cells+4},32));
            const auto block=nested_service(state,memory,"kernel32.dll","LocalAlloc",{0,std::max<std::uint32_t>(size,1)});if(!block)return 0x8007000eU;
            error=nested_service(state,memory,"advapi32.dll","RegGetValueW",{machine,key,name,any,cells,block,cells+4});
            if(error){(void)nested_service(state,memory,"kernel32.dll","LocalFree",{block});return hresult(error);}
            if(type_out)memory.store(GuestAddress{type_out},32,memory.load(GuestAddress{cells},32));
            memory.store(GuestAddress{size_out},32,memory.load(GuestAddress{cells+4},32));memory.store(GuestAddress{data_out},bits,block);return 0;};
        const auto write_value=[&](const std::u16string& subkey,std::uint64_t name,std::uint32_t type,std::uint64_t data,std::uint32_t size)->std::uint32_t{
            GuestScratch scratch(*this,memory,state);const auto key=scratch.text(subkey);if(!key)return 0x8007000eU;
            return hresult(nested_service(state,memory,"advapi32.dll","RegSetKeyValueW",{machine,key,name,type,data,size}));};
        if(symbol=="SLIsGenuineLocal" || symbol=="SLIsGenuineLocalEx"){
            // SLIsGenuineLocal(pAppId, SL_GENUINE_STATE*, SL_NONGENUINE_UI_OPTIONS* 選用)；SLIsGenuineLocalEx(pAppId, const SLID* pSkuId 選用, SL_GENUINE_STATE*)
            //（mingw 的 slpublic.h 把 pSkuId 寫成傳值，與官方宣告不符；依官方文件為指標）。
            const bool extended=symbol=="SLIsGenuineLocalEx";const auto out=arg(extended?2:1);
            if(!arg(0) || !out)return finish(invalid_argument);if(extended && arg(1))(void)app_text(arg(1));memory.check(GuestAddress{out},4,Access::Write);
            memory.store(GuestAddress{out},32,app_text(arg(0))==u"{55c92734-d682-4d71-983e-d6ec3f16059f}"?0U:1U);return finish(0);
        }
        if(symbol=="SLGetGenuineInformation"){
            // (pAppId, pwszValueName, SLDATATYPE* peDataType 選用, UINT* pcbValue, BYTE** ppbValue)
            if(!arg(0) || !arg(1) || !arg(3) || !arg(4))return finish(invalid_argument);
            if(arg(2))memory.store(GuestAddress{arg(2)},32,0);memory.store(GuestAddress{arg(3)},32,0);memory.store(GuestAddress{arg(4)},bits,0);
            if(read_utf16(memory,GuestAddress{arg(1)},256).empty())return finish(invalid_argument);
            return finish(read_value(platform+u"GenuineInformation\\"+app_text(arg(0)),arg(1),arg(2),arg(3),arg(4)));
        }
        if(symbol=="SLSetGenuineInformation"){
            // (pAppId, pwszValueName, SLDATATYPE eDataType, UINT cbValue, const BYTE* pbValue)
            const auto type=static_cast<std::uint32_t>(arg(2)),size=static_cast<std::uint32_t>(arg(3));
            if(!arg(0) || !arg(1) || (type!=0 && type!=1 && type!=3 && type!=4 && type!=7) || (size && !arg(4)) || (type==4 && size!=4))return finish(invalid_argument);
            if(read_utf16(memory,GuestAddress{arg(1)},256).empty())return finish(invalid_argument);
            return finish(write_value(platform+u"GenuineInformation\\"+app_text(arg(0)),arg(1),type,arg(4),size));
        }
        if(symbol=="SLGetSAMLicense"){ // (pApplicationId, UINT* pcbXmlLicenseData, PBYTE* ppbXmlLicenseData)
            if(!arg(0) || !arg(1) || !arg(2))return finish(invalid_argument);
            memory.store(GuestAddress{arg(1)},32,0);memory.store(GuestAddress{arg(2)},bits,0);
            return finish(read_value(platform+u"SAMLicenses\\"+app_text(arg(0)),0,0,arg(1),arg(2)));
        }
        if(symbol=="SLInstallSAMLicense"){ // (pApplicationId, UINT cbXmlLicenseData, const BYTE* pbXmlLicenseData)
            const auto size=static_cast<std::uint32_t>(arg(1));if(!arg(0) || !size || !arg(2))return finish(invalid_argument);
            return finish(write_value(platform+u"SAMLicenses\\"+app_text(arg(0)),0,3,arg(2),size));
        }
        if(symbol=="SLUninstallSAMLicense"){ // (pApplicationId)：刪除該應用程式的整個子機碼；沒有安裝時回 SL_E_VALUE_NOT_FOUND
            if(!arg(0))return finish(invalid_argument);
            GuestScratch scratch(*this,memory,state);const auto key=scratch.text(platform+u"SAMLicenses\\"+app_text(arg(0)));if(!key)return finish(0x8007000eU);
            return finish(hresult(nested_service(state,memory,"advapi32.dll","RegDeleteTreeW",{machine,key})));
        }
        if(symbol=="SLGetInstalledSAMLicenseApplications"){
            // (UINT* pnReturnedAppIds, SLID** ppReturnedAppIds)：列舉 SAMLicenses 下名稱為 GUID 的子機碼，SLID 陣列以 LocalAlloc 配置。
            if(!arg(0) || !arg(1))return finish(invalid_argument);memory.store(GuestAddress{arg(0)},32,0);memory.store(GuestAddress{arg(1)},bits,0);
            GuestScratch scratch(*this,memory,state);const auto key=scratch.text(platform+u"SAMLicenses");const auto handle_cell=scratch.allocate(8),name=scratch.allocate(96);
            if(!key || !handle_cell || !name)return finish(0x8007000eU);
            auto error=nested_service(state,memory,"advapi32.dll","RegOpenKeyExW",{machine,key,0,0x20019,handle_cell}); // KEY_READ
            if(static_cast<std::uint32_t>(error)==2)return finish(0); // 沒有安裝任何 SAM 授權
            if(error)return finish(hresult(error));
            const auto handle=memory.load(GuestAddress{handle_cell},bits);std::vector<std::array<std::uint8_t,16>> ids;
            const auto parse=[&](const std::u16string& text)->std::optional<std::array<std::uint8_t,16>>{
                if(text.size()!=38 || text.front()!=u'{' || text.back()!=u'}')return std::nullopt;std::array<std::uint8_t,16> id{};std::size_t at=1;
                const auto nibble=[](char16_t c)->int{return c>=u'0' && c<=u'9'?c-u'0':c>=u'a' && c<=u'f'?c-u'a'+10:c>=u'A' && c<=u'F'?c-u'A'+10:-1;};
                for(unsigned i=0;i<16;++i){if(i==4 || i==6 || i==8 || i==10){if(text[at]!=u'-')return std::nullopt;++at;}
                    const auto high=nibble(text[at]),low=nibble(text[at+1]);if(high<0 || low<0)return std::nullopt;id[guid_order[i]]=static_cast<std::uint8_t>(high*16+low);at+=2;}
                return id;};
            for(std::uint32_t index=0;index<65536;++index){
                memory.store(GuestAddress{name+88},32,40);
                error=nested_service(state,memory,"advapi32.dll","RegEnumKeyExW",{handle,index,name,name+88,0,0,0,0});
                if(static_cast<std::uint32_t>(error)==234){error=0;continue;} // 名稱過長：不是應用程式識別碼
                if(error)break;
                if(const auto id=parse(read_utf16(memory,GuestAddress{name},40)))ids.push_back(*id);
            }
            (void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{handle});
            if(error && static_cast<std::uint32_t>(error)!=259)return finish(hresult(error)); // ERROR_NO_MORE_ITEMS 為正常結束
            if(ids.empty())return finish(0);
            const auto block=nested_service(state,memory,"kernel32.dll","LocalAlloc",{0,ids.size()*16});if(!block)return finish(0x8007000eU);
            for(std::size_t i=0;i<ids.size();++i)memory.write(GuestAddress{block+i*16},ids[i]);
            memory.store(GuestAddress{arg(0)},32,ids.size());memory.store(GuestAddress{arg(1)},bits,block);return finish(0);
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
#include "interaction_context.inc"
// ntdsapi.dll：電腦未加入網域，沒有可繫結的目錄服務。
if(service.family=="ntdsapi.dll"){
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
    }catch(const MemoryFault&){return finish(87U);}
}
// query.dll 篩選器載入：LoadIFilter(pwcsPath, pUnkOuter, ppIUnk)、BindIFilterFromStorage(pStg, pUnkOuter, ppIUnk)、BindIFilterFromStream(pStm, pUnkOuter, ppIUnk)。
// 依 Windows Search「登錄篩選器處理常式」的配置在 HKEY_CLASSES_ROOT 找篩選器：副檔名的 PersistentHandler（沒有時經副檔名的 ProgID→CLSID→
// CLSID\{類別}\PersistentHandler），再取 CLSID\{處理常式}\PersistentAddinsRegistered\{IID_IFilter} 的篩選器 CLSID，以 CoCreateInstance
// （CLSCTX_INPROC_SERVER）建立。LoadIFilter 以 IPersistFile::Load(路徑, STGM_READ｜STGM_SHARE_DENY_NONE) 載入；路徑只有副檔名（".ext"）時不載入。
// BindIFilterFromStorage／Stream 以 Stat 的類別 CLSID 找 CLSID\{類別}\PersistentHandler，沒有時用元素名稱的副檔名，再以 IPersistStorage::Load／
// IPersistStream::Load 載入。pUnkOuter 不為 NULL 時以聚合建立（要求 IUnknown），*ppIUnk 收到內部 IUnknown；否則收到 IFilter。
// 找不到篩選器回 E_FAIL；建立、查詢介面或載入失敗時回該 HRESULT 並釋放篩選器。
if(service.family=="query.dll" && (service.symbol=="LoadIFilter" || service.symbol.starts_with("BindIFilterFrom"))){
    const WindowsCall arg(state,memory,service);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t invalid_argument=0x80070057U;
    if(!service_callback::completed(this,threads_.current,service.symbol,state)){
        try{
            if(!arg(0) || !arg(2))return finish(invalid_argument);
            memory.store(GuestAddress{arg(2)},x86_?32:64,0);
            if(service.symbol=="LoadIFilter" && read_utf16(memory,GuestAddress{arg(0)},32767).empty())return finish(invalid_argument);
        }catch(const MemoryFault&){return finish(invalid_argument);}
        catch(const std::invalid_argument&){return finish(invalid_argument);}
    }
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const unsigned unit=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(unit*8);
        const std::uint64_t classes_root=x86_?0x80000000ULL:0xffffffff80000000ULL;
        const int kind=service.symbol=="LoadIFilter"?0:service.symbol=="BindIFilterFromStorage"?1:2;
        const auto source=call(0),outer=call(1),out=call(2);
        const auto method=[&](std::uint64_t object,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{object},width)+std::uint64_t{index}*unit},width);};
        const auto failed=[](std::uint32_t status){return (status&0x80000000U)!=0;};
        const auto extension_of=[](const std::u16string& name)->std::u16string{
            const auto dot=name.find_last_of(u'.'),separator=name.find_last_of(u"\\/:");
            if(dot==name.npos || (separator!=name.npos && dot<separator) || dot+1>=name.size())return {};return name.substr(dot);};
        std::uint32_t result=0x80004005U;std::uint64_t filter=0,persist=0,name_pointer=0;
        try{
            GuestScratch scratch(*this,m,s);
            const auto key=scratch.allocate(1040),data=scratch.allocate(520),size=scratch.allocate(4),guid=scratch.allocate(16),iid=scratch.allocate(16),object=scratch.allocate(8),stat=scratch.allocate(80);
            if(!key || !data || !size || !guid || !iid || !object || !stat)throw std::bad_alloc();
            const auto put_guid=[&](std::uint64_t at,std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){
                std::vector<std::uint8_t> bytes(16);for(unsigned i=0;i<4;++i)bytes[i]=static_cast<std::uint8_t>(a>>(i*8));
                bytes[4]=static_cast<std::uint8_t>(b);bytes[5]=static_cast<std::uint8_t>(b>>8);bytes[6]=static_cast<std::uint8_t>(c);bytes[7]=static_cast<std::uint8_t>(c>>8);
                std::copy(d.begin(),d.end(),bytes.begin()+8);m.write(GuestAddress{at},bytes);};
            const auto guid_text=[&](std::uint64_t at)->std::u16string{
                std::vector<std::uint8_t> b(16);m.read(GuestAddress{at},b);
                if(std::all_of(b.begin(),b.end(),[](std::uint8_t v){return v==0;}))return {};
                char text[40];std::snprintf(text,sizeof text,"{%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                    b[3],b[2],b[1],b[0],b[5],b[4],b[7],b[6],b[8],b[9],b[10],b[11],b[12],b[13],b[14],b[15]);
                return utf8_to_utf16_lossy(text);};
            // HKCR\<path> 的預設值（RRF_RT_REG_SZ）；不存在或超過 259 個字元時為空字串。
            const auto value_of=[&](std::u16string path)->service_callback::Task<std::u16string>{
                if(path.size()>=520)co_return std::u16string{};
                m.write(GuestAddress{key},utf16_bytes(path));m.store(GuestAddress{size},32,520);
                const auto status=static_cast<std::uint32_t>(co_await service_callback::call_value(resolve("advapi32.dll","RegGetValueW").value,{classes_root,key,0,2,0,data,size}));
                if(status)co_return std::u16string{};
                co_return read_utf16_truncated(m,GuestAddress{data},260);
            };
            const auto handler_for_extension=[&](std::u16string extension)->service_callback::Task<std::u16string>{
                auto handler=co_await value_of(extension+u"\\PersistentHandler");
                if(handler.empty()){
                    const auto progid=co_await value_of(extension);
                    if(!progid.empty()){const auto klass=co_await value_of(progid+u"\\CLSID");if(!klass.empty())handler=co_await value_of(u"CLSID\\"+klass+u"\\PersistentHandler");}
                }
                co_return handler;
            };
            std::u16string handler;bool load=true;
            if(kind==0){
                const auto path=read_utf16(m,GuestAddress{source},32767);const auto extension=extension_of(path);
                load=!(path.size()==extension.size()); // 只有副檔名
                if(!extension.empty())handler=co_await handler_for_extension(extension);
            }else{
                // Stat(&statstg, STATFLAG_DEFAULT)：IStorage 第 17 槽、IStream 第 12 槽；STATSTG.clsid 在 x86 48／x64 56。
                m.write(GuestAddress{stat},std::vector<std::uint8_t>(80));
                const auto status=static_cast<std::uint32_t>(co_await service_callback::call_value(method(source,kind==1?17U:12U),{source,stat,0}));
                if(!failed(status)){
                    name_pointer=m.load(GuestAddress{stat},width);
                    const auto name=name_pointer?read_utf16_truncated(m,GuestAddress{name_pointer},4096):std::u16string{};
                    if(const auto klass=guid_text(stat+(x86_?48U:56U));!klass.empty())handler=co_await value_of(u"CLSID\\"+klass+u"\\PersistentHandler");
                    if(handler.empty()){const auto extension=extension_of(name);if(!extension.empty())handler=co_await handler_for_extension(extension);}
                }
            }
            const auto filter_class=handler.empty()?std::u16string{}:co_await value_of(u"CLSID\\"+handler+u"\\PersistentAddinsRegistered\\{89BCB740-6119-101A-BCB7-00DD010655AF}");
            if(!filter_class.empty()){
                m.write(GuestAddress{key},utf16_bytes(filter_class));
                result=static_cast<std::uint32_t>(co_await service_callback::call_value(resolve("ole32.dll","CLSIDFromString").value,{key,guid}));
                if(!failed(result)){
                    if(outer)put_guid(iid,0,0,0,{0xc0,0,0,0,0,0,0,0x46}); // IID_IUnknown
                    else put_guid(iid,0x89bcb740U,0x6119,0x101a,{0xbc,0xb7,0x00,0xdd,0x01,0x06,0x55,0xaf}); // IID_IFilter
                    m.store(GuestAddress{object},width,0);
                    result=static_cast<std::uint32_t>(co_await service_callback::call_value(resolve("ole32.dll","CoCreateInstance").value,{guid,outer,1,iid,object})); // CLSCTX_INPROC_SERVER
                    if(!failed(result))filter=m.load(GuestAddress{object},width);
                    if(!failed(result) && !filter)result=0x80004005U;
                }
                if(filter && load){
                    // IPersistFile 0000010B／IPersistStorage 0000010A／IPersistStream 00000109；Load 在第 5／6／5 槽。
                    put_guid(iid,kind==0?0x10bU:kind==1?0x10aU:0x109U,0,0,{0xc0,0,0,0,0,0,0,0x46});m.store(GuestAddress{object},width,0);
                    result=static_cast<std::uint32_t>(co_await service_callback::call_value(method(filter,0),{filter,iid,object}));
                    if(!failed(result))persist=m.load(GuestAddress{object},width);
                    if(!failed(result) && !persist)result=0x80004002U; // E_NOINTERFACE
                    if(persist){
                        result=static_cast<std::uint32_t>(kind==0?co_await service_callback::call_value(method(persist,5),{persist,source,0x40U}) // STGM_READ｜STGM_SHARE_DENY_NONE
                            :co_await service_callback::call_value(method(persist,kind==1?6U:5U),{persist,source}));
                    }
                }
                if(filter && !failed(result)){m.store(GuestAddress{out},width,filter);filter=0;result=0;}
            }else result=0x80004005U;
        }catch(const MemoryFault&){result=0x80070057U;}
        catch(const std::invalid_argument&){result=0x80070057U;}
        catch(const std::bad_alloc&){result=0x8007000eU;}
        if(persist)(void)co_await service_callback::call(method(persist,2),{persist});
        if(filter)(void)co_await service_callback::call(method(filter,2),{filter});
        if(name_pointer)(void)co_await service_callback::call(resolve("ole32.dll","CoTaskMemFree").value,{name_pointer});
        call.return_to(s,result);co_return std::nullopt;
    });
}
// fusion（組件快取路徑）、msctf（輸入範圍）、query（索引服務）、schannel（工作階段快取）。
if((service.family=="fusion.dll" && (service.symbol=="GetCachePath" || service.symbol=="InitializeFusion" || service.symbol=="ClearDownloadCache")) ||
   (service.family=="msctf.dll" && (service.symbol=="SetInputScope" || service.symbol=="SetInputScopes" || service.symbol=="SetInputScopeXML" || service.symbol=="TF_InitMlngInfo" || service.symbol=="TF_InvalidAssemblyListCacheIfExist")) ||
   (service.family=="query.dll" && (service.symbol=="CIState" || service.symbol.starts_with("LocateCatalogs"))) ||
   (service.family=="schannel.dll" && service.symbol.starts_with("SslEmptyCache"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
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
            // SetInputScopeXML(hwnd, pszXML)：輸入範圍的 XML 描述（記在同一視窗上，NULL 清除）。
            // 把輸入範圍提示記在本程序的視窗記錄上，隨視窗銷毀；其他程序的視窗只驗證參數。
            // 限制：宿主輸入法目前不讀這個提示，片語清單與規則運算式不保存。
            if(symbol=="TF_InitMlngInfo")return finish(1);
            if(symbol=="TF_InvalidAssemblyListCacheIfExist")return finish(0); // void
            if(!nested_service(state,memory,"user32.dll","IsWindow",{arg(0)}))return finish(invalid_argument);
            const auto window=gui_.windows.find(arg(0));
            if(symbol=="SetInputScopeXML"){
                auto text=arg(1)?read_utf16(memory,GuestAddress{arg(1)},65536):std::u16string{};
                if(window!=gui_.windows.end())window->second.input_scope_xml=std::move(text);
                return finish(0);
            }
            std::vector<std::uint32_t> values;
            if(symbol=="SetInputScope")values.push_back(d(1));
            else{const auto count=d(2);if(count>64 || (count && !arg(1)))return finish(invalid_argument);for(std::uint32_t i=0;i<count;++i)values.push_back(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+std::uint64_t{i}*4},32)));}
            if(window!=gui_.windows.end())window->second.input_scopes=std::move(values);
            return finish(0);
        }
        if(service.family=="query.dll"){
            // 沙盒沒有索引服務（cisvc）與內容篩選器登錄。
            if(symbol=="CIState")return finish(0x80070426U); // (pwcsCat, pwcsMachine, CI_STATE*)：ERROR_SERVICE_NOT_ACTIVE
            // LocateCatalogs(pwszScope, iBmk, pwszMachine, pccMachine, pwszCat, pccCat)：沒有涵蓋該範圍的目錄 → S_FALSE
            if(!arg(0))return finish(invalid_argument);return finish(1);
        }
        return finish(1); // SslEmptyCache(pszTargetName, dwFlags)：TLS 工作階段不跨連線快取，沒有項目要清除
    }catch(const MemoryFault&){return finish(invalid_argument);}
}
// schannel 舊版公用函式（schannel.h）：SslGenerateRandomBits、SslGetMaximumKeySize、SslCrackCertificate／SslFreeCertificate。
// X509Certificate｛DWORD Version; DWORD SerialNumber[4]; ALG_ID SignatureAlgorithm; FILETIME ValidFrom, ValidUntil; PSTR pszIssuer, pszSubject; PctPublicKey* pPublicKey｝
// （x86 52／x64 64 位元組），PctPublicKey｛DWORD Type; DWORD cbKey; UCHAR pKey[]｝。解析沿用 crypt32 的 CertCreateCertificateContext、CertOIDToAlgId
// 與 CertNameToStrA（CERT_X500_NAME_STR）；結構、名稱字串與公開金鑰放在同一個程序堆積區塊，由 SslFreeCertificate 釋放。
// SerialNumber 取 CERT_INFO 序號（小端序）的前 16 位元組；公開金鑰 Type＝SubjectPublicKeyInfo 演算法的 ALG_ID（RSA 為 CALG_RSA_KEYX），
// pKey＝金鑰位元字串（RSA 為 DER RSAPublicKey）。限制：dwFlags（CF_CERT_FROM_FILE／簽章驗證）接受但不驗證簽章（沒有簽發者金鑰）；
// 舊版 PCT 金鑰格式未文件化，以 ALG_ID 與 DER 金鑰表示。
if(service.family=="schannel.dll" && (service.symbol=="SslGenerateRandomBits" || service.symbol=="SslGetMaximumKeySize" || service.symbol=="SslCrackCertificate" || service.symbol=="SslFreeCertificate")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(symbol=="SslGetMaximumKeySize")return finish(16384); // (DWORD Reserved)：與 RSA 提供者可產生的最大模數長度一致
    if(symbol=="SslGenerateRandomBits"){
        // (PUCHAR pRandomData, LONG cRandomData)：VOID；與 CryptGenRandom 共用亂數來源。
        const auto count=static_cast<std::int32_t>(arg(1));
        try{if(arg(0) && count>0)(void)fill_random(memory,arg(0),static_cast<std::uint64_t>(count));}catch(const MemoryFault&){}
        return finish(0);
    }
    if(symbol=="SslFreeCertificate"){if(arg(0))(void)free_heap(memory,arg(0),state);return finish(0);} // (PX509Certificate)：VOID
    // SslCrackCertificate(PUCHAR pbCertificate, DWORD cbCertificate, DWORD dwFlags, PX509Certificate* ppCertificate)
    if(!arg(0) || !static_cast<std::uint32_t>(arg(1)) || !arg(3)){last_error_=87;return finish(0);}
    std::vector<std::uint64_t> blocks;std::uint64_t context=0;
    struct Release {WindowsServices& self;GuestState& state;GuestMemory& memory;std::vector<std::uint64_t>& blocks;std::uint64_t& context;
        ~Release(){try{if(context)(void)self.nested_service(state,memory,"crypt32.dll","CertFreeCertificateContext",{context});}catch(...){}for(const auto block:blocks)(void)self.free_heap(memory,block,state);}}
        release{*this,state,memory,blocks,context};
    const auto scratch=[&](std::size_t size)->std::uint64_t{const auto block=allocate_heap(memory,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};blocks.push_back(block);return block;};
    try{
        memory.check(GuestAddress{arg(3)},unit,Access::Write);memory.store(GuestAddress{arg(3)},bits,0);
        context=nested_service(state,memory,"crypt32.dll","CertCreateCertificateContext",{1,arg(0),static_cast<std::uint32_t>(arg(1))}); // X509_ASN_ENCODING
        if(!context)return finish(0); // LastError 由 CertCreateCertificateContext 設定（CRYPT_E_ASN1_*）
        // CERT_CONTEXT.pCertInfo 在 3 個字組處；CERT_INFO：序號 unit、簽章演算法 3·unit、簽發者 6·unit、有效期間 8·unit、主體 8·unit+16、公開金鑰資訊 8·unit+16+2·unit。
        const auto info=memory.load(GuestAddress{context+3*unit},bits);
        const auto u32=[&](std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));};
        const auto pointer=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
        const auto bytes=[&](std::uint64_t at,std::uint32_t size){std::vector<std::uint8_t> data(size);if(size)memory.read(GuestAddress{at},data);return data;};
        const auto algorithm=[&](std::uint64_t oid){return oid?static_cast<std::uint32_t>(nested_service(state,memory,"crypt32.dll","CertOIDToAlgId",{oid})):0U;};
        const auto name=[&](std::uint64_t blob)->std::string{
            const auto length=static_cast<std::uint32_t>(nested_service(state,memory,"crypt32.dll","CertNameToStrA",{1,blob,3,0,0}));if(length<=1)return {};
            const auto buffer=scratch(length);(void)nested_service(state,memory,"crypt32.dll","CertNameToStrA",{1,blob,3,buffer,length});return read_ansi(memory,buffer,length);};
        const auto subject_at=info+8*unit+16,key_info=subject_at+2*unit;
        const auto serial=bytes(pointer(info+2*unit),std::min<std::uint32_t>(u32(info+unit),16));
        const auto issuer=name(info+6*unit),subject=name(subject_at);
        const auto key_size=u32(key_info+3*unit);if(key_size>(1U<<20)){last_error_=0x80093102U;return finish(0);} // CRYPT_E_ASN1_LARGE
        const auto key=bytes(pointer(key_info+4*unit),key_size);
        const std::uint64_t head=x86_?52U:64U,issuer_at=head,subject_text=issuer_at+issuer.size()+1,key_at=(subject_text+subject.size()+1+3)&~std::uint64_t{3};
        std::vector<std::uint8_t> out(static_cast<std::size_t>(key_at+8+key.size()));
        const auto put=[&](std::uint64_t at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)out[static_cast<std::size_t>(at+i)]=static_cast<std::uint8_t>(value>>(8*i));};
        const auto block=allocate_heap(memory,out.size());if(!block){last_error_=8;return finish(0);}
        put(0,u32(info),4);std::copy(serial.begin(),serial.end(),out.begin()+4);put(20,algorithm(pointer(info+3*unit)),4);
        put(24,memory.load(GuestAddress{info+8*unit},64),8);put(32,memory.load(GuestAddress{info+8*unit+8},64),8);
        put(40,block+issuer_at,unit);put(40+unit,block+subject_text,unit);put(40+2*unit,block+key_at,unit);
        std::copy(issuer.begin(),issuer.end(),out.begin()+static_cast<std::ptrdiff_t>(issuer_at));std::copy(subject.begin(),subject.end(),out.begin()+static_cast<std::ptrdiff_t>(subject_text));
        put(key_at,algorithm(pointer(key_info)),4);put(key_at+4,key.size(),4);std::copy(key.begin(),key.end(),out.begin()+static_cast<std::ptrdiff_t>(key_at+8));
        memory.write(GuestAddress{block},out);memory.store(GuestAddress{arg(3)},bits,block);return finish(1);
    }catch(const MemoryFault&){last_error_=998;return finish(0);}catch(const std::bad_alloc&){last_error_=8;return finish(0);}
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
// Get／SetNetScheduleAccountInformation 設定的是 AT 服務執行工作所用的帳戶，同樣隨 AT 服務移除：參數檢查後回 HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)。
if(service.family=="mstask.dll" && (service.symbol=="NetrJobEnum" || service.symbol.ends_with("NetScheduleAccountInformation"))){
    const WindowsCall arg(state,memory,service);const unsigned unit=x86_?4U:8U;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(service.symbol=="GetNetScheduleAccountInformation"){
            // (LPCWSTR pwszServerName, DWORD ccAccount, WCHAR wszAccount[])
            const auto count=static_cast<std::uint32_t>(arg(1));if(!arg(2) || !count)return finish(0x80070057U);
            memory.check(GuestAddress{arg(2)},std::uint64_t{count}*2,Access::Write);memory.store(GuestAddress{arg(2)},16,0);return finish(0x80070032U);
        }
        if(service.symbol=="SetNetScheduleAccountInformation"){
            // (LPCWSTR pwszServerName, LPCWSTR pwszAccount, LPCWSTR pwszPassword)：pwszAccount 為 NULL 表示改回 LocalSystem；指定帳戶時必須給密碼。
            if(arg(1) && !arg(2))return finish(0x80070057U);return finish(0x80070032U);
        }
        if(!arg(1) || !arg(3))return finish(87);
        memory.store(GuestAddress{arg(1)},32,0);memory.store(GuestAddress{arg(1)+unit},static_cast<std::uint8_t>(unit*8),0);memory.store(GuestAddress{arg(3)},32,0);
        return finish(50);
    }catch(const MemoryFault&){return finish(service.symbol=="NetrJobEnum"?87U:0x80004003U);} // HRESULT 入口：E_POINTER
}
// mpr：連線對話框與連線屬性。沙盒沒有「連線網路磁碟機」介面。
if(service.family=="mpr.dll" && (service.symbol.starts_with("WNetConnectionDialog") || service.symbol.starts_with("WNetDisconnectDialog") || service.symbol.starts_with("WNetSetConnection"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t cancelled=0xffffffffU; // 文件：使用者取消對話框時回 −1
    try{
        if(symbol.starts_with("WNetSetConnection")){
            // (lpName, dwProperty, pvValue)：內建的網路提供者沒有可設定的連線屬性。
            if(!arg(0) || !arg(2))return finish(87);return finish(50);
        }
        if(symbol=="WNetDisconnectDialog" || symbol=="WNetConnectionDialog"){ // (hwnd, dwType)：RESOURCETYPE_DISK 1／PRINT 2；需要使用者在對話框選擇，視同取消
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
// wintypes：API 合約查詢（ApiInformation 的底層）。RoIsApiContractMajorVersionPresent(PCWSTR name, UINT16 major, BOOL* present)、
// RoIsApiContractPresent(PCWSTR name, UINT16 major, UINT16 minor, BOOL* present)。合約版本依引擎呈現的 Windows 10 組建 19045：
// UniversalApiContract 10.0、FoundationContract 4.0；引擎的 WinRT 執行階段類別（Windows.Gaming.Input、Windows.Storage.Streams 等）都屬這兩個合約。
// 其他合約（電話、Xbox Live、企業資料等）引擎沒有對應類別，回報不存在。合約名稱區分大小寫（與中繼資料的型別名稱相同）。
if(service.family=="wintypes.dll" && service.symbol.starts_with("RoIsApiContract")){
    const WindowsCall arg(state,memory,service);const bool minor=service.symbol=="RoIsApiContractPresent";
    const auto finish=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto out=arg(minor?3:2);
    if(!arg(0))return finish(0x80070057U);if(!out)return finish(0x80004003U);
    try{
        const auto name=read_utf16(memory,GuestAddress{arg(0)},512);if(name.empty())return finish(0x80070057U);
        static constexpr std::pair<std::u16string_view,std::uint32_t> contracts[]{
            {u"Windows.Foundation.UniversalApiContract",10U<<16},{u"Windows.Foundation.FoundationContract",4U<<16}};
        const std::uint32_t wanted=static_cast<std::uint32_t>(static_cast<std::uint16_t>(arg(1)))<<16|(minor?static_cast<std::uint16_t>(arg(2)):0U);
        std::uint32_t present=0;
        for(const auto& [contract,version]:contracts)if(contract==name){present=minor?(version>=wanted):((version>>16)>=(wanted>>16));break;}
        memory.store(GuestAddress{out},32,present);return finish(0);
    }catch(const MemoryFault&){return finish(0x80004003U);}
     catch(const std::invalid_argument&){ // 名稱超過上限：任何已知合約都遠短於此，回報不存在
        try{memory.store(GuestAddress{out},32,0);}catch(const MemoryFault&){return finish(0x80004003U);}return finish(0);
    }
}
// davclnt：WebDAV 迷你重新導向器的認證回呼登錄。DavRegisterAuthCallback(PFNDAVAUTHCALLBACK, ULONG Version) 回傳非 0 的 OPAQUE_HANDLE（DWORD），
// DavUnregisterAuthCallback(OPAQUE_HANDLE) 取消登錄。沙盒沒有 WebDAV 重新導向器，回呼只保存、不會被呼叫。
if(service.family=="davclnt.dll" && (service.symbol=="DavRegisterAuthCallback" || service.symbol=="DavUnregisterAuthCallback")){
    const WindowsCall arg(state,memory,service);
    static std::mutex guard;static std::map<const WindowsServices*,std::map<std::uint32_t,std::uint64_t>> callbacks;static std::uint32_t next=0;
    const std::lock_guard lock(guard);auto& table=callbacks[this];
    if(service.symbol=="DavUnregisterAuthCallback"){table.erase(static_cast<std::uint32_t>(arg(0)));arg.return_to(state,0);return std::nullopt;}
    if(!arg(0) || table.size()>=4096){last_error_=arg(0)?8U:87U;arg.return_to(state,0);return std::nullopt;}
    do{++next;}while(!next || table.contains(next));
    table.emplace(next,arg(0));arg.return_to(state,next);return std::nullopt;
}
// davclnt：WebDAV 網路提供者（"Web Client Network"，WNNC_NET_DAV）的 NP* 介面（npapi.h）與 Dav* 工具函式。
// 沙盒沒有 WebClient 服務與 DAV 重新導向器（MPR 的宿主後端只有 SMB），因此本提供者沒有任何連線、快取或可列舉的資源：
// 需要連到 DAV 伺服器的作業回 WN_NO_NETWORK，查詢既有連線的作業回 WN_NOT_CONNECTED，列舉為空；
// 名稱格式化與上層資源推算是純字串運算，照常完成。所有 NP* 都以回傳值報告結果（不設定 LastError）。
if(service.family=="davclnt.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t success=0,bad_handle=6,not_supported=50,bad_netname=67,bad_value=87,bad_level=124,more_data=234,no_more_entries=259,
        bad_localname=1200,no_network=1222,not_connected=2250;
    constexpr std::u16string_view provider=u"Web Client Network";
    static std::mutex guard;static std::map<const WindowsServices*,std::map<std::uint64_t,std::size_t>> enumerations;static std::uint64_t next_enumeration=0;
    const auto text=[&](std::uint64_t at){return read_utf16(memory,GuestAddress{at},32767);};
    // DAV 遠端名稱：UNC（\\server[\path]）或 http／https URL（含主機）。回傳 {前綴, 路徑元件}；前綴是 "\\" 或 "scheme://"。
    const auto split=[](std::u16string_view name)->std::optional<std::pair<std::u16string,std::vector<std::u16string>>>{
        std::u16string prefix;std::u16string_view rest;
        const auto lower=[](std::u16string_view value){std::u16string out(value);for(auto& c:out)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return out;};
        if(name.size()>2 && (name[0]==u'\\' || name[0]==u'/') && (name[1]==u'\\' || name[1]==u'/')){prefix=u"\\\\";rest=name.substr(2);}
        else if(lower(name.substr(0,7))==u"http://"){prefix=std::u16string(name.substr(0,7));rest=name.substr(7);}
        else if(lower(name.substr(0,8))==u"https://"){prefix=std::u16string(name.substr(0,8));rest=name.substr(8);}
        else return std::nullopt;
        std::vector<std::u16string> parts;std::u16string part;
        for(const auto c:rest){if(c==u'\\' || c==u'/'){if(!part.empty())parts.push_back(std::move(part));part.clear();}else part+=c;}
        if(!part.empty())parts.push_back(std::move(part));
        if(parts.empty() || (prefix==u"\\\\" && rest.starts_with(u"\\")))return std::nullopt; // 必須有伺服器名稱
        return std::pair{prefix,parts};
    };
    const auto join=[](const std::u16string& prefix,const std::vector<std::u16string>& parts,std::size_t count){
        std::u16string out=prefix;const char16_t separator=prefix==u"\\\\"?u'\\':u'/';
        for(std::size_t n=0;n<count;++n){if(n)out+=separator;out+=parts[n];}
        return out;
    };
    const auto device=[](std::u16string_view name){ // "X:" 形式的本機裝置名稱
        return name.size()==2 && name[1]==u':' && ((name[0]>=u'A' && name[0]<=u'Z') || (name[0]>=u'a' && name[0]<=u'z'));};
    const auto remote_of=[&](std::uint64_t resource)->std::optional<std::u16string>{ // NETRESOURCEW.lpRemoteName（位移 16＋1 個指標）
        const auto pointer=memory.load(GuestAddress{resource+16+unit},bits);if(!pointer)return std::nullopt;return text(pointer);};
    try{
        if(symbol=="NPGetCaps"){
            switch(static_cast<std::uint32_t>(arg(0))){
            case 0x01:return finish(0x00050001U); // WNNC_SPEC_VERSION：WNNC_SPEC_VERSION51
            case 0x02:return finish(0x002e0000U); // WNNC_NET_TYPE：WNNC_NET_DAV
            case 0x03:return finish(1);           // WNNC_DRIVER_VERSION
            case 0x04:return finish(0x01);        // WNNC_USER：WNNC_USR_GETUSER
            case 0x06:return finish(0x0f);        // WNNC_CONNECTION：Add／Cancel／GetConnections／Add3
            case 0x08:return finish(0x0a80);      // WNNC_DIALOG：FormatNetworkName／GetResourceParent／GetResourceInformation
            case 0x0b:return finish(0x02);        // WNNC_ENUMERATION：只有 WNNC_ENUM_LOCAL（已連線資源）
            default:return finish(0);             // WNNC_START＝0：WebClient 服務不存在、不會啟動；WNNC_ADMIN 與其他索引不支援
            }
        }
        if(symbol=="NPAddConnection" || symbol=="NPAddConnection3"){
            // (NETRESOURCEW*, Password, UserName)／(HWND, NETRESOURCEW*, Password, UserName, Flags)
            const auto resource=arg(symbol=="NPAddConnection"?0:1);if(!resource)return finish(bad_value);
            const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{resource+4},32));
            if(type!=0 && type!=1)return finish(not_supported); // 只有磁碟資源（RESOURCETYPE_ANY／DISK）
            const auto local_pointer=memory.load(GuestAddress{resource+16},bits);
            if(local_pointer){const auto local=text(local_pointer);if(!local.empty() && !device(local))return finish(bad_localname);}
            const auto remote=remote_of(resource);if(!remote || !split(*remote))return finish(bad_netname);
            return finish(no_network);
        }
        if(symbol=="NPCancelConnection"){if(!arg(0))return finish(bad_value);(void)text(arg(0));return finish(not_connected);}
        if(symbol=="NPGetConnection"){
            // (LocalName, RemoteName, *BufferLen)：本提供者沒有重新導向任何裝置。
            if(!arg(0) || !arg(2))return finish(bad_value);
            if(!device(text(arg(0))))return finish(bad_localname);
            return finish(not_connected);
        }
        if(symbol=="NPGetUniversalName"){
            // (LocalPath, InfoLevel, Buffer, *BufferSize)：UNIVERSAL_NAME_INFO_LEVEL 1／REMOTE_NAME_INFO_LEVEL 2。
            const auto level=static_cast<std::uint32_t>(arg(1));if(level!=1 && level!=2)return finish(bad_level);
            if(!arg(0) || !arg(3))return finish(bad_value);
            const auto path=text(arg(0));if(path.size()<2 || !device(path.substr(0,2)))return finish(bad_localname);
            return finish(not_connected);
        }
        if(symbol=="NPGetUser"){
            // (Name, UserName, *BufferLen 字元數)：NULL 或空名稱回目前登入的使用者；裝置或網路名稱都沒有本提供者的連線。
            if(!arg(2))return finish(bad_value);
            if(arg(0) && !text(arg(0)).empty())return finish(not_connected);
            initialize_tokens();const auto& sid=runtime_.token_objects.at(effective_token_id()).user.sid;
            const auto account=security::resolve_account(sid,runtime_.token_objects.at(1).user.sid);if(!account)return finish(not_connected);
            const auto name=utf8_to_utf16(std::string(account->name));const auto needed=static_cast<std::uint32_t>(name.size()+1);
            const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));
            if(!arg(1) || capacity<needed){memory.store(GuestAddress{arg(2)},32,needed);return finish(more_data);}
            memory.write(GuestAddress{arg(1)},utf16_bytes(name));return finish(success);
        }
        if(symbol=="NPFormatNetworkName"){
            // (RemoteName, FormattedName, *Length 字元數, Flags, AveCharPerLine)：WNFMT_INENUM 只顯示最後一個路徑元件；
            // WNFMT_MULTILINE／WNFMT_ABBREVIATED 允許提供者斷行或縮寫，DAV 名稱照原樣顯示。
            if(!arg(0) || !arg(2))return finish(bad_value);
            auto name=text(arg(0));
            if(arg(3)&0x10U){
                std::u16string_view view(name);while(view.size()>1 && (view.back()==u'\\' || view.back()==u'/'))view.remove_suffix(1);
                const auto cut=view.find_last_of(u"\\/");
                name=std::u16string(cut==std::u16string_view::npos?view:view.substr(cut+1));
            }
            const auto needed=static_cast<std::uint32_t>(name.size()+1);
            const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));
            if(!arg(1) || capacity<needed){memory.store(GuestAddress{arg(2)},32,needed);return finish(more_data);}
            memory.write(GuestAddress{arg(1)},utf16_bytes(name));return finish(success);
        }
        if(symbol=="NPGetResourceParent"){
            // (NETRESOURCEW*, Buffer, *BufferSize 位元組)：\\server\share\dir → \\server\share（共用）→ \\server（伺服器）→ 網路最上層（lpRemoteName 為 NULL）。
            if(!arg(0) || !arg(2))return finish(bad_value);
            const auto remote=remote_of(arg(0));if(!remote)return finish(bad_value);
            const auto parsed=split(*remote);if(!parsed)return finish(bad_netname);
            const auto& [prefix,parts]=*parsed;
            std::uint32_t type=0,display=6,usage=2;std::optional<std::u16string> parent; // 最上層：RESOURCEDISPLAYTYPE_NETWORK、RESOURCEUSAGE_CONTAINER
            if(parts.size()==2){parent=join(prefix,parts,1);display=2;}                   // 伺服器
            else if(parts.size()>2){parent=join(prefix,parts,parts.size()-1);type=1;usage=3;display=parts.size()==3?3:9;} // 共用／目錄
            const unsigned header=16+4*unit;
            const auto parent_bytes=parent?utf16_bytes(*parent):std::vector<std::uint8_t>{};const auto provider_bytes=utf16_bytes(provider);
            const auto needed=static_cast<std::uint32_t>(header+parent_bytes.size()+provider_bytes.size());
            const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));
            if(!arg(1) || capacity<needed){memory.store(GuestAddress{arg(2)},32,needed);return finish(more_data);}
            const auto out=arg(1);memory.check(GuestAddress{out},needed,Access::Write);memory.fill(GuestAddress{out},0,header);
            memory.store(GuestAddress{out},32,2);memory.store(GuestAddress{out+4},32,type);memory.store(GuestAddress{out+8},32,display);memory.store(GuestAddress{out+12},32,usage);
            auto cursor=out+header;
            if(parent){memory.write(GuestAddress{cursor},parent_bytes);memory.store(GuestAddress{out+16+unit},bits,cursor);cursor+=parent_bytes.size();}
            memory.write(GuestAddress{cursor},provider_bytes);memory.store(GuestAddress{out+16+3*unit},bits,cursor);
            return finish(success);
        }
        if(symbol=="NPGetResourceInformation"){
            // (NETRESOURCEW*, Buffer, *BufferSize, LPWSTR* System)：判斷資源型別需要向 DAV 伺服器查詢。
            if(!arg(0) || !arg(2))return finish(bad_value);
            const auto remote=remote_of(arg(0));if(!remote)return finish(bad_value);
            if(!split(*remote))return finish(bad_netname);
            return finish(no_network);
        }
        if(symbol=="NPOpenEnum"){
            // (Scope, Type, Usage, NETRESOURCEW*, HANDLE*)：只支援 RESOURCE_CONNECTED（沒有連線，列舉為空）。
            if(!arg(4))return finish(bad_value);
            const auto scope=static_cast<std::uint32_t>(arg(0)),type=static_cast<std::uint32_t>(arg(1));
            if(type>2)return finish(bad_value);
            if(scope==2 || scope==3 || scope==5)return finish(not_supported); // GLOBALNET／REMEMBERED／CONTEXT
            if(scope!=1)return finish(bad_value);
            memory.check(GuestAddress{arg(4)},unit,Access::Write);
            const std::lock_guard lock(guard);auto& table=enumerations[this];if(table.size()>=4096)return finish(8);
            do{++next_enumeration;}while(!next_enumeration || table.contains(next_enumeration));
            table.emplace(next_enumeration,0);memory.store(GuestAddress{arg(4)},bits,next_enumeration);return finish(success);
        }
        if(symbol=="NPEnumResource"){
            // (HANDLE, *Count, Buffer, *BufferSize)
            {const std::lock_guard lock(guard);if(!enumerations[this].contains(arg(0)))return finish(bad_handle);}
            if(!arg(1) || !arg(3))return finish(bad_value);
            memory.store(GuestAddress{arg(1)},32,0);return finish(no_more_entries);
        }
        if(symbol=="NPCloseEnum"){const std::lock_guard lock(guard);return finish(enumerations[this].erase(arg(0))?success:bad_handle);}
        if(symbol=="DavCancelConnectionsToServer"){
            // (lpName, fForce)：沒有連到任何 DAV 伺服器的連線。
            if(!arg(0))return finish(bad_value);
            if(!split(text(arg(0))))return finish(bad_value);
            return finish(not_connected);
        }
        if(symbol=="DavInvalidateCache"){
            // (URLName)：DAV 重新導向器從未取得任何檔案，快取中沒有對應項目，無事可做。
            if(!arg(0) || !split(text(arg(0))))return finish(bad_value);
            return finish(success);
        }
        if(symbol=="DavGetTheLockOwnerOfTheFile"){
            // (FileName, LockOwnerName, *LockOwnerNameLengthInBytes)：只有 DAV 伺服器上的檔案有鎖定擁有者；
            // UNC／URL 需要 DAV 重新導向器（WN_NO_NETWORK），本機或已對應的磁碟機路徑不會是 DAV 檔案。
            if(!arg(0) || !arg(2))return finish(bad_value);
            if(!split(text(arg(0))))return finish(bad_value);
            return finish(no_network);
        }
        return finish(not_supported);
    }catch(const MemoryFault&){return finish(bad_value);}
    catch(const std::invalid_argument&){return finish(bad_value);}
    catch(const std::bad_alloc&){return finish(8);}
}
// vssapi：磁碟區陰影複製（VSS）的非 COM 入口（vsbackup.h；公開名稱與 *Internal 匯出同一實作）。沙盒沒有 VSS 服務、也沒有登錄任何快照提供者，
// 因此沒有磁碟區有陰影複製：IsVolumeSnapshotted 回 FALSE 與能力 0，GetProviderMgmtInterface 回 VSS_E_PROVIDER_NOT_REGISTERED。
// IsVolumeSnapshotted／GetProviderMgmtInterface 需要已提升的系統管理員或備份權限（SeBackupPrivilege），ShouldBlockRevert 需要系統管理員，否則 E_ACCESSDENIED。
if(service.family=="vssapi.dll"){
    const WindowsCall arg(state,memory,service);std::string_view symbol=service.symbol;if(symbol.ends_with("Internal"))symbol.remove_suffix(8);
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t s_ok=0,access_denied=0x80070005U,invalid=0x80070057U,out_of_memory=0x8007000eU,
        object_not_found=0x80042308U,provider_not_registered=0x80042304U;
    try{
        if(symbol=="VssFreeSnapshotProperties"){
            // VSS_SNAPSHOT_PROP：兩個 VSS_ID 與 LONG 之後是六個 VSS_PWSZ（CoTaskMemAlloc 配置）；釋放後清為 NULL，結構可再次使用。
            if(arg(0)){
                const auto first=arg(0)+(x86_?36U:40U);
                for(unsigned n=0;n<6;++n){
                    const auto at=first+n*unit;const auto pointer=memory.load(GuestAddress{at},bits);
                    if(pointer){(void)nested_service(state,memory,"ole32.dll","CoTaskMemFree",{pointer});memory.store(GuestAddress{at},bits,0);}
                }
            }
            return finish(0);
        }
        initialize_tokens();const auto& token=runtime_.token_objects.at(effective_token_id());
        const bool administrator=elevated_administrator(token),backup=administrator || token.has_privilege(17); // SeBackupPrivilege 的 LUID 為 17
        if(symbol=="ShouldBlockRevert"){
            // (wszVolumeName, bool* pbBlock)：磁碟區是否含 VSS\Settings\WritersBlockingRevert 列出之寫入器的元件；沒有 VSS 寫入器，結果為 false。
            if(!administrator)return finish(access_denied);
            if(!arg(0) || !arg(1))return finish(invalid);
        }else if(!backup)return finish(access_denied);
        if(symbol=="GetProviderMgmtInterface"){
            // (VSS_ID ProviderId, IID InterfaceId, IUnknown** ppItf)：兩個 GUID 以值傳遞；沒有已登錄的提供者。
            if(!arg(2))return finish(invalid);
            (void)memory.load(GuestAddress{arg(0)},64);(void)memory.load(GuestAddress{arg(1)},64);
            memory.store(GuestAddress{arg(2)},bits,0);return finish(provider_not_registered);
        }
        if(symbol=="IsVolumeSnapshotted"){if(!arg(0) || !arg(1) || !arg(2))return finish(invalid);}
        // 磁碟區名稱：掛載資料夾、磁碟機代號或 \\?\Volume{GUID}\，結尾必須是反斜線；以 GetVolumeNameForVolumeMountPointW 確認磁碟區存在。
        const auto name=read_utf16(memory,GuestAddress{arg(0)},32767);
        if(name.empty() || name.back()!=u'\\')return finish(invalid);
        {
            GuestScratch scratch(*this,memory,state);const auto buffer=scratch.allocate(50*2);if(!buffer)return finish(out_of_memory);
            const auto saved=last_error_;
            const auto found=nested_service(state,memory,"kernel32.dll","GetVolumeNameForVolumeMountPointW",{arg(0),buffer,50});
            last_error_=saved;
            if(!found)return finish(object_not_found);
        }
        if(symbol=="ShouldBlockRevert"){memory.store(GuestAddress{arg(1)},8,0);return finish(s_ok);}
        memory.check(GuestAddress{arg(1)},4,Access::Write);memory.check(GuestAddress{arg(2)},4,Access::Write);
        memory.store(GuestAddress{arg(1)},32,0);memory.store(GuestAddress{arg(2)},32,0); // 沒有陰影複製；VSS_SNAPSHOT_COMPATIBILITY 無任何停用項目
        return finish(s_ok);
    }catch(const MemoryFault&){return finish(invalid);}
    catch(const std::invalid_argument&){return finish(invalid);}
    catch(const std::bad_alloc&){return finish(out_of_memory);}
}
// vdmdbg：16 位元 VDM（NTVDM／WOW）除錯介面。沙盒（與 64 位元 Windows 相同）沒有 NTVDM，列舉回 0 個程序／工作，
// 偵測、啟動、結束 WOW 工作都回 FALSE。VDMProcessException(LPDEBUG_EVENT)：只有 STATUS_VDM_EVENT（STATUS_SEGMENT_NOTIFICATION，0x40000005）
// 的例外事件屬於 VDM，回 FALSE 表示除錯器應略過；其他事件回 TRUE 交由除錯器照常處理。
if(service.family=="vdmdbg.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(symbol=="VDMProcessException"){
        if(!arg(0))return finish(1);
        try{
            // DEBUG_EVENT｛DWORD dwDebugEventCode, dwProcessId, dwThreadId; union u（x64 依指標對齊在位移 16）｝；EXCEPTION_DEBUG_EVENT＝1，ExceptionRecord.ExceptionCode 在 union 開頭。
            const auto code=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)},32));
            if(code!=1)return finish(1);
            return finish(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+(x86_?12U:16U)},32))==0x40000005U?0:1);
        }catch(const MemoryFault&){return finish(1);}
    }
    return finish(0); // VDMEnumProcessWOW、VDMEnumTaskWOW(Ex)：列舉 0 筆；VDMDetectWOW、VDMKillWOW、VDMStartTaskInWOW、VDMTerminateTaskWOW：FALSE
}
// wofutil：Windows Overlay Filter（WIM 回溯、系統壓縮）。沙盒磁碟沒有 WOF 提供者：
// - WofIsExternalFile(FilePath, PBOOL IsExternalFile, PULONG Provider, PVOID ExternalFileInfo, PULONG BufferLength)：檔案存在時回 S_OK、
//   *IsExternalFile＝FALSE（其餘輸出不寫）；開啟失敗回 HRESULT_FROM_WIN32(錯誤碼)。存在檢查經 kernel32 GetFileAttributesW（沿用沙箱路徑對應）。
// - WofShouldCompressBinaries(Volume, PULONG Algorithm)：系統未設定精簡（Compact OS）模式，回 FALSE，不寫 Algorithm。
if(service.family=="wofutil.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(symbol=="WofShouldCompressBinaries")return finish(0);
    try{
        if(!arg(0))return finish(0x80070057U);
        if(arg(1))memory.check(GuestAddress{arg(1)},4,Access::Write);
        if((nested_service(state,memory,"kernel32.dll","GetFileAttributesW",{arg(0)})&0xffffffffU)==0xffffffffU){
            const auto error=last_error_?last_error_:2U;return finish(0x80070000U|(error&0xffffU));
        }
        if(arg(1))memory.store(GuestAddress{arg(1)},32,0);
        return finish(0);
    }catch(const MemoryFault&){return finish(0x80004003U);} // E_POINTER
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
// wintrust：內建目錄與 SIP 的註冊入口。目錄 API 與主體介面由引擎內建、不經登錄的提供者表，所以註冊與取消註冊沒有要寫入的東西，回 S_OK。
//（SoftpubDllRegisterServer／Unregister 會寫入預設信任動作，見 windows_wintrust_provider.inc。）
if(service.family=="wintrust.dll" && (service.symbol=="mscat32DllRegisterServer" ||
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
// httpapi（HTTP Server API）：沙盒沒有核心 HTTP 接聽器（http.sys）。工作階段、URL 群組與要求佇列的生命週期照做（佇列是檔案表中的裝置物件
// "\\Device\\Http\\ReqQueue\\序號"，可交給 CloseHandle、GetOverlappedResult、CancelIo(Ex)、CreateIoCompletionPort 與等待函式），
// 但 URL 無法登錄（等同沒有 URL 保留區的一般使用者：ERROR_ACCESS_DENIED），因此不會有連線與要求。回傳值都是 Win32 錯誤碼。
// 屬性（HTTP_SERVER_PROPERTY）依物件保存：Set 驗證後把結構連同字串、陣列複製成「位元組＋指標重定位」的快照，Query 把快照寫進呼叫端緩衝區並把指標改指緩衝區內部；
// 從未設定的屬性回 http.sys 預設值。回應片段快取的 URL 必須屬於佇列已登錄的 URL 命名空間，沒有可登錄的 URL，所以不會有快取項目。
if(service.family=="httpapi.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    struct HttpBlob {std::vector<std::uint8_t> bytes;std::vector<std::pair<std::uint32_t,std::uint32_t>> relocations;}; // 指標欄位位移 → 快照內目標位移
    struct HttpServerState{std::uint64_t next{1};std::set<std::uint64_t> sessions;std::map<std::uint64_t,std::uint64_t> groups;
        // 要求佇列：v2 為 HttpCreateRequestQueue 建立（HttpCreateHttpHandle 為 1.0 handle），controller 為 HTTP_CREATE_REQUEST_QUEUE_FLAG_CONTROLLER；
        // 擱置中的 HttpReceiveHttpRequest／HttpWaitForDemandStart 登錄為共用的裝置要求（device_requests_），HttpShutdownRequestQueue、HttpCloseRequestQueue、
        // CloseHandle、CancelIo(Ex) 與發出要求的執行緒結束時以 ERROR_OPERATION_ABORTED（STATUS_CANCELLED）完成。
        // 佇列以裝置物件（FileHandle::object，DuplicateHandle 的複本共用）為鍵，屬性也以它為物件；path 用來辨認 handle 仍是這個佇列（直接 CloseHandle 後值可能被重用）。
        struct HttpQueue {bool shut_down{},v2{},controller{};std::uint64_t demand{},id{};std::string path;};
        std::map<std::uint64_t,HttpQueue> queues;
        std::map<std::pair<std::uint64_t,std::uint32_t>,HttpBlob> properties;};
    static std::mutex http_mutex;static std::map<const WindowsServices*,HttpServerState> http_states;
    std::lock_guard http_lock(http_mutex);auto& http=http_states[this];
    // handle（或它的 DuplicateHandle 複本）對應的佇列；檔案表沒有這個裝置物件、或值已被其他物件重用時回 nullptr。
    // 佇列的最後一個 handle 被直接 CloseHandle 後，殘留狀態在下次以同一物件值建立佇列時覆寫；擱置要求已在關閉時由 cancel_file_io 完成。
    const auto live=[&](std::uint64_t handle)->HttpServerState::HttpQueue*{
        const auto file=files_.find(handle);if(file==files_.end())return nullptr;
        const auto found=http.queues.find(file->second.object);
        return found!=http.queues.end() && found->second.path==file->second.path?&found->second:nullptr;};
    // 佇列所有 handle 上的擱置要求以 ERROR_OPERATION_ABORTED 完成。
    const auto cancel_queue=[&](const HttpServerState::HttpQueue& queue){
        std::vector<std::uint64_t> handles;
        for(const auto& [handle,file]:files_)if(file.object==queue.id && file.path==queue.path)handles.push_back(handle);
        for(const auto handle:handles)(void)cancel_device_requests(memory,handle);};
    // 非同步要求擱置：Internal 設為 STATUS_PENDING、重設 hEvent 與佇列物件的訊號（與 I/O 管理員開始非同步 I/O 時相同），登錄為共用的裝置要求。
    // hEvent 無效或不是事件時回 ERROR_INVALID_HANDLE、缺少 EVENT_MODIFY_STATE 時回 ERROR_ACCESS_DENIED（與 SetEvent 相同的檢查），都不登錄要求。
    const auto start_pending=[&](std::uint64_t handle,std::uint64_t overlapped)->std::uint32_t{
        memory.check(GuestAddress{overlapped},x86_?20U:32U,Access::Write);
        const auto event=memory.load(GuestAddress{overlapped+2*unit+8},bits)&~std::uint64_t{1};
        if(event){
            const auto found=runtime_.wait_objects.find(event);
            if(found==runtime_.wait_objects.end() || found->second.kind!=WaitObject::Kind::Event)return 6;
            if(!(found->second.access&2U))return 5;
        }
        if(device_requests_.size()>=4096)return 8;
        memory.store(GuestAddress{overlapped},bits,0x103);memory.store(GuestAddress{overlapped+unit},bits,0);
        if(event)(void)nested_service(state,memory,"kernel32.dll","ResetEvent",{event});
        set_file_io_signaled(handle,false);
        device_requests_.push_back({handle,overlapped,memory.load(GuestAddress{overlapped+2*unit+8},bits),threads_.current});return 0;};
    try{
        if(symbol=="HttpInitialize" || symbol=="HttpTerminate")return finish(0);
        if(symbol=="HttpCreateHttpHandle" || symbol=="HttpCreateRequestQueue"){
            const auto out=arg(symbol=="HttpCreateHttpHandle"?0:4);if(!out)return finish(87);memory.check(GuestAddress{out},unit,Access::Write);
            if(!file_table_has_room(files_.size()))return finish(8);
            static std::atomic<std::uint64_t> serial{0};
            FileHandle file;file.bytes=std::make_shared<const std::vector<std::uint8_t>>();file.path=file.key="\\Device\\Http\\ReqQueue\\"+std::to_string(++serial);
            file.access=0x1f01ffU;file.sharing=7;file.mode=0; // 可重疊 I/O
            const auto handle=runtime_.allocate_wait_handle();file.object=handle;const auto path=file.path;
            // 與其他檔案物件相同登錄目前位置（一般檔案 API 以 .at() 取用）。
            runtime_.win_file_positions.emplace(handle,0);
            try{files_.emplace(handle,std::move(file));}catch(...){runtime_.win_file_positions.erase(handle);throw;}
            // handle 值可能被重複使用（例如之前直接以 CloseHandle 關閉佇列），新佇列不繼承舊的狀態與屬性。
            HttpServerState::HttpQueue queue;queue.v2=symbol=="HttpCreateRequestQueue";queue.controller=queue.v2 && (static_cast<std::uint32_t>(arg(3))&2U);queue.path=path;queue.id=handle;
            http.queues[handle]=std::move(queue);std::erase_if(http.properties,[&](const auto& row){return row.first.first==handle;});
            memory.store(GuestAddress{out},bits,handle);return finish(0);
        }
        if(symbol=="HttpCloseRequestQueue"){
            // 關閉這個佇列 handle；擱置要求由 CloseHandle 的 cancel_file_io 完成。沒有其他複本 handle 時佇列與屬性一併移除。
            const auto* queue=live(arg(0));if(!queue)return finish(6);
            const auto id=queue->id;const auto path=queue->path;
            if(!nested_service(state,memory,"kernel32.dll","CloseHandle",{arg(0)}))return finish(6);
            if(std::none_of(files_.begin(),files_.end(),[&](const auto& entry){return entry.second.object==id && entry.second.path==path;})){
                http.queues.erase(id);std::erase_if(http.properties,[&](const auto& row){return row.first.first==id;});
            }
            return finish(0);
        }
        if(symbol=="HttpCreateServerSession"){
            if(!arg(1))return finish(87);memory.check(GuestAddress{arg(1)},8,Access::Write);
            const auto id=0xff00000000000000ULL|http.next++;http.sessions.insert(id);memory.store(GuestAddress{arg(1)},64,id);return finish(0);
        }
        if(symbol=="HttpCloseServerSession"){
            if(!http.sessions.erase(arg(0)))return finish(87);
            std::erase_if(http.properties,[&](const auto& row){const auto group=http.groups.find(row.first.first);
                return row.first.first==arg(0) || (group!=http.groups.end() && group->second==arg(0));});
            std::erase_if(http.groups,[&](const auto& row){return row.second==arg(0);});return finish(0);
        }
        if(symbol=="HttpCreateUrlGroup"){
            if(!arg(1) || !http.sessions.contains(arg(0)))return finish(87);memory.check(GuestAddress{arg(1)},8,Access::Write);
            const auto id=0xfe00000000000000ULL|http.next++;http.groups[id]=arg(0);memory.store(GuestAddress{arg(1)},64,id);return finish(0);
        }
        if(symbol=="HttpCloseUrlGroup"){
            if(!http.groups.erase(arg(0)))return finish(87);
            std::erase_if(http.properties,[&](const auto& row){return row.first.first==arg(0);});return finish(0);
        }
        if((symbol.starts_with("HttpSet") || symbol.starts_with("HttpQuery")) && symbol.ends_with("Property")){
            // 物件種類：0 伺服器工作階段、1 URL 群組、2 要求佇列。可設定／查詢的屬性依 HttpSet*Property／HttpQuery*Property 文件。
            const bool query=symbol.starts_with("HttpQuery");
            const unsigned kind=symbol.find("ServerSession")!=symbol.npos?0U:symbol.find("UrlGroup")!=symbol.npos?1U:2U;
            auto object=arg(0);const auto property=static_cast<std::uint32_t>(arg(1));const auto info=arg(2);const auto length=static_cast<std::uint32_t>(arg(3));
            if(kind==0 && !http.sessions.contains(object))return finish(87);
            if(kind==1 && !http.groups.contains(object))return finish(87);
            const auto* queue_object=kind==2?live(object):nullptr;
            if(kind==2 && !queue_object)return finish(6);
            if(kind==2 && !queue_object->v2)return finish(50); // HTTP 1.0 handle 不支援屬性管理
            if(kind==2)object=queue_object->id; // 複本 handle 共用同一組佇列屬性
            if(kind==2 && (static_cast<std::uint32_t>(arg(4)) || (!query && arg(5)) || (query && arg(6))))return finish(87); // Reserved（ULONG）與 pReserved 必須為 0
            constexpr std::uint32_t authentication=0,logging=1,qos=2,timeouts=3,queue_length=4,enabled_state=5,verbosity=6,binding=7,extended_authentication=8,channel_bind=10;
            const auto allowed=[&]{
                if(kind==2)return property==queue_length || property==enabled_state || property==verbosity;
                if(property==authentication || property==qos || property==timeouts || property==enabled_state || property==extended_authentication || property==channel_bind)return true;
                if(property==logging)return !query;
                return property==binding && kind==1;
            }();
            if(!allowed)return finish(87);
            // 結構大小：HTTP_SERVER_AUTHENTICATION_INFO、HTTP_QOS_SETTING_INFO、HTTP_TIMEOUT_LIMIT_INFO、HTTP_STATE_INFO（佇列為 HTTP_ENABLED_STATE）、
            // HTTP_BINDING_INFO、HTTP_CHANNEL_BIND_INFO、HTTP_LOGGING_INFO、佇列長度與 503 詳細程度（ULONG）。
            const std::uint32_t size=property==authentication || property==extended_authentication?(x86_?36U:64U):property==qos?2*unit:property==timeouts?20U:
                property==enabled_state?(kind==2?4U:8U):property==binding?2*unit:property==channel_bind?(x86_?16U:24U):property==logging?(x86_?48U:72U):4U;
            const auto put=[](HttpBlob& blob,std::uint32_t at,std::uint64_t value,unsigned width){for(unsigned i=0;i<width;++i)blob.bytes[at+i]=static_cast<std::uint8_t>(value>>(i*8));};
            const auto append=[](HttpBlob& blob,std::span<const std::uint8_t> data){
                while(blob.bytes.size()%8)blob.bytes.push_back(0);const auto at=static_cast<std::uint32_t>(blob.bytes.size());blob.bytes.insert(blob.bytes.end(),data.begin(),data.end());return at;};
            const auto read_counted=[&](std::uint64_t text,std::uint32_t bytes)->std::vector<std::uint8_t>{ // 以位元組計的 UTF-16 長度，複製時補 NUL
                if(bytes%2 || (bytes && !text))throw std::invalid_argument("httpapi string");
                std::vector<std::uint8_t> data(bytes);if(bytes)memory.read(GuestAddress{text},data);data.push_back(0);data.push_back(0);return data;};
            const auto qos_size=[](std::uint32_t type)->std::uint32_t{return type==2?16U:type<=1?8U:0U;}; // 頻寬上限、連線上限、流量速率
            if(!query){
                if(!info || length<size)return finish(87);
                HttpBlob blob;blob.bytes.resize(size);memory.read(GuestAddress{info},blob.bytes);
                auto key=property;
                switch(property){
                case authentication:case extended_authentication:{
                    // DigestParams｛DomainNameLength, DomainName, RealmLength, Realm｝與 BasicParams｛RealmLength, Realm｝的字串一併保存。
                    const std::array<std::pair<std::uint32_t,std::uint32_t>,3> strings{{{x86_?12U:16U,x86_?16U:24U},{x86_?20U:32U,x86_?24U:40U},{x86_?28U:48U,x86_?32U:56U}}};
                    const auto snapshot=blob.bytes;
                    for(const auto& [count_at,pointer_at]:strings){
                        const auto bytes=static_cast<std::uint32_t>(snapshot[count_at]|(snapshot[count_at+1]<<8));
                        std::uint64_t text=0;for(unsigned i=0;i<unit;++i)text|=std::uint64_t{snapshot[pointer_at+i]}<<(i*8);
                        put(blob,pointer_at,0,unit);if(!bytes)continue;
                        const auto at=append(blob,read_counted(text,bytes));blob.relocations.emplace_back(pointer_at,at);
                    }
                    break;
                }
                case qos:{
                    // HTTP_QOS_SETTING_INFO｛QosType, QosSetting*｝：依型別分開保存內容。
                    const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{info},32));const auto setting=memory.load(GuestAddress{info+unit},bits);
                    const auto bytes=qos_size(type);if(!bytes || !setting)return finish(87);
                    blob.bytes.assign(bytes,0);memory.read(GuestAddress{setting},blob.bytes);
                    if(type==1 && kind==0)return finish(87); // 連線上限只適用於 URL 群組
                    // 頻寬上限與流量速率的 MaxBandwidth 不可低於 HTTP_MIN_ALLOWED_BANDWIDTH_THROTTLING_RATE（1024），HTTP_LIMIT_INFINITE 除外。
                    if((type==0 || type==2) && (blob.bytes[0]&1U)){
                        const auto maximum=std::uint32_t{blob.bytes[4]}|(std::uint32_t{blob.bytes[5]}<<8)|(std::uint32_t{blob.bytes[6]}<<16)|(std::uint32_t{blob.bytes[7]}<<24);
                        if(maximum!=0xffffffffU && maximum<1024)return finish(87);
                    }
                    key=0x100U|type;break;
                }
                case timeouts:break;
                case enabled_state:{const auto value=memory.load(GuestAddress{info+(kind==2?0U:4U)},32);if(value>1)return finish(87);break;}
                case queue_length:{const auto value=memory.load(GuestAddress{info},32);if(!value || value>65535)return finish(87);break;}
                case verbosity:if(memory.load(GuestAddress{info},32)>2)return finish(87);break;
                case binding:{
                    // HTTP_BINDING_INFO｛Flags, RequestQueueHandle｝：Present 時必須是本程序建立的要求佇列。
                    const auto handle=memory.load(GuestAddress{info+unit},bits);
                    if((memory.load(GuestAddress{info},32)&1U) && !live(handle))return finish(87);
                    break;
                }
                case channel_bind:{
                    // HTTP_CHANNEL_BIND_INFO｛Hardening, Flags, ServiceNames**, NumberOfServiceNames｝：服務名稱為 HTTP_SERVICE_BINDING_W／A｛Base.Type, Buffer, Length｝。
                    const auto names=memory.load(GuestAddress{info+8},bits);const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{info+(x86_?12U:16U)},32));
                    if(memory.load(GuestAddress{info},32)>2 || count>256 || (count && !names))return finish(87);
                    put(blob,8,0,unit);
                    if(count){
                        const auto table=append(blob,std::vector<std::uint8_t>(static_cast<std::size_t>(count)*unit));blob.relocations.emplace_back(8,table);
                        for(std::uint32_t i=0;i<count;++i){
                            const auto entry=memory.load(GuestAddress{names+i*unit},bits);if(!entry)return finish(87);
                            const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{entry},32));if(type!=1 && type!=2)return finish(87); // HttpServiceBindingTypeW、A
                            const auto buffer=memory.load(GuestAddress{entry+unit},bits);const auto bytes=static_cast<std::uint32_t>(memory.load(GuestAddress{entry+2*unit},32));
                            if(bytes>65534 || (bytes && !buffer))return finish(87);
                            std::vector<std::uint8_t> record(3*unit);record[0]=static_cast<std::uint8_t>(type);
                            for(unsigned b=0;b<4;++b)record[2*unit+b]=static_cast<std::uint8_t>(bytes>>(b*8));
                            const auto record_at=append(blob,record);blob.relocations.emplace_back(table+i*unit,record_at);
                            std::vector<std::uint8_t> text(bytes);if(bytes)memory.read(GuestAddress{buffer},text);text.push_back(0);text.push_back(0);
                            const auto text_at=append(blob,text);blob.relocations.emplace_back(record_at+unit,text_at);
                        }
                    }
                    break;
                }
                case logging:{
                    // HTTP_LOGGING_INFO：Present 時必須有記錄目錄；沒有要求可記錄，因此只驗證並保存設定。
                    const auto present=memory.load(GuestAddress{info},32)&1U;const auto directory=memory.load(GuestAddress{info+(x86_?16U:24U)},bits);
                    const auto directory_bytes=memory.load(GuestAddress{info+(x86_?14U:18U)},16);
                    if(present && (!directory || !directory_bytes || directory_bytes%2))return finish(87);
                    return finish(0);
                }
                default:return finish(87);
                }
                http.properties[{object,key}]=std::move(blob);return finish(0);
            }
            // 查詢：輸出快照（指標改指緩衝區內部）；緩衝區太小回 ERROR_MORE_DATA 並以 pReturnLength 回報需要的大小。
            const auto returned=arg(kind==2?5U:4U);
            std::uint32_t key=property;
            if(property==qos){
                if(!info || length<size)return finish(87);
                const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{info},32));const auto setting=memory.load(GuestAddress{info+unit},bits);
                if(!qos_size(type) || !setting || (type==1 && kind==0))return finish(87);
                key=0x100U|type;
                std::vector<std::uint8_t> value(qos_size(type),0xff);for(unsigned i=0;i<4;++i)value[i]=0; // 未設定：Flags.Present 為 0、上限為 HTTP_LIMIT_INFINITE
                if(const auto found=http.properties.find({object,key});found!=http.properties.end())value=found->second.bytes;
                memory.write(GuestAddress{setting},value);if(returned)memory.store(GuestAddress{returned},32,size);return finish(0);
            }
            HttpBlob value;
            if(const auto found=http.properties.find({object,key});found!=http.properties.end())value=found->second;
            else{
                value.bytes.assign(size,0);
                if(property==enabled_state && kind!=2)value.bytes[0]=1; // Present、HttpEnabledStateActive
                if(property==queue_length)put(value,0,1000,4);
                if(property==timeouts){put(value,4,120,2);put(value,6,120,2);put(value,8,120,2);put(value,10,120,2);put(value,12,120,2);put(value,16,150,4);} // http.sys 預設計時器
            }
            const auto need=static_cast<std::uint32_t>(value.bytes.size());
            if(!info || !length)return finish(87);
            if(returned)memory.store(GuestAddress{returned},32,need);
            if(length<need)return finish(234); // ERROR_MORE_DATA
            memory.write(GuestAddress{info},value.bytes);
            for(const auto& [field,target]:value.relocations)memory.store(GuestAddress{info+field},bits,info+target);
            return finish(0);
        }
        if(symbol=="HttpAddUrl")return finish(arg(0) && arg(1)?5U:87U);
        if(symbol=="HttpAddUrlToUrlGroup")return finish(http.groups.contains(arg(0)) && arg(1)?5U:87U);
        if(symbol=="HttpRemoveUrl")return finish(arg(0) && arg(1)?2U:87U);
        if(symbol=="HttpRemoveUrlFromUrlGroup")return finish(http.groups.contains(arg(0))?2U:87U);
        // 同步完成但有 OVERLAPPED 時與 http.sys 相同填入 Internal／InternalHigh 並觸發事件（hEvent 的低位元只抑制完成連接埠通知）。
        const auto complete_overlapped=[&](std::uint64_t overlapped){
            if(!overlapped)return;memory.store(GuestAddress{overlapped},bits,0);memory.store(GuestAddress{overlapped+unit},bits,0);
            if(const auto event=memory.load(GuestAddress{overlapped+2*unit+8},bits)&~std::uint64_t{1})(void)nested_service(state,memory,"kernel32.dll","SetEvent",{event});};
        if(symbol=="HttpShutdownRequestQueue"){
            // 停止接收並取消擱置中的 HttpReceiveHttpRequest 與 HttpWaitForDemandStart；只適用於 HttpCreateRequestQueue 建立的佇列。
            auto* queue=live(arg(0));if(!queue)return finish(6);if(!queue->v2)return finish(87);
            queue->shut_down=true;cancel_queue(*queue);return finish(0);
        }
        if(symbol=="HttpAddFragmentToCache" || symbol=="HttpReadFragmentFromCache" || symbol=="HttpFlushResponseCache"){
            // 片段名稱必須在佇列已登錄的 URL 命名空間內；沒有可登錄的 URL，因此加入被拒、讀取找不到、清除沒有項目。
            if(!live(arg(0)))return finish(6);
            if(!arg(1) || read_utf16(memory,GuestAddress{arg(1)},2048).empty())return finish(87);
            if(symbol=="HttpAddFragmentToCache"){
                // HTTP_DATA_CHUNK 必須是 HttpDataChunkFromMemory；HTTP_CACHE_POLICY 的 Policy 為 Nocache／UserInvalidates／TimeToLive。
                if(!arg(2) || !arg(3) || memory.load(GuestAddress{arg(2)},32)!=0 || memory.load(GuestAddress{arg(3)},32)>2)return finish(87);
                // HTTP_DATA_CHUNK 的 union 含 HTTP_BYTE_RANGE（8 位元組對齊），x86／x64 都從位移 8 開始：FromMemory.pBuffer、BufferLength。
                if(memory.load(GuestAddress{arg(2)+8+unit},32) && !memory.load(GuestAddress{arg(2)+8},bits))return finish(87);
                return finish(5);
            }
            if(symbol=="HttpReadFragmentFromCache"){if(!arg(3) && static_cast<std::uint32_t>(arg(4)))return finish(87);return finish(1168);} // ERROR_NOT_FOUND
            if(static_cast<std::uint32_t>(arg(2))&~1U)return finish(87); // HTTP_FLUSH_RESPONSE_FLAG_RECURSIVE
            complete_overlapped(arg(3));return finish(0);
        }
        if(symbol=="HttpCancelHttpRequest" || symbol=="HttpReceiveClientCertificate" || symbol=="HttpWaitForDisconnect"){
            // 指定的要求或連線不存在（不會有連線）。
            if(!live(arg(0)))return finish(6);
            if(symbol=="HttpReceiveClientCertificate" && ((static_cast<std::uint32_t>(arg(2))&~1U) || !arg(3)))return finish(87);
            return finish(1229); // ERROR_CONNECTION_INVALID
        }
        if(symbol=="HttpWaitForDemandStart"){
            // 已關閉或已 Shutdown 的佇列回 ERROR_INVALID_HANDLE；只有 controller 可呼叫（ERROR_INVALID_ID_AUTHORITY）；同時只允許一個擱置中的登錄（ERROR_ALREADY_EXISTS）。
            auto* queue=live(arg(0));if(!queue || queue->shut_down)return finish(6);
            if(!queue->controller)return finish(1343);
            // 擱置中的登錄可能已被 CancelIoEx 取消：以共用裝置要求清單判斷。
            if(queue->demand && std::any_of(device_requests_.begin(),device_requests_.end(),[&](const auto& request){
                const auto file=files_.find(request.handle);
                return request.overlapped==queue->demand && file!=files_.end() && file->second.object==queue->id && file->second.path==queue->path;}))return finish(183);
            if(!arg(1))return finish(50); // 不會有要求到達：同步會永久阻塞，與 HttpReceiveHttpRequest 相同改回 ERROR_NOT_SUPPORTED
            if(const auto error=start_pending(arg(0),arg(1)))return finish(error);
            queue->demand=arg(1);return finish(997);
        }
        if(symbol=="HttpReceiveHttpRequest"){
            // (queue, RequestId, flags, buffer, length, bytesReturned, OVERLAPPED*)：指定既有要求時該連線不存在；等待新要求時永遠不會有（沒有已登錄的 URL）。
            if(!arg(0) || !arg(3))return finish(87);
            auto* queue=live(arg(0));if(!queue)return finish(6);
            if(queue->shut_down)return finish(995);
            if(arg(1))return finish(1229); // ERROR_CONNECTION_INVALID
            if(!arg(6))return finish(50); // 同步會永久阻塞，改回 ERROR_NOT_SUPPORTED
            if(const auto error=start_pending(arg(0),arg(6)))return finish(error);
            return finish(997); // 非同步：ERROR_IO_PENDING，直到 Shutdown／Close／CancelIo 或發出要求的執行緒結束時取消
        }
        if(symbol=="HttpReceiveRequestEntityBody" || symbol=="HttpSendHttpResponse" || symbol=="HttpSendResponseEntityBody")return finish(arg(0)?1229U:87U);
        if(symbol=="HttpQueryServiceConfiguration")return finish(arg(7)?2U:87U); // 沒有任何 SSL／URL 保留區設定
        if(symbol=="HttpDeleteServiceConfiguration")return finish(arg(2)?2U:87U);
        if(symbol=="HttpSetServiceConfiguration")return finish(arg(2)?5U:87U);
    }catch(const MemoryFault&){return finish(998);}catch(const std::invalid_argument&){return finish(87);}catch(const std::bad_alloc&){return finish(8);}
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
        if(symbol=="NetDfsRename")return finish(arg(0) && arg(1)?no_such_volume:87U); // (Path, NewPath)：與 NetDfsMove 相同，沒有 DFS 命名空間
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
// rpcrt4：伺服器管理的設定入口與延伸錯誤資訊（rpcasync.h 的 RPC_EXTENDED_ERROR_INFO）。引擎沒有獨立的 RPC 伺服器執行緒池與連線閒置清理。
// 延伸錯誤記錄依執行緒保存：引擎本身的 RPC 失敗不產生記錄，只有應用程式以 RpcErrorAddRecord 加入的記錄（GeneratingComponent 由執行階段設為
// EEInfoGCApplication（1）、時間為加入當下、ProcessID 為本程序，沒有電腦名稱）。列舉從最新加入的記錄開始；每個執行緒最多保留 64 筆，超過時捨棄最舊的
// 一筆並在新的最舊記錄標上 EEInfoNextRecordsMissing。列舉 handle 是記錄的快照，RpcErrorSaveErrorInfo 的 blob 為本引擎的私有格式，只供 RpcErrorLoadErrorInfo 讀回。
if(service.family=="rpcrt4.dll" && (service.symbol=="RpcMgmtEnableIdleCleanup" || service.symbol=="RpcMgmtSetCancelTimeout" || service.symbol=="RpcMgmtSetServerStackSize" ||
   service.symbol=="RpcMgmtSetAuthorizationFn" || service.symbol=="RpcSsDontSerializeContext" || service.symbol.starts_with("RpcError"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t entry_not_found=1761,buffer_too_small=122,enum_signature=0x45455245U;
    struct EeParameter {std::uint32_t type{};std::uint64_t value{};std::vector<std::uint8_t> bytes;}; // 字串（含結尾 NUL）與二進位內容放 bytes
    struct EeRecord {std::uint32_t process{},component{},status{};std::uint16_t location{},flags{};std::uint64_t time{};std::vector<EeParameter> parameters;};
    struct EeEnumeration {std::vector<EeRecord> records;std::size_t position{};std::vector<std::uint64_t> strings;}; // strings：CopyStrings 為 FALSE 時配置、結束列舉時釋放
    struct EeState {std::mutex guard;std::map<std::pair<const void*,std::uint32_t>,std::deque<EeRecord>> threads;
        std::map<std::pair<const void*,std::uint64_t>,EeEnumeration> enumerations;std::uint64_t next{1};};
    static EeState ee;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    // RPC_EXTENDED_ERROR_INFO：x86 Version 0、ComputerName 4、ProcessID 8、u 12、GeneratingComponent 28、Status 32、DetectionLocation 36、Flags 38、
    // NumberOfParameters 40、Parameters 48（每個 16）；x64 依序 0、8、16、20、36、40、44、46、48、56（每個 24）。RPC_EE_INFO_PARAM 的聯集位於 +8，
    // BinaryParam｛Buffer, Size（short）｝。RPC_ERROR_ENUM_HANDLE｛Signature, CurrentPos, Head｝。
    const unsigned o_process=x86_?8U:16U,o_time=x86_?12U:20U,o_component=x86_?28U:36U,o_status=x86_?32U:40U,o_location=x86_?36U:44U,
        o_flags=x86_?38U:46U,o_count=x86_?40U:48U,o_parameters=x86_?48U:56U,parameter_size=x86_?16U:24U;
    const auto enumeration_of=[&](std::uint64_t handle)->EeEnumeration*{ // 呼叫端持有 ee.guard
        if(!handle || memory.load(GuestAddress{handle},32)!=enum_signature)return nullptr;
        const auto found=ee.enumerations.find({this,memory.load(GuestAddress{handle+2*unit},bits)});return found==ee.enumerations.end()?nullptr:&found->second;};
    const auto close_enumeration=[&](std::uint64_t handle){ // 呼叫端持有 ee.guard
        if(!handle || memory.load(GuestAddress{handle},32)!=enum_signature)return false;
        const auto found=ee.enumerations.find({this,memory.load(GuestAddress{handle+2*unit},bits)});if(found==ee.enumerations.end())return false;
        for(const auto text:found->second.strings)(void)free_heap(memory,text,state);
        ee.enumerations.erase(found);return true;};
    const auto open_enumeration=[&](std::uint64_t handle,std::vector<EeRecord> records){ // 呼叫端持有 ee.guard；同一 handle 重新開始時先結束舊的列舉
        memory.check(GuestAddress{handle},3*unit,Access::Write);(void)close_enumeration(handle);
        const auto id=ee.next++;ee.enumerations[{this,id}]=EeEnumeration{std::move(records),0,{}};
        memory.store(GuestAddress{handle},32,enum_signature);memory.store(GuestAddress{handle+unit},bits,0);memory.store(GuestAddress{handle+2*unit},bits,id);};
    try{
        if(symbol=="RpcErrorAddRecord" || symbol=="RpcErrorClearInformation" || symbol=="RpcErrorStartEnumeration"){
            const auto thread=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetCurrentThreadId",{}));
            if(symbol=="RpcErrorClearInformation"){const std::lock_guard lock(ee.guard);ee.threads.erase({this,thread});return finish(0);} // void
            if(symbol=="RpcErrorStartEnumeration"){
                if(!arg(0))return finish(87);
                const std::lock_guard lock(ee.guard);const auto found=ee.threads.find({this,thread});
                if(found==ee.threads.end() || found->second.empty())return finish(entry_not_found);
                open_enumeration(arg(0),std::vector<EeRecord>(found->second.begin(),found->second.end()));return finish(0);
            }
            // RpcErrorAddRecord(RPC_EXTENDED_ERROR_INFO*)：Version 必須為 RPC_EEINFO_VERSION；ComputerName、ProcessID、GeneratingComponent、DetectionLocation 必須為 0；
            // 時間欄位忽略；NumberOfParameters 為 0～MaxNumberOfEEInfoParams（4），字串與二進位參數複製保存。
            const auto info=arg(0);if(!info)return finish(87);
            if(memory.load(GuestAddress{info},32)!=1 || memory.load(GuestAddress{info+unit},bits) || memory.load(GuestAddress{info+o_process},32) ||
               memory.load(GuestAddress{info+o_component},32) || memory.load(GuestAddress{info+o_location},16))return finish(87);
            const auto count=static_cast<std::int32_t>(memory.load(GuestAddress{info+o_count},32));if(count<0 || count>4)return finish(87);
            EeRecord record;record.process=process_id();record.component=1;record.status=static_cast<std::uint32_t>(memory.load(GuestAddress{info+o_status},32));
            for(std::int32_t i=0;i<count;++i){
                const auto at=info+o_parameters+static_cast<std::uint64_t>(i)*parameter_size,value=at+8;EeParameter parameter;
                parameter.type=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));
                switch(parameter.type){
                case 1:{
                    const auto text=memory.load(GuestAddress{value},bits);
                    if(text){std::string ansi;try{ansi=read_ansi(memory,text,65535);}catch(const HostCallFault&){return finish(87);}parameter.bytes.assign(ansi.begin(),ansi.end());}
                    parameter.bytes.push_back(0);break;
                }
                case 2:{const auto text=memory.load(GuestAddress{value},bits);parameter.bytes=text?utf16_bytes(read_utf16(memory,GuestAddress{text},32767)):std::vector<std::uint8_t>{0,0};break;}
                case 3:parameter.value=memory.load(GuestAddress{value},32);break;
                case 4:parameter.value=memory.load(GuestAddress{value},16);break;
                case 5:parameter.value=memory.load(GuestAddress{value},64);break; // 指標一律以 64 位元的 PVal 傳遞
                case 6:break;
                case 7:{
                    const auto buffer=memory.load(GuestAddress{value},bits);const auto size=static_cast<std::int16_t>(memory.load(GuestAddress{value+unit},16));
                    if(size<0 || (size && !buffer))return finish(87);
                    parameter.bytes.resize(static_cast<std::size_t>(size));if(size)memory.read(GuestAddress{buffer},parameter.bytes);break;
                }
                default:return finish(87);
                }
                record.parameters.push_back(std::move(parameter));
            }
            {GuestScratch scratch(*this,memory,state);const auto cell=scratch.allocate(8);if(!cell)return finish(14);
                (void)nested_service(state,memory,"kernel32.dll","GetSystemTimeAsFileTime",{cell});record.time=memory.load(GuestAddress{cell},64);}
            const std::lock_guard lock(ee.guard);
            // Windows 在執行緒結束時釋放它的延伸錯誤資訊；這裡在加入記錄時回收執行緒物件已不存在者的記錄鏈（仍有 handle 的已結束執行緒保留到物件釋放）。
            if(ee.threads.size()>8){
                std::set<std::uint32_t> live;for(const auto& item:threads_.items)live.insert(thread_identifier(item.first));live.insert(thread);
                std::erase_if(ee.threads,[&](const auto& row){return row.first.first==this && !live.contains(row.first.second);});
            }
            auto& chain=ee.threads[{this,thread}];
            chain.push_front(std::move(record));
            if(chain.size()>64){chain.pop_back();chain.back().flags|=2U;} // EEInfoNextRecordsMissing
            return finish(0);
        }
        if(symbol=="RpcErrorGetNextRecord"){
            // (EnumHandle, CopyStrings, ErrorInfo)：輸入時 Version 為 RPC_EEINFO_VERSION、Flags 為 0 或 EEInfoUseFileTime（4）、NumberOfParameters 為可用的參數空間。
            // CopyStrings 為 TRUE 時字串配置在程序堆積並交給呼叫端；否則屬於列舉，RpcErrorEndEnumeration 時釋放。失敗時列舉位置不前進。
            const auto info=arg(2);if(!arg(0) || !info)return finish(87);
            const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{info+o_flags},16));
            const auto capacity=static_cast<std::int32_t>(memory.load(GuestAddress{info+o_count},32));
            if(memory.load(GuestAddress{info},32)!=1 || (flags&~4U) || capacity<0 || capacity>4)return finish(87);
            GuestScratch scratch(*this,memory,state);const auto cell=scratch.allocate(8);if(!cell)return finish(14);
            const std::lock_guard lock(ee.guard);auto* enumeration=enumeration_of(arg(0));if(!enumeration)return finish(87);
            if(enumeration->position>=enumeration->records.size())return finish(entry_not_found);
            const auto& record=enumeration->records[enumeration->position];const auto used=static_cast<std::int32_t>(record.parameters.size());
            if(used>capacity)return finish(buffer_too_small);
            memory.check(GuestAddress{info},o_parameters+static_cast<std::uint64_t>(used)*parameter_size,Access::Write);
            std::vector<std::uint64_t> made,pointers(record.parameters.size());
            for(std::size_t i=0;i<record.parameters.size();++i){
                const auto& parameter=record.parameters[i];if(parameter.type!=1 && parameter.type!=2 && (parameter.type!=7 || parameter.bytes.empty()))continue;
                const auto copy=allocate_heap(memory,std::max<std::size_t>(parameter.bytes.size(),1));
                if(!copy){for(const auto block:made)(void)free_heap(memory,block,state);return finish(14);}
                memory.write(GuestAddress{copy},parameter.bytes);made.push_back(copy);pointers[i]=copy;
            }
            memory.store(GuestAddress{info+unit},bits,0);memory.store(GuestAddress{info+o_process},32,record.process);
            if(flags&4U)memory.store(GuestAddress{info+o_time},64,record.time);
            else{memory.store(GuestAddress{cell},64,record.time);(void)nested_service(state,memory,"kernel32.dll","FileTimeToSystemTime",{cell,info+o_time});}
            memory.store(GuestAddress{info+o_component},32,record.component);memory.store(GuestAddress{info+o_status},32,record.status);
            memory.store(GuestAddress{info+o_location},16,record.location);memory.store(GuestAddress{info+o_flags},16,record.flags|(flags&4U));
            memory.store(GuestAddress{info+o_count},32,static_cast<std::uint32_t>(used));
            for(std::size_t i=0;i<record.parameters.size();++i){
                const auto& parameter=record.parameters[i];const auto at=info+o_parameters+i*parameter_size;
                memory.write(GuestAddress{at},std::vector<std::uint8_t>(parameter_size));memory.store(GuestAddress{at},32,parameter.type);
                if(parameter.type==1 || parameter.type==2)memory.store(GuestAddress{at+8},bits,pointers[i]);
                else if(parameter.type==7){memory.store(GuestAddress{at+8},bits,pointers[i]);memory.store(GuestAddress{at+8+unit},16,parameter.bytes.size());}
                else if(parameter.type!=6)memory.store(GuestAddress{at+8},parameter.type==3?32:parameter.type==4?16:64,parameter.value);
            }
            if(!arg(1))enumeration->strings.insert(enumeration->strings.end(),made.begin(),made.end());
            ++enumeration->position;memory.store(GuestAddress{arg(0)+unit},bits,enumeration->position);return finish(0);
        }
        if(symbol=="RpcErrorEndEnumeration" || symbol=="RpcErrorResetEnumeration" || symbol=="RpcErrorGetNumberOfRecords"){
            if(!arg(0) || (symbol=="RpcErrorGetNumberOfRecords" && !arg(1)))return finish(87);
            const std::lock_guard lock(ee.guard);
            if(symbol=="RpcErrorEndEnumeration"){if(!close_enumeration(arg(0)))return finish(87);memory.store(GuestAddress{arg(0)},32,0);return finish(0);}
            auto* enumeration=enumeration_of(arg(0));if(!enumeration)return finish(87);
            if(symbol=="RpcErrorResetEnumeration"){enumeration->position=0;memory.store(GuestAddress{arg(0)+unit},bits,0);return finish(0);}
            memory.store(GuestAddress{arg(1)},32,enumeration->records.size());return finish(0); // 總記錄數，與目前位置無關
        }
        // 私有 blob：'EEB1'、記錄數，每筆｛ProcessID, GeneratingComponent, Status, DetectionLocation(16), Flags(16), 時間(64), 參數數｝與參數｛型別, 數值(64), 長度, 內容｝。
        if(symbol=="RpcErrorSaveErrorInfo"){
            // (EnumHandle, PVOID* ErrorBlob, size_t* BlobSize)：保存整條記錄鏈（與列舉位置無關），blob 配置在程序堆積並交給呼叫端。
            if(!arg(0) || !arg(1) || !arg(2))return finish(87);
            memory.check(GuestAddress{arg(1)},unit,Access::Write);memory.check(GuestAddress{arg(2)},unit,Access::Write);
            std::vector<std::uint8_t> blob;const auto put=[&](std::uint64_t value,unsigned bytes){for(unsigned i=0;i<bytes;++i)blob.push_back(static_cast<std::uint8_t>(value>>(i*8)));};
            {const std::lock_guard lock(ee.guard);const auto* enumeration=enumeration_of(arg(0));if(!enumeration)return finish(87);
                put(0x31424545U,4);put(enumeration->records.size(),4);
                for(const auto& record:enumeration->records){
                    put(record.process,4);put(record.component,4);put(record.status,4);put(record.location,2);put(record.flags,2);put(record.time,8);put(record.parameters.size(),4);
                    for(const auto& parameter:record.parameters){put(parameter.type,4);put(parameter.value,8);put(parameter.bytes.size(),4);blob.insert(blob.end(),parameter.bytes.begin(),parameter.bytes.end());}
                }}
            const auto copy=allocate_heap(memory,blob.size());if(!copy)return finish(14);
            memory.write(GuestAddress{copy},blob);memory.store(GuestAddress{arg(1)},bits,copy);memory.store(GuestAddress{arg(2)},bits,blob.size());return finish(0);
        }
        if(symbol=="RpcErrorLoadErrorInfo"){
            // (ErrorBlob, BlobSize, EnumHandle)：讀回 RpcErrorSaveErrorInfo 的 blob 並開始列舉；blob 仍屬呼叫端。
            if(!arg(0) || !arg(2))return finish(87);
            constexpr std::uint64_t max_records=64,max_blob=8+max_records*(28+4*(16+65536ULL));
            const auto size=arg(1);if(size<8 || size>max_blob)return finish(87);
            std::vector<std::uint8_t> blob(static_cast<std::size_t>(size));memory.read(GuestAddress{arg(0)},blob);std::size_t at=0;bool bad=false;
            const auto get=[&](unsigned bytes)->std::uint64_t{if(at+bytes>blob.size()){bad=true;return 0;}std::uint64_t value=0;for(unsigned i=0;i<bytes;++i)value|=std::uint64_t{blob[at+i]}<<(i*8);at+=bytes;return value;};
            if(get(4)!=0x31424545U)return finish(87);
            const auto records=get(4);if(records>max_records)return finish(87);
            std::vector<EeRecord> chain;
            for(std::uint64_t r=0;r<records && !bad;++r){
                EeRecord record;record.process=static_cast<std::uint32_t>(get(4));record.component=static_cast<std::uint32_t>(get(4));record.status=static_cast<std::uint32_t>(get(4));
                record.location=static_cast<std::uint16_t>(get(2));record.flags=static_cast<std::uint16_t>(get(2));record.time=get(8);
                const auto parameters=get(4);if(parameters>4){bad=true;break;}
                for(std::uint64_t i=0;i<parameters && !bad;++i){
                    EeParameter parameter;parameter.type=static_cast<std::uint32_t>(get(4));parameter.value=get(8);const auto length=get(4);
                    if(bad || parameter.type<1 || parameter.type>7 || length>blob.size()-at){bad=true;break;}
                    const auto last=[&](std::size_t back){return blob[at+static_cast<std::size_t>(length)-back];};
                    const bool valid=parameter.type==1?length>=1 && length<=65536 && !last(1):
                        parameter.type==2?length>=2 && length<=65536 && !(length%2) && !last(1) && !last(2):
                        parameter.type==7?length<=32767:length==0;
                    if(!valid){bad=true;break;}
                    parameter.bytes.assign(blob.begin()+static_cast<std::ptrdiff_t>(at),blob.begin()+static_cast<std::ptrdiff_t>(at+length));at+=length;
                    record.parameters.push_back(std::move(parameter));
                }
                chain.push_back(std::move(record));
            }
            if(bad || chain.empty())return finish(87);
            const std::lock_guard lock(ee.guard);open_enumeration(arg(2),std::move(chain));return finish(0);
        }
        if(symbol=="RpcMgmtSetCancelTimeout" && static_cast<std::int32_t>(arg(0))<-1)return finish(87);
        return finish(0); // 設定被接受；沒有對應的執行緒池、取消逾時或管理授權回呼可套用
    }catch(const MemoryFault&){return finish(87);}catch(const std::invalid_argument&){return finish(87);}catch(const std::bad_alloc&){return finish(14);}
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
   service.symbol=="NtUserRegisterTouchPadCapable" || service.symbol=="NtUserModifyUserStartupInfoFlags")){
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
        return finish(1); // 觸控板能力登錄：接受設定（NtUserEnableMouseInPointerForThread 轉送 user32，共用指標輸入狀態）
    }catch(const MemoryFault&){return finish(0);}
}
// imagehlp：BindImage／BindImageEx 與 Get／SetImageConfigInformation（Set 把呼叫端的結構寫回映像既有的載入設定目錄，保留目錄原本的 Size 欄位；
// 映像沒有載入設定目錄時不新增，回 ERROR_INVALID_PARAMETER；MapAndLoad 以唯讀對映時回 ERROR_ACCESS_DENIED，寫入在 UnMapAndLoad 時落到檔案）。
// 限制：繫結（把匯入位址預先寫進檔案）是載入最佳化，這裡確認映像存在後不改寫檔案，映像維持未繫結（載入器視為有效）；不呼叫狀態回呼。
if(service.family=="imagehlp.dll" && (service.symbol=="BindImage" || service.symbol=="BindImageEx" || service.symbol=="GetImageConfigInformation" || service.symbol=="SetImageConfigInformation")){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol=="BindImage" || symbol=="BindImageEx"){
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
        if(symbol=="SetImageConfigInformation"){
            // LOADED_IMAGE.fReadOnly（Characteristics 之後第 3 個位元組）；第一個 DWORD（Size）維持映像原值。
            if(memory.load(GuestAddress{arg(0)+7*unit+6},8)){last_error_=5;return finish(0);}
            if(size<=4){last_error_=87;return finish(0);}
            std::vector<std::uint8_t> bytes(size-4);memory.read(GuestAddress{arg(1)+4},bytes);memory.write(GuestAddress{source+4},bytes);return finish(1);
        }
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
// UpdatePerfNameFiles(新計數器檔, 新說明檔, 語言識別碼, dwFlags)、SetServiceAsTrusted(szReserved＝NULL, 服務名稱)、
// RestorePerfRegistryFromFileW(檔名, 語言) 都會改寫資料庫，同樣回 ERROR_ACCESS_DENIED。BackupPerfRegistryToFileW(檔名, 註解) 的
// 存檔格式（lodctr /S）未公開，無法產生可供 Windows 還原的檔案：回 ERROR_NOT_SUPPORTED。
if(service.family=="loadperf.dll" || (service.family=="shell32.dll" && service.symbol=="SHFlushSFCache")){
    const WindowsCall arg(state,memory,service);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(service.family=="shell32.dll")return finish(0); // void：特殊資料夾路徑每次查詢時解析，沒有快取要清
    if(service.symbol.starts_with("SetServiceAsTrusted"))return finish(arg(0) || !arg(1)?87U:5U);
    if(service.symbol.starts_with("UpdatePerfNameFiles"))return finish(arg(0)?5U:87U);
    if(service.symbol=="BackupPerfRegistryToFileW")return finish(arg(0)?50U:87U);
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
// shdocvw（shlobj.h）的軟體更新通知與隱私權報告。
// SoftwareUpdateMessageBox(hWnd, pszDistUnit, dwFlags（保留，須為 0）, psdi)：以 urlmon GetSoftwareUpdateInfo 取得散佈單元的更新資訊；有待處理的
// 更新（通告狀態 SOFTDIST_ADSTATE_AVAILABLE／DOWNLOADED 且更新版本高於已安裝版本）時以訊息方塊詢問：「是」回 IDYES（呼叫端導覽到 szHREF）、
// 「否」回 IDNO；沒有待處理的更新回 IDIGNORE；參數錯誤、配置失敗或無法顯示訊息方塊回 IDABORT。psdi（cbSize 須為 sizeof(SOFTDISTINFO)：
// x86 52／x64 72）在 IDYES／IDNO 時收到更新資訊（字串的擁有權移交呼叫端，以 CoTaskMemFree 釋放），其他情況不變。
// DoPrivacyDlg(hwndOwner, pszUrl, pPrivacyEnum, fReportAllSites)：隱私權報告。以 IEnumPrivacyRecords（mshtml.h 的槽位：Reset 3、GetSize 4、
// Next 6）列出網頁內容的來源網站與 Cookie 處理結果（隱私權旗標：低字組 COOKIEACTION_*、高字組 PRIVACY_URL*）；fReportAllSites 為 FALSE 時
// 只列出受限制的網站（COOKIEACTION_REJECT／DOWNGRADE／LEASH／SUPPRESS）。以共用選取對話框顯示清單，選取網站時以訊息方塊顯示該網站的
// Cookie 處理與隱私權原則摘要，關閉清單後回 S_OK。同一網址的多筆記錄合併成一個網站（旗標取聯集、原則參照取第一個非空者），
// 篩選、清單狀態與摘要都依合併結果；最多讀取 65536 筆記錄、列出 4096 個網站。擁有者為桌面視窗時視同沒有擁有者。
if(service.family=="shdocvw.dll" && (service.symbol=="SoftwareUpdateMessageBox" || service.symbol=="DoPrivacyDlg")){
    const WindowsCall arg(state,memory,service);const bool update=service.symbol=="SoftwareUpdateMessageBox";
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t idabort=3;
    if(!service_callback::completed(this,threads_.current,service.symbol,state)){
        try{
            if(!dialog_owner(arg(0)).has_value()){last_error_=1400;return finish(update?idabort:0x80070578U);} // HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE)
            if(update){
                if(!arg(1) || static_cast<std::uint32_t>(arg(2)))return finish(idabort);
                if(arg(3)){memory.check(GuestAddress{arg(3)},x86_?52U:72U,Access::Write);if(memory.load(GuestAddress{arg(3)},32)!=(x86_?52U:72U))return finish(idabort);}
            }else{
                if(!arg(2))return finish(0x80070057U);
                if(!native_gui_)return finish(0x80070032U); // 沒有互動桌面：HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)
            }
        }catch(const MemoryFault&){return finish(update?idabort:0x80004003U);}
    }
    if(update)return nested_continuation(state,memory,service.symbol,[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const unsigned unit=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(unit*8);
        // SOFTDISTINFO：cbSize、dwFlags、dwAdState、szTitle、szAbstract、szHREF，之後是已安裝、更新、通告三組版本（MS、LS）與 dwReserved。
        const unsigned size=x86_?52U:72U,strings=x86_?12U:16U,versions=strings+3*unit;
        std::array<std::uint64_t,3> owned{};std::uint32_t result=5; // IDIGNORE
        try{
            GuestScratch scratch(*this,m,s);const auto info=scratch.allocate(size);if(!info)throw std::bad_alloc();
            m.write(GuestAddress{info},std::vector<std::uint8_t>(size));m.store(GuestAddress{info},32,size);
            const auto status=static_cast<std::uint32_t>(co_await service_callback::call_value(resolve("urlmon.dll","GetSoftwareUpdateInfo").value,{call(1),info}));
            for(unsigned i=0;i<3;++i)owned[i]=m.load(GuestAddress{info+strings+i*unit},width);
            if(status==0x80070057U || status==0x8007000eU)result=3; // E_INVALIDARG、E_OUTOFMEMORY：IDABORT
            else if(!(status&0x80000000U)){
                const auto version=[&](unsigned index){return (std::uint64_t{static_cast<std::uint32_t>(m.load(GuestAddress{info+versions+index*8},32))}<<32)|static_cast<std::uint32_t>(m.load(GuestAddress{info+versions+index*8+4},32));};
                const auto advertisement=static_cast<std::uint32_t>(m.load(GuestAddress{info+8},32));const auto installed=version(0),available=version(1);
                if((advertisement==1 || advertisement==2) && available>installed){
                    const auto text_at=[&](unsigned index){return owned[index]?read_utf16_truncated(m,GuestAddress{owned[index]},4096):std::u16string{};};
                    const auto format=[](std::uint64_t value){std::string out;for(int part=3;part>=0;--part){out+=std::to_string((value>>(part*16))&0xffffU);if(part)out+='.';}return utf8_to_utf16_lossy(out);};
                    const auto title=text_at(0),summary=text_at(1);
                    const auto text=scratch.text((summary.empty()?std::u16string(u"有可用的軟體更新。"):summary)+u"\n\n目前版本："+format(installed)+u"\n可用版本："+format(available)+u"\n\n要立即更新嗎？");
                    const auto caption=scratch.text(title.empty()?std::u16string(u"軟體更新"):title);if(!text || !caption)throw std::bad_alloc();
                    const auto owner=dialog_owner(call(0)).value_or(0); // 桌面與跨程序視窗作擁有者等同沒有擁有者
                    const auto choice=static_cast<std::uint32_t>(co_await service_callback::call_value(resolve("user32.dll","MessageBoxW").value,{owner,text,caption,0x44U})); // MB_YESNO｜MB_ICONINFORMATION
                    result=choice==6?6U:choice==7?7U:3U;
                    if(result!=3 && call(3)){
                        // 交給呼叫端：cbSize 保持呼叫端的值，其餘欄位複製，字串的擁有權一併移交。
                        std::vector<std::uint8_t> bytes(size-4);m.read(GuestAddress{info+4},bytes);m.write(GuestAddress{call(3)+4},bytes);owned={};
                    }
                }
            }
        }catch(const MemoryFault&){result=3;}
        catch(const std::bad_alloc&){result=3;}
        for(const auto pointer:owned)if(pointer)(void)co_await service_callback::call(resolve("ole32.dll","CoTaskMemFree").value,{pointer});
        call.return_to(s,result);co_return std::nullopt;
    });
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const unsigned unit=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(unit*8);
        const auto records=call(2),owner=dialog_owner(call(0)).value_or(0);const bool all_sites=static_cast<std::uint32_t>(call(3))!=0;
        const auto method=[&](unsigned index){return m.load(GuestAddress{m.load(GuestAddress{records},width)+std::uint64_t{index}*unit},width);};
        const auto failed=[](std::uint32_t status){return (status&0x80000000U)!=0;};
        struct Site {std::u16string url,policy;std::uint32_t flags{};};
        std::vector<Site> sites;std::uint32_t result=0;
        try{
            GuestScratch scratch(*this,m,s);
            const auto size_at=scratch.allocate(4),url_at=scratch.allocate(8),policy_at=scratch.allocate(8),flags_at=scratch.allocate(4);
            if(!size_at || !url_at || !policy_at || !flags_at)throw std::bad_alloc();
            const auto page=call(1)?read_utf16_truncated(m,GuestAddress{call(1)},2048):std::u16string{};
            result=static_cast<std::uint32_t>(co_await service_callback::call_value(method(3),{records})); // Reset
            if(!failed(result)){m.store(GuestAddress{size_at},32,0);result=static_cast<std::uint32_t>(co_await service_callback::call_value(method(4),{records,size_at}));} // GetSize
            if(!failed(result)){
                result=0;const auto count=std::min<std::uint32_t>(static_cast<std::uint32_t>(m.load(GuestAddress{size_at},32)),65536U);
                for(std::uint32_t i=0;i<count;++i){
                    // Next(&bstrUrl, &bstrPolicyRef, pdwReserved（NULL）, &dwPrivacyFlags)：S_OK 為一筆，其他值表示沒有更多記錄。
                    m.store(GuestAddress{url_at},width,0);m.store(GuestAddress{policy_at},width,0);m.store(GuestAddress{flags_at},32,0);
                    const auto status=static_cast<std::uint32_t>(co_await service_callback::call_value(method(6),{records,url_at,policy_at,0,flags_at}));
                    const auto url=m.load(GuestAddress{url_at},width),policy=m.load(GuestAddress{policy_at},width);
                    Site site;site.flags=static_cast<std::uint32_t>(m.load(GuestAddress{flags_at},32));
                    if(url)site.url=read_utf16_truncated(m,GuestAddress{url},4096);
                    if(policy)site.policy=read_utf16_truncated(m,GuestAddress{policy},4096);
                    if(url)(void)co_await service_callback::call(resolve("oleaut32.dll","SysFreeString").value,{url});
                    if(policy)(void)co_await service_callback::call(resolve("oleaut32.dll","SysFreeString").value,{policy});
                    if(status)break;
                    if(site.url.empty())continue; // 空白網址是文件所述的分隔記錄
                    // 同一網址可能有多筆記錄，需全部合併才是該網址完整的報告。
                    const auto same=std::find_if(sites.begin(),sites.end(),[&](const Site& old){return old.url==site.url;});
                    if(same!=sites.end()){same->flags|=site.flags;if(same->policy.empty())same->policy=std::move(site.policy);}
                    else if(sites.size()<4096)sites.push_back(std::move(site));
                }
                if(!all_sites)std::erase_if(sites,[](const Site& site){return !(site.flags&0x1eU);});
                const auto heading=(page.empty()?std::u16string(u"這個網頁"):u"網頁「"+page+u"」")+(all_sites?u"的內容來自下列網站。":u"中下列網站的 Cookie 受到限制。");
                const auto title=scratch.text(u"隱私權報告");if(!title)throw std::bad_alloc();
                const auto message_box=resolve("user32.dll","MessageBoxW").value;
                if(sites.empty()){
                    const auto text=scratch.text(page.empty()?std::u16string(all_sites?u"這個網頁沒有來自任何網站的內容記錄。":u"這個網頁沒有受到限制的網站。"):
                        u"網頁「"+page+(all_sites?u"」沒有來自任何網站的內容記錄。":u"」沒有受到限制的網站。"));
                    if(!text)throw std::bad_alloc();(void)co_await service_callback::call_value(message_box,{owner,text,title,0x40U}); // MB_ICONINFORMATION
                }else{
                    const auto status_of=[](std::uint32_t flags)->std::u16string{
                        if(flags&0x12U)return u"已封鎖";if(flags&0x0cU)return u"已限制";if(flags&1U)return u"已接受";if(flags&0x20U)return u"已讀取";return u"沒有 Cookie";};
                    std::u16string labels;for(const auto& site:sites){labels+=(site.url.substr(0,2000)+u" — "+status_of(site.flags));labels.push_back(0);}
                    const auto prompt=scratch.text(heading+u"\n選取網站可檢視摘要；關閉清單即結束報告。"),label=scratch.text(labels);if(!prompt || !label)throw std::bad_alloc();
                    for(unsigned guard=0;guard<4096;++guard){
                        const auto index=static_cast<std::uint32_t>(co_await service_callback::call_value(resolve("internal-selection","SelectionDialog").value,{owner,title,prompt,label,sites.size()}));
                        if(!index || index>sites.size())break; // 關閉清單
                        const auto& site=sites[index-1];
                        std::u16string actions;
                        static constexpr std::array<std::pair<std::uint32_t,std::u16string_view>,6> names{{{1U,u"已接受"},{2U,u"已拒絕"},{4U,u"已由永久 Cookie 降級為工作階段 Cookie"},
                            {8U,u"只限第一方使用（不在第三方情境傳送）"},{0x10U,u"已封鎖"},{0x20U,u"已讀取"}}};
                        for(const auto& [bit,name]:names)if(site.flags&bit){if(!actions.empty())actions+=u"、";actions+=name;}
                        std::u16string policy;
                        if(site.flags&0x20000U)policy+=u"\n網站在 P3P 標頭提供精簡隱私權原則。";
                        if(site.flags&0x300000U)policy+=u"\n網站提供完整隱私權原則"+(site.policy.empty()?std::u16string(u"。"):u"："+site.policy);
                        if(!(site.flags&0x320000U))policy+=u"\n網站沒有提供隱私權原則。";
                        const auto detail=scratch.text(u"網站："+site.url+((site.flags&0x10000U)?u"（最上層網頁）":u"")+u"\nCookie："+(actions.empty()?std::u16string(u"沒有 Cookie 動作"):actions)+policy);
                        const auto caption=scratch.text(u"隱私權摘要");if(!detail || !caption)throw std::bad_alloc();
                        (void)co_await service_callback::call_value(message_box,{owner,detail,caption,0x40U});
                    }
                }
            }
        }catch(const MemoryFault&){result=0x80004003U;}
        catch(const std::bad_alloc&){result=0x8007000eU;}
        call.return_to(s,result);co_return std::nullopt;
    });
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
// 限制：這七種對話方塊尚未實作（只有忙碌對話方塊有實作）。檢查結構後以使用者取消（OLEUI_CANCEL）返回，呼叫端不會得到選取結果。
// 沙盒沒有登錄可轉換的 OLE 類別對應。
if((service.family=="oledlg.dll" && (service.symbol.starts_with("OleUIInsertObject") || service.symbol.starts_with("OleUIPasteSpecial") || service.symbol.starts_with("OleUIEditLinks") ||
     service.symbol.starts_with("OleUIChangeIcon") || service.symbol.starts_with("OleUIConvert") || service.symbol.starts_with("OleUIObjectProperties") ||
     service.symbol.starts_with("OleUIChangeSource") || service.symbol=="OleUICanConvertOrActivateAs"))){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(symbol=="OleUICanConvertOrActivateAs")return finish(0); // (REFCLSID, fIsLinkedObject, wFormat)
        if(!arg(0))return finish(101); // OLEUI_ERR_STRUCTURENULL
        if(memory.load(GuestAddress{arg(0)},32)<4U+(x86_?4U:8U))return finish(102); // OLEUI_ERR_STRUCTUREINVALID
        return finish(2); // OLEUI_CANCEL
    }catch(const MemoryFault&){return finish(102U);}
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
