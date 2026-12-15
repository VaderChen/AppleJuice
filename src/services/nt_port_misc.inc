// ntdll 的 LPC／ALPC 連接埠與雜項 Nt／Zw 入口。包含於 invoke_compatibility 開頭。
// 沙盒的實際狀態：沒有任何 LPC／ALPC 伺服端（沒有 csrss、lsass 等連接埠），所以連線回找不到名稱、連接埠 handle 一律無效。
// 限制：本程序自建連接埠（NtCreatePort／NtAlpcCreatePort）未提供（STATUS_NOT_SUPPORTED）；NtRaiseHardError 不顯示對話框（回 ResponseNotHandled，字串參數寫進診斷輸出）；
// NtNotifyChangeMultipleKeys 只支援沒有附屬機碼的形式；NtLoadKeyEx 不支援信任機碼、事件與根 handle 輸出；特殊使用者 APC 不支援。
if(service.family=="ntdll.dll"){
    const std::string_view symbol=service.symbol;const bool native=symbol.starts_with("Nt") || symbol.starts_with("Zw");
    const auto base=native?symbol.substr(2):symbol;
    const auto in=[&](std::initializer_list<std::string_view> names){return native && std::find(names.begin(),names.end(),base)!=names.end();};
    const bool port_handle=in({"AcceptConnectPort","CompleteConnectPort","ListenPort","ReplyPort","ReplyWaitReceivePort","ReplyWaitReceivePortEx","RequestWaitReplyPort","ReadRequestData",
        "WriteRequestData","ImpersonateClientOfPort","RegisterThreadTerminatePort","AlpcAcceptConnectPort","AlpcDisconnectPort","AlpcImpersonateClientOfPort","AlpcSendWaitReceivePort"});
    const bool port_open=in({"ConnectPort","SecureConnectPort","AlpcConnectPort","CreatePort","AlpcCreatePort"});
    const bool other=in({"QueryEaFile","SetEaFile","QueueApcThreadEx2","SetIoCompletionEx","NotifyChangeMultipleKeys","LoadKeyEx","RaiseHardError","SystemDebugControl","CreateToken",
        "OpenIoCompletion","QuerySystemEnvironmentValue","QuerySystemEnvironmentValueEx","SetDebugFilterState","SetIntervalProfile","SetSystemInformation","TraceControl","CreateLowBoxToken","SetDefaultLocale","SetDefaultUILanguage"});
    if(symbol=="RtlUserThreadStart"){
        // (StartAddress, Argument)：執行緒的使用者模式起點；呼叫起始常式後以其回傳值結束執行緒。
        return nested_continuation(state,memory,"RtlUserThreadStart",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto code=static_cast<std::uint32_t>(co_await service_callback::call(call(0),{call(1)}));
            (void)co_await service_callback::call(resolve("ntdll.dll","RtlExitUserThread").value,{code});
            call.return_to(s,code);co_return std::optional<std::uint32_t>{};
        });
    }
    if(port_handle || port_open || other || symbol=="RtlpQueryDefaultUILanguage" || symbol=="RtlAssert"){
        const WindowsCall arg(state,memory,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
        const auto d=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
        constexpr std::uint32_t invalid_handle=0xc0000008U,invalid_parameter=0xc000000dU,access_violation=0xc0000005U,name_not_found=0xc0000034U,not_supported=0xc00000bbU,privilege_not_held=0xc0000061U;
        try{
            if(port_handle)return finish(invalid_handle);
            if(port_open){
                // 第一個參數是輸出的 PortHandle。
                if(!arg(0))return finish(access_violation);memory.check(GuestAddress{arg(0)},unit,Access::Write);memory.store(GuestAddress{arg(0)},bits,0);
                return finish(base.ends_with("CreatePort")?not_supported:name_not_found);
            }
            if(base=="QueryEaFile" || base=="SetEaFile"){
                // (FileHandle, IoStatusBlock, Buffer, Length, …)：沙盒的檔案系統沒有延伸屬性。
                if(!nested_service(state,memory,"kernel32.dll","GetFileType",{arg(0)}))return finish(invalid_handle);
                const auto status=base=="QueryEaFile"?0xc0000052U:0xc000004fU; // STATUS_NO_EAS_ON_FILE／STATUS_EAS_NOT_SUPPORTED
                if(arg(1)){memory.check(GuestAddress{arg(1)},2*unit,Access::Write);memory.store(GuestAddress{arg(1)},bits,status);memory.store(GuestAddress{arg(1)+unit},bits,0);}
                return finish(status);
            }
            if(base=="QueueApcThreadEx2"){
                // (ThreadHandle, ReserveHandle, ApcFlags, ApcRoutine, Arg1, Arg2, Arg3)：一般 APC 轉 NtQueueApcThread。
                if(d(2))return finish(not_supported);
                return finish(nested_service(state,memory,"ntdll.dll","NtQueueApcThread",{arg(0),arg(3),arg(4),arg(5),arg(6)}));
            }
            if(base=="SetIoCompletionEx") // (Port, ReserveHandle, Key, ApcContext, Status, Information)：保留物件只影響核心配置，結果相同。
                return finish(nested_service(state,memory,"ntdll.dll","NtSetIoCompletion",{arg(0),arg(2),arg(3),d(4),arg(5)}));
            if(base=="NotifyChangeMultipleKeys"){
                // (Key, Count, SubordinateObjects, Event, ApcRoutine, ApcContext, IoStatusBlock, Filter, WatchTree, Buffer, Length, Asynchronous)
                if(d(1) || arg(2))return finish(d(1)>1?invalid_parameter:not_supported);
                // 同步模式（Asynchronous＝FALSE）會讓執行緒進入等待，不能在巢狀呼叫內完成。限制：這個入口只支援非同步模式。
                if(!d(11))return finish(not_supported);
                return finish(nested_service(state,memory,"ntdll.dll","NtNotifyChangeKey",{arg(0),arg(3),arg(4),arg(5),arg(6),d(7),d(8),arg(9),d(10),d(11)}));
            }
            if(base=="LoadKeyEx"){
                // (TargetKey, SourceFile, Flags, TrustClassKey, Event, DesiredAccess, RootHandle*, IoStatus)
                if(arg(3) || arg(4) || arg(6))return finish(not_supported);
                return finish(nested_service(state,memory,"ntdll.dll","NtLoadKey2",{arg(0),arg(1),d(2)}));
            }
            if(base=="RaiseHardError"){
                // (ErrorStatus, NumberOfParameters, UnicodeStringParameterMask, Parameters, ResponseOption, Response*)：OptionShutdownSystem 6 需要 SeShutdownPrivilege。
                if(d(1)>5 || d(4)>8 || (d(1) && !arg(3)))return finish(invalid_parameter);
                if(d(4)==6){initialize_tokens();if(!runtime_.token_objects.at(effective_token_id()).has_privilege(19,true))return finish(privilege_not_held);}
                // 對話框不顯示：把字串參數（如 STATUS_SERVICE_NOTIFICATION 的訊息與標題、保護層的錯誤說明）寫進診斷輸出。
                try{
                    for(std::uint32_t i=0;i<d(1);++i){
                        if(!((d(2)>>i)&1U))continue;
                        const auto counted=memory.load(GuestAddress{arg(3)+i*unit},bits);if(!counted)continue;
                        const auto length=std::min<std::uint64_t>(memory.load(GuestAddress{counted},16),4096)/2;const auto buffer=memory.load(GuestAddress{counted+unit},bits);
                        std::u16string value;for(std::uint64_t n=0;n<length && buffer;++n)value.push_back(static_cast<char16_t>(memory.load(GuestAddress{buffer+n*2},16)));
                        std::fprintf(stderr,"[hard_error] pid=%u status=%x parameter=%u text=%s\n",process_id(),d(0),i,utf16_to_utf8(value).c_str());
                    }
                }catch(const MemoryFault&){}
                if(arg(5)){memory.check(GuestAddress{arg(5)},4,Access::Write);memory.store(GuestAddress{arg(5)},32,1);} // ResponseNotHandled
                return finish(0);
            }
            const auto privileged=[&](std::uint32_t luid){initialize_tokens();return runtime_.token_objects.at(effective_token_id()).has_privilege(luid,true);};
            if(base=="OpenIoCompletion"){
                // (PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES)：完成連接埠在引擎裡沒有具名物件，名稱一律找不到。
                if(!arg(0) || !arg(2))return finish(invalid_parameter);memory.store(GuestAddress{arg(0)},bits,0);return finish(name_not_found);
            }
            if(base=="QuerySystemEnvironmentValue" || base=="QuerySystemEnvironmentValueEx"){
                // 韌體環境變數（UEFI／NVRAM）：需要 SeSystemEnvironmentPrivilege（22）；沙盒沒有韌體變數存放區。
                if(!arg(0) || !arg(1))return finish(invalid_parameter);
                if(!privileged(22))return finish(privilege_not_held);
                const auto length=arg(3);if(length)memory.store(GuestAddress{length},32,0); // 兩者第 4 個參數都是 PULONG（Ex：ValueLength；非 Ex：ReturnLength）
                return finish(0xc0000100U); // STATUS_VARIABLE_NOT_FOUND
            }
            if(base=="SetDebugFilterState"){
                // (ComponentId, Level, State)：需要 SeDebugPrivilege（20）。沒有核心偵錯輸出，篩選狀態不保存（查詢仍回未啟用）。
                return finish(privileged(20)?0U:0xc0000022U);
            }
            if(base=="SetDefaultLocale" || base=="SetDefaultUILanguage"){
                // NtSetDefaultLocale(BOOLEAN UserProfile, LCID)／NtSetDefaultUILanguage(LANGID)：沙盒的預設地區與介面語言由 Launcher 設定決定，
                // 客體不能變更：識別碼無效回 STATUS_INVALID_PARAMETER，其餘回 STATUS_ACCESS_DENIED（查詢結果維持不變）。
                const auto locale=base=="SetDefaultLocale"?arg(1)&0xffffffffULL:arg(0)&0xffffULL;
                if(!locale || !nested_service(state,memory,"kernel32.dll","IsValidLocale",{locale,1}))return finish(0xc000000dU);
                return finish(0xc0000022U);
            }
            if(base=="SetIntervalProfile"){
                // (Interval, KPROFILE_SOURCE)：需要 SeSystemProfilePrivilege（11）。沙盒沒有核心取樣剖析器，間隔沒有作用。
                return finish(privileged(11)?0U:privilege_not_held);
            }
            if(base=="SetSystemInformation"){
                // (SystemInformationClass, buffer, length)：可設定的類別都需要系統權限；沙盒不開放客體改寫系統層設定。
                if(d(2) && !arg(1))return finish(access_violation);
                initialize_tokens();return finish(elevated_administrator(runtime_.token_objects.at(effective_token_id()))?0xc0000003U:privilege_not_held); // STATUS_INVALID_INFO_CLASS
            }
            if(base=="TraceControl"){
                // (FunctionCode, InBuffer, InLength, OutBuffer, OutLength, PULONG ReturnLength)：ETW 工作階段由 advapi32 層的實作管理，沒有核心記錄器控制碼。
                if(arg(5))memory.store(GuestAddress{arg(5)},32,0);return finish(0xc0000010U); // STATUS_INVALID_DEVICE_REQUEST
            }
            if(base=="CreateLowBoxToken"){
                // (PHANDLE, ExistingToken, DesiredAccess, ObjectAttributes, PackageSid, CapabilityCount, Capabilities, HandleCount, Handles)：沙盒沒有 AppContainer。
                if(!arg(0) || !arg(1) || !arg(4))return finish(invalid_parameter);memory.store(GuestAddress{arg(0)},bits,0);return finish(not_supported);
            }
            if(base=="SystemDebugControl")return finish(0xc0000354U); // STATUS_DEBUGGER_INACTIVE：沒有核心偵錯器
            if(base=="CreateToken"){
                // 需要 SeCreateTokenPrivilege（一般與系統管理員權杖都沒有）。
                if(arg(0)){memory.check(GuestAddress{arg(0)},unit,Access::Write);memory.store(GuestAddress{arg(0)},bits,0);}
                initialize_tokens();return finish(runtime_.token_objects.at(effective_token_id()).has_privilege(2,true)?not_supported:privilege_not_held);
            }
            if(symbol=="RtlpQueryDefaultUILanguage")return finish(nested_service(state,memory,"ntdll.dll","NtQueryDefaultUILanguage",{arg(0)})); // (LANGID*, BOOLEAN)
            // RtlAssert(Assertion, FileName, LineNumber, Message)：輸出判斷失敗訊息；沒有偵錯器可中斷，直接返回。
            const auto text=[&](std::uint64_t pointer){return pointer?read_ansi(memory,pointer,1024):std::string{};};
            std::fprintf(stderr,"RtlAssert: %s (%s:%u) %s\n",text(arg(0)).c_str(),text(arg(1)).c_str(),d(2),text(arg(3)).c_str());
            return finish(0);
        }catch(const MemoryFault&){return finish(access_violation);}
    }
}
