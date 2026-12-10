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
    const auto from_win32=[&]{const auto error=last_error_;return !error?failed:error&0x80000000U?error:0x80070000U|(error&0xffffU);};
    if(name.starts_with("AdvInstallFile")){
        // (hwnd, lpszSourceDir, lpszSourceFile, lpszDestDir, lpszDestFile, dwFlags, dwReserved)：把來源檔複製到目的目錄；目的檔名省略時沿用來源檔名。
        // 限制：直接複製並覆寫，不做版本比較，也不處理使用中檔案的延後取代（dwFlags 的 AIF_* 不解讀）。
        const bool ansi=!wide;if(!call(1) || !call(2) || !call(3))co_return finish(e_invalidarg);
        const auto directory=string_at(call(1),!ansi),file=string_at(call(2),!ansi),target_directory=string_at(call(3),!ansi);
        const auto target_file=call(4)?string_at(call(4),!ansi):file;if(file.empty() || target_directory.empty())co_return finish(e_invalidarg);
        const auto join=[](std::u16string base,const std::u16string& leaf){if(!base.empty() && base.back()!=u'\\' && base.back()!=u'/')base.push_back(u'\\');return base+leaf;};
        (void)co_await api("kernel32.dll","CreateDirectoryW",{text(target_directory),0});
        if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","CopyFileW",{text(join(directory,file)),text(join(target_directory,target_file.empty()?file:target_file)),0})))co_return finish(from_win32());
        co_return finish(0);
    }
    if(name.starts_with("AddDelBackupEntry") || name.starts_with("FileSaveMarkNotExist")){
        // AddDelBackupEntry(lpcszFileList, lpcszBackupDir, lpcszBaseName, dwFlags)／FileSaveMarkNotExist(同前三個引數，等於 AADBE_ADD_ENTRY)。
        // 檔案清單是以雙 NUL 結尾的字串序列。在〈備份目錄〉\〈基底名稱〉.ini 的 [backup] 區段，把每個檔案標為「原本不存在」
        // （AADBE_ADD_ENTRY 1：值 "-1,0,0,0,0,0,-1"）或刪除該項（AADBE_DEL_ENTRY 2）。備份目錄省略時用 Windows 目錄。
        const bool mark=name.starts_with("FileSaveMarkNotExist");const auto flags=mark?1U:static_cast<std::uint32_t>(call(3));
        if(!call(0) || !call(2))co_return finish(mark?e_invalidarg:0U);
        std::vector<std::u16string> files;
        for(std::uint64_t at=call(0);files.size()<4096;){
            const auto item=string_at(at,wide);if(item.empty())break;
            at+=wide?(item.size()+1)*2:read_ansi(m,at,32768).size()+1;files.push_back(item);
        }
        auto directory=string_at(call(1),wide);
        if(directory.empty()){const auto buffer=scratch(520);const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetWindowsDirectoryW",{buffer,260}));if(!length || length>=260)co_return finish(failed);directory=read_utf16(m,GuestAddress{buffer},260);}
        if(directory.back()!=u'\\' && directory.back()!=u'/')directory.push_back(u'\\');
        const auto ini=text(directory+string_at(call(2),wide)+u".ini"),backup=text(u"backup"),absent=text(u"-1,0,0,0,0,0,-1");
        (void)co_await api("kernel32.dll","SetFileAttributesW",{ini,0x80});
        if(flags&3U)for(const auto& file:files)(void)co_await api("kernel32.dll","WritePrivateProfileStringW",{backup,text(file),flags&1U?absent:0,ini});
        (void)co_await api("kernel32.dll","WritePrivateProfileStringW",{0,0,0,ini}); // 寫回快取
        (void)co_await api("kernel32.dll","SetFileAttributesW",{ini,0x3}); // 唯讀＋隱藏
        co_return finish(0);
    }
    if(name.starts_with("SetPerUserSecValues")){
        // (PERUSERSECTION*｛szGUID[59], szDispName[128], szLocale[10], szStub[1040], szVersion[32], szCompID[128], DWORD dwIsInstalled, BOOL bRollback｝)：
        // 在 HKLM\Software\Microsoft\Active Setup\Installed Components\〈GUID〉寫入每位使用者安裝存根的設定。限制：不處理 bRollback 的還原鍵。
        if(!call(0))co_return finish(e_invalidarg);
        const unsigned width=wide?2U:1U;const auto field=[&](unsigned at){return string_at(call(0)+std::uint64_t{at}*width,wide);};
        const auto guid=field(0),display=field(59),locale=field(187),stub=field(197),version=field(1237),component=field(1269);
        const auto installed=static_cast<std::uint32_t>(m.load(GuestAddress{call(0)+(wide?2796U:1400U)},32));
        if(guid.empty())co_return finish(e_invalidarg);
        const auto cell=scratch(16);
        if(static_cast<std::uint32_t>(co_await api("advapi32.dll","RegCreateKeyExW",{x86_?0x80000002ULL:0xffffffff80000002ULL,
            text(u"Software\\Microsoft\\Active Setup\\Installed Components\\"+guid),0,0,0,0xf003f,0,cell,0})))co_return finish(failed);
        const auto key=m.load(GuestAddress{cell},bits);bool complete=true;
        const auto set_text=[&](std::u16string_view value_name,const std::u16string& value)->std::pair<std::uint64_t,std::vector<std::uint64_t>>{
            return {0,{key,value_name.empty()?0:text(value_name),0,1,text(value),(value.size()+1)*2}};};
        for(const auto& [value_name,value]:std::initializer_list<std::pair<std::u16string_view,const std::u16string*>>{{u"",&display},{u"ComponentID",&component},{u"Locale",&locale},{u"StubPath",&stub},{u"Version",&version}}){
            if(value->empty())continue;const auto arguments=set_text(value_name,*value).second;
            if(static_cast<std::uint32_t>(co_await api("advapi32.dll","RegSetValueExW",{arguments[0],arguments[1],arguments[2],arguments[3],arguments[4],arguments[5]})))complete=false;
        }
        m.store(GuestAddress{cell+8},32,installed);
        if(static_cast<std::uint32_t>(co_await api("advapi32.dll","RegSetValueExW",{key,text(u"IsInstalled"),0,4,cell+8,4})))complete=false;
        (void)co_await api("advapi32.dll","RegCloseKey",{key});
        co_return finish(complete?0U:failed);
    }
    if(name.starts_with("ExtractFiles")){
        // (CabName, ExpandDir, Flags, FileList, LReserved, Reserved)：把 CAB 內的檔案解到目錄；FileList 是以冒號分隔的檔名（NULL 表示全部）。
        // 解碼沿用 cabinet_archive.hpp（未壓縮與 MSZIP）。限制：不支援 LZX／Quantum 與跨卷檔案；Flags 不解讀；單一 CAB 上限 256 MiB。
        if(!call(0) || !call(1))co_return finish(e_invalidarg);
        const auto cabinet_path=string_at(call(0),wide),directory=string_at(call(1),wide);if(cabinet_path.empty() || directory.empty())co_return finish(e_invalidarg);
        const auto lower=[](std::u16string value){for(auto& c:value)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return value;};
        std::vector<std::u16string> wanted;
        if(call(3)){std::u16string part;for(const auto c:string_at(call(3),wide)+u":"){if(c!=u':'){part.push_back(c);continue;}part=lower(trimmed(part));if(!part.empty())wanted.push_back(part);part.clear();}}
        const auto mask=x86_?0xffffffffULL:~0ULL;
        const auto source_file=co_await api("kernel32.dll","CreateFileW",{text(cabinet_path),0x80000000ULL,1,0,3,0,0});
        if((source_file&mask)==mask)co_return finish(from_win32());
        const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileSize",{source_file,0}));
        std::vector<std::uint8_t> image;std::uint32_t status=0;
        if(length==0xffffffffU || length<36 || length>(256U<<20))status=failed;
        else{
            const auto buffer=scratch(length),count=scratch(4);
            if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","ReadFile",{source_file,buffer,length,count,0})) || m.load(GuestAddress{count},32)!=length)status=from_win32();
            else{image.resize(length);m.read(GuestAddress{buffer},image);}
        }
        (void)co_await api("kernel32.dll","CloseHandle",{source_file});
        if(status)co_return finish(status);
        if(!cabinet::is_cabinet(image))co_return finish(failed);
        const auto archive=cabinet::parse(image);if(!archive)co_return finish(failed);
        (void)co_await api("kernel32.dll","CreateDirectoryW",{text(directory),0});
        std::map<std::uint16_t,cabinet::Data> folders;
        for(std::size_t index=0;index<archive->files.size();++index){
            const auto& entry=archive->files[index];
            auto relative=entry.attributes&0x80U?utf8_to_utf16_lossy(entry.name):ansi_to_utf16_lossy(entry.name);
            for(auto& c:relative)if(c==u'/')c=u'\\';
            if(!wanted.empty() && std::find(wanted.begin(),wanted.end(),lower(relative))==wanted.end())continue;
            // 不允許離開目的目錄的路徑。
            if(relative.empty() || relative.front()==u'\\' || relative.find(u':')!=relative.npos || relative==u".." || relative.starts_with(u"..\\") || relative.ends_with(u"\\..") || relative.find(u"\\..\\")!=relative.npos){status=failed;break;}
            if(entry.folder>=0xfffdU){status=failed;break;}
            auto found=folders.find(entry.folder);if(found==folders.end())found=folders.emplace(entry.folder,cabinet::folder_data(image,*archive,entry.folder)).first;
            if(found->second.error || std::size_t{entry.offset}+entry.size>found->second.bytes.size()){status=failed;break;}
            auto target=directory;if(target.back()!=u'\\' && target.back()!=u'/')target.push_back(u'\\');
            for(std::size_t at=relative.find(u'\\');at!=relative.npos;at=relative.find(u'\\',at+1))(void)co_await api("kernel32.dll","CreateDirectoryW",{text(target+relative.substr(0,at)),0});
            const auto output=co_await api("kernel32.dll","CreateFileW",{text(target+relative),0x40000000ULL,0,0,2,static_cast<std::uint64_t>(entry.attributes&0x27U),0});
            if((output&mask)==mask){status=from_win32();break;}
            bool written=true;
            if(entry.size){
                const auto buffer=scratch(entry.size),count=scratch(4);
                m.write(GuestAddress{buffer},std::span(found->second.bytes.data()+entry.offset,entry.size));
                written=static_cast<std::uint32_t>(co_await api("kernel32.dll","WriteFile",{output,buffer,entry.size,count,0})) && m.load(GuestAddress{count},32)==entry.size;
                if(!written)status=from_win32();
            }
            if(written){
                const auto times=scratch(16);
                if(static_cast<std::uint32_t>(co_await api("kernel32.dll","DosDateTimeToFileTime",{entry.date,entry.time,times})) &&
                   static_cast<std::uint32_t>(co_await api("kernel32.dll","LocalFileTimeToFileTime",{times,times+8})))(void)co_await api("kernel32.dll","SetFileTime",{output,0,0,times+8});
            }
            (void)co_await api("kernel32.dll","CloseHandle",{output});
            if(!written)break;
        }
        co_return finish(status);
    }
    std::u16string inf,section,source;std::uint64_t window=0,temporary=0;std::uint32_t install_flags=0x7ff;
    if(name.starts_with("RunSetupCommand")){
        // (hWnd, szCmdName, szInfSection, szDir, lpszTitle, HANDLE* phEXE, dwFlags, pvReserved)。RSC_FLAG_INF（1）：安裝 INF 區段，否則執行命令列。
        if(!call(1) || !call(3))co_return finish(e_invalidarg);
        const auto command=string_at(call(1),wide),directory=string_at(call(3),wide);window=call(0);
        if(command.empty())co_return finish(e_invalidarg);
        if(static_cast<std::uint32_t>(call(6))&1U){
            inf=command;if(inf.find_first_of(u"\\/")==inf.npos && !directory.empty())inf=directory+u"\\"+inf;
            section=string_at(call(2),wide);if(section.empty())section=u"DefaultInstall";source=directory;
        }else{
            // 執行檔：phEXE 非 NULL 時交回程序 handle 並回 S_ASYNCHRONOUS（0x401E8），否則等它結束。
            const unsigned startup_size=x86_?68U:104U;const auto startup=scratch(startup_size),process=scratch(4*unit);
            m.store(GuestAddress{startup},32,startup_size);
            if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","CreateProcessW",{0,text(command),0,0,0,0,0,directory.empty()?0:text(directory),startup,process})))co_return finish(from_win32());
            const auto handle=m.load(GuestAddress{process},bits),thread=m.load(GuestAddress{process+unit},bits);
            (void)co_await api("kernel32.dll","CloseHandle",{thread});
            if(call(5)){m.check(GuestAddress{call(5)},unit,Access::Write);m.store(GuestAddress{call(5)},bits,handle);co_return finish(0x401e8U);}
            (void)co_await api("kernel32.dll","WaitForSingleObject",{handle,0xffffffffULL});(void)co_await api("kernel32.dll","CloseHandle",{handle});
            co_return finish(0);
        }
    }else if(name.starts_with("ExecuteCab")){
        // (hwnd, CABINFO*｛pszCab, pszInf, pszSection, szSrcPath[MAX_PATH], dwFlags｝, pReserved)：指定 CAB 時先把 INF 解到來源路徑，再安裝指定區段（省略時為 DefaultInstall）。
        // 限制：dwFlags 不解讀；INF 區段要複製的其他檔案不會自動從 CAB 取出（只解出 INF 本身）。
        if(!call(1))co_return finish(e_invalidarg);const auto pointer=[&](unsigned index){return m.load(GuestAddress{call(1)+index*unit},bits);};
        window=call(0);const auto cabinet_name=string_at(pointer(0),wide);inf=string_at(pointer(1),wide);section=string_at(pointer(2),wide);source=string_at(call(1)+3*unit,wide);
        if(inf.empty())co_return finish(e_invalidarg);if(section.empty())section=u"DefaultInstall";
        if(!cabinet_name.empty()){
            if(source.empty())co_return finish(e_invalidarg);
            const auto status=static_cast<std::uint32_t>(co_await api("advpack.dll","ExtractFilesW",{text(cabinet_name),text(source),0,text(inf),0,0}));
            if(status)co_return finish(status);
        }
        if(inf.find_first_of(u"\\/")==inf.npos && !source.empty())inf=source+(source.back()==u'\\'?u"":u"\\")+inf;
    }else if(name.starts_with("LaunchINFSection")){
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
