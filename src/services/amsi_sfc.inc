// amsi.dll（Antimalware Scan Interface）與 sfc.dll／sfc_os.dll／srclient.dll（Windows 檔案保護、系統還原點）。
// AMSI：沙盒沒有登記任何反惡意程式提供者，掃描結果為 AMSI_RESULT_NOT_DETECTED（1）；context 與 session 仍依契約驗證。
// SFC：系統檔案由引擎內建提供，沒有 Windows 檔案保護清單，也沒有系統還原服務。
if(service.family=="amsi.dll" || service.family=="sfc.dll" || service.family=="sfc_os.dll" || service.family=="srclient.dll"){
    const WindowsCall call(state,memory,service);const auto name=service.symbol;
    const auto done=[&](std::uint64_t value){call.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto failed=[&](std::uint32_t error){last_error_=error;call.return_to(state,0);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t e_invalidarg=0x80070057U,signature=0x49534d41U; // 'AMSI'
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    try{
        if(service.family=="amsi.dll"){
            // context：堆積區塊｛簽章, 下一個 session 編號｝。
            const auto valid=[&](std::uint64_t context){return context && memory.query(GuestAddress{context}) && memory.load(GuestAddress{context},32)==signature;};
            if(name=="AmsiInitialize"){
                // (LPCWSTR appName, HAMSICONTEXT* amsiContext)
                if(!call(0) || !call(1))return done(e_invalidarg);
                memory.check(GuestAddress{call(1)},unit,Access::Write);(void)read_utf16(memory,GuestAddress{call(0)},32768);
                const auto context=allocate_heap(memory,8);if(!context)return done(0x8007000eU);
                memory.store(GuestAddress{context},32,signature);memory.store(GuestAddress{context+4},32,1);memory.store(GuestAddress{call(1)},bits,context);return done(0);
            }
            if(name=="AmsiUninitialize"){if(valid(call(0))){memory.store(GuestAddress{call(0)},32,0);(void)free_heap(memory,call(0),state);}return done(0);}
            if(name=="AmsiOpenSession"){
                // (HAMSICONTEXT, HAMSISESSION*)：session 是遞增的編號，用來關聯同一段內容的多次掃描。
                if(!valid(call(0)) || !call(1))return done(e_invalidarg);
                memory.check(GuestAddress{call(1)},unit,Access::Write);
                const auto next=static_cast<std::uint32_t>(memory.load(GuestAddress{call(0)+4},32));memory.store(GuestAddress{call(0)+4},32,next==UINT32_MAX?1U:next+1);
                memory.store(GuestAddress{call(1)},bits,next);return done(0);
            }
            if(name=="AmsiCloseSession")return done(0); // (HAMSICONTEXT, HAMSISESSION)：沒有回傳值
            if(name=="AmsiScanBuffer" || name=="AmsiScanString"){
                // ScanBuffer(context, buffer, length, contentName, session, AMSI_RESULT*)；ScanString(context, string, contentName, session, AMSI_RESULT*)
                const bool buffer=name=="AmsiScanBuffer";const auto out=call(buffer?5:4);
                if(!valid(call(0)) || !call(1) || !out || (buffer && !static_cast<std::uint32_t>(call(2))))return done(e_invalidarg);
                memory.check(GuestAddress{out},4,Access::Write);
                if(buffer)memory.check(GuestAddress{call(1)},static_cast<std::uint32_t>(call(2)),Access::Read);else (void)read_utf16(memory,GuestAddress{call(1)},1U<<24);
                memory.store(GuestAddress{out},32,1);return done(0);
            }
            if(name=="DllGetClassObject"){if(call(2)){memory.check(GuestAddress{call(2)},unit,Access::Write);memory.store(GuestAddress{call(2)},bits,0);}return done(0x80040111U);} // CLASS_E_CLASSNOTAVAILABLE
            if(name=="DllCanUnloadNow")return done(1); // S_FALSE：仍可能有使用中的 context
            return done(0); // DllRegisterServer／DllUnregisterServer：沒有要登錄的提供者
        }
        if(name=="SfcIsFileProtected"){
            // (HANDLE RpcHandle, LPCWSTR ProtFileName)：不在保護清單回 FALSE，LastError＝ERROR_FILE_NOT_FOUND。
            if(!call(1))return failed(87);(void)read_utf16(memory,GuestAddress{call(1)},32768);return failed(2);
        }
        if(name=="SfpVerifyFile"){
            // (LPCSTR pszFileName, LPSTR pszError, DWORD dwErrSize)：沒有受保護檔案清單與目錄可比對，與 SfcIsFileProtected 相同視為不在保護範圍：
            // 回 FALSE、LastError＝ERROR_FILE_NOT_FOUND，並把對應的系統錯誤訊息寫入 pszError（依 dwErrSize 截斷）。
            if(!call(0))return failed(87);(void)read_ansi(memory,call(0),32768);
            const auto size=static_cast<std::uint32_t>(call(2));
            if(call(1) && size){
                memory.check(GuestAddress{call(1)},size,Access::Write);
                if(!nested_service(state,memory,"kernel32.dll","FormatMessageA",{0x1200,0,2,0,call(1),size,0}))memory.store(GuestAddress{call(1)},8,0); // FROM_SYSTEM｜IGNORE_INSERTS
            }
            return failed(2);
        }
        if(name=="SfcIsKeyProtected"){
            // (HKEY KeyHandle, LPCWSTR SubKeyName, REGSAM KeySam)：沒有受保護的機碼。
            if(!call(0))return failed(6);return failed(2);
        }
        if(name=="SfcGetNextProtectedFile"){
            // (HANDLE RpcHandle, PPROTECTED_FILE_DATA)：清單為空，ERROR_NO_MORE_FILES。
            if(!call(1))return failed(87);return failed(18);
        }
        if(name.starts_with("SRSetRestorePoint")){
            // (PRESTOREPOINTINFO, PSTATEMGRSTATUS｛DWORD nStatus; INT64 llSequenceNumber｝，1 位元組對齊)：沒有系統還原服務，ERROR_SERVICE_DISABLED。
            if(!call(0) || !call(1))return failed(87);
            memory.check(GuestAddress{call(1)},12,Access::Write);memory.store(GuestAddress{call(1)},32,1058);memory.store(GuestAddress{call(1)+4},64,0);
            return failed(1058);
        }
        // SRRemoveRestorePoint(DWORD dwRPNum)：回傳錯誤碼。沒有系統還原服務，ERROR_SERVICE_DISABLED。
        if(name=="SRRemoveRestorePoint")return done(1058);
        throw HostCallFault("未知的 sfc 入口");
    }catch(const MemoryFault&){if(service.family=="amsi.dll")return done(e_invalidarg);return failed(998);}
}
