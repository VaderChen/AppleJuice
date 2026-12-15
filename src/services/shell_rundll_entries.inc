// shell32 的 rundll32 進入點與雜項（在 invoke_shell_utilities 的協程內；call／api／text／scratch／finish 由外層提供）。
if(name.starts_with("Control_RunDLL")){
    // (hwnd, hinst, pszCmdLine, nCmdShow)：啟動控制台小程式。命令列「檔案.cpl[,@索引｜名稱][,參數]」，檔案可加引號。
    // 流程：LoadLibrary → CPlApplet(CPL_INIT 1) → CPL_GETCOUNT 2 → CPL_INQUIRE 3／CPL_NEWINQUIRE 8 →
    // CPL_STARTWPARMSW 10（有參數時）或 CPL_DBLCLK 5 → CPL_STOP 6 → CPL_EXIT 7 → FreeLibrary。沒有回傳值。
    const bool wide=name.ends_with('W');if(!call(2))co_return finish(0);
    const auto line=wide?read_utf16(m,GuestAddress{call(2)},32768):ansi_to_utf16_lossy(read_ansi(m,call(2),32768));
    std::size_t at=line.find_first_not_of(u" \t");if(at==line.npos)co_return finish(0);
    std::u16string file;
    if(line[at]==u'"'){const auto end=line.find(u'"',at+1);file=line.substr(at+1,end==line.npos?line.npos:end-at-1);at=end==line.npos?line.size():end+1;}
    else{const auto end=line.find(u',',at);file=line.substr(at,end==line.npos?line.npos:end-at);at=end==line.npos?line.size():end;}
    while(!file.empty() && (file.back()==u' ' || file.back()==u'\t'))file.pop_back();
    std::u16string selector,parameters;
    if(const auto comma=line.find(u',',at);comma!=line.npos){
        const auto next=line.find(u',',comma+1);selector=line.substr(comma+1,next==line.npos?line.npos:next-comma-1);
        if(next!=line.npos)parameters=line.substr(next+1);
    }
    const auto trim=[](std::u16string& value){while(!value.empty() && (value.front()==u' ' || value.front()==u'\t'))value.erase(0,1);while(!value.empty() && (value.back()==u' ' || value.back()==u'\t'))value.pop_back();};
    trim(selector);trim(parameters);
    if(file.empty())co_return finish(0);
    const auto module=co_await api("kernel32.dll","LoadLibraryW",{text(file)});if(!module)co_return finish(0);
    const auto symbol_at=scratch(16);{const std::string_view symbol="CPlApplet";m.write(GuestAddress{symbol_at},std::span(reinterpret_cast<const std::uint8_t*>(symbol.data()),symbol.size()));}
    const auto applet=co_await api("kernel32.dll","GetProcAddress",{module,symbol_at});
    if(applet && static_cast<std::uint32_t>(co_await service_callback::call_value(applet,{call(0),1,0,0}))){
        const auto count=std::min<std::uint32_t>(static_cast<std::uint32_t>(co_await service_callback::call_value(applet,{call(0),2,0,0})),256U); // 一個 .cpl 的小程式數量上限
        // CPLINFO｛idIcon, idName, idInfo, lData｝；NEWCPLINFOW｛dwSize, dwFlags, dwHelpContext, lData, hIcon, szName[32], …｝。
        const auto info=scratch(32),extended=scratch(x86_?20+2*(32+64+128):32+2*(32+64+128)),label=scratch(2*64);
        std::uint32_t index=0;bool selected=selector.empty();
        if(selector.starts_with(u"@")){index=0;for(std::size_t i=1;i<selector.size() && selector[i]>=u'0' && selector[i]<=u'9';++i)index=index*10+static_cast<std::uint32_t>(selector[i]-u'0');selected=index<count;}
        const auto lower=[](std::u16string value){for(auto& c:value)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c-u'A'+u'a');return value;};
        std::vector<std::uint64_t> data(count);
        for(std::uint32_t i=0;i<count && i<256;++i){
            m.fill(GuestAddress{info},0,32);(void)co_await service_callback::call_value(applet,{call(0),3,i,info});
            const auto name_id=static_cast<std::uint32_t>(m.load(GuestAddress{info+4},32));data[i]=m.load(GuestAddress{info+(x86_?12U:16U)},bits);
            if(selected)continue;
            std::u16string title;
            if(name_id){m.fill(GuestAddress{label},0,2*64);(void)co_await api("user32.dll","LoadStringW",{module,name_id,label,64});title=read_utf16(m,GuestAddress{label},64);}
            else{m.fill(GuestAddress{extended},0,x86_?20U:32U);m.store(GuestAddress{extended},32,x86_?20U+2*(32+64+128):32U+2*(32+64+128));
                (void)co_await service_callback::call_value(applet,{call(0),8,i,extended});title=read_utf16(m,GuestAddress{extended+(x86_?20U:32U)},32);
                if(const auto dynamic=m.load(GuestAddress{extended+(x86_?12U:16U)},bits))data[i]=dynamic;}
            if(lower(title)==lower(selector)){index=i;selected=true;}
        }
        if(selected && index<count){
            bool started=false;
            if(!parameters.empty())started=static_cast<std::uint32_t>(co_await service_callback::call_value(applet,{call(0),10,index,text(parameters)}))!=0;
            if(!started)(void)co_await service_callback::call_value(applet,{call(0),5,index,data[index]});
        }
        for(std::uint32_t i=0;i<count && i<256;++i)(void)co_await service_callback::call_value(applet,{call(0),6,i,data[i]});
        (void)co_await service_callback::call_value(applet,{call(0),7,0,0});
    }
    (void)co_await api("kernel32.dll","FreeLibrary",{module});
    co_return finish(0);
}
if(name.starts_with("SHHelpShortcuts_RunDLL")){
    // (hwnd, hinst, pszCmdLine, nCmdShow)：命令 AddPrinter、PrintersFolder、FontsFolder、Connect。沒有回傳值。
    // 字型資料夾開啟實際路徑；印表機資料夾（新增印表機精靈也由它進入）以 shell: 名稱開啟；Connect 顯示連線網路磁碟機對話框。
    const bool wide=name.ends_with('W');if(!call(2))co_return finish(0);
    auto command=wide?read_utf16(m,GuestAddress{call(2)},260):ansi_to_utf16_lossy(read_ansi(m,call(2),260));
    for(auto& c:command)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c-u'A'+u'a');
    std::uint64_t target=0;
    if(command==u"fontsfolder"){const auto path=scratch(2*260);if(static_cast<std::int32_t>(co_await api("shell32.dll","SHGetFolderPathW",{0,0x14,0,0,path}))>=0)target=path;}
    else if(command==u"printersfolder" || command==u"addprinter")target=text(u"shell:PrintersFolder");
    else if(command==u"connect"){if(resolve("mpr.dll","WNetConnectionDialog").value)(void)co_await api("mpr.dll","WNetConnectionDialog",{call(0),1});co_return finish(0);}
    if(target){
        const unsigned size=x86_?60U:112U;const auto info=scratch(size);
        m.store(GuestAddress{info},32,size);m.store(GuestAddress{info+4},32,0x400U);m.store(GuestAddress{info+8},bits,call(0));
        m.store(GuestAddress{info+8+2*unit},bits,target);m.store(GuestAddress{info+8+5*unit},32,static_cast<std::uint32_t>(call(3)));
        (void)co_await api("shell32.dll","ShellExecuteExW",{info});
    }
    co_return finish(0);
}
if(name=="SHFormatDrive"){
    // (hwnd, drive, fmtID, options)：顯示格式化對話框。磁碟機是對應到宿主資料夾的磁碟區，不能格式化：
    // 存在的磁碟機回 SHFMT_NOFORMAT（0xFFFFFFFD），不存在的回 SHFMT_ERROR（0xFFFFFFFF）。
    const auto drive=static_cast<std::uint32_t>(call(1));if(drive>25)co_return finish(0xffffffffU);
    std::u16string root=u"A:\\";root[0]=static_cast<char16_t>(u'A'+drive);
    const auto type=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetDriveTypeW",{text(root)}));
    co_return finish(type<=1?0xffffffffU:0xfffffffdU);
}
if(name=="RegenerateUserEnvironment"){
    // (void** pNewEnv, BOOL bSetCurrentEnv)：依登錄重建目前使用者的環境區塊；bSetCurrentEnv 時同時套用到本程序。區塊由呼叫端以 DestroyEnvironmentBlock 釋放。
    if(!call(0))co_return finish(0);m.check(GuestAddress{call(0)},unit,Access::Write);
    const auto cell=scratch(2*unit);
    if(!(co_await api("advapi32.dll","OpenProcessToken",{x86_?0xffffffffULL:~0ULL,0x8,cell})))co_return finish(0);
    const auto token=m.load(GuestAddress{cell},bits);
    const auto created=co_await api("userenv.dll","CreateEnvironmentBlock",{cell+unit,token,0});
    (void)co_await api("kernel32.dll","CloseHandle",{token});
    if(!created)co_return finish(0);
    const auto block=m.load(GuestAddress{cell+unit},bits);
    if(static_cast<std::uint32_t>(call(1))){
        std::vector<std::pair<std::u16string,std::u16string>> variables;
        for(std::uint64_t at=block;variables.size()<4096;){
            const auto entry=read_utf16(m,GuestAddress{at},32768);if(entry.empty())break;at+=(entry.size()+1)*2;
            const auto equals=entry.find(u'=',1);if(entry[0]==u'=' || equals==entry.npos)continue;
            variables.emplace_back(entry.substr(0,equals),entry.substr(equals+1));
        }
        for(const auto& [variable,value]:variables)(void)co_await api("kernel32.dll","SetEnvironmentVariableW",{text(variable),text(value)});
    }
    m.store(GuestAddress{call(0)},bits,block);co_return finish(1);
}
if(name=="WOWShellExecute"){
    // (hwnd, lpOperation, lpFile, lpParameters, lpDirectory, nShowCmd, callback)：16 位元子系統用的 ShellExecuteA；callback 只給 WOW 啟動 16 位元程式，這裡沒有 16 位元工作。
    co_return finish(co_await api("shell32.dll","ShellExecuteA",{call(0),call(1),call(2),call(3),call(4),static_cast<std::uint32_t>(call(5))}));
}
if(name=="SHLoadInProc"){
    // (REFCLSID)：在殼層程序內建立物件；Windows Vista 起不再支援，固定回 E_NOTIMPL。
    co_return finish(0x80004001U);
}
if(name=="SHLoadOLE"){
    // (lParam)：舊版殼層在 OLE 載入後通知用；OLE 由引擎內建、不需延後載入，固定回 S_OK。
    co_return finish(0);
}
if(name=="SHRunControlPanel"){
    // (lpcszCmdLine, hwndMsgParent)：在新執行緒以 Control_RunDLLW 開啟控制台項目（命令列與 Control_RunDLL 相同，例如 "appwiz.cpl,2"、
    // "desk.cpl,Settings"），呼叫端不必等小程式結束。依官方文件 Windows Vista 起一律回 FALSE；項目仍照常開啟。
    if(!call(0))co_return finish(0);
    const auto line=read_utf16(m,GuestAddress{call(0)},32767);
    if(line.find_first_not_of(u" \t")==line.npos)co_return finish(0);
    // 執行緒參數 {HWND, 命令列 UTF-16} 以引擎堆積配置，由執行緒釋放；建立失敗時在這裡釋放。
    const auto bytes=utf16_bytes(line);const auto block=allocate_heap(m,unit+bytes.size());if(!block)co_return finish(0);
    const auto owner=call(1) && gui_.windows.contains(call(1))?call(1):0;
    m.store(GuestAddress{block},bits,owner);m.write(GuestAddress{block+unit},bytes);
    const auto thread=co_await api("kernel32.dll","CreateThread",{0,0,resolve("internal-shell-control-panel","Thread").value,block,0,0});
    if(!(x86_?thread&UINT32_MAX:thread)){(void)free_heap(m,block,s);co_return finish(0);}
    (void)co_await api("kernel32.dll","CloseHandle",{thread});
    co_return finish(0);
}
if(service.family=="internal-shell-control-panel"){
    // SHRunControlPanel 的執行緒：初始化 COM（小程式常用殼層物件）→ Control_RunDLLW(hwnd, NULL, 命令列, SW_SHOWNORMAL) → 釋放參數。
    const auto block=call(0);if(!block)co_return finish(0);
    const bool com_ready=!(static_cast<std::uint32_t>(co_await api("ole32.dll","CoInitializeEx",{0,0x6U}))&0x80000000U);
    (void)co_await api("shell32.dll","Control_RunDLLW",{m.load(GuestAddress{block},bits),0,block+unit,1});
    if(com_ready)(void)co_await api("ole32.dll","CoUninitialize",{});
    (void)free_heap(m,block,s);
    co_return finish(0);
}
if(name=="PathProcessCommand"){
    // (pszSrc, pszDest, cchDest, dwFlags)：把命令字串的程式部分解析成完整路徑（Windows XP SP2 之後不建議使用）。
    // 加引號的程式名稱照引號切開；未加引號時依空白切出前綴，預設由短到長、PPCF_LONGESTPOSSIBLE（0x80）由長到短，取第一個存在者。
    // 不含路徑的名稱以 SearchPathW 的標準順序搜尋；相對路徑（含 "\x"、"C:x"）以 GetFullPathNameW 補成完整路徑，PPCF_FORCEQUALIFY（0x40）
    // 連絕對路徑也正規化。沒有副檔名時依序嘗試 .pif .com .exe .bat .lnk .cmd，最後才試原名稱；PPCF_NODIRECTORIES（0x10）不接受資料夾。
    // PPCF_ADDQUOTES（0x1）路徑含空白時加引號；PPCF_ADDARGUMENTS（0x3）再附上其餘參數。
    // 回傳結果的字元數（含結尾 NUL）；pszDest 為 NULL 時只回報所需大小；找不到程式或緩衝區（cchDest 個字元）不足回 -1。
    constexpr std::uint32_t failure=0xffffffffU;
    if(!call(0))co_return finish(failure);
    const auto flags=static_cast<std::uint32_t>(call(3));const auto capacity=static_cast<std::int32_t>(static_cast<std::uint32_t>(call(2)));
    auto command=read_utf16(m,GuestAddress{call(0)},32767);
    while(!command.empty() && (command.front()==u' ' || command.front()==u'\t'))command.erase(0,1);
    if(command.empty())co_return finish(failure);
    const auto found_at=scratch(2*32768);
    const auto accept=[&](const std::u16string& path)->service_callback::Task<bool>{
        const auto attributes=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileAttributesW",{text(path)}));
        co_return attributes!=0xffffffffU && !((flags&0x10U) && (attributes&0x10U));
    };
    const auto locate=[&](std::u16string candidate)->service_callback::Task<std::u16string>{
        while(!candidate.empty() && (candidate.back()==u' ' || candidate.back()==u'\t'))candidate.pop_back();
        if(candidate.empty() || candidate.size()>=32768)co_return std::u16string{};
        const auto separator=candidate.find_last_of(u"\\/");
        const bool drive=candidate.size()>1 && candidate[1]==u':';
        const bool bare=separator==candidate.npos && !drive;
        const bool has_extension=candidate.find(u'.',separator==candidate.npos?(drive?2:0):separator+1)!=candidate.npos;
        std::vector<std::u16string> names;
        if(!has_extension)for(const std::u16string_view extension:{u".pif",u".com",u".exe",u".bat",u".lnk",u".cmd"})names.push_back(candidate+std::u16string(extension));
        names.push_back(candidate);
        const bool absolute=(candidate.size()>2 && drive && (candidate[2]==u'\\' || candidate[2]==u'/')) ||
            (candidate.size()>1 && (candidate[0]==u'\\' || candidate[0]==u'/') && (candidate[1]==u'\\' || candidate[1]==u'/'));
        for(const auto& name_variant:names){
            std::u16string path;
            if(bare){
                const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","SearchPathW",{0,text(name_variant),0,32768,found_at,0}));
                if(!length || length>=32768)continue;
                path=read_utf16(m,GuestAddress{found_at},32768);
            }else if(!absolute || (flags&0x40U)){
                const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFullPathNameW",{text(name_variant),32768,found_at,0}));
                if(!length || length>=32768)continue;
                path=read_utf16(m,GuestAddress{found_at},32768);
            }else path=name_variant;
            if(co_await accept(path))co_return path;
        }
        co_return std::u16string{};
    };
    std::u16string application,rest;
    if(command.front()==u'"'){
        const auto end=command.find(u'"',1);
        application=co_await locate(command.substr(1,end==command.npos?command.npos:end-1));
        if(end!=command.npos)rest=command.substr(end+1);
    }else{
        std::vector<std::size_t> splits;
        for(auto at=command.find_first_of(u" \t");at!=command.npos;at=command.find_first_of(u" \t",at+1))splits.push_back(at);
        splits.push_back(command.npos);
        if(flags&0x80U)std::reverse(splits.begin(),splits.end());
        for(const auto at:splits){
            application=co_await locate(command.substr(0,at));
            if(!application.empty()){if(at!=command.npos)rest=command.substr(at);break;}
        }
    }
    if(application.empty())co_return finish(failure);
    while(!rest.empty() && (rest.front()==u' ' || rest.front()==u'\t'))rest.erase(0,1);
    auto result=application;
    if((flags&0x1U) && result.find(u' ')!=result.npos)result=u"\""+result+u"\"";
    if((flags&0x2U) && !rest.empty())result+=u" "+rest;
    const auto required=result.size()+1;
    if(call(1)){
        if(capacity<=0 || required>static_cast<std::size_t>(capacity))co_return finish(failure);
        m.write(GuestAddress{call(1)},utf16_bytes(result));
    }
    co_return finish(static_cast<std::uint32_t>(required));
}
if(name=="SHCreateProcessAsUserW"){
    // (PSHCREATEPROCESSINFOW)：{cbSize, fMask, hwnd, pszFile, pszParameters, pszCurrentDirectory, hUserToken, lpProcessAttributes,
    // lpThreadAttributes, bInheritHandles, dwCreationFlags, lpStartupInfo, lpProcessInformation}（x86 52、x64 88 位元組）。
    // 以 hUserToken 呼叫 CreateProcessAsUserW（沒有權杖時 CreateProcessW）執行 pszFile，命令列為 "pszFile" pszParameters；失敗時沿用其錯誤碼。
    // fMask：SEE_MASK_DOENVSUBST（0x200）展開檔案與目錄中的環境變數；SEE_MASK_NO_CONSOLE（0x8000）加 CREATE_NEW_CONSOLE；
    // SEE_MASK_NOCLOSEPROCESS（0x40）保留 PROCESS_INFORMATION 的控制代碼，否則回傳前關閉並把兩個控制代碼欄位清為 NULL（識別碼保留）。
    const auto info=call(0);const unsigned size=x86_?52U:88U;
    if(!info){last_error_=87;co_return finish(0);}
    m.check(GuestAddress{info},size,Access::Read);
    if(static_cast<std::uint32_t>(m.load(GuestAddress{info},32))!=size){last_error_=87;co_return finish(0);}
    const auto field=[&](unsigned index){return m.load(GuestAddress{info+8+index*unit},bits);}; // 0 hwnd … 6 lpThreadAttributes
    const auto mask=static_cast<std::uint32_t>(m.load(GuestAddress{info+4},32));
    const auto file_at=field(1),parameters_at=field(2),directory_at=field(3),token=field(4),process_attributes=field(5),thread_attributes=field(6);
    const auto tail=info+8+7*unit;
    const auto inherit=static_cast<std::uint32_t>(m.load(GuestAddress{tail},32)),creation=static_cast<std::uint32_t>(m.load(GuestAddress{tail+4},32));
    auto startup=m.load(GuestAddress{tail+8},bits),process_information=m.load(GuestAddress{tail+8+unit},bits);
    if(!file_at){last_error_=87;co_return finish(0);}
    const auto expand=[&](std::u16string value)->service_callback::Task<std::u16string>{
        if(!(mask&0x200U))co_return value;
        const auto output=scratch(2*32768);
        const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","ExpandEnvironmentStringsW",{text(value),output,32768}));
        co_return length && length<=32768?read_utf16(m,GuestAddress{output},32768):value;
    };
    const auto file=co_await expand(read_utf16(m,GuestAddress{file_at},32767));
    if(file.empty()){last_error_=2;co_return finish(0);}
    const auto parameters=parameters_at?read_utf16(m,GuestAddress{parameters_at},32767):std::u16string{};
    std::uint64_t directory=0;
    if(directory_at){const auto value=co_await expand(read_utf16(m,GuestAddress{directory_at},32767));if(!value.empty())directory=text(value);}
    const auto line=u"\""+file+u"\""+(parameters.empty()?u"":u" "+parameters);
    if(line.size()>=32767){last_error_=206;co_return finish(0);} // ERROR_FILENAME_EXCED_RANGE
    const auto command=text(line);
    if(!startup){const unsigned startup_size=x86_?68U:104U;startup=scratch(startup_size);m.store(GuestAddress{startup},32,startup_size);}
    const bool caller_information=process_information!=0;
    if(!process_information)process_information=scratch(x86_?16U:24U);
    else m.check(GuestAddress{process_information},x86_?16U:24U,Access::Write);
    const auto flags=creation|((mask&0x8000U)?0x10U:0U);
    const auto created=token?co_await api("advapi32.dll","CreateProcessAsUserW",{token,0,command,process_attributes,thread_attributes,inherit,flags,0,directory,startup,process_information}):
        co_await api("kernel32.dll","CreateProcessW",{0,command,process_attributes,thread_attributes,inherit,flags,0,directory,startup,process_information});
    if(!static_cast<std::uint32_t>(created))co_return finish(0);
    if(!(mask&0x40U) || !caller_information){
        for(const unsigned index:{0U,1U}){const auto handle=m.load(GuestAddress{process_information+index*unit},bits);if(handle)(void)co_await api("kernel32.dll","CloseHandle",{handle});
            m.store(GuestAddress{process_information+index*unit},bits,0);}
    }
    co_return finish(1);
}
if(name=="ShellHookProc"){
    // (code, wParam, lParam)：殼層掛鉤程序，交給掛鉤鏈的下一個。
    co_return finish(co_await api("user32.dll","CallNextHookEx",{0,static_cast<std::uint32_t>(call(0)),call(1),call(2)}));
}
if(name=="DllInstall" || name=="DllRegisterServer" || name=="DllUnregisterServer"){
    // 殼層類別由引擎內建並已在登錄中，沒有要寫入或移除的登錄資料。DllInstall(bInstall, pszCmdLine)。
    co_return finish(0);
}
if(name=="SHEvaluateSystemCommandTemplate"){
    // (pszCmdTemplate, ppszApplication, ppszCommandLine, ppszParameters)：把命令範本拆成應用程式完整路徑、可交給 CreateProcess 的命令列與參數。
    // 應用程式可加引號；未加引號而含空白時由短到長嘗試各個以空白結尾的前綴。相對名稱只在系統目錄與 Windows 目錄搜尋（不含目前目錄）。
    // 輸出字串以 CoTaskMemAlloc 配置；找不到應用程式回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)。
    if(!call(0) || !call(1))co_return finish(e_invalidarg);
    m.check(GuestAddress{call(1)},unit,Access::Write);m.store(GuestAddress{call(1)},bits,0);
    for(const unsigned index:{2U,3U})if(call(index)){m.check(GuestAddress{call(index)},unit,Access::Write);m.store(GuestAddress{call(index)},bits,0);}
    const auto expanded_at=scratch(2*32768);
    const auto expanded_size=static_cast<std::uint32_t>(co_await api("kernel32.dll","ExpandEnvironmentStringsW",{call(0),expanded_at,32768}));
    if(!expanded_size || expanded_size>32768)co_return finish(e_invalidarg);
    auto command=read_utf16(m,GuestAddress{expanded_at},32768);
    while(!command.empty() && (command.front()==u' ' || command.front()==u'\t'))command.erase(0,1);
    if(command.empty())co_return finish(e_invalidarg);
    // 搜尋路徑：系統目錄；Windows 目錄。
    const auto directory=scratch(2*260);std::u16string search;
    if(co_await api("kernel32.dll","GetSystemDirectoryW",{directory,260}))search=read_utf16(m,GuestAddress{directory},260);
    if(co_await api("kernel32.dll","GetWindowsDirectoryW",{directory,260}))search+=u";"+read_utf16(m,GuestAddress{directory},260);
    const auto search_at=text(search),found_at=scratch(2*32768),extension_at=text(u".exe");
    const auto locate=[&](std::u16string candidate)->service_callback::Task<std::u16string>{
        while(!candidate.empty() && (candidate.back()==u' ' || candidate.back()==u'\t'))candidate.pop_back();
        if(candidate.empty())co_return std::u16string{};
        const bool qualified=candidate.find_first_of(u"\\/")!=candidate.npos || (candidate.size()>1 && candidate[1]==u':');
        if(!qualified){
            const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","SearchPathW",{search_at,text(candidate),extension_at,32768,found_at,0}));
            co_return length && length<32768?read_utf16(m,GuestAddress{found_at},32768):std::u16string{};
        }
        const auto separator=candidate.find_last_of(u"\\/");const bool has_extension=candidate.find(u'.',separator==candidate.npos?0:separator)!=candidate.npos;
        // 先試原名稱；沒有副檔名時再補 .exe。
        for(unsigned attempt=0;attempt<(has_extension?1U:2U);++attempt){
            const auto path=attempt?candidate+u".exe":candidate;
            const auto attributes=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileAttributesW",{text(path)}));
            if(attributes!=0xffffffffU && !(attributes&0x10U))co_return path;
        }
        co_return std::u16string{};
    };
    std::u16string application,rest;
    if(command.front()==u'"'){
        const auto end=command.find(u'"',1);if(end==command.npos)co_return finish(e_invalidarg);
        application=co_await locate(command.substr(1,end-1));rest=command.substr(end+1);
    }else{
        for(std::size_t at=command.find_first_of(u" \t");;at=command.find_first_of(u" \t",at+1)){
            const auto prefix=command.substr(0,at);
            application=co_await locate(prefix);
            if(!application.empty()){rest=at==command.npos?std::u16string{}:command.substr(at);break;}
            if(at==command.npos)break;
        }
    }
    if(application.empty())co_return finish(0x80070002U);
    while(!rest.empty() && (rest.front()==u' ' || rest.front()==u'\t'))rest.erase(0,1);
    const auto publish=[&](std::uint64_t out,const std::u16string& value)->service_callback::Task<bool>{
        if(!out)co_return true;
        const auto bytes=utf16_bytes(value);const auto block=co_await api("ole32.dll","CoTaskMemAlloc",{bytes.size()});if(!block)co_return false;
        m.write(GuestAddress{block},bytes);m.store(GuestAddress{out},bits,block);co_return true;
    };
    const auto line=u"\""+application+u"\""+(rest.empty()?u"":u" "+rest);
    const bool complete=(co_await publish(call(1),application)) && (co_await publish(call(2),line)) && (co_await publish(call(3),rest));
    if(!complete){
        for(const unsigned index:{1U,2U,3U})if(call(index))if(const auto block=m.load(GuestAddress{call(index)},bits)){(void)co_await api("ole32.dll","CoTaskMemFree",{block});m.store(GuestAddress{call(index)},bits,0);}
        co_return finish(e_outofmemory);
    }
    co_return finish(0);
}
// url.dll（intshcut.h）。
if(service.family=="url.dll"){
    if(name.starts_with("FileProtocolHandler") || name.starts_with("OpenURL")){
        // (hwnd, hinst, lpszCmdLine, nCmdShow)：rundll32 進入點，以預設處理程式開啟檔案或 URL。沒有回傳值。
        if(call(2))(void)co_await api("shell32.dll","ShellExecuteA",{call(0),0,call(2),0,0,static_cast<std::uint32_t>(call(3))});
        co_return finish(0);
    }
    if(name.starts_with("URLAssociationDialog") || name.starts_with("MIMEAssociationDialog")){
        // (hwndParent, dwInFlags, pcszFile, pcszURL／pcszMIMEContentType, pszAppBuf, ucAppBufLen)：官方文件註明 Windows XP SP2 起不再支援，
        // 所有情況都回 E_NOTIMPL，不顯示對話框也不寫入 pszAppBuf（未知協定與內容類型改由 ShellExecute 的「開啟方式」處理）。
        co_return finish(0x80004001U);
    }
    if(name=="InetIsOffline"){
        // (dwFlags，須為 0)：系統目前沒有網際網路連線時回 TRUE。
        const auto cell=scratch(4);
        const auto connected=co_await api("wininet.dll","InternetGetConnectedState",{cell,0});
        co_return finish(connected?0U:1U);
    }
    if(name=="TranslateURLA" || name=="TranslateURLW"){
        // (pcszURL, dwInFlags, ppszTranslatedURL)：TRANSLATEURL_FL_GUESS_PROTOCOL 1（www.→http://、ftp.→ftp://）、USE_DEFAULT_PROTOCOL 2（其餘補 http://）。
        // 有轉換回 S_OK 與 LocalAlloc 的字串；不需轉換回 S_FALSE 且輸出 NULL；旗標無效回 E_FLAGS（0x80041000）。
        const bool wide=name.ends_with('W');if(!call(0) || !call(2))co_return finish(e_invalidarg);
        m.check(GuestAddress{call(2)},unit,Access::Write);m.store(GuestAddress{call(2)},bits,0);
        const auto flags=static_cast<std::uint32_t>(call(1));if(flags&~3U)co_return finish(0x80041000U);
        auto url=wide?read_utf16(m,GuestAddress{call(0)},32768):ansi_to_utf16_lossy(read_ansi(m,call(0),32768));
        while(!url.empty() && (url.front()==u' ' || url.front()==u'\t'))url.erase(0,1);
        if(url.empty())co_return finish(e_invalidarg);
        // 已有配置（字母開頭，接字母、數字、+ - .，再接冒號，且不是磁碟機代號）就不需轉換。
        std::size_t colon=0;while(colon<url.size() && ((url[colon]>=u'a' && url[colon]<=u'z') || (url[colon]>=u'A' && url[colon]<=u'Z') || (colon && ((url[colon]>=u'0' && url[colon]<=u'9') || url[colon]==u'+' || url[colon]==u'-' || url[colon]==u'.'))))++colon;
        if(colon>1 && colon<url.size() && url[colon]==u':')co_return finish(1);
        const auto lower=[](std::u16string value){for(auto& c:value)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c-u'A'+u'a');return value;}(url);
        std::u16string prefix;
        if(flags&1U){if(lower.starts_with(u"www."))prefix=u"http://";else if(lower.starts_with(u"ftp."))prefix=u"ftp://";}
        if(prefix.empty() && (flags&2U))prefix=u"http://";
        if(prefix.empty())co_return finish(1);
        const auto translated=prefix+url;std::vector<std::uint8_t> bytes;
        if(wide)bytes=utf16_bytes(translated);else{const auto narrow=utf16_to_ansi(translated);bytes.assign(narrow.begin(),narrow.end());bytes.push_back(0);}
        const auto block=co_await api("kernel32.dll","LocalAlloc",{0,bytes.size()});if(!block)co_return finish(e_outofmemory);
        m.write(GuestAddress{block},bytes);m.store(GuestAddress{call(2)},bits,block);co_return finish(0);
    }
}
