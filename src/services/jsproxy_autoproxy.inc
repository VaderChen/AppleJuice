// jsproxy：自動代理 DLL 介面（windows_autoproxy.cpp 的 invoke_autoproxy 開頭引入）。指令碼由呼叫端交付（已下載的暫存檔或記憶體緩衝區），
// 以宿主 CFNetwork 的 PAC 引擎執行（與 WinHTTP 自動代理共用 evaluate_autoproxy_script 的同一段執行與結果解析），不下載、不快取。
// - InternetInitializeAutoProxyDll(dwVersion, lpszDownloadedTempFile, lpszMime, lpAutoProxyCallbacks, lpAutoProxyScriptBuffer)：
//   AUTO_PROXY_SCRIPT_BUFFER 的 dwStructSize 符合時優先使用緩衝區，否則經 kernel32 讀取暫存檔（沿用沙箱路徑與存取檢查）。
//   兩者都沒有回 FALSE／ERROR_INVALID_PARAMETER。lpAutoProxyCallbacks（宿主自訂的 DNS／IP 輔助函式）不使用：PAC 的 dnsResolve、
//   myIpAddress 由 CFNetwork 以宿主解析器提供。
// - InternetGetProxyInfo：回傳 FindProxyForURL 結果字串（"PROXY host:port; SOCKS host:port; DIRECT"，由解析後的清單重組），
//   以 GlobalAlloc 配置，長度含結尾 NUL；呼叫端以 GlobalFree 釋放。尚未初始化或指令碼執行失敗回 FALSE／ERROR_CAN_NOT_COMPLETE。
// - InternetDeInitializeAutoProxyDll：捨棄目前的指令碼。
// 指令碼依 WindowsServices 個體（即客體程序）保存。
if(service.family=="jsproxy.dll"){
    static std::mutex scripts_guard;static std::map<const WindowsServices*,std::string> scripts;
    const WindowsCall arg(state,memory,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint32_t error){if(error)last_error_=error;arg.return_to(state,error?0:1);return std::optional<std::uint32_t>{};};
    constexpr std::size_t script_limit=16U*1024U*1024U;
    try{
        if(symbol=="InternetDeInitializeAutoProxyDll"){
            const std::lock_guard lock(scripts_guard);scripts.erase(this);return finish(0);
        }
        if(symbol=="InternetInitializeAutoProxyDll"){
            std::string script;bool loaded=false;
            if(const auto buffer=arg(4)){
                // AUTO_PROXY_SCRIPT_BUFFER｛DWORD dwStructSize; LPSTR lpszScriptBuffer; DWORD dwScriptBufferSize;｝
                const auto expected=x86_?12U:24U;
                if(static_cast<std::uint32_t>(memory.load(GuestAddress{buffer},32))==expected){
                    const auto text=memory.load(GuestAddress{buffer+unit},bits);const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{buffer+2U*unit},32));
                    if(text && size){
                        if(size>script_limit)return finish(8);
                        std::vector<std::uint8_t> bytes(size);memory.read(GuestAddress{text},bytes);
                        const auto end=std::find(bytes.begin(),bytes.end(),std::uint8_t{0});script.assign(bytes.begin(),end);loaded=true;
                    }
                }
            }
            if(!loaded && arg(1)){
                const auto path=read_ansi(memory,arg(1),32768);GuestScratch scratch(*this,memory,state);
                const auto path_text=scratch.text(ansi_to_utf16(path));const auto cell=scratch.allocate(4),chunk=scratch.allocate(65536);
                if(!path_text || !cell || !chunk)return finish(8);
                const auto file=nested_service(state,memory,"kernel32.dll","CreateFileW",{path_text,0x80000000U,1,0,3,0x80,0});
                if(file==(x86_?UINT64_C(0xffffffff):UINT64_MAX))return finish(last_error_?last_error_:2);
                bool ok=true;
                for(;;){
                    memory.store(GuestAddress{cell},32,0);
                    if(!(nested_service(state,memory,"kernel32.dll","ReadFile",{file,chunk,65536,cell,0})&UINT32_MAX)){ok=false;break;}
                    const auto got=static_cast<std::uint32_t>(memory.load(GuestAddress{cell},32));if(!got)break;
                    if(got>65536U || script.size()+got>script_limit){ok=false;break;}
                    std::vector<std::uint8_t> bytes(got);memory.read(GuestAddress{chunk},bytes);script.append(bytes.begin(),bytes.end());
                }
                (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{file});
                if(!ok)return finish(30); // ERROR_READ_FAULT
                if(const auto end=script.find('\0');end!=script.npos)script.resize(end);
                loaded=true;
            }
            if(!loaded)return finish(87);
            const std::lock_guard lock(scripts_guard);scripts[this]=std::move(script);return finish(0);
        }
        // InternetGetProxyInfo(lpszUrl, dwUrlLength, lpszUrlHostName, dwUrlHostNameLength, lplpszProxyHostName, lpdwProxyHostNameLength)
        if(!arg(0) || !arg(2) || !arg(4) || !arg(5))return finish(87);
        std::string script;
        {const std::lock_guard lock(scripts_guard);const auto found=scripts.find(this);if(found==scripts.end())return finish(1003);script=found->second;}
        const auto read_counted=[&](std::uint64_t address,std::uint32_t count){
            if(count>65536U)throw std::invalid_argument("網址過長");
            std::vector<std::uint8_t> bytes(count);if(count)memory.read(GuestAddress{address},bytes);
            const auto end=std::find(bytes.begin(),bytes.end(),std::uint8_t{0});return std::string(bytes.begin(),end);
        };
        const auto url=read_counted(arg(0),static_cast<std::uint32_t>(arg(1))),host=read_counted(arg(2),static_cast<std::uint32_t>(arg(3)));
        if(url.empty())return finish(87);
        memory.check(GuestAddress{arg(4)},unit,Access::Write);memory.check(GuestAddress{arg(5)},4,Access::Write);
        // 指令碼、網址與主機名稱是程序 ANSI 碼頁的位元組（與 Windows 依 CP_ACP 解讀相同），轉成 UTF-8 交給宿主 PAC 引擎。
        const auto utf8=[](std::string_view bytes){return utf16_to_utf8(ansi_to_utf16_lossy(bytes));};
        const auto result=evaluate_autoproxy_script(utf8(script),utf8(url),utf8(host));
        if(result.error && result.error!=12178)return finish(1003); // ERROR_CAN_NOT_COMPLETE
        std::string text;
        for(const auto& entry:result.entries){
            if(!text.empty())text+="; ";
            if(!entry.proxy){text+="DIRECT";continue;}
            text+=entry.scheme==4?"SOCKS ":"PROXY ";
            text+=(entry.host.find(':')!=entry.host.npos?"["+entry.host+"]":entry.host)+":"+std::to_string(entry.port);
        }
        if(text.empty())text="DIRECT";
        text=utf8_to_ansi(text); // 回給客體的 LPSTR 使用程序 ANSI 碼頁
        const auto block=nested_service(state,memory,"kernel32.dll","GlobalAlloc",{0,text.size()+1}); // GMEM_FIXED
        if(!block)return finish(8);
        std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);memory.write(GuestAddress{block},bytes);
        memory.store(GuestAddress{arg(4)},bits,block);memory.store(GuestAddress{arg(5)},32,bytes.size());
        return finish(0);
    }catch(const MemoryFault&){return finish(998);}
     catch(const std::invalid_argument&){return finish(87);}
     catch(const std::bad_alloc&){return finish(8);}
}
