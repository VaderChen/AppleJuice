if(service.symbol=="CreateProcessWithLogonW")
return service_callback::invoke<std::optional<std::uint32_t>>(
    this,threads_.current,state,memory,"CreateProcessWithLogonW",
    [this](GuestState& s,GuestMemory& m,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){
        start_callbacks(s,m,{{target,std::move(args)}},Continuation::NestedResult,id);
    },
    [this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto flags=static_cast<std::uint32_t>(call(3));
        const auto done=[&](bool success,std::uint32_t error=0){if(!success)last_error_=error;call.return_to(s,success);return std::optional<std::uint32_t>{};};
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        struct Resources {
            WindowsServices& self;GuestState& state;GuestMemory& memory;std::uint64_t scratch{},token{},environment{};
            ~Resources(){
                if(environment){self.runtime_.environment_blocks.erase(environment);(void)self.free_heap(memory,environment,state);}
                if(token){self.runtime_.token_handles.erase(token);self.runtime_.token_handle_objects.erase(token);self.runtime_.handle_flags.erase(token);self.collect_tokens();}
                if(scratch)(void)self.free_heap(memory,scratch,state);
            }
        } resources{*this,s,m};
        try{
            if((flags&~3U) || flags==3 || !call(0) || !call(2) || !call(9) || !call(10))co_return done(false,87);
            if(call(5) && read_utf16(m,GuestAddress{call(5)},1025).size()>1024)co_return done(false,87);
            m.check(GuestAddress{call(10)},2*unit+8,Access::Write);
            resources.scratch=allocate_heap(m,2*unit);if(!resources.scratch)co_return done(false,8);
            m.write(GuestAddress{resources.scratch},std::vector<std::uint8_t>(2*unit));
            const auto logged=co_await service_callback::call(resolve("advapi32.dll","LogonUserW").value,
                {call(0),call(1),call(2),(flags&2U)?9U:2U,3,resources.scratch});
            if(!logged)co_return done(false,last_error_);
            resources.token=m.load(GuestAddress{resources.scratch},bits);
            auto environment=call(7);auto creation=static_cast<std::uint32_t>(call(6));
            // 虛擬使用者的 hive 已由 SID 隔離的 registry store 載入；環境由同一 profile 建立。
            if(!environment){
                if(!(co_await service_callback::call(resolve("userenv.dll","CreateEnvironmentBlock").value,{resources.scratch+unit,resources.token,0})))co_return done(false,last_error_);
                resources.environment=environment=m.load(GuestAddress{resources.scratch+unit},bits);creation|=0x400U;
            }
            const auto created=co_await service_callback::call(resolve("advapi32.dll","CreateProcessAsUserW").value,
                {resources.token,call(4),call(5),0,0,0,creation,environment,call(8),call(9),call(10)});
            co_return done(created!=0,last_error_);
        }catch(const MemoryFault&){co_return done(false,998);}catch(const std::bad_alloc&){co_return done(false,8);}
    });
// CreateProcessWithTokenW(hToken, dwLogonFlags, lpApplicationName, lpCommandLine, dwCreationFlags, lpEnvironment, lpCurrentDirectory,
// lpStartupInfo, lpProcessInformation)：呼叫者需要 SeImpersonatePrivilege（LUID 29）；權杖的存取權與型別由 CreateProcessAsUserW 檢查。
// dwLogonFlags：LOGON_WITH_PROFILE 1、LOGON_NETCREDENTIALS_ONLY 2（不可同時指定）。沒有指定環境時以權杖的設定檔建立。
if(service.symbol=="CreateProcessWithTokenW")
return service_callback::invoke<std::optional<std::uint32_t>>(
    this,threads_.current,state,memory,"CreateProcessWithTokenW",
    [this](GuestState& s,GuestMemory& m,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){
        start_callbacks(s,m,{{target,std::move(args)}},Continuation::NestedResult,id);
    },
    [this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto flags=static_cast<std::uint32_t>(call(1));
        const auto done=[&](bool success,std::uint32_t error=0){if(!success)last_error_=error;call.return_to(s,success);return std::optional<std::uint32_t>{};};
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        struct Resources {
            WindowsServices& self;GuestState& state;GuestMemory& memory;std::uint64_t scratch{},environment{};
            ~Resources(){
                if(environment){self.runtime_.environment_blocks.erase(environment);(void)self.free_heap(memory,environment,state);}
                if(scratch)(void)self.free_heap(memory,scratch,state);
            }
        } resources{*this,s,m};
        try{
            if((flags&~3U) || flags==3 || !call(7) || !call(8) || (!call(2) && !call(3)))co_return done(false,87);
            if(!call(0))co_return done(false,6);
            if(call(3) && read_utf16(m,GuestAddress{call(3)},1025).size()>1024)co_return done(false,87);
            m.check(GuestAddress{call(8)},2*unit+8,Access::Write);
            initialize_tokens();
            if(!runtime_.token_objects.at(effective_token_id()).has_privilege(29,true))co_return done(false,1314);
            auto environment=call(5);auto creation=static_cast<std::uint32_t>(call(4));
            if(!environment){
                resources.scratch=allocate_heap(m,unit);if(!resources.scratch)co_return done(false,8);
                m.write(GuestAddress{resources.scratch},std::vector<std::uint8_t>(unit));
                if(!(co_await service_callback::call(resolve("userenv.dll","CreateEnvironmentBlock").value,{resources.scratch,call(0),0})))co_return done(false,last_error_);
                resources.environment=environment=m.load(GuestAddress{resources.scratch},bits);creation|=0x400U;
            }
            const auto created=co_await service_callback::call(resolve("advapi32.dll","CreateProcessAsUserW").value,
                {call(0),call(2),call(3),0,0,0,creation,environment,call(6),call(7),call(8)});
            co_return done(created!=0,last_error_);
        }catch(const MemoryFault&){co_return done(false,998);}catch(const std::bad_alloc&){co_return done(false,8);}
    });
