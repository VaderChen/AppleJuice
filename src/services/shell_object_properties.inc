// shell32 內容表（windows_shell_item.cpp 結尾引入）：SHObjectProperties、SHMultiFileProperties，以及內容頁延伸陣列
// SHCreatePropSheetExtArray／SHAddFromPropSheetExtArray／SHReplaceFromPropSheetExtArray／SHDestroyPropSheetExtArray。
// - 內容表與 Windows 相同以非模態方式出現：呼叫端立即返回，另一條執行緒（內部入口 Thread）建立「一般」頁、載入關聯類別登錄的
//   shellex\PropertySheetHandlers 延伸頁，再以 PropertySheetW 顯示（該執行緒自己的訊息迴圈），結束後釋放所有資源。
// - 「一般」頁的文字在建立範本時寫入（類型、開啟檔案、位置、大小、磁碟大小、包含、日期；磁碟為類型、檔案系統與空間）；頁面程序處理
//   圖示、屬性核取方塊與套用：重新命名（MoveFileExW）、屬性（SetFileAttributesW；多個項目不一致時為三態，維持不確定者不變更）、
//   磁碟標籤（SetVolumeLabelW）。資料夾大小與項目數由檔案系統遞迴統計（最多 200000 個項目、深度 64，不進入重新分析點）。
// - SHOP_PRINTERNAME 在同一種執行緒以 OpenPrinterW＋PrinterProperties 顯示印表機內容；SHOP_VOLUMEGUID 以 GetVolumePathNamesForVolumeNameW
//   找到掛載點後顯示磁碟內容。
// - 延伸陣列：每個子機碼的 shellex\PropertySheetHandlers 下，子機碼名稱為 CLSID 或其預設值為 CLSID；以 CoCreateInstance 取得
//   IShellPropSheetExt（有資料物件時先以 IShellExtInit::Initialize(NULL, pdtobj, hKey) 初始化，不支援者略過）。AddPages／ReplacePage 的
//   回呼經內部 AddPage 轉接並計數（ReplacePage 每個延伸只接受一頁）。
namespace {
constexpr Guid shell_prop_sheet_ext_iid{0xe9,0x14,0x02,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr Guid shell_ext_init_iid{0xe8,0x14,0x02,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr std::uint32_t property_icon_id=0x3000,property_name_id=0x3001,property_check_id=0x3010;
constexpr std::array<std::uint32_t,3> property_check_bits{0x1U,0x2U,0x20U}; // FILE_ATTRIBUTE_READONLY、HIDDEN、ARCHIVE
std::u16string property_digits(std::uint64_t value){
    auto text=std::to_string(value);for(auto at=static_cast<std::ptrdiff_t>(text.size())-3;at>0;at-=3)text.insert(static_cast<std::size_t>(at),",");
    return std::u16string(text.begin(),text.end());}
std::u16string property_leaf(const std::u16string& path){
    if(path.size()<=3)return path;const auto slash=path.find_last_of(u'\\');return slash==path.npos?path:path.substr(slash+1);}
std::u16string property_parent(const std::u16string& path){
    if(path.size()<=3)return {};const auto slash=path.find_last_of(u'\\');if(slash==path.npos)return {};return path.substr(0,slash<3?3:slash);}
}

bool WindowsServices::start_shell_property_sheet(GuestState& state,GuestMemory& memory,ShellPropertySheet sheet){
    if(shell_property_sheets_.size()>=64)return false;
    const auto id=next_shell_property_sheet_++;shell_property_sheets_.emplace(id,std::move(sheet));
    // 執行緒可能立即開始：先登錄內容再建立；建立失敗時移除（資料物件參照由呼叫端釋放）。
    const auto thread=nested_service(state,memory,"kernel32.dll","CreateThread",{0,0,resolve("internal-shell-properties","Thread").value,id,0,0});
    if(!(x86_?thread&UINT32_MAX:thread)){shell_property_sheets_.erase(id);return false;}
    (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{thread});
    return true;
}

std::optional<std::uint32_t> WindowsServices::invoke_shell_object_properties(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;const bool internal=service.family=="internal-shell-properties";
    const auto done=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto u32=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
    // 續行完成後以進入點狀態重入一次：Destroy 已移除陣列、SHMultiFileProperties 已登錄內容表，都不可重做。
    for(const std::string_view kind:{"ShellPsxaCreate","ShellPsxaDestroy","ShellPsxaAdd","ShellPsxaPage","ShellMultiProperties","ShellPropertiesThread","ShellPropertiesPage"})
        if(service_callback::completed(this,threads_.current,kind,state))
            return nested_continuation(state,memory,kind,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{
                throw HostCallFault("內容表續行不應重新開始");});
    try{
    if(symbol=="SHObjectProperties"){
        // (hwnd, shopObjectType, pszObjectName, pszPropertyPage)：成功開始顯示即回 TRUE。
        const auto type=u32(1);if(!arg(2)){last_error_=87;return done(0);}
        ShellPropertySheet sheet;const auto object=read_utf16(memory,GuestAddress{arg(2)},32767);
        if(arg(3))sheet.start_page=read_utf16(memory,GuestAddress{arg(3)},259);
        if(type==1){if(object.empty()){last_error_=87;return done(0);}sheet.kind=2;sheet.printer=object;} // SHOP_PRINTERNAME
        else if(type==2){ // SHOP_FILEPATH
            if(object.empty()){last_error_=87;return done(0);}
            auto path=canonical(object,runtime_.current_directory);while(path.size()>3 && path.back()==u'\\')path.pop_back();
            GuestScratch scratch(*this,memory,state);const auto text=scratch.text(path);if(!text)return done(0);
            if(static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetFileAttributesW",{text}))==UINT32_MAX)return done(0);
            sheet.kind=path.size()==3 && path[1]==u':'?1U:0U;sheet.paths.push_back(std::move(path));
        }else if(type==4){ // SHOP_VOLUMEGUID：第一個掛載路徑
            GuestScratch scratch(*this,memory,state);const auto buffer=scratch.allocate(2048),length=scratch.allocate(4);if(!buffer || !length)return done(0);
            memory.fill(GuestAddress{buffer},0,2048);memory.store(GuestAddress{length},32,0);
            if(!(nested_service(state,memory,"kernel32.dll","GetVolumePathNamesForVolumeNameW",{arg(2),buffer,1023,length})&UINT32_MAX))return done(0);
            auto root=read_utf16(memory,GuestAddress{buffer},1023);if(root.empty()){last_error_=2;return done(0);}
            while(root.size()>3 && root.back()==u'\\')root.pop_back();
            sheet.kind=root.size()==3?1U:0U;sheet.paths.push_back(std::move(root));
        }else{last_error_=87;return done(0);}
        return done(start_shell_property_sheet(state,memory,std::move(sheet))?1U:0U);
    }
    if(symbol=="SHDestroyPropSheetExtArray"){
        const auto found=shell_prop_sheet_arrays_.find(arg(0));if(found==shell_prop_sheet_arrays_.end())return done(0);
        auto interfaces=std::move(found->second);shell_prop_sheet_arrays_.erase(found);
        if(interfaces.empty())return done(0);
        return nested_continuation(state,memory,"ShellPsxaDestroy",[this,service,interfaces](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            for(const auto held:interfaces)(void)co_await service_callback::call(m.load(GuestAddress{m.load(GuestAddress{held},width)+2*size},width),{held});
            call.return_to(s,0);co_return std::nullopt;});
    }
    if(internal && symbol=="CollectPage"){
        // 內容表執行緒收集延伸頁：lParam 為內容表代碼。
        const auto found=shell_property_sheets_.find(arg(1));
        if(found==shell_property_sheets_.end() || !arg(0) || found->second.pages.size()>=32)return done(0);
        found->second.pages.push_back(arg(0));return done(1);
    }
    if(internal && symbol=="PageProc"){
        const auto window=arg(0);const auto message=u32(1);
        if(message==2){ // WM_DESTROY：解除頁面視窗並釋放圖示
            for(auto& [id,sheet]:shell_property_sheets_)if(sheet.window==window){
                sheet.window=0;if(sheet.icon){(void)nested_service(state,memory,"user32.dll","DestroyIcon",{sheet.icon});sheet.icon=0;}}
            return done(0);
        }
        if(message==0x111){ // WM_COMMAND：名稱編輯框 EN_CHANGE、核取方塊 BN_CLICKED
            const auto code=static_cast<std::uint32_t>(arg(2)>>16)&0xffffU,id=static_cast<std::uint32_t>(arg(2))&0xffffU;
            if(!((code==0x300 && id==property_name_id) || (code==0 && id>=property_check_id && id<property_check_id+3)))return done(0);
        }else if(message==0x4e){ // WM_NOTIFY：只處理 PSN_APPLY
            if(!arg(3) || static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)+(x86_?8:16)},32))!=0xffffff36U)return done(0);
        }else if(message!=0x110)return done(0);
        return nested_continuation(state,memory,"ShellPropertiesPage",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            const auto window=call(0);const auto message=static_cast<std::uint32_t>(call(1));
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto user=[&](std::string_view name){return resolve("user32.dll",name).value;};
            const auto sheet_of=[&]()->std::pair<std::uint64_t,ShellPropertySheet*>{
                for(auto& [id,sheet]:shell_property_sheets_)if(sheet.window==window)return {id,&sheet};return {0,nullptr};};
            if(message==0x110){
                // WM_INITDIALOG：lParam 為頁面的 PROPSHEETPAGEW 複本，其 lParam（x86 28／x64 48）是內容表代碼。
                const auto id=call(3)?m.load(GuestAddress{call(3)+(x86_?28:48)},width):0;
                const auto found=shell_property_sheets_.find(id);if(found==shell_property_sheets_.end())co_return finish(1);
                found->second.window=window;const auto kind=found->second.kind;const auto first=found->second.paths.empty()?std::u16string{}:found->second.paths.front();
                const auto states=found->second.states;
                if(!first.empty()){
                    // SHGetFileInfoW(SHGFI_ICON)：SHFILEINFOW 的 hIcon 在 0（x86 692／x64 696 位元組）。
                    GuestScratch scratch(*this,m,s);const unsigned info_size=x86_?692U:696U;const auto path=scratch.text(first),info=scratch.allocate(info_size);
                    if(path && info){
                        m.fill(GuestAddress{info},0,info_size);
                        if(co_await service_callback::call_value(resolve("shell32.dll","SHGetFileInfoW").value,{path,0,info,info_size,0x100})){
                            auto icon=m.load(GuestAddress{info},width);if(x86_)icon&=UINT32_MAX;
                            const auto again=shell_property_sheets_.find(id);
                            if(icon && again!=shell_property_sheets_.end() && again->second.window==window){
                                again->second.icon=icon;(void)co_await service_callback::call(user("SendDlgItemMessageW"),{window,property_icon_id,0x170,icon,0}); // STM_SETICON
                            }else if(icon)(void)co_await service_callback::call(user("DestroyIcon"),{icon});
                        }
                    }
                }
                if(kind==0)for(unsigned i=0;i<3;++i)(void)co_await service_callback::call(user("CheckDlgButton"),{window,property_check_id+i,states[i]});
                co_return finish(1);
            }
            if(message==0x111){
                // PropSheet_Changed：PSM_CHANGED 送給內容表。
                auto parent=co_await service_callback::call_value(user("GetParent"),{window});if(x86_)parent&=UINT32_MAX;
                if(parent)(void)co_await service_callback::call(user("SendMessageW"),{parent,0x468,window,0});
                co_return finish(0);
            }
            // PSN_APPLY：結果以 DWLP_MSGRESULT（索引 0）回報；失敗時 PSNRET_INVALID_NOCHANGEPAGE（2）留在本頁。
            std::uint64_t result=0;
            const auto report=[&](std::u16string text)->service_callback::Task<std::uint32_t>{
                const auto found=sheet_of();const auto title=found.second?found.second->title:std::u16string{};
                GuestScratch scratch(*this,m,s);const auto body=scratch.text(text),caption=scratch.text(title);
                if(body)(void)co_await service_callback::call(user("MessageBoxW"),{window,body,caption,0x10}); // MB_ICONERROR
                result=2;co_return 0;};
            const auto dialog_text=[&](std::uint32_t id)->service_callback::Task<std::u16string>{
                GuestScratch scratch(*this,m,s);const auto buffer=scratch.allocate(1024);if(!buffer)co_return std::u16string{};
                m.store(GuestAddress{buffer},16,0);(void)co_await service_callback::call(user("GetDlgItemTextW"),{window,id,buffer,512});
                co_return read_utf16(m,GuestAddress{buffer},511);};
            const auto trim=[](std::u16string text){while(!text.empty() && text.front()==u' ')text.erase(0,1);while(!text.empty() && (text.back()==u' ' || text.back()==u'.'))text.pop_back();return text;};
            std::uint64_t id=0;ShellPropertySheet* sheet=nullptr;std::tie(id,sheet)=sheet_of();
            if(sheet && sheet->kind==0){
                // 1. 先讀核取狀態（與初始狀態不同時才變更該屬性；不確定（2）維持每個項目原本的值），選取項目中有資料夾而唯讀有變更時
                //    先詢問是否包含子資料夾：在改名與任何屬性寫入之前取得答案，取消時什麼都不變更（與 Windows「確認屬性變更」相同）。
                std::uint32_t set=0,clear=0;std::array<std::uint8_t,3> now{};const auto initial=sheet->states;
                for(unsigned i=0;i<3;++i){
                    now[i]=static_cast<std::uint8_t>(co_await service_callback::call(user("IsDlgButtonChecked"),{window,property_check_id+i}));
                    if(now[i]==initial[i] || now[i]>1)continue;
                    (now[i]?set:clear)|=property_check_bits[i];
                }
                std::optional<bool> recursive;
                if((set|clear)&1U){
                    bool has_directory=false;
                    if(const auto current=sheet_of().second)for(const auto& path:current->paths){
                        GuestScratch scratch(*this,m,s);const auto text=scratch.text(path);if(!text)continue;
                        const auto attributes=static_cast<std::uint32_t>(nested_service(s,m,"kernel32.dll","GetFileAttributesW",{text}));
                        if(attributes!=UINT32_MAX && (attributes&0x10U)){has_directory=true;break;}
                    }
                    if(has_directory){
                        // MB_YESNOCANCEL｜MB_ICONQUESTION：是＝含子資料夾（IDYES 6）、否＝只有此資料夾中的檔案（IDNO 7）、取消＝留在本頁。
                        const auto title=sheet_of().second?sheet_of().second->title:std::u16string{};
                        GuestScratch prompt(*this,m,s);const auto body=prompt.text(u"是否也將「唯讀」變更套用到子資料夾中的檔案？\n\n選「是」套用到資料夾、子資料夾及其中所有檔案；選「否」只套用到此資料夾中的檔案。"),
                            caption=prompt.text(title);
                        const auto answer=body?static_cast<std::uint32_t>(co_await service_callback::call(user("MessageBoxW"),{window,body,caption,0x23})):2U;
                        if(answer!=6 && answer!=7)result=2;else recursive=answer==6;
                    }
                }
                // 2. 改名。
                std::tie(id,sheet)=sheet_of();
                if(!result && sheet && sheet->paths.size()==1){
                    const auto old=sheet->paths.front();const auto shown=sheet->shown_name;
                    const auto name=trim(co_await dialog_text(property_name_id));
                    if(name!=shown){
                        if(name.empty() || name.find_first_of(u"\\/:*?\"<>|")!=name.npos)(void)co_await report(u"檔案名稱不可為空白，也不能包含下列字元：\\ / : * ? \" < > |");
                        else{
                            const auto parent=property_parent(old);const auto target=parent+(parent.ends_with(u'\\')?u"":u"\\")+name;
                            GuestScratch scratch(*this,m,s);const auto from=scratch.text(old),to=scratch.text(target);
                            if(!from || !to || !(co_await service_callback::call(resolve("kernel32.dll","MoveFileExW").value,{from,to,0})&UINT32_MAX))
                                (void)co_await report(u"無法重新命名「"+property_leaf(old)+u"」（錯誤 "+utf8_to_utf16(std::to_string(last_error_))+u"）。");
                            else if(auto [again_id,again]=sheet_of();again && again_id==id){again->paths.front()=target;again->shown_name=name;}
                        }
                    }
                }
                // 3. 寫入屬性（路徑在改名之後重新取得）。
                std::tie(id,sheet)=sheet_of();
                if(!result && sheet){
                    const auto paths=sheet->paths;
                    // 資料夾的唯讀變更套用到其中的檔案（依選擇是否包含子資料夾；深度 64 層、20 萬個項目為上限），不改目錄本身的唯讀位元。
                    const auto apply_readonly=[&](const std::u16string& root,bool recursive,bool on,std::u16string& failure){
                        std::size_t visited=0;
                        const std::function<void(const std::u16string&,unsigned)> visit=[&](const std::u16string& directory,unsigned depth){
                            if(depth>64 || !failure.empty())return;const auto listing=filesystem_.list(utf16_to_utf8(directory));if(listing.error)return;
                            const auto separator=directory.ends_with(u'\\')?u"":u"\\";
                            for(const auto& item:listing.entries){
                                if(item.name=="." || item.name=="..")continue;if(++visited>200000 || !failure.empty())return;
                                const auto child=directory+separator+utf8_to_utf16_lossy(item.name);
                                if(item.metadata.attributes&16U){if(recursive && !(item.metadata.attributes&0x400U))visit(child,depth+1);continue;}
                                const auto current=item.metadata.attributes&0x3127U;auto wanted=on?current|1U:current&~1U;if(wanted==current)continue;if(!wanted)wanted=0x80U;
                                GuestScratch scratch(*this,m,s);const auto text=scratch.text(child);
                                if(!text || !(nested_service(s,m,"kernel32.dll","SetFileAttributesW",{text,wanted})&UINT32_MAX)){failure=child;return;}
                            }};
                        visit(root,0);};
                    if(set|clear)for(const auto& path:paths){
                        GuestScratch scratch(*this,m,s);const auto text=scratch.text(path);if(!text){result=2;break;}
                        const auto attributes=static_cast<std::uint32_t>(nested_service(s,m,"kernel32.dll","GetFileAttributesW",{text}));
                        if(attributes==UINT32_MAX){(void)co_await report(u"找不到「"+property_leaf(path)+u"」。");break;}
                        const bool directory=attributes&0x10U;const auto own_set=directory?set&~1U:set,own_clear=directory?clear&~1U:clear;
                        auto wanted=((attributes&~own_clear)|own_set)&0x3127U; // 可由 SetFileAttributesW 設定的屬性
                        if(wanted!=(attributes&0x3127U)){
                            if(!wanted)wanted=0x80U; // FILE_ATTRIBUTE_NORMAL
                            if(!(nested_service(s,m,"kernel32.dll","SetFileAttributesW",{text,wanted})&UINT32_MAX)){
                                (void)co_await report(u"無法變更「"+property_leaf(path)+u"」的屬性（錯誤 "+utf8_to_utf16(std::to_string(last_error_))+u"）。");break;}
                        }
                        if(directory && ((set|clear)&1U)){
                            std::u16string failure;apply_readonly(path,recursive.value_or(false),(set&1U)!=0,failure);
                            if(!failure.empty()){(void)co_await report(u"無法變更「"+property_leaf(failure)+u"」的屬性（錯誤 "+utf8_to_utf16(std::to_string(last_error_))+u"）。");break;}
                        }
                    }
                    if(!result)if(auto [again_id,again]=sheet_of();again && again_id==id)for(unsigned i=0;i<3;++i)if(now[i]<=1)again->states[i]=now[i];
                }
            }else if(sheet && sheet->kind==1 && !sheet->paths.empty()){
                const auto root=sheet->paths.front()+(sheet->paths.front().ends_with(u'\\')?u"":u"\\");const auto shown=sheet->shown_name;
                const auto label=co_await dialog_text(property_name_id);
                if(label!=shown){
                    GuestScratch scratch(*this,m,s);const auto path=scratch.text(root),value=scratch.text(label);
                    if(!path || !value || !(nested_service(s,m,"kernel32.dll","SetVolumeLabelW",{path,value})&UINT32_MAX))
                        (void)co_await report(u"無法變更磁碟標籤（錯誤 "+utf8_to_utf16(std::to_string(last_error_))+u"）。");
                    else if(auto [again_id,again]=sheet_of();again && again_id==id)again->shown_name=label;
                }
            }
            (void)co_await service_callback::call(user(x86_?"SetWindowLongW":"SetWindowLongPtrW"),{window,0,result});
            co_return finish(1);
        });
    }
    if(internal && symbol=="AddPage"){
        // LPFNADDPROPSHEETPAGE 轉接：(hpage, lParam＝呼叫紀錄)；呼叫端的函式接受後才計數。
        const auto found=shell_prop_sheet_calls_.find(arg(1));
        if(found==shell_prop_sheet_calls_.end() || !found->second.function || (!found->second.multiple && found->second.called) || found->second.count>=128)return done(0);
        return nested_continuation(state,memory,"ShellPsxaPage",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const auto token=call(1);
            const auto found=shell_prop_sheet_calls_.find(token);if(found==shell_prop_sheet_calls_.end()){call.return_to(s,0);co_return std::nullopt;}
            const auto function=found->second.function,parameter=found->second.parameter;
            const auto accepted=co_await service_callback::call(function,{call(0),parameter});
            if(accepted)if(const auto again=shell_prop_sheet_calls_.find(token);again!=shell_prop_sheet_calls_.end()){again->second.called=true;++again->second.count;}
            call.return_to(s,accepted?1U:0U);co_return std::nullopt;});
    }
    if(symbol=="SHAddFromPropSheetExtArray" || symbol=="SHReplaceFromPropSheetExtArray"){
        // (hpsxa, lpfnAddPage, lParam)／(hpsxa, uPageID, lpfnReplaceWith, lParam)：回傳加入（或取代）的頁數。
        const bool replace=symbol=="SHReplaceFromPropSheetExtArray";
        if(!shell_prop_sheet_arrays_.contains(arg(0)) || !arg(replace?2:1))return done(0);
        return nested_continuation(state,memory,"ShellPsxaAdd",[this,service,replace](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            const auto handle=call(0);const auto token=next_shell_prop_sheet_handle_++;
            shell_prop_sheet_calls_[token]=ShellPropSheetCall{call(replace?2:1),call(replace?3:2),0,!replace,false};
            const auto wrapper=resolve("internal-shell-properties","AddPage").value;
            for(std::size_t i=0;;++i){
                // 回呼期間陣列可能被銷毀：每次重新查表，只呼叫仍在陣列中的介面。
                const auto found=shell_prop_sheet_arrays_.find(handle);if(found==shell_prop_sheet_arrays_.end() || i>=found->second.size())break;
                const auto extension=found->second[i];const auto table=m.load(GuestAddress{extension},width);
                if(auto record=shell_prop_sheet_calls_.find(token);record!=shell_prop_sheet_calls_.end())record->second.called=false;
                if(replace)(void)co_await service_callback::call(m.load(GuestAddress{table+4*size},width),{extension,static_cast<std::uint32_t>(call(1)),wrapper,token}); // ReplacePage
                else (void)co_await service_callback::call(m.load(GuestAddress{table+3*size},width),{extension,wrapper,token}); // AddPages
            }
            std::uint32_t count=0;if(const auto record=shell_prop_sheet_calls_.find(token);record!=shell_prop_sheet_calls_.end()){count=record->second.count;shell_prop_sheet_calls_.erase(record);}
            call.return_to(s,count);co_return std::nullopt;});
    }
    if(symbol=="SHCreatePropSheetExtArray" || symbol=="SHCreatePropSheetExtArrayEx" || (internal && symbol=="CreateExtArray")){
        // (hKey, pszSubKey, max_iface)、Ex (hKey, pszSubKey, max_iface, pdtobj)：pszSubKey 為 NULL 或空字串代表 hKey 本身（與 RegOpenKey 相同）。
        // 內部版本 (HKEY 陣列, 個數, max_iface, pdtobj) 供內容表執行緒使用：各關聯類別機碼依序列舉 shellex\PropertySheetHandlers，
        // 跨類別去除重複的 CLSID，IShellExtInit::Initialize 收到找到該處理常式的類別機碼。
        const auto max=std::min<std::uint32_t>(u32(2),256);if((internal && (!arg(0) || !u32(1))) || !max)return done(0);
        std::vector<std::uint64_t> keys;std::vector<std::u16string> subkeys;
        if(!internal){keys.push_back(arg(0));subkeys.push_back(arg(1)?read_utf16(memory,GuestAddress{arg(1)},1024):std::u16string{});}
        else{
            const unsigned unit=x86_?4U:8U;
            for(std::uint32_t i=0;i<std::min<std::uint32_t>(u32(1),32);++i){
                auto key=memory.load(GuestAddress{arg(0)+i*unit},static_cast<std::uint8_t>(unit*8));if(x86_)key&=UINT32_MAX;
                keys.push_back(key);subkeys.emplace_back();
            }
        }
        return nested_continuation(state,memory,"ShellPsxaCreate",[this,service,keys,subkeys,max](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            const auto data=service.symbol=="SHCreatePropSheetExtArray"?0:call(3);
            const auto load=[&](std::uint64_t at){auto value=m.load(GuestAddress{at},width);return x86_?value&UINT32_MAX:value;};
            const auto method=[&](std::uint64_t object,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{object},width)+index*size},width);};
            const auto failed=[](std::uint32_t status){return (status&0x80000000U)!=0;};
            std::vector<std::uint64_t> interfaces;std::vector<Guid> seen;
            GuestScratch scratch(*this,m,s);const auto slot=scratch.allocate(8),name=scratch.allocate(512),length=scratch.allocate(4),value=scratch.allocate(512),
                clsid=scratch.allocate(16),iid=scratch.allocate(16);
            if(!slot || !name || !length || !value || !clsid || !iid){call.return_to(s,0);co_return std::nullopt;}
            for(std::size_t n=0;n<subkeys.size();++n){
                if(interfaces.size()>=max)break;
                const auto key=keys[n];
                const auto base=(subkeys[n].empty()?std::u16string{}:subkeys[n]+u"\\")+u"shellex\\PropertySheetHandlers";std::vector<std::u16string> names;
                {
                    GuestScratch strings(*this,m,s);const auto path=strings.text(base);if(!path)break;m.store(GuestAddress{slot},width,0);
                    if(nested_service(s,m,"advapi32.dll","RegOpenKeyExW",{key,path,0,0x20019,slot})&UINT32_MAX)continue; // KEY_READ
                    const auto handlers=load(slot);
                    for(std::uint32_t i=0;i<256;++i){
                        m.store(GuestAddress{length},32,256);
                        const auto status=static_cast<std::uint32_t>(nested_service(s,m,"advapi32.dll","RegEnumKeyExW",{handlers,i,name,length,0,0,0,0}));
                        if(status==259)break;if(status)continue; // ERROR_NO_MORE_ITEMS
                        names.push_back(read_utf16_counted(m,GuestAddress{name},std::min<std::uint32_t>(static_cast<std::uint32_t>(m.load(GuestAddress{length},32)),255)));
                    }
                    (void)nested_service(s,m,"advapi32.dll","RegCloseKey",{handlers});
                }
                for(const auto& handler:names){
                    if(interfaces.size()>=max)break;
                    // 子機碼名稱本身是 CLSID，否則取其預設值（RRF_RT_REG_SZ）。
                    const auto parse=[&](const std::u16string& text){
                        if(!text.starts_with(u'{'))return false;GuestScratch strings(*this,m,s);const auto at=strings.text(text);
                        return at && !(nested_service(s,m,"ole32.dll","CLSIDFromString",{at,clsid})&0x80000000U);};
                    bool parsed=parse(handler);
                    if(!parsed){
                        GuestScratch strings(*this,m,s);const auto path=strings.text(base+u"\\"+handler);if(!path)continue;m.store(GuestAddress{length},32,512);
                        if(!(nested_service(s,m,"advapi32.dll","RegGetValueW",{key,path,0,2,0,value,length})&UINT32_MAX))parsed=parse(read_utf16(m,GuestAddress{value},255));
                    }
                    if(!parsed)continue;
                    Guid id{};m.read(GuestAddress{clsid},id);if(std::find(seen.begin(),seen.end(),id)!=seen.end())continue;seen.push_back(id);
                    m.write(GuestAddress{iid},shell_prop_sheet_ext_iid);m.store(GuestAddress{slot},width,0);
                    if(failed(co_await service_callback::call(resolve("ole32.dll","CoCreateInstance").value,{clsid,0,1,iid,slot})))continue; // CLSCTX_INPROC_SERVER
                    const auto extension=load(slot);if(!extension)continue;
                    bool keep=true;
                    if(data){
                        m.write(GuestAddress{iid},shell_ext_init_iid);m.store(GuestAddress{slot},width,0);
                        keep=!failed(co_await service_callback::call(method(extension,0),{extension,iid,slot}));
                        if(keep){const auto init=load(slot);keep=!failed(co_await service_callback::call(method(init,3),{init,0,data,key}));(void)co_await service_callback::call(method(init,2),{init});} // IShellExtInit::Initialize
                    }
                    if(keep)interfaces.push_back(extension);else (void)co_await service_callback::call(method(extension,2),{extension});
                }
            }
            if(interfaces.empty()){call.return_to(s,0);co_return std::nullopt;}
            const auto handle=next_shell_prop_sheet_handle_++;shell_prop_sheet_arrays_.emplace(handle,std::move(interfaces));
            call.return_to(s,handle);co_return std::nullopt;});
    }
    if(symbol=="SHMultiFileProperties"){
        // (pdtobj, dwFlags)：資料物件中的檔案系統項目（Shell IDList Array 或 CF_HDROP）顯示在同一個內容表。
        if(!arg(0))return done(0x80070057U);
        return nested_continuation(state,memory,"ShellMultiProperties",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto load=[&](std::uint64_t at){auto value=m.load(GuestAddress{at},width);return x86_?value&UINT32_MAX:value;};
            const auto method=[&](std::uint64_t object,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{object},width)+index*size},width);};
            const auto failed=[](std::uint32_t status){return (status&0x80000000U)!=0;};
            const auto data=call(0);std::vector<std::u16string> paths;
            {
                GuestScratch scratch(*this,m,s);const auto iid=scratch.allocate(16),slot=scratch.allocate(8),value=scratch.allocate(8);if(!iid || !slot || !value)co_return finish(0x8007000eU);
                m.write(GuestAddress{iid},array_iid);m.store(GuestAddress{slot},width,0);
                if(!failed(co_await service_callback::call(resolve("shell32.dll","SHCreateShellItemArrayFromDataObject").value,{data,iid,slot}))){
                    const auto array=load(slot);m.store(GuestAddress{value},32,0);
                    if(!failed(co_await service_callback::call(method(array,7),{array,value}))){ // IShellItemArray::GetCount
                        const auto count=std::min<std::uint32_t>(static_cast<std::uint32_t>(m.load(GuestAddress{value},32)),65536);
                        for(std::uint32_t i=0;i<count;++i){
                            m.store(GuestAddress{slot},width,0);if(failed(co_await service_callback::call(method(array,8),{array,i,slot})))continue; // GetItemAt
                            const auto item=load(slot);m.store(GuestAddress{value},width,0);
                            if(!failed(co_await service_callback::call(method(item,5),{item,0x80058000U,value}))){ // GetDisplayName(SIGDN_FILESYSPATH)
                                const auto text=load(value);
                                if(text){auto path=read_utf16(m,GuestAddress{text},32767);(void)co_await service_callback::call(resolve("ole32.dll","CoTaskMemFree").value,{text});
                                    while(path.size()>3 && path.back()==u'\\')path.pop_back();if(!path.empty())paths.push_back(std::move(path));}
                            }
                            (void)co_await service_callback::call(method(item,2),{item});
                        }
                    }
                    (void)co_await service_callback::call(method(array,2),{array});
                }
            }
            if(paths.empty())co_return finish(0x80004005U);
            (void)co_await service_callback::call(method(data,1),{data}); // 內容表執行緒持有一個參照
            ShellPropertySheet sheet;sheet.kind=paths.size()==1 && paths.front().size()==3 && paths.front()[1]==u':'?1U:0U;sheet.paths=std::move(paths);sheet.data_object=data;
            if(!start_shell_property_sheet(s,m,std::move(sheet))){(void)co_await service_callback::call(method(data,2),{data});co_return finish(0x8007000eU);}
            co_return finish(0);
        });
    }
    if(internal && symbol=="Thread"){
        return nested_continuation(state,memory,"ShellPropertiesThread",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            const auto finish=[&]{call.return_to(s,0);return std::optional<std::uint32_t>{};};
            const auto api=[&](std::string_view dll,std::string_view function){return resolve(dll,function).value;};
            const auto load=[&](std::uint64_t at){auto value=m.load(GuestAddress{at},width);return x86_?value&UINT32_MAX:value;};
            const auto method=[&](std::uint64_t object,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{object},width)+index*size},width);};
            const auto id=call(0);
            auto entry=shell_property_sheets_.find(id);if(entry==shell_property_sheets_.end())co_return finish();
            const auto kind=entry->second.kind;const auto paths=entry->second.paths;const auto printer=entry->second.printer;const auto start_page=entry->second.start_page;
            auto data_object=entry->second.data_object;
            // 與 Windows 殼層內容表執行緒相同：以 STA 初始化 COM（COINIT_APARTMENTTHREADED｜COINIT_DISABLE_OLE1DDE）。延伸的 CoCreateInstance、
            // SHGetFileInfoW（類型名稱與圖示）及延伸頁的對話程序都需要；所有 COM 物件釋放後才解除初始化。
            const bool com_ready=!(co_await service_callback::call(api("ole32.dll","CoInitializeEx"),{0,0x6U})&0x80000000U);
            if(kind==2){
                // 印表機：OpenPrinterW＋PrinterProperties（驅動程式的內容對話方塊）＋ClosePrinter。
                GuestScratch scratch(*this,m,s);const auto name=scratch.text(printer),slot=scratch.allocate(8);
                if(name && slot){
                    m.store(GuestAddress{slot},width,0);
                    if(co_await service_callback::call(api("winspool.drv","OpenPrinterW"),{name,slot,0})){
                        const auto handle=load(slot);(void)co_await service_callback::call(api("winspool.drv","PrinterProperties"),{0,handle});
                        (void)co_await service_callback::call(api("winspool.drv","ClosePrinter"),{handle});
                    }
                }
                shell_property_sheets_.erase(id);
                if(com_ready)(void)co_await service_callback::call(api("ole32.dll","CoUninitialize"),{});
                co_return finish();
            }
            std::vector<std::uint64_t> blocks,pidls;bool failed_build=false;std::uint64_t header=0;
            const auto heap=[&](std::span<const std::uint8_t> bytes)->std::uint64_t{
                const auto block=allocate_heap(m,std::max<std::size_t>(bytes.size(),2));if(!block)throw std::bad_alloc();blocks.push_back(block);
                if(!bytes.empty())m.write(GuestAddress{block},bytes);return block;};
            const auto heap_text=[&](const std::u16string& text){return heap(utf16_bytes(text+std::u16string(1,u'\0')));};
            // ── 收集顯示資料 ──
            std::u16string title,name_text;std::vector<std::pair<std::u16string,std::u16string>> rows; // 標籤為空＝分隔線
            std::array<std::uint8_t,3> states{};bool editable=true,folder_contents=false; // folder_contents：唯讀方塊套用到資料夾中的檔案
            const auto size_text=[&](std::uint64_t value)->service_callback::Task<std::u16string>{
                GuestScratch scratch(*this,m,s);const auto buffer=scratch.allocate(128);if(!buffer)co_return property_digits(value)+u" 位元組";
                const auto shown=x86_?co_await service_callback::call_value(api("shlwapi.dll","StrFormatByteSizeW"),{value&UINT32_MAX,value>>32,buffer,64}):
                                      co_await service_callback::call_value(api("shlwapi.dll","StrFormatByteSizeW"),{value,buffer,64});
                const auto prefix=shown?read_utf16(m,GuestAddress{buffer},63):std::u16string{};
                co_return prefix.empty()?property_digits(value)+u" 位元組":prefix+u" ("+property_digits(value)+u" 位元組)";};
            const auto date_text=[&](std::uint64_t filetime)->std::u16string{
                if(!filetime)return {};
                GuestScratch scratch(*this,m,s);const auto source=scratch.allocate(8),local=scratch.allocate(8),system=scratch.allocate(16),buffer=scratch.allocate(512);
                if(!source || !local || !system || !buffer)return {};m.store(GuestAddress{source},64,filetime);
                if(!(nested_service(s,m,"kernel32.dll","FileTimeToLocalFileTime",{source,local})&UINT32_MAX) ||
                   !(nested_service(s,m,"kernel32.dll","FileTimeToSystemTime",{local,system})&UINT32_MAX))return {};
                if(!(nested_service(s,m,"kernel32.dll","GetDateFormatW",{0x400,2,system,0,buffer,128})&UINT32_MAX))return {}; // DATE_LONGDATE
                auto text=read_utf16(m,GuestAddress{buffer},127);
                if(nested_service(s,m,"kernel32.dll","GetTimeFormatW",{0x400,0,system,0,buffer,128})&UINT32_MAX)text+=u"，"+read_utf16(m,GuestAddress{buffer},127);
                return text;};
            const auto type_name=[&](const std::u16string& path)->service_callback::Task<std::u16string>{
                // SHGetFileInfoW(SHGFI_TYPENAME)：szTypeName 在 x86 532／x64 536（80 字元）。
                GuestScratch scratch(*this,m,s);const unsigned info_size=x86_?692U:696U;const auto text=scratch.text(path),info=scratch.allocate(info_size);
                if(!text || !info)co_return std::u16string{};m.fill(GuestAddress{info},0,info_size);
                if(!co_await service_callback::call_value(api("shell32.dll","SHGetFileInfoW"),{text,0,info,info_size,0x400}))co_return std::u16string{};
                co_return read_utf16(m,GuestAddress{info+(x86_?532:536)},79);};
            // 叢集大小：GetDiskFreeSpaceW 的每叢集磁區數×每磁區位元組數（沒有配置大小時以此進位）。
            const auto cluster_of=[&](const std::u16string& path)->std::uint64_t{
                GuestScratch scratch(*this,m,s);auto root=path.size()>=3 && path[1]==u':'?path.substr(0,3):path;
                const auto text=scratch.text(root),sectors=scratch.allocate(4),bytes=scratch.allocate(4),free=scratch.allocate(4),total=scratch.allocate(4);
                if(!text || !sectors || !bytes || !free || !total)return 4096;
                if(!(nested_service(s,m,"kernel32.dll","GetDiskFreeSpaceW",{text,sectors,bytes,free,total})&UINT32_MAX))return 4096;
                const auto value=m.load(GuestAddress{sectors},32)*m.load(GuestAddress{bytes},32);return value?value:4096;};
            struct Totals {std::uint64_t size{},disk{},files{},folders{};bool truncated{};};
            const auto add_entry=[](Totals& totals,const FileMetadata& metadata,std::uint64_t cluster){
                totals.size+=metadata.size;totals.disk+=metadata.allocation_size?metadata.allocation_size:(metadata.size+cluster-1)/cluster*cluster;};
            const auto walk=[&](const std::u16string& root,Totals& totals,std::uint64_t cluster){
                std::size_t visited=0;
                const std::function<void(const std::u16string&,unsigned)> visit=[&](const std::u16string& directory,unsigned depth){
                    if(depth>64 || totals.truncated)return;const auto listing=filesystem_.list(utf16_to_utf8(directory));if(listing.error)return;
                    const auto separator=directory.ends_with(u'\\')?u"":u"\\";
                    for(const auto& item:listing.entries){
                        if(item.name=="." || item.name=="..")continue;
                        if(++visited>200000){totals.truncated=true;return;}
                        if(item.metadata.attributes&16U){++totals.folders;if(!(item.metadata.attributes&0x400U))visit(directory+separator+utf8_to_utf16_lossy(item.name),depth+1);}
                        else{++totals.files;add_entry(totals,item.metadata,cluster);}
                    }};
                visit(root,0);};
            try{
                if(paths.empty())throw std::invalid_argument("內容表沒有項目");
                if(kind==1){
                    // 磁碟：GetVolumeInformationW（標籤、檔案系統）、GetDriveTypeW、GetDiskFreeSpaceExW。
                    const auto root=paths.front()+(paths.front().ends_with(u'\\')?u"":u"\\");
                    GuestScratch scratch(*this,m,s);const auto text=scratch.text(root),label=scratch.allocate(522),system=scratch.allocate(522),
                        available=scratch.allocate(8),total=scratch.allocate(8),free=scratch.allocate(8);
                    if(!text || !label || !system || !available || !total || !free)throw std::bad_alloc();
                    m.store(GuestAddress{label},16,0);m.store(GuestAddress{system},16,0);
                    std::u16string volume_label,file_system;
                    if(nested_service(s,m,"kernel32.dll","GetVolumeInformationW",{text,label,261,0,0,0,system,261})&UINT32_MAX){
                        volume_label=read_utf16(m,GuestAddress{label},260);file_system=read_utf16(m,GuestAddress{system},260);}
                    const auto drive_type=static_cast<std::uint32_t>(nested_service(s,m,"kernel32.dll","GetDriveTypeW",{text}));
                    const std::u16string type=drive_type==2?u"卸除式磁碟":drive_type==4?u"網路磁碟機":drive_type==5?u"CD 光碟機":drive_type==6?u"RAM 磁碟":u"本機磁碟";
                    title=(volume_label.empty()?type:volume_label)+u" ("+root.substr(0,2)+u") 內容";name_text=volume_label;
                    rows.push_back({u"類型：",type});rows.push_back({u"檔案系統：",file_system.empty()?u"未知":file_system});rows.push_back({});
                    if(nested_service(s,m,"kernel32.dll","GetDiskFreeSpaceExW",{text,available,total,free})&UINT32_MAX){
                        const auto capacity=m.load(GuestAddress{total},64),unused=m.load(GuestAddress{free},64);
                        rows.push_back({u"已使用空間：",co_await size_text(capacity>unused?capacity-unused:0)});rows.push_back({u"可用空間：",co_await size_text(unused)});
                        rows.push_back({});rows.push_back({u"容量：",co_await size_text(capacity)});
                    }
                }else{
                    const auto cluster=cluster_of(paths.front());Totals totals;std::uint32_t direct_files=0,direct_folders=0;
                    std::array<std::uint32_t,3> on{};bool same_parent=true,same_type=true;std::u16string first_type;
                    const auto parent=property_parent(paths.front());
                    std::optional<FileMetadata> single;
                    for(const auto& path:paths){
                        const auto info=filesystem_.information(utf16_to_utf8(path));if(info.error)throw std::invalid_argument("項目不存在");
                        // 目錄的 FILE_ATTRIBUTE_READONLY 不代表唯讀（檔案總管把它當作自訂資料夾的標記）：資料夾的唯讀方塊只套用到其中的檔案，
                        // 以不確定狀態顯示，也不計入目錄本身的唯讀位元。
                        const bool directory=info.metadata.attributes&16U;if(directory)folder_contents=true;
                        for(unsigned i=0;i<3;++i)if(!(i==0 && directory) && (info.metadata.attributes&property_check_bits[i]))++on[i];
                        if(menu_fold(property_parent(path))!=menu_fold(parent))same_parent=false;
                        const auto type=co_await type_name(path);if(path==paths.front())first_type=type;else if(type!=first_type)same_type=false;
                        if(info.metadata.attributes&16U){++direct_folders;walk(path,totals,cluster);}else{++direct_files;add_entry(totals,info.metadata,cluster);}
                        if(paths.size()==1)single=info.metadata;
                    }
                    for(unsigned i=0;i<3;++i)states[i]=on[i]==0?0:on[i]==paths.size()?1:2;
                    if(folder_contents)states[0]=2;
                    const bool folder=single && (single->attributes&16U);
                    const auto approximate=totals.truncated?u"超過 ":u"";
                    if(single){
                        name_text=property_leaf(paths.front());title=name_text+u" 內容";
                        rows.push_back({u"類型：",first_type.empty()?(folder?u"檔案資料夾":u"檔案"):first_type});
                        if(!folder){
                            // 開啟檔案：ASSOCSTR_FRIENDLYAPPNAME（4）。
                            const auto slash=paths.front().find_last_of(u'\\'),dot=paths.front().find_last_of(u'.');
                            if(dot!=paths.front().npos && (slash==paths.front().npos || dot>slash)){
                                GuestScratch scratch(*this,m,s);const auto extension=scratch.text(paths.front().substr(dot)),buffer=scratch.allocate(520),length=scratch.allocate(4);
                                if(extension && buffer && length){m.store(GuestAddress{length},32,260);
                                    if(!(co_await service_callback::call(api("shlwapi.dll","AssocQueryStringW"),{0,4,extension,0,buffer,length})&0x80000000U))
                                        rows.push_back({u"開啟檔案：",read_utf16(m,GuestAddress{buffer},259)});}
                            }
                        }
                        rows.push_back({});rows.push_back({u"位置：",parent});
                    }else{
                        name_text=property_digits(direct_files)+u" 個檔案，"+property_digits(direct_folders)+u" 個資料夾";editable=false;
                        title=property_leaf(paths.front())+u"，... 內容";
                        rows.push_back({u"類型：",same_type?u"全部為 "+first_type:u"多種類型"});rows.push_back({});
                        rows.push_back({u"位置：",same_parent?u"全部位於 "+parent:u"多個位置"});
                    }
                    rows.push_back({u"大小：",approximate+co_await size_text(totals.size)});rows.push_back({u"磁碟大小：",approximate+co_await size_text(totals.disk)});
                    if(folder || direct_folders)rows.push_back({u"包含：",approximate+property_digits(totals.files)+u" 個檔案，"+property_digits(totals.folders)+u" 個資料夾"});
                    if(single){
                        rows.push_back({});rows.push_back({u"建立日期：",date_text(single->created)});
                        if(!folder){rows.push_back({u"修改日期：",date_text(single->modified)});rows.push_back({u"存取日期：",date_text(single->accessed)});}
                    }
                    rows.push_back({});
                }
                if(auto again=shell_property_sheets_.find(id);again!=shell_property_sheets_.end()){
                    again->second.title=title;again->second.shown_name=name_text;again->second.states=states;}
                // ── 「一般」頁範本：DS_SETFONT｜WS_CHILD｜WS_CAPTION，9 點 Segoe UI，227×215 DLU ──
                std::vector<std::uint8_t> items;unsigned count=0;
                const auto put=[](std::vector<std::uint8_t>& out,std::uint32_t value,unsigned bytes){for(unsigned i=0;i<bytes;++i)out.push_back(static_cast<std::uint8_t>(value>>(8*i)));};
                const auto string=[&](std::vector<std::uint8_t>& out,std::u16string_view value){for(const auto c:value)put(out,c,2);put(out,0,2);};
                const auto item=[&](std::uint32_t control,unsigned cls,std::u16string_view label,unsigned x,unsigned y,unsigned w,unsigned h,std::uint32_t style){
                    while(items.size()%4)items.push_back(0);put(items,0x50000000U|style,4);put(items,0,4);put(items,x,2);put(items,y,2);put(items,w,2);put(items,h,2);
                    put(items,control,2);put(items,0xffff,2);put(items,cls,2);string(items,label.substr(0,1024));put(items,0,2);++count;};
                item(property_icon_id,0x82,u"",7,7,21,20,0x3U); // SS_ICON
                if(editable)item(property_name_id,0x81,name_text,45,10,175,13,0x00810080U); // WS_BORDER｜WS_TABSTOP｜ES_AUTOHSCROLL
                else item(property_name_id,0x82,name_text,45,12,175,10,0x80U);
                unsigned y=34;item(0xffff,0x82,u"",7,y,213,1,0x10U);y+=6; // SS_ETCHEDHORZ
                for(const auto& [label,value]:rows){
                    if(label.empty()){if(y>40)item(0xffff,0x82,u"",7,y,213,1,0x10U);y+=6;continue;}
                    item(0xffff,0x82,label,7,y,58,8,0x80U); // SS_NOPREFIX
                    item(0xffff,0x82,value,68,y,152,8,label==u"位置："?0x8080U:0x4080U); // SS_PATHELLIPSIS／SS_ENDELLIPSIS
                    y+=12;
                }
                if(kind==0){
                    item(0xffff,0x82,u"屬性：",7,y,58,8,0x80U);
                    constexpr std::array<std::u16string_view,3> labels{u"唯讀(&R)",u"隱藏(&H)",u"封存(&I)"};
                    for(unsigned i=0;i<3;++i)item(property_check_id+i,0x80,labels[i],68+i*52,y-1,50,10,0x10000U|(states[i]==2?6U:3U)); // BS_AUTO3STATE／BS_AUTOCHECKBOX
                    y+=14;
                    if(folder_contents){item(0xffff,0x82,u"（資料夾的唯讀只套用到其中的檔案）",68,y-2,152,8,0x80U);y+=10;}
                }
                std::vector<std::uint8_t> templ;put(templ,0x40c00040U,4);put(templ,0,4);put(templ,count,2);put(templ,0,2);put(templ,0,2);put(templ,227,2);
                put(templ,std::max(215U,y+7),2);put(templ,0,2);put(templ,0,2);string(templ,u"一般");put(templ,9,2);string(templ,u"Segoe UI");
                while(templ.size()%4)templ.push_back(0);templ.insert(templ.end(),items.begin(),items.end());
                const auto resource=heap(templ),page_title=heap_text(u"一般");
                // PROPSHEETPAGEW（V1）：PSP_DLGINDIRECT｜PSP_USETITLE；pfnDlgProc（x86 24／x64 40）、lParam（x86 28／x64 48）。
                const unsigned page_size=x86_?40U:72U;std::vector<std::uint8_t> page(page_size,0);const auto at=heap(page);
                m.store(GuestAddress{at},32,page_size);m.store(GuestAddress{at+4},32,0x9U);m.store(GuestAddress{at+8+size},width,resource);
                m.store(GuestAddress{at+8+3*size},width,page_title);m.store(GuestAddress{at+8+4*size},width,resolve("internal-shell-properties","PageProc").value);
                m.store(GuestAddress{at+8+5*size},width,id);
                const auto handle=co_await service_callback::call_value(api("comctl32.dll","CreatePropertySheetPageW"),{at});
                if(!(x86_?handle&UINT32_MAX:handle))throw std::bad_alloc();
                if(auto again=shell_property_sheets_.find(id);again!=shell_property_sheets_.end())again->second.pages.insert(again->second.pages.begin(),x86_?handle&UINT32_MAX:handle);
            }catch(const std::bad_alloc&){failed_build=true;}catch(const std::invalid_argument&){failed_build=true;}catch(const MemoryFault&){failed_build=true;}
            // ── 延伸頁：各項目共同的關聯類別；沒有資料物件時以項目的絕對 PIDL 建立 ──
            std::uint64_t array=0;std::vector<std::uint64_t> class_keys;
            if(!failed_build && kind<=1){
                std::vector<std::u16string> classes=shell_association_classes(paths.front());
                for(std::size_t i=1;i<paths.size();++i){
                    const auto other=shell_association_classes(paths[i]);
                    std::erase_if(classes,[&](const std::u16string& name){return std::find(other.begin(),other.end(),name)==other.end();});
                }
                if(!data_object){
                    GuestScratch scratch(*this,m,s);const auto list=scratch.allocate(paths.size()*size),iid=scratch.allocate(16),slot=scratch.allocate(8);
                    bool ready=list && iid && slot;
                    for(std::size_t i=0;ready && i<paths.size();++i){const auto pidl=shell_make_pidl(m,paths[i]);if(!pidl){ready=false;break;}pidls.push_back(pidl);m.store(GuestAddress{list+i*size},width,pidl);}
                    if(ready){
                        m.write(GuestAddress{iid},data_object_iid);m.store(GuestAddress{slot},width,0);
                        if(!(co_await service_callback::call(api("shell32.dll","SHCreateDataObject"),{0,paths.size(),list,0,iid,slot})&0x80000000U))data_object=load(slot);
                    }
                }
                // 檔案／磁碟內容表的延伸一定以資料物件初始化；建立失敗（路徑 ≥260、PIDL 表已滿或配置失敗）時不載入延伸，只顯示「一般」頁。
                if(!classes.empty() && data_object){
                    // 各關聯類別機碼（KEY_READ）在整個內容表期間保持開啟，PropertySheetW 返回並銷毀延伸陣列後才關閉（與 Windows 相同）。
                    {
                        GuestScratch scratch(*this,m,s);const auto slot=scratch.allocate(8);
                        for(const auto& name:classes){
                            if(!slot || class_keys.size()>=32)break;GuestScratch strings(*this,m,s);const auto text=strings.text(name);if(!text)break;
                            m.store(GuestAddress{slot},width,0);
                            if(!(nested_service(s,m,"advapi32.dll","RegOpenKeyExW",{0x80000000U,text,0,0x20019,slot})&UINT32_MAX))class_keys.push_back(load(slot));
                        }
                    }
                    GuestScratch scratch(*this,m,s);const auto list=class_keys.empty()?0:scratch.allocate(class_keys.size()*size);
                    if(list){
                        for(std::size_t i=0;i<class_keys.size();++i)m.store(GuestAddress{list+i*size},width,class_keys[i]);
                        array=co_await service_callback::call_value(resolve("internal-shell-properties","CreateExtArray").value,{list,class_keys.size(),32,data_object});if(x86_)array&=UINT32_MAX;
                        if(array)(void)co_await service_callback::call(api("shell32.dll","SHAddFromPropSheetExtArray"),{array,resolve("internal-shell-properties","CollectPage").value,id});
                    }
                }
            }
            // ── 顯示：PROPSHEETHEADERW（V1，x86 40／x64 72），phpage 為頁面代碼陣列 ──
            std::vector<std::uint64_t> pages;if(const auto again=shell_property_sheets_.find(id);again!=shell_property_sheets_.end())pages=again->second.pages;
            if(!failed_build && !pages.empty()){
                try{
                    const unsigned header_size=x86_?40U:72U;std::vector<std::uint8_t> zero(header_size,0);header=heap(zero);
                    std::vector<std::uint8_t> handles(pages.size()*size,0);const auto list=heap(handles);
                    for(std::size_t i=0;i<pages.size();++i)m.store(GuestAddress{list+i*size},width,pages[i]);
                    m.store(GuestAddress{header},32,header_size);m.store(GuestAddress{header+4},32,0x2000000U|(start_page.empty()?0U:0x40U)); // PSH_NOCONTEXTHELP｜PSH_USEPSTARTPAGE
                    m.store(GuestAddress{header+8+3*size},width,heap_text(title));m.store(GuestAddress{header+8+4*size},32,pages.size());
                    if(!start_page.empty())m.store(GuestAddress{header+8+5*size},width,heap_text(start_page));
                    m.store(GuestAddress{header+8+6*size},width,list);
                }catch(const std::bad_alloc&){failed_build=true;}
                if(!failed_build && header)(void)co_await service_callback::call_value(api("comctl32.dll","PropertySheetW"),{header});
            }
            // ── 清理：沒有交給內容表的頁面、延伸陣列、資料物件、PIDL 與範本 ──
            for(const auto page:pages)if(const auto found=gui_.property_pages.find(page);found!=gui_.property_pages.end() && !found->second.used && !found->second.phase)
                (void)co_await service_callback::call(api("comctl32.dll","DestroyPropertySheetPage"),{page});
            if(array)(void)co_await service_callback::call(api("shell32.dll","SHDestroyPropSheetExtArray"),{array});
            for(const auto key:class_keys)(void)nested_service(s,m,"advapi32.dll","RegCloseKey",{key});
            if(data_object)(void)co_await service_callback::call(method(data_object,2),{data_object});
            for(const auto pidl:pidls){gui_.shell_pidls.erase(pidl);gui_.task_allocations.erase(pidl);(void)free_heap(m,pidl,s);}
            for(const auto block:blocks)(void)free_heap(m,block,s);
            if(const auto again=shell_property_sheets_.find(id);again!=shell_property_sheets_.end()){
                if(again->second.icon)(void)nested_service(s,m,"user32.dll","DestroyIcon",{again->second.icon});
                shell_property_sheets_.erase(again);
            }
            if(com_ready)(void)co_await service_callback::call(api("ole32.dll","CoUninitialize"),{});
            co_return finish();
        });
    }
    }catch(const std::bad_alloc&){return done(0);}catch(const MemoryFault&){return done(0);}catch(const std::invalid_argument&){return done(0);}
    return done(0);
}
