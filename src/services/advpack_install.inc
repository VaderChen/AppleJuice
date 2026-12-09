// advpack.dll 的安裝入口（advpub.h）。包含於 invoke_shell_utilities 的協程內；call／api／text／scratch／finish／unit／bits／name 由外層提供。
// INF 區段安裝沿用 setupapi 的 SetupInstallFromInfSection（與 InstallHinfSection 相同的旗標與預設佇列回呼）。
// 限制：advpack 專屬的區段指令（RunPreSetupCommands、RegisterOCXs、PerUserInstall、BeginPrompt 等）不處理；不支援從 CAB 取出 INF。
if(service.family=="advpack.dll"){
    const bool wide=name.ends_with('W');
    const auto narrow=[&](std::string_view value){const auto block=scratch(value.size()+1);if(!value.empty())m.write(GuestAddress{block},std::span(reinterpret_cast<const std::uint8_t*>(value.data()),value.size()));return block;};
    const auto string_at=[&](std::uint64_t pointer,bool is_wide){return !pointer?std::u16string{}:is_wide?read_utf16(m,GuestAddress{pointer},32768):ansi_to_utf16_lossy(read_ansi(m,pointer,32768));};
    const auto trimmed=[](std::u16string value){while(!value.empty() && (value.front()==u' ' || value.front()==u'\t'))value.erase(0,1);while(!value.empty() && (value.back()==u' ' || value.back()==u'\t'))value.pop_back();
        if(value.size()>=2 && value.front()==u'"' && value.back()==u'"')value=value.substr(1,value.size()-2);return value;};
    const auto fields=[&](const std::u16string& line){std::vector<std::u16string> out;std::u16string part;bool quoted=false;
        for(const auto c:line){if(c==u'"')quoted=!quoted;if(c==u',' && !quoted){out.push_back(trimmed(part));part.clear();}else part.push_back(c);}out.push_back(trimmed(part));return out;};
    const auto parent=[](const std::u16string& path){const auto slash=path.find_last_of(u"\\/");return slash==path.npos?std::u16string{}:path.substr(0,slash);};
    constexpr std::uint32_t failed=0x80004005U;
    if(name=="IsNTAdmin"){
        // (dwReserved, lpdwMemParts)：目前使用者是否屬於 Administrators 群組。
        initialize_tokens();const bool admin=elevated_administrator(runtime_.token_objects.at(effective_token_id()));
        if(call(1)){m.check(GuestAddress{call(1)},4,Access::Write);m.store(GuestAddress{call(1)},32,0);}co_return finish(admin?1U:0U);
    }
    if(name=="NeedRebootInit" || name=="NeedReboot"){
        // NeedRebootInit() 取得重新開機狀態的快照；NeedReboot(快照) 比較之後是否新增了待處理的檔案更名。以 PendingFileRenameOperations 的大小為準。
        const auto cell=scratch(16);std::uint32_t pending=0;
        if(!static_cast<std::uint32_t>(co_await api("advapi32.dll","RegOpenKeyExW",{x86_?0x80000002ULL:0xffffffff80000002ULL,text(u"SYSTEM\\CurrentControlSet\\Control\\Session Manager"),0,0x20019,cell}))){
            const auto key=m.load(GuestAddress{cell},bits);
            if(!static_cast<std::uint32_t>(co_await api("advapi32.dll","RegQueryValueExW",{key,text(u"PendingFileRenameOperations"),0,0,0,cell+8})))pending=static_cast<std::uint32_t>(m.load(GuestAddress{cell+8},32));
            (void)co_await api("advapi32.dll","RegCloseKey",{key});
        }
        co_return finish(name=="NeedRebootInit"?pending:pending!=static_cast<std::uint32_t>(call(0))?1U:0U);
    }
    if(name=="RegisterOCX"){
        // (hWnd, hInst, cmdline, show)：rundll32 入口；載入命令列第一欄的 DLL 並呼叫 DllRegisterServer。
        const auto parts=fields(string_at(call(2),false));if(parts.empty() || parts[0].empty())co_return finish(failed);
        const auto module=co_await api("kernel32.dll","LoadLibraryExW",{text(parts[0]),0,8});if(!module)co_return finish(failed);
        const auto entry=co_await api("kernel32.dll","GetProcAddress",{module,narrow("DllRegisterServer")});
        std::uint32_t status=failed;if(entry)status=static_cast<std::uint32_t>(co_await service_callback::call_value(entry,{}));
        (void)co_await api("kernel32.dll","FreeLibrary",{module});co_return finish(status&0x80000000U?failed:0U);
    }
    std::u16string inf,section,source;std::uint64_t window=0,temporary=0;std::uint32_t install_flags=0x7ff;
    if(name.starts_with("LaunchINFSection")){
        // (hWnd, hInst, cmdline, show)：「INF,區段,旗標[,重新開機]」；Ex 版為「INF,區段,CAB,旗標[,重新開機]」。區段省略時為 DefaultInstall。
        const bool extended=name.starts_with("LaunchINFSectionEx");const auto parts=fields(string_at(call(2),wide));window=call(0);
        if(parts.empty() || parts[0].empty())co_return finish(e_invalidarg);
        if(extended && parts.size()>2 && !parts[2].empty())co_return finish(0x80070032U); // 需要從 CAB 取出：ERROR_NOT_SUPPORTED
        inf=parts[0];section=parts.size()>1 && !parts[1].empty()?parts[1]:u"DefaultInstall";source=parent(inf);
    }else if(name=="DoInfInstall"){
        // (ADVPACKARGS*｛hwnd, title, inf_name, dir, section_name｝)：欄位字串為 ANSI。
        if(!call(0))co_return finish(e_invalidarg);const auto field=[&](unsigned index){return m.load(GuestAddress{call(0)+index*unit},bits);};
        window=field(0);inf=string_at(field(2),false);source=string_at(field(3),false);section=string_at(field(4),false);
        if(inf.empty())co_return finish(e_invalidarg);if(section.empty())section=u"DefaultInstall";
        if(inf.find_first_of(u"\\/")==inf.npos && !source.empty())inf=source+u"\\"+inf;
    }else if(name.starts_with("RegInstall")){
        // (hm, pszSection, STRTABLE*｛cEntries, STRENTRY*｛pszName, pszValue｝｝)：取出模組的 REGINST 資源（INF 文字）寫入暫存檔，
        // 在 [Strings] 加入 _MOD_PATH、_SYS_MOD_PATH 與呼叫端的替換字串後，安裝指定區段，最後刪除暫存檔。
        if(!call(0) || !call(1))co_return finish(e_invalidarg);section=string_at(call(1),wide);
        const auto resource=co_await api("kernel32.dll","FindResourceA",{call(0),narrow("REGINST"),narrow("REGINST")});if(!resource)co_return finish(failed);
        const auto size=static_cast<std::uint32_t>(co_await api("kernel32.dll","SizeofResource",{call(0),resource}));
        const auto loaded=co_await api("kernel32.dll","LoadResource",{call(0),resource});
        const auto data=loaded?co_await api("kernel32.dll","LockResource",{loaded}):0;if(!data || !size || size>(16U<<20))co_return finish(failed);
        const auto directory=scratch(260);temporary=scratch(260);
        if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","GetTempPathA",{260,directory})) ||
           !static_cast<std::uint32_t>(co_await api("kernel32.dll","GetTempFileNameA",{directory,narrow("RGI"),0,temporary})))co_return finish(failed);
        const auto file=static_cast<std::uint32_t>(co_await api("kernel32.dll","_lcreat",{temporary,0}));if(file==0xffffffffU)co_return finish(failed);
        const auto written=static_cast<std::uint32_t>(co_await api("kernel32.dll","_lwrite",{file,data,size}));(void)co_await api("kernel32.dll","_lclose",{file});
        const auto strings=narrow("Strings");bool complete=written==size;
        const auto quoted=[&](const std::string& value){return narrow("\""+value+"\"");};
        if(complete){
            const auto path=scratch(260);const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetModuleFileNameA",{call(0),path,260}));
            const auto module_path=length?read_ansi(m,path,260):std::string{};
            static constexpr std::array<std::string_view,2> module_keys{"_MOD_PATH","_SYS_MOD_PATH"};
            for(std::size_t i=0;i<module_keys.size();++i)if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","WritePrivateProfileStringA",{strings,narrow(module_keys[i]),quoted(module_path),temporary})))complete=false;
        }
        if(complete && call(2)){
            const auto count=static_cast<std::uint32_t>(m.load(GuestAddress{call(2)},32));const auto entries=m.load(GuestAddress{call(2)+unit},bits);
            if(count>4096 || (count && !entries))complete=false;
            for(std::uint32_t i=0;complete && i<count;++i){
                const auto key=string_at(m.load(GuestAddress{entries+i*2ULL*unit},bits),wide),value=string_at(m.load(GuestAddress{entries+i*2ULL*unit+unit},bits),wide);
                if(key.empty())continue;
                if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","WritePrivateProfileStringA",{strings,narrow(utf16_to_ansi(key)),quoted(utf16_to_ansi(value)),temporary})))complete=false;
            }
        }
        if(!complete){(void)co_await api("kernel32.dll","DeleteFileA",{temporary});co_return finish(failed);}
        inf=ansi_to_utf16_lossy(read_ansi(m,temporary,260));install_flags=0x7efU; // 不含檔案複製（SPINST_FILES 0x10）
    }
    if(!inf.empty()){
        std::uint32_t status=0;const auto mask=x86_?0xffffffffULL:~0ULL;
        const auto opened=co_await api("setupapi.dll","SetupOpenInfFileW",{text(inf),0,2,0});
        const auto from_error=[&]{const auto error=last_error_;return !error?failed:(error&0xe0000000U)==0xe0000000U?0x800f0000U|(error&0xffffU):error&0x80000000U?error:0x80070000U|(error&0xffffU);};
        if(!opened || (opened&mask)==mask)status=from_error();
        else{
            const auto context=co_await api("setupapi.dll","SetupInitDefaultQueueCallback",{window});
            const auto installed=static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupInstallFromInfSectionW",
                {window,opened,text(section),install_flags,0,source.empty()?0:text(source),4,resolve("setupapi.dll","SetupDefaultQueueCallbackW").value,context,0,0}));
            if(!installed)status=from_error();
            if(context)(void)co_await api("setupapi.dll","SetupTermDefaultQueueCallback",{context});
            (void)co_await api("setupapi.dll","SetupCloseInfFile",{opened});
        }
        if(temporary)(void)co_await api("kernel32.dll","DeleteFileA",{temporary});
        co_return finish(status);
    }
}