// kernel32 的程序／執行緒雜項。
if(service.symbol=="CreateProcessInternalW" || service.symbol=="CreateProcessInternalA" || service.symbol=="BaseThreadInitThunk")
return service_callback::invoke<std::optional<std::uint32_t>>(
    this,threads_.current,state,memory,"kernel32 程序雜項",
    [this](GuestState& s,GuestMemory& m,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){
        start_callbacks(s,m,{{target,std::move(args)}},Continuation::NestedResult,id);
    },
    [this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        if(service.symbol=="BaseThreadInitThunk"){
            // (Unknown, StartAddress, Argument)：執行緒的使用者模式起點；呼叫起始常式後以其回傳值結束執行緒。
            const auto code=static_cast<std::uint32_t>(co_await service_callback::call(call(1),{call(2)}));
            (void)co_await service_callback::call(resolve("kernel32.dll","ExitThread").value,{code});
            call.return_to(s,code);co_return std::nullopt;
        }
        // (hUserToken, lpApplicationName, lpCommandLine, lpProcessAttributes, lpThreadAttributes, bInheritHandles, dwCreationFlags, lpEnvironment,
        //  lpCurrentDirectory, lpStartupInfo, lpProcessInformation, hRestrictedUserToken*)：CreateProcess 家族的共同入口。
        // 有權杖時等同 CreateProcessAsUser，否則等同 CreateProcess；沒有另外產生受限權杖，輸出為 NULL。
        const bool wide=service.symbol.ends_with('W');
        try{if(call(11)){m.check(GuestAddress{call(11)},x86_?4:8,Access::Write);m.store(GuestAddress{call(11)},x86_?32:64,0);}}
        catch(const MemoryFault&){last_error_=998;call.return_to(s,0);co_return std::nullopt;}
        const std::vector<std::uint64_t> tail{call(1),call(2),call(3),call(4),static_cast<std::uint32_t>(call(5)),static_cast<std::uint32_t>(call(6)),call(7),call(8),call(9),call(10)};
        std::uint64_t created=0;
        if(call(0)){std::vector<std::uint64_t> arguments{call(0)};arguments.insert(arguments.end(),tail.begin(),tail.end());
            created=co_await service_callback::call(resolve("advapi32.dll",wide?"CreateProcessAsUserW":"CreateProcessAsUserA").value,std::move(arguments));}
        else created=co_await service_callback::call(resolve("kernel32.dll",wide?"CreateProcessW":"CreateProcessA").value,tail);
        call.return_to(s,created?1U:0U);co_return std::nullopt;
    });
if(service.symbol=="IsEnclaveTypeSupported" || service.symbol=="QueueUserAPC2" || service.symbol=="RequestWakeupLatency" || service.symbol=="RequestDeviceWakeup" ||
   service.symbol=="ConvertToGlobalHandle" || service.symbol=="MakeCriticalSectionGlobal" || service.symbol=="RegisterServiceProcess" || service.symbol=="GetProcessFlags" ||
   service.symbol=="BaseFlushAppcompatCache"){
    const WindowsCall call(state,memory,service);const auto symbol=service.symbol;
    const auto done=[&](std::uint64_t value,std::uint32_t error=0){if(error)last_error_=error;call.return_to(state,value);return std::optional<std::uint32_t>{};};
    // 沒有 SGX／VBS 記憶體保護區。
    if(symbol=="IsEnclaveTypeSupported")return done(0,50);
    if(symbol=="QueueUserAPC2"){
        // (pfnAPC, hThread, dwData, Flags)：QUEUE_USER_APC_FLAGS_NONE 0 等同 QueueUserAPC；SPECIAL_USER_APC 1（不需可警示等待即送達）沒有對應的排程機制。
        const auto flags=static_cast<std::uint32_t>(call(3));if(flags&~1U)return done(0,87);if(flags)return done(0,50);
        return done(nested_service(state,memory,"kernel32.dll","QueueUserAPC",{call(0),call(1),call(2)}));
    }
    if(symbol=="RequestWakeupLatency")return done(static_cast<std::uint32_t>(call(0))<=1?1U:0U,static_cast<std::uint32_t>(call(0))<=1?0U:87U); // LT_DONT_CARE 0、LT_LOWEST_LATENCY 1；沒有作用
    if(symbol=="RequestDeviceWakeup")return done(0,120); // ERROR_CALL_NOT_IMPLEMENTED
    // Windows 9x 的全域 handle、全域臨界區段、服務程序與程序旗標：NT 系列的 handle 與臨界區段沒有全域／區域之分。
    if(symbol=="ConvertToGlobalHandle")return done(call(0));
    if(symbol=="MakeCriticalSectionGlobal")return done(0);
    if(symbol=="RegisterServiceProcess")return done(1);
    if(symbol=="GetProcessFlags")return done(0);
    // 沒有應用程式相容性快取要清除。
    return done(1);
}
