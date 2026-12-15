// shell32 的 RestartDialog／RestartDialogEx、PickIconDlg、SHDoDragDrop、SignalFileOpen、SHLimitInputEdit、SHFindFiles（由 windows_shell.cpp 的
// invoke_shell 引入）。
// - RestartDialog(Ex)：MessageBoxW（MB_YESNO｜MB_ICONQUESTION）詢問；回答「是」時啟用 SeShutdownPrivilege 後以 ExitWindowsEx(dwReturn, 原因) 執行，
//   回傳 IDYES／IDNO。關機政策沿用 ExitWindowsEx（目前只接受立即強制關機，其餘回失敗）。
// - PickIconDlg：與 ShellAbout 相同由主機產生對話範本；檔案路徑編輯框、瀏覽（GetOpenFileNameW）、大圖示清單檢視（ExtractIconExW＋ImageList＋
//   LVM_INSERTITEMW）。路徑先 ExpandEnvironmentStringsW 展開再載入；檔案沒有圖示時提示並改用 shell32.dll（再沒有則用內建圖示庫）。
//   按「確定」時路徑若已修改，先載入新檔案的圖示（與 Windows 相同不關閉）；雙按圖示等同確定。寫回使用者輸入的（未展開）路徑與索引。
// - SHDoDragDrop：沒有指定 IDropSource 時建立預設來源（Esc 或左右鍵同時按下取消、按鍵都放開即放下、使用預設游標），再交給既有 DoDragDrop。
//   沒有 Windows 以 IDragSourceHelper 自動產生的拖曳影像。
// - SignalFileOpen：檔案系統 PIDL 交給 SHAddToRecentDocs(SHARD_PIDL)。
// - SHLimitInputEdit：以 IItemNameLimits 取得有效／無效字元與長度上限（引擎 Shell 資料夾為檔案系統規則：\ / : * ? " < > |、255 字元），
//   SetWindowSubclass 過濾 WM_CHAR（MessageBeep＋EM_SHOWBALLOONTIP）；WM_PASTE 與 Ctrl+V 先過濾剪貼簿文字再以 EM_REPLACESEL 插入；
//   原生 Edit 的鍵入在 pump_gui 套用前過濾（windows_gui.cpp）；WM_NCDESTROY 移除。
// - SHFindFiles：以 ShellExecuteW 開啟 search-ms:（指定資料夾時 crumb=location:<路徑>），沒有處理程式時回 FALSE。pidlSaveFile 依官方文件
//   （Windows Vista 起不使用、應為 NULL）忽略，不會當成開啟目標。
if(service.symbol=="RestartDialog" || service.symbol=="RestartDialogEx" || service.symbol=="PickIconDlg" || service.symbol=="SHDoDragDrop" ||
   service.symbol=="SignalFileOpen" || service.symbol=="SHLimitInputEdit" || service.symbol=="SHFindFiles" || service.family=="internal-shell-pick-icon" ||
   service.family=="internal-shell-limit-input" || service.family=="internal-shell-drop-source"){
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto done=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    static constexpr std::array<std::uint8_t,16> unknown_iid{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    static constexpr std::array<std::uint8_t,16> drop_source_iid{0x21,0x01,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    static constexpr std::array<std::uint8_t,16> item_name_limits_iid{0xf1,0xd7,0xf0,0x1d,0x67,0xb2,0x28,0x4d,0x8b,0x10,0x12,0xe2,0x32,0x02,0xa5,0xc4};
    static constexpr std::uint32_t limit_subclass_id=0x534c4945U; // SHLimitInputEdit 的 uIdSubclass
    // ── 預設 IDropSource：同步方法 ──
    if(service.family=="internal-shell-drop-source"){
        const auto object=arg(0);const auto found=shell_drop_sources_.find(object);
        if(found==shell_drop_sources_.end())return done(0x8000ffffU);
        if(symbol=="QueryInterface"){
            if(!arg(2))return done(0x80004003U);memory.store(GuestAddress{arg(2)},bits,0);if(!arg(1))return done(0x80070057U);
            std::array<std::uint8_t,16> iid{};memory.read(GuestAddress{arg(1)},iid);
            if(iid!=unknown_iid && iid!=drop_source_iid)return done(0x80004002U);
            ++found->second;memory.store(GuestAddress{arg(2)},bits,object);return done(0);
        }
        if(symbol=="AddRef")return done(++found->second);
        if(symbol=="Release"){
            const auto left=--found->second;if(!left){shell_drop_sources_.erase(found);(void)free_heap(memory,object,state);}
            return done(left);
        }
        if(symbol=="QueryContinueDrag"){
            const auto keys=static_cast<std::uint32_t>(arg(2));
            if(static_cast<std::uint32_t>(arg(1)) || (keys&3U)==3U)return done(0x00040101U); // DRAGDROP_S_CANCEL
            if(!(keys&0x13U))return done(0x00040100U); // MK_LBUTTON｜MK_RBUTTON｜MK_MBUTTON 都已放開：DRAGDROP_S_DROP
            return done(0);
        }
        return done(0x00040102U); // GiveFeedback：DRAGDROP_S_USEDEFAULTCURSORS
    }
    if(symbol=="SHDoDragDrop"){
        // (hwnd, pdtobj, pdsrc, dwOKEffects, pdwEffect)
        if(!arg(1))return done(0x80070057U);
        return nested_continuation(state,memory,"ShellDoDragDrop",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            auto source=call(2);bool own=false;
            if(!source){
                try{
                    if(!shell_drop_source_vtable_){
                        static constexpr std::array<std::string_view,5> methods{"QueryInterface","AddRef","Release","QueryContinueDrag","GiveFeedback"};
                        const auto table=runtime_allocate(m,{},methods.size()*size);
                        if(table){for(std::size_t i=0;i<methods.size();++i)m.store(GuestAddress{table+i*size},width,resolve("internal-shell-drop-source",methods[i]).value);shell_drop_source_vtable_=table;}
                    }
                    if(shell_drop_source_vtable_ && shell_drop_sources_.size()<4096)source=allocate_heap(m,size);
                }catch(const std::bad_alloc&){source=0;}
                if(!source)co_return finish(0x8007000eU);
                m.store(GuestAddress{source},width,shell_drop_source_vtable_);shell_drop_sources_.emplace(source,1U);own=true;
            }
            GuestScratch scratch(*this,m,s);const auto effect=call(4)?call(4):scratch.allocate(4);
            std::uint32_t result=0x8007000eU;
            if(effect){
                if(!call(4))m.store(GuestAddress{effect},32,0);
                result=co_await service_callback::call(resolve("ole32.dll","DoDragDrop").value,{call(1),source,static_cast<std::uint32_t>(call(3)),effect});
            }
            if(own)(void)co_await service_callback::call(m.load(GuestAddress{m.load(GuestAddress{source},width)+2*size},width),{source}); // Release
            co_return finish(result);
        });
    }
    if(symbol=="RestartDialog" || symbol=="RestartDialogEx"){
        // (hwnd, pszPrompt, dwReturn[, dwReasonCode])：dwReturn 為 EWX_* 旗標。
        return nested_continuation(state,memory,"ShellRestartDialog",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto flags=static_cast<std::uint32_t>(call(2));const auto reason=service.symbol=="RestartDialogEx"?static_cast<std::uint32_t>(call(3)):0U;
            const bool shutdown=(flags&9U) && !(flags&2U); // EWX_SHUTDOWN／EWX_POWEROFF，且不是 EWX_REBOOT
            auto text=call(1)?read_utf16(m,GuestAddress{call(1)},4096):std::u16string{};
            if(text.empty())text=shutdown?u"必須關閉電腦，新的設定才會生效。":u"必須重新啟動電腦，新的設定才會生效。";
            if(text.back()!=u'\n' && text.back()!=u' ')text+=u"\n\n";
            text+=shutdown?u"要立即關閉電腦嗎？":u"要立即重新啟動電腦嗎？";
            GuestScratch scratch(*this,m,s);const auto body=scratch.text(text),title=scratch.text(u"系統設定變更");
            if(!body || !title)co_return finish(7); // IDNO
            const auto owner=call(0) && gui_.windows.contains(call(0))?call(0):0;
            const auto answer=co_await service_callback::call(resolve("user32.dll","MessageBoxW").value,{owner,body,title,0x24}); // MB_YESNO｜MB_ICONQUESTION
            if(answer==6){
                const auto previous=scratch.allocate(4);std::uint32_t adjusted=1;
                if(previous){m.store(GuestAddress{previous},32,0);adjusted=static_cast<std::uint32_t>(nested_service(s,m,"ntdll.dll","RtlAdjustPrivilege",{19,1,0,previous}));} // SE_SHUTDOWN_PRIVILEGE
                (void)co_await service_callback::call(resolve("user32.dll","ExitWindowsEx").value,{flags,reason});
                // 與 Windows 相同：ExitWindowsEx 之後還原原本的特權狀態（只在本函式確實由停用改為啟用時）。
                if(previous && !adjusted && !(m.load(GuestAddress{previous},8)&0xffU))(void)nested_service(s,m,"ntdll.dll","RtlAdjustPrivilege",{19,0,0,previous});
            }
            co_return finish(answer==6?6U:7U);
        });
    }
    if(symbol=="SignalFileOpen"){
        if(!arg(0))return done(0);
        return nested_continuation(state,memory,"ShellSignalFileOpen",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            GuestScratch scratch(*this,m,s);const auto buffer=scratch.allocate(1040);if(!buffer)co_return finish(0);
            m.store(GuestAddress{buffer},16,0);
            if(!co_await service_callback::call(resolve("shell32.dll","SHGetPathFromIDListW").value,{call(0),buffer}))co_return finish(0); // 只記錄檔案系統項目
            (void)co_await service_callback::call(resolve("shell32.dll","SHAddToRecentDocs").value,{1,call(0)}); // SHARD_PIDL
            co_return finish(1);
        });
    }
    if(symbol=="SHFindFiles"){
        // (pidlFolder, pidlSaveFile)
        return nested_continuation(state,memory,"ShellFindFiles",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            GuestScratch scratch(*this,m,s);const auto buffer=scratch.allocate(1040);if(!buffer)co_return finish(0);
            const auto path_of=[&](std::uint64_t pidl)->service_callback::Task<std::u16string>{
                m.store(GuestAddress{buffer},16,0);
                if(!co_await service_callback::call(resolve("shell32.dll","SHGetPathFromIDListW").value,{pidl,buffer}))co_return std::u16string{};
                co_return read_utf16(m,GuestAddress{buffer},519);};
            std::u16string target=u"search-ms:";
            if(call(0)){ // pidlSaveFile（call(1)）不使用
                // crumb=location:<路徑>：路徑以 UTF-8 百分比編碼（保留 A-Z a-z 0-9 - _ . ~）。
                const auto folder=co_await path_of(call(0));
                if(!folder.empty()){
                    std::string encoded;
                    for(const auto byte:utf16_to_utf8(folder)){
                        const auto c=static_cast<unsigned char>(byte);
                        if(std::isalnum(c) || c=='-' || c=='_' || c=='.' || c=='~')encoded+=static_cast<char>(c);
                        else{constexpr char digits[]="0123456789ABCDEF";encoded+='%';encoded+=digits[c>>4];encoded+=digits[c&15];}
                    }
                    target+=u"crumb=location:"+utf8_to_utf16(encoded);
                }
            }
            const auto file=scratch.text(target),verb=scratch.text(u"open");if(!file || !verb)co_return finish(0);
            const auto result=co_await service_callback::call_value(resolve("shell32.dll","ShellExecuteW").value,{0,verb,file,0,0,1});
            co_return finish((x86_?result&UINT32_MAX:result)>32?1U:0U);
        });
    }
    if(symbol=="SHLimitInputEdit"){
        // (hwndEdit, psf)
        const auto window=arg(0);const auto found=gui_.windows.find(window);
        if(found==gui_.windows.end() || gui_control_class(found->second)!=u"edit" || !arg(1))return done(0x80070057U);
        return nested_continuation(state,memory,"ShellLimitInput",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto load=[&](std::uint64_t at){auto value=m.load(GuestAddress{at},width);return x86_?value&UINT32_MAX:value;};
            const auto method=[&](std::uint64_t object,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{object},width)+index*size},width);};
            const auto window=call(0),folder=call(1);std::u16string valid,invalid;std::int32_t maximum=0;
            if(gui_.shell_folders.contains(folder)){invalid=u"\\/:*?\"<>|";maximum=255;} // 引擎 Shell 資料夾：檔案系統名稱規則
            else{
                GuestScratch scratch(*this,m,s);const auto iid=scratch.allocate(16),slot=scratch.allocate(8),first=scratch.allocate(8),second=scratch.allocate(8),length=scratch.allocate(4),empty=scratch.text(u"");
                if(!iid || !slot || !first || !second || !length || !empty)co_return finish(0x8007000eU);
                m.write(GuestAddress{iid},item_name_limits_iid);m.store(GuestAddress{slot},width,0);
                const auto status=co_await service_callback::call(method(folder,0),{folder,iid,slot});
                if(status&0x80000000U)co_return finish(status);
                const auto limits=load(slot);if(!limits)co_return finish(0x80004002U);
                m.store(GuestAddress{first},width,0);m.store(GuestAddress{second},width,0);
                if(!(co_await service_callback::call(method(limits,3),{limits,first,second})&0x80000000U)){ // GetValidCharacters
                    for(const auto [cell,out]:{std::pair{first,&valid},std::pair{second,&invalid}})if(const auto text=load(cell)){
                        *out=read_utf16(m,GuestAddress{text},4096);(void)co_await service_callback::call(resolve("ole32.dll","CoTaskMemFree").value,{text});}
                }
                m.store(GuestAddress{length},32,0);
                if(!(co_await service_callback::call(method(limits,4),{limits,empty,length})&0x80000000U))maximum=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(m.load(GuestAddress{length},32))); // GetMaxLength
                (void)co_await service_callback::call(method(limits,2),{limits});
            }
            if(!gui_.windows.contains(window))co_return finish(0x80070057U);
            const auto proc=resolve("internal-shell-limit-input","SubclassProc").value;
            if(!valid.empty() || !invalid.empty()){
                if(!shell_limit_inputs_.contains(window) && shell_limit_inputs_.size()>=4096)co_return finish(0x8007000eU);
                shell_limit_inputs_[window]=ShellLimitInput{valid,invalid};
                if(!co_await service_callback::call(resolve("comctl32.dll","SetWindowSubclass").value,{window,proc,limit_subclass_id,0})){
                    shell_limit_inputs_.erase(window);co_return finish(0x80004005U);}
            }
            if(maximum>0)(void)co_await service_callback::call(resolve("user32.dll","SendMessageW").value,{window,0xc5,static_cast<std::uint32_t>(maximum),0}); // EM_LIMITTEXT
            co_return finish(0);
        });
    }
    if(service.family=="internal-shell-limit-input"){
        // SUBCLASSPROC(hWnd, uMsg, wParam, lParam, uIdSubclass, dwRefData)
        return nested_continuation(state,memory,"ShellLimitInputProc",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto window=call(0);const auto message=static_cast<std::uint32_t>(call(1));const auto wparam=call(2),lparam=call(3);
            const auto api=[&](std::string_view dll,std::string_view name){return resolve(dll,name).value;};
            const auto forward=[&]()->service_callback::Task<std::uint64_t>{co_return co_await service_callback::call_value(api("comctl32.dll","DefSubclassProc"),{window,message,wparam,lparam});};
            if(message==0x82){ // WM_NCDESTROY
                shell_limit_inputs_.erase(window);
                (void)co_await service_callback::call(api("comctl32.dll","RemoveWindowSubclass"),{window,resolve("internal-shell-limit-input","SubclassProc").value,limit_subclass_id});
                co_return finish(co_await forward());
            }
            const auto found=shell_limit_inputs_.find(window);if(found==shell_limit_inputs_.end() || (message!=0x102 && message!=0x302))co_return finish(co_await forward());
            const auto rule=found->second;
            const auto allowed=[&](char16_t c){
                if(c<0x20)return true; // 控制字元（退格、Ctrl 組合）照常處理
                if(!rule.invalid.empty() && rule.invalid.find(c)!=std::u16string::npos)return false;
                return rule.valid.empty() || rule.valid.find(c)!=std::u16string::npos;};
            const auto reject=[&]()->service_callback::Task<std::uint32_t>{
                (void)co_await service_callback::call(api("user32.dll","MessageBeep"),{0});
                // EDITBALLOONTIP｛cbStruct, pszTitle, pszText, ttiIcon｝（x86 16／x64 32 位元組），TTI_ERROR 3。
                std::u16string listed;for(const auto c:rule.invalid.empty()?rule.valid:rule.invalid){if(!listed.empty())listed+=u' ';listed+=c;}
                const auto text=(rule.invalid.empty()?u"這裡只能輸入下列字元：\n":u"名稱不能包含下列任何字元：\n")+listed.substr(0,512);
                GuestScratch scratch(*this,m,s);const unsigned bytes=x86_?16U:32U;const auto tip=scratch.allocate(bytes),title=scratch.text(u"無法使用這個字元"),body=scratch.text(text);
                if(tip && title && body){
                    m.fill(GuestAddress{tip},0,bytes);m.store(GuestAddress{tip},32,bytes);const auto width=static_cast<std::uint8_t>(size*8);m.store(GuestAddress{tip+size},width,title);m.store(GuestAddress{tip+2*size},width,body);
                    m.store(GuestAddress{tip+3*size},32,3);
                    (void)co_await service_callback::call(api("user32.dll","SendMessageW"),{window,0x1503,0,tip}); // EM_SHOWBALLOONTIP
                }
                co_return 0;};
            const bool paste_key=message==0x102 && (wparam&0xffffU)==0x16; // Ctrl+V：引擎 Edit 收到後直接貼上、不另送 WM_PASTE
            if(message==0x102 && !paste_key){ // WM_CHAR
                if(allowed(static_cast<char16_t>(wparam&0xffffU)))co_return finish(co_await forward());
                (void)co_await reject();co_return finish(0);
            }
            // WM_PASTE／Ctrl+V：先讀剪貼簿的 CF_UNICODETEXT 並移除不允許的字元，再以 EM_REPLACESEL 取代選取範圍；原訊息不轉送。
            // 既有文字不動，游標停在插入內容之後，修改旗標與復原照常；單行 Edit 只取第一行，唯讀 Edit 不貼上。
            std::uint32_t style=0;
            if(const auto edit=gui_.windows.find(window);edit!=gui_.windows.end())style=edit->second.style;else co_return finish(0);
            if(style&0x800U)co_return finish(0); // ES_READONLY
            std::u16string text;
            if(co_await service_callback::call(api("user32.dll","OpenClipboard"),{window})){
                auto handle=co_await service_callback::call_value(api("user32.dll","GetClipboardData"),{13});if(x86_)handle&=UINT32_MAX; // CF_UNICODETEXT
                if(handle){
                    auto bytes=co_await service_callback::call_value(api("kernel32.dll","GlobalSize"),{handle});if(x86_)bytes&=UINT32_MAX;
                    auto data=co_await service_callback::call_value(api("kernel32.dll","GlobalLock"),{handle});if(x86_)data&=UINT32_MAX;
                    if(data){
                        text=read_utf16(m,GuestAddress{data},static_cast<std::size_t>(std::min<std::uint64_t>(bytes/2,UINT64_C(1)<<20)));
                        (void)co_await service_callback::call(api("kernel32.dll","GlobalUnlock"),{handle});
                    }
                }
                (void)co_await service_callback::call(api("user32.dll","CloseClipboard"),{});
            }
            if(!(style&4U)){const auto line_end=text.find_first_of(u"\r\n");if(line_end!=std::u16string::npos)text.resize(line_end);} // ES_MULTILINE 以外
            std::u16string kept;for(const auto c:text)if(allowed(c))kept+=c;
            if(!kept.empty()){
                GuestScratch scratch(*this,m,s);
                if(const auto value=scratch.text(kept))(void)co_await service_callback::call(api("user32.dll","SendMessageW"),{window,0xc2,1,value}); // EM_REPLACESEL(fCanUndo)
            }
            if(kept.size()!=text.size())(void)co_await reject();
            co_return finish(0);
        });
    }
    if(service.family=="internal-shell-pick-icon"){
        // 對話程序 (hwnd, uMsg, wParam, lParam)：只有下列訊息需要續行。
        const auto window=arg(0);const auto message=static_cast<std::uint32_t>(arg(1));
        if(message==2){ // WM_DESTROY：釋放圖示清單（清單檢視為 LVS_SHAREIMAGELISTS，不會自行銷毀）
            for(auto& [id,pick]:shell_pick_icons_)if(pick.window==window){
                pick.window=0;if(pick.image_list){(void)nested_service(state,memory,"comctl32.dll","ImageList_Destroy",{pick.image_list});pick.image_list=0;}}
            return done(0);
        }
        if(message==0x111){const auto id=arg(2)&0xffffU;if((arg(2)>>16)&0xffffU || (id!=1 && id!=2 && id!=0x3102))return done(0);} // BN_CLICKED
        else if(message==0x4e){
            if(!arg(3))return done(0);
            const auto from=memory.load(GuestAddress{arg(3)+unit},bits),code=memory.load(GuestAddress{arg(3)+2*unit},32);
            if((from&0xffffU)!=0x3103 || static_cast<std::uint32_t>(code)!=0xfffffffdU)return done(0); // 清單檢視的 NM_DBLCLK
        }else if(message!=0x110 && message!=0x10)return done(0);
        return nested_continuation(state,memory,"ShellPickIconProc",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            const auto window=call(0);const auto message=static_cast<std::uint32_t>(call(1));
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto api=[&](std::string_view dll,std::string_view name){return resolve(dll,name).value;};
            const auto pick_of=[&]()->ShellPickIcon*{for(auto& [id,pick]:shell_pick_icons_)if(pick.window==window)return &pick;return nullptr;};
            const auto send=[&](std::uint32_t message_id,std::uint64_t wparam,std::uint64_t lparam)->service_callback::Task<std::uint64_t>{
                co_return co_await service_callback::call_value(api("user32.dll","SendDlgItemMessageW"),{window,0x3103,message_id,wparam,lparam});};
            const auto notice=[&](std::u16string text)->service_callback::Task<std::uint32_t>{
                GuestScratch scratch(*this,m,s);const auto body=scratch.text(text),title=scratch.text(u"變更圖示");
                if(body && title)(void)co_await service_callback::call(api("user32.dll","MessageBoxW"),{window,body,title,0x30}); // MB_ICONWARNING
                co_return 0;};
            const auto set_path=[&](const std::u16string& text)->service_callback::Task<std::uint32_t>{
                GuestScratch scratch(*this,m,s);const auto value=scratch.text(text);
                if(value)(void)co_await service_callback::call(api("user32.dll","SetDlgItemTextW"),{window,0x3101,value});co_return 0;};
            // 載入 text 指定檔案的全部圖示（最多 1024 個）並選取 select；回傳圖示數。
            const auto load=[&](std::u16string text,std::int32_t select)->service_callback::Task<std::uint32_t>{
                GuestScratch scratch(*this,m,s);const auto source=scratch.text(text),expanded=scratch.allocate(65536),icon=scratch.allocate(8),item=scratch.allocate(88);
                if(!source || !expanded || !icon || !item)co_return 0;
                const auto chars=static_cast<std::uint32_t>(nested_service(s,m,"kernel32.dll","ExpandEnvironmentStringsW",{source,expanded,32767}));
                const auto path=chars && chars<=32767?read_utf16(m,GuestAddress{expanded},32767):text;const auto file=scratch.text(path);if(!file)co_return 0;
                auto count=static_cast<std::uint32_t>(nested_service(s,m,"shell32.dll","ExtractIconExW",{file,UINT32_MAX,0,0,0}));
                if(count==UINT32_MAX)count=0;count=std::min<std::uint32_t>(count,1024);
                const auto metric=[&](unsigned index){const auto value=static_cast<std::uint32_t>(nested_service(s,m,"user32.dll","GetSystemMetrics",{index}));return value?value:32U;};
                auto list=nested_service(s,m,"comctl32.dll","ImageList_Create",{metric(11),metric(12),0x21,std::max<std::uint32_t>(count,1),0});if(x86_)list&=UINT32_MAX; // ILC_COLOR32｜ILC_MASK
                (void)co_await send(0x1009,0,0); // LVM_DELETEALLITEMS
                (void)co_await send(0x1003,0,list); // LVM_SETIMAGELIST(LVSIL_NORMAL)
                auto* pick=pick_of();
                if(!pick){if(list)(void)nested_service(s,m,"comctl32.dll","ImageList_Destroy",{list});co_return 0;}
                if(pick->image_list && pick->image_list!=list)(void)nested_service(s,m,"comctl32.dll","ImageList_Destroy",{pick->image_list});
                pick->image_list=list;pick->loaded=text;
                for(std::uint32_t i=0;i<count && list;++i){
                    m.store(GuestAddress{icon},width,0);std::int32_t image=-2; // I_IMAGENONE
                    const auto got=static_cast<std::uint32_t>(nested_service(s,m,"shell32.dll","ExtractIconExW",{file,i,icon,0,1}));
                    auto handle=m.load(GuestAddress{icon},width);if(x86_)handle&=UINT32_MAX;
                    if(got && got!=UINT32_MAX && handle){
                        image=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(nested_service(s,m,"comctl32.dll","ImageList_ReplaceIcon",{list,UINT32_MAX,handle})));
                        (void)nested_service(s,m,"user32.dll","DestroyIcon",{handle});
                    }
                    // LVITEMW：mask LVIF_IMAGE（2）、iItem 4、iImage（x86 28／x64 36）。
                    m.fill(GuestAddress{item},0,88);m.store(GuestAddress{item},32,2);m.store(GuestAddress{item+4},32,i);m.store(GuestAddress{item+(x86_?28:36)},32,static_cast<std::uint32_t>(image));
                    if(static_cast<std::int32_t>(co_await send(0x104d,0,item))<0)break; // LVM_INSERTITEMW
                    if(!pick_of())co_return 0;
                }
                if(count){
                    // 負值是負的資源 ID（例如 shell32.dll,-153）：換算成清單位置，規則與 ExtractIconExW 相同；內建圖示庫為 -(0x4000＋識別碼)。
                    std::uint32_t chosen=0;
                    if(select>=0){if(static_cast<std::uint32_t>(select)<count)chosen=static_cast<std::uint32_t>(select);}
                    else{
                        std::size_t at=SIZE_MAX;
                        if(is_stock_icon_path(path)){
                            const auto ids=stock_icon_ids();const auto resource=-static_cast<std::int64_t>(select);
                            if(resource>=0x4000 && resource<=INT64_C(0x4000)+UINT32_MAX)
                                at=static_cast<std::size_t>(std::find(ids.begin(),ids.end(),static_cast<std::uint32_t>(resource-0x4000))-ids.begin());
                        }else{
                            // 路徑不是合法 UTF-16 或檔案格式不合法時維持第一個（catch 內不 co_await）。
                            try{if(const auto snapshot=filesystem_.open(utf16_to_utf8(path));!snapshot.error && snapshot.bytes)at=IconSource(*snapshot.bytes).index(select);}
                            catch(const std::invalid_argument&){}
                        }
                        if(at<count)chosen=static_cast<std::uint32_t>(at);
                    }
                    m.fill(GuestAddress{item},0,88);m.store(GuestAddress{item+12},32,3);m.store(GuestAddress{item+16},32,3); // LVIS_SELECTED｜LVIS_FOCUSED
                    (void)co_await send(0x102b,chosen,item); // LVM_SETITEMSTATE
                    (void)co_await send(0x1013,chosen,0); // LVM_ENSUREVISIBLE
                }
                co_return count;};
            // 載入失敗時依序退回 shell32.dll 與內建圖示庫。
            const auto load_or_fallback=[&](std::u16string text,std::int32_t select)->service_callback::Task<std::uint32_t>{
                if(const auto count=co_await load(text,select))co_return count;
                (void)co_await notice(u"檔案「"+text+u"」不含圖示。\n\n請從清單中選取圖示，或指定其他檔案。");
                for(const auto& fallback:{std::u16string(u"%SystemRoot%\\System32\\shell32.dll"),std::u16string(stock_icon_path)}){
                    if(fallback==text)continue;(void)co_await set_path(fallback);
                    if(const auto count=co_await load(fallback,0))co_return count;
                }
                co_return 0;};
            const auto end=[&](std::uint32_t result)->service_callback::Task<std::uint32_t>{
                (void)co_await service_callback::call(api("user32.dll","EndDialog"),{window,result});co_return 0;};
            if(message==0x110){
                const auto found=shell_pick_icons_.find(call(3));if(found==shell_pick_icons_.end())co_return finish(1);
                found->second.window=window;const auto path=found->second.path;const auto index=found->second.index;
                (void)co_await set_path(path);
                (void)co_await service_callback::call(api("user32.dll","SendDlgItemMessageW"),{window,0x3101,0xc5,32767,0}); // EM_LIMITTEXT
                (void)co_await load_or_fallback(path,index);
                co_return finish(1);
            }
            if(message==0x10 || (message==0x111 && (call(2)&0xffffU)==2)){(void)co_await end(0);co_return finish(1);} // WM_CLOSE／IDCANCEL
            if(message==0x111 && (call(2)&0xffffU)==0x3102){
                // 瀏覽：OPENFILENAMEW（x86 88／x64 152 位元組）。
                GuestScratch scratch(*this,m,s);const unsigned bytes=x86_?88U:152U;
                std::u16string filter=u"圖示檔案";filter+=u'\0';filter+=u"*.ico;*.exe;*.dll";filter+=u'\0';filter+=u"程式";filter+=u'\0';filter+=u"*.exe";filter+=u'\0';
                filter+=u"程式庫";filter+=u'\0';filter+=u"*.dll";filter+=u'\0';filter+=u"圖示";filter+=u'\0';filter+=u"*.ico";filter+=u'\0';
                filter+=u"所有檔案";filter+=u'\0';filter+=u"*.*";filter+=u'\0';filter+=u'\0';
                const auto filter_bytes=utf16_bytes(filter);
                const auto info=scratch.allocate(bytes),file=scratch.allocate(2048),filters=scratch.allocate(filter_bytes.size()),title=scratch.text(u"變更圖示");
                if(!info || !file || !filters || !title)co_return finish(1);
                m.fill(GuestAddress{info},0,bytes);m.fill(GuestAddress{file},0,2048);m.write(GuestAddress{filters},filter_bytes);
                m.store(GuestAddress{info},32,bytes);m.store(GuestAddress{info+size},width,window);m.store(GuestAddress{info+3*size},width,filters);
                m.store(GuestAddress{info+(x86_?24:44)},32,1);m.store(GuestAddress{info+(x86_?28:48)},width,file);m.store(GuestAddress{info+(x86_?32:56)},32,1024);
                m.store(GuestAddress{info+(x86_?48:88)},width,title);m.store(GuestAddress{info+(x86_?52:96)},32,0x02081804U); // OFN_DONTADDTORECENT｜EXPLORER｜FILEMUSTEXIST｜PATHMUSTEXIST｜HIDEREADONLY
                if(!co_await service_callback::call(api("comdlg32.dll","GetOpenFileNameW"),{info}))co_return finish(1);
                const auto chosen=read_utf16(m,GuestAddress{file},1023);if(chosen.empty())co_return finish(1);
                (void)co_await set_path(chosen);(void)co_await load_or_fallback(chosen,0);
                co_return finish(1);
            }
            // 確定或雙按圖示：路徑已修改時先載入新檔案。
            auto* pick=pick_of();if(!pick)co_return finish(1);
            std::u16string current;
            {
                GuestScratch scratch(*this,m,s);const auto buffer=scratch.allocate(65536);if(!buffer)co_return finish(1);
                m.store(GuestAddress{buffer},16,0);(void)co_await service_callback::call(api("user32.dll","GetDlgItemTextW"),{window,0x3101,buffer,32768});
                current=read_utf16(m,GuestAddress{buffer},32767);
                while(!current.empty() && current.front()==u' ')current.erase(0,1);while(!current.empty() && current.back()==u' ')current.pop_back();
            }
            pick=pick_of();if(!pick)co_return finish(1);
            if(current!=pick->loaded){
                if(current.empty())co_return finish(1);
                (void)co_await load_or_fallback(current,0);co_return finish(1);
            }
            const auto selected=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(co_await send(0x100c,x86_?UINT32_MAX:UINT64_MAX,2))); // LVM_GETNEXTITEM(-1, LVNI_SELECTED)
            if(selected<0){(void)co_await service_callback::call(api("user32.dll","MessageBeep"),{0});co_return finish(1);}
            pick=pick_of();if(!pick)co_return finish(1);
            pick->result_path=current;pick->index=selected;pick->accepted=true;
            (void)co_await end(1);co_return finish(1);
        });
    }
    if(symbol=="PickIconDlg"){
        // (hwnd, pszIconPath, cchIconPath, piIconIndex)：確定時回 1 並寫回路徑與索引，取消回 0。
        if(!arg(1) || !static_cast<std::uint32_t>(arg(2)))return done(0);
        return nested_continuation(state,memory,"ShellPickIcon",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto capacity=std::min<std::uint32_t>(static_cast<std::uint32_t>(call(2)),32768);
            auto path=read_utf16(m,GuestAddress{call(1)},capacity-1);if(path.empty())path=u"%SystemRoot%\\System32\\shell32.dll";
            const auto index=call(3)?std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(m.load(GuestAddress{call(3)},32))):0;
            if(shell_pick_icons_.size()>=64)co_return finish(0);
            const auto id=next_shell_pick_icon_++;shell_pick_icons_.emplace(id,ShellPickIcon{path,{},{},index});
            // 對話範本：WS_POPUP｜WS_VISIBLE｜WS_CAPTION｜WS_SYSMENU｜DS_MODALFRAME｜DS_SETFONT，9 點 Segoe UI，250×180 DLU。
            std::vector<std::uint8_t> items;unsigned count=0;
            const auto put=[](std::vector<std::uint8_t>& out,std::uint32_t value,unsigned bytes){for(unsigned i=0;i<bytes;++i)out.push_back(static_cast<std::uint8_t>(value>>(8*i)));};
            const auto string=[&](std::vector<std::uint8_t>& out,std::u16string_view value){for(const auto c:value)put(out,c,2);put(out,0,2);};
            const auto item=[&](std::uint32_t control,unsigned atom,std::u16string_view class_name,std::u16string_view label,unsigned x,unsigned y,unsigned w,unsigned h,std::uint32_t style){
                while(items.size()%4)items.push_back(0);put(items,0x50000000U|style,4);put(items,0,4);put(items,x,2);put(items,y,2);put(items,w,2);put(items,h,2);put(items,control,2);
                if(class_name.empty()){put(items,0xffff,2);put(items,atom,2);}else string(items,class_name);
                string(items,label);put(items,0,2);++count;};
            item(0xffff,0x82,{},u"在此檔案中尋找圖示(&L)：",7,7,236,8,0);
            item(0x3101,0x81,{},u"",7,18,180,13,0x00810080U); // WS_BORDER｜WS_TABSTOP｜ES_AUTOHSCROLL
            item(0x3102,0x80,{},u"瀏覽(&B)...",193,17,50,14,0x10000U);
            item(0xffff,0x82,{},u"從以下清單選取圖示(&S)：",7,37,236,8,0);
            item(0x3103,0,u"SysListView32",u"",7,48,236,104,0x0081014CU); // WS_BORDER｜WS_TABSTOP｜LVS_ICON｜SINGLESEL｜SHOWSELALWAYS｜SHAREIMAGELISTS｜AUTOARRANGE
            item(1,0x80,{},u"確定",139,159,50,14,0x10001U); // BS_DEFPUSHBUTTON
            item(2,0x80,{},u"取消",193,159,50,14,0x10000U);
            std::vector<std::uint8_t> bytes;put(bytes,0x90c800c0U,4);put(bytes,0,4);put(bytes,count,2);put(bytes,0,2);put(bytes,0,2);put(bytes,250,2);put(bytes,180,2);put(bytes,0,2);put(bytes,0,2);
            string(bytes,u"變更圖示");put(bytes,9,2);string(bytes,u"Segoe UI");
            while(bytes.size()%4)bytes.push_back(0);bytes.insert(bytes.end(),items.begin(),items.end());
            GuestScratch scratch(*this,m,s);const auto source=scratch.allocate(bytes.size());
            std::uint32_t result=UINT32_MAX;
            if(source){
                m.write(GuestAddress{source},bytes);const auto owner=call(0) && gui_.windows.contains(call(0))?call(0):0;
                result=co_await service_callback::call(resolve("user32.dll","DialogBoxIndirectParamW").value,{0,source,owner,resolve("internal-shell-pick-icon","DialogProc").value,id});
            }
            ShellPickIcon pick;if(const auto found=shell_pick_icons_.find(id);found!=shell_pick_icons_.end()){pick=std::move(found->second);shell_pick_icons_.erase(found);}
            if(pick.image_list)(void)nested_service(s,m,"comctl32.dll","ImageList_Destroy",{pick.image_list});
            if(result!=1 || !pick.accepted)co_return finish(0);
            auto out=pick.result_path;if(out.size()>=capacity)out.resize(capacity-1); // utf16_bytes 已含結尾 NUL
            m.write(GuestAddress{call(1)},utf16_bytes(out));if(call(3))m.store(GuestAddress{call(3)},32,static_cast<std::uint32_t>(pick.index));
            co_return finish(1);
        });
    }
}
