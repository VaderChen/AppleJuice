// shell32 預設右鍵選單（windows_shell_item.cpp 結尾引入）：SHCreateDefaultContextMenu、CDefFolderMenu_Create2 與引擎 Shell 資料夾
// GetUIObjectOf(IID_IContextMenu／2／3) 共用同一個物件（第一個 vtable 為 IContextMenu3，第二個為 IObjectWithSite）。
// - 登錄動詞：各關聯機碼的 shell\<動詞>；顯示文字依 MUIVerb（「@」開頭以 SHLoadIndirectString 取出）、預設值、常見動詞名稱；LegacyDisable、
//   ProgrammaticAccessOnly 不顯示，Extended 只在 CMF_EXTENDEDVERBS 顯示。預設項目依 shell 的預設值（逗號分隔清單）、open、第一個動詞。
//   執行時每個項目以 ShellExecuteExW(SEE_MASK_CLASSKEY，hkeyClass 為動詞所在機碼) 開啟；資料夾背景選單作用在資料夾本身。
// - 回呼（IContextMenuCB::CallBack 或 LPFNDFMCALLBACK，參數 psf, hwnd, pdtobj, uMsg, wParam, lParam；pdtobj 為選取項目的資料物件，
//   取自 psf 的 GetUIObjectOf(IID_IDataObject)，失敗才以 SHCreateDataObject 建立）：
//   DFM_MODIFYQCMFLAGS、DFM_MERGECONTEXTMENU／DFM_MERGECONTEXTMENU_BOTTOM（QCMINFO，回呼把 idCmdFirst 推進到下一個可用 ID；回呼項目的
//   相對位移以該次 idCmdFirst 為基準）、DFM_GETDEFSTATICID（登錄沒有明確預設、也沒有 open 時由回呼指定預設的標準項目）、DFM_INVOKECOMMAND（合併項目以相對
//   位移、標準項目以 DFM_CMD_*；回 S_OK 表示已處理，其餘由預設動作接手）、DFM_GETVERBA/W、DFM_GETHELPTEXT/W、DFM_WM_*。
// - 標準項目依 IShellFolder::GetAttributesOf（沒有資料夾物件時依檔案系統）：剪下、複製（資料物件加 Preferred DropEffect 後
//   OleSetClipboard）、建立捷徑（項目所在資料夾的「名稱 - 捷徑.lnk」）、刪除（SHFileOperationW FO_DELETE，預設可復原，Shift 為永久刪除）、
//   重新命名（CMF_CANRENAME；經網站的 IShellBrowser→IShellView::SelectItem(SVSI_EDIT)）、內容（SFGAO_HASPROPSHEET；SHMultiFileProperties）；資料夾背景選單為
//   貼上／貼上捷徑（剪貼簿項目以 SHFileOperationW 複製或依 Preferred DropEffect 移動）。
namespace {
constexpr Guid object_with_site_iid{0xa3,0x01,0x48,0xfc,0xa9,0x2b,0xcf,0x11,0xa2,0x29,0x00,0xaa,0x00,0x3d,0x73,0x52};
constexpr Guid query_associations_iid{0x90,0xa5,0x6c,0xc4,0x3f,0x3c,0xd2,0x11,0xbe,0xe6,0x00,0x00,0xf8,0x05,0xca,0x57};
constexpr Guid shell_browser_iid{0xe2,0x14,0x02,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46}; // IID_IShellBrowser，也是 SID_SShellBrowser
// 標準項目：正式動詞（GCS_VERB／以字串呼叫 InvokeCommand）、DFM_CMD_*、顯示文字。
struct StandardMenuCommand {std::u16string_view name;std::uint32_t dfm;std::u16string_view text;};
constexpr std::array<StandardMenuCommand,8> standard_menu_commands{{
    {u"cut",0xfffffffeU,u"剪下(&T)"},{u"copy",0xfffffffdU,u"複製(&C)"},{u"link",0xfffffffcU,u"建立捷徑(&S)"},{u"delete",0xffffffffU,u"刪除(&D)"},
    {u"rename",0xfffffff3U,u"重新命名(&M)"},{u"properties",0xfffffffbU,u"內容(&R)"},{u"paste",0xfffffff9U,u"貼上(&P)"},{u"pastelink",0xfffffff6U,u"貼上捷徑(&S)"}}};
std::u16string menu_fold(std::u16string text){for(auto& c:text)c=unicode_case_unit(c,false);return text;}
}

WindowsServices::ShellMenuVerbs WindowsServices::shell_menu_verbs(GuestState& state,GuestMemory& memory,const std::vector<std::uint64_t>& keys,bool extended,bool programmatic){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    ShellMenuVerbs result;std::set<std::u16string> seen;std::vector<std::u16string> defaults;
    GuestScratch scratch(*this,memory,state);constexpr std::uint32_t capacity=4096; // 字元數
    const auto data=scratch.allocate(capacity*2),size=scratch.allocate(4),slot=scratch.allocate(8),name=scratch.allocate(512),length=scratch.allocate(4),label=scratch.allocate(1024);
    if(!data || !size || !slot || !name || !length || !label)throw std::bad_alloc();
    // 登錄字串值（RRF_RT_REG_SZ，REG_EXPAND_SZ 會展開）；不存在時為 nullopt。
    const auto reg_text=[&](std::uint64_t key,const std::u16string& subkey,std::u16string_view value)->std::optional<std::u16string>{
        GuestScratch strings(*this,memory,state);const auto path=strings.text(subkey),field=value.empty()?0:strings.text(std::u16string(value));
        if(!path || (!value.empty() && !field))throw std::bad_alloc();
        memory.store(GuestAddress{size},32,capacity*2);
        if(nested_service(state,memory,"advapi32.dll","RegGetValueW",{key,path,field,2,0,data,size})&UINT32_MAX)return std::nullopt;
        auto text=read_utf16_counted(memory,GuestAddress{data},std::min<std::uint32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{size},32)),capacity*2)/2);
        while(!text.empty() && !text.back())text.pop_back();return text;};
    const auto reg_exists=[&](std::uint64_t key,const std::u16string& subkey,std::u16string_view value){
        GuestScratch strings(*this,memory,state);const auto path=strings.text(subkey),field=strings.text(std::u16string(value));if(!path || !field)throw std::bad_alloc();
        memory.store(GuestAddress{size},32,0);
        return (nested_service(state,memory,"advapi32.dll","RegGetValueW",{key,path,field,0xffff,0,0,size})&UINT32_MAX)==0;}; // RRF_RT_ANY
    const auto known=[](const std::u16string& verb)->std::u16string{
        static constexpr std::array<std::pair<std::u16string_view,std::u16string_view>,9> table{{
            {u"open",u"開啟(&O)"},{u"edit",u"編輯(&E)"},{u"print",u"列印(&P)"},{u"printto",u"列印到(&T)"},{u"explore",u"檔案總管(&X)"},
            {u"opennewwindow",u"在新視窗中開啟(&E)"},{u"find",u"搜尋(&F)"},{u"runas",u"以系統管理員身分執行(&A)"},{u"openas",u"開啟檔案(&H)"}}};
        for(const auto& [verb_name,text]:table)if(verb==verb_name)return std::u16string(text);
        return {};};
    for(std::size_t index=0;index<keys.size();++index){
        const auto key=keys[index];
        if(defaults.empty())if(const auto list=reg_text(key,u"shell",u""))
            for(std::size_t at=0;at<list->size();){auto end=list->find_first_of(u", ",at);if(end==list->npos)end=list->size();if(end>at)defaults.push_back(menu_fold(list->substr(at,end-at)));at=end+1;}
        std::vector<std::u16string> names;
        {
            GuestScratch strings(*this,memory,state);const auto shell_text=strings.text(u"shell");if(!shell_text)throw std::bad_alloc();
            memory.store(GuestAddress{slot},bits,0);
            if(nested_service(state,memory,"advapi32.dll","RegOpenKeyExW",{key,shell_text,0,0x20019,slot})&UINT32_MAX)continue; // KEY_READ
            const auto shell=memory.load(GuestAddress{slot},bits);
            for(std::uint32_t i=0;i<256;++i){
                memory.store(GuestAddress{length},32,256);
                const auto status=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegEnumKeyExW",{shell,i,name,length,0,0,0,0}));
                if(status==259)break; // ERROR_NO_MORE_ITEMS
                if(status)continue;
                names.push_back(read_utf16_counted(memory,GuestAddress{name},std::min<std::uint32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{length},32)),255)));
            }
            (void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{shell});
        }
        for(const auto& verb:names){
            if(verb.empty() || verb.find(u'\\')!=verb.npos || result.verbs.size()>=256)continue;
            const auto folded=menu_fold(verb);if(seen.contains(folded))continue;
            const auto base=u"shell\\"+verb;
            // ProgrammaticAccessOnly 只是不顯示在選單：以動詞字串呼叫（programmatic）時仍可找到。
            if(reg_exists(key,base,u"LegacyDisable") || (!programmatic && reg_exists(key,base,u"ProgrammaticAccessOnly")) || (!extended && reg_exists(key,base,u"Extended")))continue;
            std::u16string text;
            if(const auto mui=reg_text(key,base,u"MUIVerb")){
                text=*mui;
                if(text.starts_with(u'@')){
                    GuestScratch strings(*this,memory,state);const auto source=strings.text(text);if(!source)throw std::bad_alloc();
                    text=(nested_service(state,memory,"shlwapi.dll","SHLoadIndirectString",{source,label,512,0})&0x80000000U)?std::u16string{}:read_utf16(memory,GuestAddress{label},511);
                }
            }
            if(text.empty())if(const auto value=reg_text(key,base,u""))text=*value;
            if(text.empty())text=known(folded);
            if(text.empty())text=verb;
            seen.insert(folded);result.verbs.push_back({index,verb,std::move(text)});
        }
    }
    for(const auto& candidate:defaults){
        for(std::size_t i=0;i<result.verbs.size() && !result.preferred;++i)if(menu_fold(result.verbs[i].name)==candidate){result.preferred=i;result.explicit_default=true;}
        if(result.preferred)break;
    }
    if(!result.preferred)for(std::size_t i=0;i<result.verbs.size();++i)if(menu_fold(result.verbs[i].name)==u"open"){result.preferred=i;break;}
    if(!result.preferred && !result.verbs.empty())result.preferred=0;
    return result;
}

// 檔案系統項目的關聯類別（HKCR 子機碼名稱）：檔案為 ProgID、SystemFileAssociations\<副檔名>、*、AllFilesystemObjects；資料夾為 Directory、
// Folder、AllFilesystemObjects；磁碟根目錄只有 Drive、Folder（Directory 是檔案資料夾，AllFilesystemObjects 只含檔案與檔案資料夾）。
// 預設右鍵選單（shell 動詞）與內容表（shellex\PropertySheetHandlers）共用。
std::vector<std::u16string> WindowsServices::shell_association_classes(const std::u16string& path){
    std::vector<std::u16string> classes;
    const auto info=filesystem_.information(utf16_to_utf8(path));
    if(!info.error && (info.metadata.attributes&16U)){
        if((path.size()==2 && path[1]==u':') || (path.size()==3 && path[1]==u':' && (path[2]==u'\\' || path[2]==u'/'))){
            classes.push_back(u"Drive");classes.push_back(u"Folder");return classes;}
        classes.push_back(u"Directory");classes.push_back(u"Folder");
    }else{
        const auto slash=path.find_last_of(u'\\'),dot=path.find_last_of(u'.');
        if(dot!=path.npos && (slash==path.npos || dot>slash) && dot+1<path.size()){
            const auto extension=path.substr(dot);std::u16string progid;
            if(!query_association(0,20,extension,u"",progid) && !progid.empty())classes.push_back(progid); // ASSOCSTR_PROGID
            classes.push_back(u"SystemFileAssociations\\"+extension);
        }
        classes.push_back(u"*");
    }
    classes.push_back(u"AllFilesystemObjects");
    return classes;
}

// 上述類別中存在的機碼（KEY_READ），由呼叫端關閉。
std::vector<std::uint64_t> WindowsServices::shell_association_keys(GuestState& state,GuestMemory& memory,const std::u16string& path){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto classes=shell_association_classes(path);
    std::vector<std::uint64_t> keys;GuestScratch scratch(*this,memory,state);const auto slot=scratch.allocate(8);if(!slot)throw std::bad_alloc();
    for(const auto& name:classes){
        GuestScratch strings(*this,memory,state);const auto text=strings.text(name);if(!text)throw std::bad_alloc();memory.store(GuestAddress{slot},bits,0);
        if(!(nested_service(state,memory,"advapi32.dll","RegOpenKeyExW",{0x80000000U,text,0,0x20019,slot})&UINT32_MAX))keys.push_back(memory.load(GuestAddress{slot},bits)); // HKEY_CLASSES_ROOT、KEY_READ
    }
    return keys;
}

// PIDL 複製到引擎配置的區塊（呼叫端可在建立選單後釋放原本的 PIDL）；每個項目長度至少 2、總長不超過 64 KiB。
std::uint64_t WindowsServices::copy_shell_pidl(GuestMemory& memory,std::uint64_t pidl){
    std::uint64_t total=0;
    for(;;){const auto cb=static_cast<std::uint32_t>(memory.load(GuestAddress{pidl+total},16));if(!cb)break;if(cb<2)throw std::invalid_argument("PIDL 項目長度錯誤");total+=cb;if(total>65536)throw std::invalid_argument("PIDL 過長");}
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(total));if(total)memory.read(GuestAddress{pidl},bytes);bytes.push_back(0);bytes.push_back(0);
    const auto copy=allocate_heap(memory,bytes.size());if(!copy)throw std::bad_alloc();memory.write(GuestAddress{copy},bytes);return copy;
}

std::uint64_t WindowsServices::create_shell_context_menu(GuestMemory& memory,ShellContextMenu& menu){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    if(shell_context_menus_.size()>=4096)return 0;
    static constexpr std::array<std::string_view,2> families{"internal-shell-context-menu","internal-shell-context-site"};
    for(std::size_t kind=0;kind<families.size();++kind){
        auto& table=shell_context_menu_vtables_[kind];if(table)continue;
        std::vector<std::string_view> methods;for(const auto& entry:shell_item_service_descriptors())if(entry.family==families[kind])methods.push_back(entry.symbol);
        const auto address=runtime_allocate(memory,{},methods.size()*unit);if(!address)return 0;
        for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{address+i*unit},bits,resolve(families[kind],methods[i]).value);
        table=address;
    }
    const auto object=allocate_heap(memory,2ULL*unit);if(!object)return 0;
    memory.store(GuestAddress{object},bits,shell_context_menu_vtables_[0]);memory.store(GuestAddress{object+unit},bits,shell_context_menu_vtables_[1]);
    shell_context_menus_.emplace(object,std::move(menu));menu=ShellContextMenu{}; // 已移交：呼叫端不可再釋放
    return object;
}

// 選單自己持有的同步資源：複製的登錄機碼與 PIDL。介面參照由呼叫端以客體回呼釋放。
void WindowsServices::free_shell_context_menu_resources(GuestState& state,GuestMemory& memory,const ShellContextMenu& menu){
    for(const auto key:menu.keys)(void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{key});
    const auto release=[&](std::uint64_t pidl){if(!pidl)return;gui_.shell_pidls.erase(pidl);gui_.task_allocations.erase(pidl);(void)free_heap(memory,pidl,state);};
    release(menu.folder_pidl);for(const auto pidl:menu.child_pidls)release(pidl);
}

std::optional<std::uint32_t> WindowsServices::invoke_shell_context_menu(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;const auto family=service.family;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto done=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    // 續行完成後 API 會以進入點狀態重入一次取回結果：建立、釋放與各方法都不可重做（Release 已刪除物件、建立已寫入輸出）。
    for(const std::string_view kind:{"ShellMenuCreate","ShellMenuRelease","ShellMenuQuery","ShellMenuInvoke","ShellMenuString","ShellMenuMessage","ShellMenuSite"})
        if(service_callback::completed(this,threads_.current,kind,state))
            return nested_continuation(state,memory,kind,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{
                throw HostCallFault("預設右鍵選單續行不應重新建立");});
    if(symbol=="SHCreateDefaultContextMenu" || symbol=="CDefFolderMenu_Create2"){
        // SHCreateDefaultContextMenu(const DEFCONTEXTMENU*, REFIID, void**)：DEFCONTEXTMENU｛hwnd, pcmcb, pidlFolder, psf, cidl, apidl,
        // punkAssociationInfo, cKeys, aKeys｝（x86 0／4／8／12／16／20／24／28／32；x64 0／8／16／24／32／40／48／56／64）。沒有 aKeys 時以
        // punkAssociationInfo 的 IQueryAssociations::GetKey(ASSOCKEY_CLASS／ASSOCKEY_BASECLASS) 取得機碼。
        // CDefFolderMenu_Create2(pidlFolder, hwnd, cidl, apidl, psf, pfn, nKeys, ahkeys, IContextMenu**)。機碼都複製一份（RegOpenKeyExW(key, NULL)）。
        const bool legacy=symbol=="CDefFolderMenu_Create2";const auto out=arg(legacy?8:2);
        if(!out)return done(pointer_error);memory.check(GuestAddress{out},unit,Access::Write);memory.store(GuestAddress{out},bits,0);
        Guid requested=context_menu_iid;
        if(!legacy){
            if(!arg(0) || !arg(1))return done(invalid);
            requested=guid(memory,arg(1));if(!context_menu_interface(requested) && requested!=object_with_site_iid)return done(no_interface);
        }
        return nested_continuation(state,memory,"ShellMenuCreate",[this,service,legacy,requested](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto handle=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
            const auto load=[&](std::uint64_t at){return handle(m.load(GuestAddress{at},width));};
            const auto method=[&](std::uint64_t object,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{object},width)+index*size},width);};
            const auto failed=[](std::uint32_t status){return (status&0x80000000U)!=0;};
            std::uint64_t window=0,callback_object=0,callback_function=0,folder_pidl=0,folder_object=0,apidl=0,association=0,key_array=0;std::uint32_t count=0,key_count=0;
            ShellContextMenu menu;std::uint32_t status=0;
            const auto copy_pidl=[&](std::uint64_t pidl){return copy_shell_pidl(m,pidl);};
            try{
                if(legacy){folder_pidl=call(0);window=call(1);count=static_cast<std::uint32_t>(call(2));apidl=call(3);folder_object=call(4);callback_function=call(5);
                    key_count=static_cast<std::uint32_t>(call(6));key_array=call(7);}
                else{
                    const auto p=call(0);window=load(p);callback_object=load(p+size);folder_pidl=load(p+2*size);folder_object=load(p+3*size);
                    count=static_cast<std::uint32_t>(m.load(GuestAddress{p+4*size},32));apidl=load(p+(x86_?20:40));association=load(p+(x86_?24:48));
                    key_count=static_cast<std::uint32_t>(m.load(GuestAddress{p+(x86_?28:56)},32));key_array=load(p+(x86_?32:64));
                }
                if((count && !apidl) || count>16384 || key_count>64 || (key_count && !key_array))co_return finish(invalid);
                menu.window=window;
                if(folder_pidl)menu.folder_pidl=copy_pidl(folder_pidl);
                for(std::uint32_t i=0;i<count;++i){const auto child=load(apidl+std::uint64_t{i}*size);if(!child)throw std::invalid_argument("apidl 含 NULL");menu.child_pidls.push_back(copy_pidl(child));}
                GuestScratch scratch(*this,m,s);const auto slot=scratch.allocate(8);if(!slot)throw std::bad_alloc();
                for(std::uint32_t i=0;i<key_count;++i){
                    const auto key=load(key_array+std::uint64_t{i}*size);if(!key)continue;m.store(GuestAddress{slot},width,0);
                    if(!(nested_service(s,m,"advapi32.dll","RegOpenKeyExW",{key,0,0,0x20019,slot})&UINT32_MAX))menu.keys.push_back(load(slot));
                }
                // 父資料夾路徑：pidlFolder（空 PIDL 為桌面）或引擎資料夾物件；客體資料夾以 IPersistFolder2::GetCurFolder 取得。
                if(menu.folder_pidl)menu.folder=m.load(GuestAddress{menu.folder_pidl},16)?shell_pidl_path(m,menu.folder_pidl):std::optional<std::u16string>{u""};
                else if(const auto found=gui_.shell_folders.find(folder_object);folder_object && found!=gui_.shell_folders.end()){
                    menu.folder=found->second.path;
                    if(!menu.folder->empty()){menu.folder_pidl=shell_make_pidl(m,*menu.folder);if(!menu.folder_pidl)throw std::bad_alloc();}
                }
            }catch(const std::bad_alloc&){status=no_memory;}catch(const std::invalid_argument&){status=invalid;}catch(const MemoryFault&){status=invalid;}
            if(status){free_shell_context_menu_resources(s,m,menu);co_return finish(status);}
            if(!menu.folder && !menu.folder_pidl && folder_object){
                GuestScratch scratch(*this,m,s);const auto iid=scratch.allocate(16),slot=scratch.allocate(8);
                if(iid && slot){
                    m.write(GuestAddress{iid},persist_folder2_iid);m.store(GuestAddress{slot},width,0);
                    if(!failed(co_await service_callback::call(method(folder_object,0),{folder_object,iid,slot}))){
                        const auto persist=load(slot);m.store(GuestAddress{slot},width,0);
                        if(persist && !failed(co_await service_callback::call(method(persist,5),{persist,slot}))){ // IPersistFolder2::GetCurFolder
                            const auto current=load(slot);
                            if(current){
                                try{menu.folder_pidl=copy_pidl(current);menu.folder=m.load(GuestAddress{current},16)?shell_pidl_path(m,current):std::optional<std::u16string>{u""};}
                                catch(const std::bad_alloc&){status=no_memory;}catch(const std::invalid_argument&){}catch(const MemoryFault&){}
                                (void)co_await service_callback::call(resolve("ole32.dll","CoTaskMemFree").value,{current});
                            }
                        }
                        if(persist)(void)co_await service_callback::call(method(persist,2),{persist});
                    }
                }
                if(status){free_shell_context_menu_resources(s,m,menu);co_return finish(status);}
            }
            try{
                for(const auto child:menu.child_pidls){
                    std::optional<std::u16string> path;
                    if(menu.folder)path=menu.folder->empty()?shell_pidl_path(m,child):shell_pidl_path(m,child,*menu.folder);
                    menu.items.push_back(path.value_or(u""));
                }
            }catch(const std::bad_alloc&){status=no_memory;}catch(const std::invalid_argument&){status=invalid;}catch(const MemoryFault&){status=invalid;}
            if(status){free_shell_context_menu_resources(s,m,menu);co_return finish(status);}
            if(!legacy && !key_count && association){
                GuestScratch scratch(*this,m,s);const auto iid=scratch.allocate(16),slot=scratch.allocate(8);
                if(iid && slot){
                    m.write(GuestAddress{iid},query_associations_iid);m.store(GuestAddress{slot},width,0);
                    if(!failed(co_await service_callback::call(method(association,0),{association,iid,slot}))){
                        const auto query=load(slot);
                        if(query){
                            for(const std::uint32_t kind:{3U,4U}){ // ASSOCKEY_CLASS、ASSOCKEY_BASECLASS
                                m.store(GuestAddress{slot},width,0);
                                if(!failed(co_await service_callback::call(method(query,5),{query,0,kind,0,slot})))if(const auto key=load(slot))menu.keys.push_back(key);
                            }
                            (void)co_await service_callback::call(method(query,2),{query});
                        }
                    }
                }
            }
            if(folder_object){(void)co_await service_callback::call(method(folder_object,1),{folder_object});menu.folder_object=folder_object;}
            if(callback_object){(void)co_await service_callback::call(method(callback_object,1),{callback_object});menu.callback_object=callback_object;}
            menu.callback_function=callback_function;
            std::uint64_t object=0;
            try{object=create_shell_context_menu(m,menu);}catch(const std::bad_alloc&){object=0;}
            if(!object){
                free_shell_context_menu_resources(s,m,menu);
                for(const auto held:{menu.folder_object,menu.callback_object})if(held)(void)co_await service_callback::call(method(held,2),{held});
                co_return finish(no_memory);
            }
            m.store(GuestAddress{call(legacy?8:2)},width,requested==object_with_site_iid?object+size:object);
            co_return finish(0);
        });
    }
    const bool site_interface=family=="internal-shell-context-site";const auto object=site_interface?arg(0)-unit:arg(0);
    const auto found=shell_context_menus_.find(object);if(found==shell_context_menus_.end())return done(0x80010108U); // RPC_E_DISCONNECTED
    auto& menu=found->second;
    if(symbol=="QueryInterface"){
        if(!arg(2))return done(pointer_error);memory.store(GuestAddress{arg(2)},bits,0);if(!arg(1))return done(pointer_error);
        const auto iid=guid(memory,arg(1));
        if(context_menu_interface(iid)){++menu.references;memory.store(GuestAddress{arg(2)},bits,object);return done(0);}
        if(iid==object_with_site_iid){++menu.references;memory.store(GuestAddress{arg(2)},bits,object+unit);return done(0);}
        return done(no_interface);
    }
    if(symbol=="AddRef")return done(++menu.references);
    if(symbol=="Release"){
        if(--menu.references)return done(menu.references);
        const auto released=std::move(menu);shell_context_menus_.erase(found);
        free_shell_context_menu_resources(state,memory,released);(void)free_heap(memory,object,state);
        std::vector<std::uint64_t> interfaces;for(const auto held:{released.folder_object,released.callback_object,released.site,released.data_object})if(held)interfaces.push_back(held);
        if(interfaces.empty())return done(0);
        return nested_continuation(state,memory,"ShellMenuRelease",[this,service,interfaces](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
            for(const auto held:interfaces)(void)co_await service_callback::call(m.load(GuestAddress{m.load(GuestAddress{held},width)+2*size},width),{held});
            call.return_to(s,0);co_return std::nullopt;});
    }
    // 沒有回呼時 HandleMenuMsg／HandleMenuMsg2 不需要續行。
    if(symbol=="HandleMenuMsg" || symbol=="HandleMenuMsg2"){
        if(symbol=="HandleMenuMsg2" && arg(4))memory.store(GuestAddress{arg(4)},bits,0);
        const auto message=static_cast<std::uint32_t>(arg(1));
        if((!menu.callback_object && !menu.callback_function) || (message!=0x117 && message!=0x2b && message!=0x2c))return done(0);
    }
    if(symbol=="GetCommandString"){
        // (idCmd, uType, pReserved, pszName, cchMax)：自己的項目同步回答；回呼合併的項目才需要續行。
        const auto offset=arg(1);const auto type=static_cast<std::uint32_t>(arg(2));const auto name=arg(4);const auto capacity=static_cast<std::uint32_t>(arg(5));
        if(!menu.queried || offset>=0x10000)return done(invalid);
        const bool callback_item=(offset>=menu.callback_first && offset<menu.callback_end) || (offset>=menu.bottom_first && offset<menu.bottom_end);
        if(!callback_item){
            const auto command=std::find_if(menu.commands.begin(),menu.commands.end(),[&](const auto& item){return item.offset==offset;});
            if(command==menu.commands.end())return done(invalid);
            if(type==2 || type==6)return done(0); // GCS_VALIDATEA／W
            if(type!=0 && type!=4)return done(0x80004001U); // 說明文字與圖示：E_NOTIMPL
            if(!name || !capacity)return done(invalid);
            auto text=command->name;if(text.size()>=capacity)text.resize(capacity-1);
            if(type==4){auto bytes=utf16_bytes(text);memory.write(GuestAddress{name},bytes);}
            else{
                // ANSI 依程序碼頁轉換，截斷時不切開雙位元組字元。
                const auto ansi=utf16_to_ansi(text);std::vector<std::uint8_t> bytes(ansi.begin(),ansi.begin()+static_cast<std::ptrdiff_t>(ansi_prefix_length(ansi,capacity-1)));
                bytes.push_back(0);memory.write(GuestAddress{name},bytes);
            }
            return done(0);
        }
    }
    const auto kind=symbol=="QueryContextMenu"?std::string_view{"ShellMenuQuery"}:symbol=="InvokeCommand"?std::string_view{"ShellMenuInvoke"}:
                    symbol=="GetCommandString"?std::string_view{"ShellMenuString"}:symbol.starts_with("HandleMenuMsg")?std::string_view{"ShellMenuMessage"}:std::string_view{"ShellMenuSite"};
    return nested_continuation(state,memory,kind,[this,service,object](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto name=service.symbol;const unsigned size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(size*8);
        const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        const auto handle=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
        const auto load=[&](std::uint64_t at){return handle(m.load(GuestAddress{at},width));};
        const auto method=[&](std::uint64_t target,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{target},width)+index*size},width);};
        const auto failed=[](std::uint32_t status){return (status&0x80000000U)!=0;};
        const auto api=[&](std::string_view dll,std::string_view function){return resolve(dll,function).value;};
        // 每次回呼後物件可能已被釋放（回呼內 Release），需要時重新查表。
        const auto lookup=[this,object]()->ShellContextMenu*{const auto found=shell_context_menus_.find(object);return found==shell_context_menus_.end()?nullptr:&found->second;};
        if(!lookup())co_return finish(0x8000ffffU);
        // 選取項目的資料物件：與 Windows 相同，第一次需要時先向資料夾取 IShellFolder::GetUIObjectOf(IID_IDataObject)（命名空間擴充的私有
        // 格式與介面），沒有資料夾或取得失敗才以 SHCreateDataObject 建立；選單持有一個參照。
        const auto data_object=[&]()->service_callback::Task<std::uint64_t>{
            auto* menu=lookup();if(!menu || menu->child_pidls.empty())co_return 0;
            if(menu->data_object)co_return menu->data_object;
            GuestScratch scratch(*this,m,s);const auto count=menu->child_pidls.size();
            const auto iid=scratch.allocate(16),slot=scratch.allocate(8),array=scratch.allocate(count*size);if(!iid || !slot || !array)co_return 0;
            const auto prepare=[&](const ShellContextMenu& current){
                m.write(GuestAddress{iid},data_object_iid);m.store(GuestAddress{slot},width,0);
                for(std::size_t i=0;i<count;++i)m.store(GuestAddress{array+i*size},width,current.child_pidls[i]);};
            std::uint64_t created=0;
            if(const auto folder=menu->folder_object){
                prepare(*menu);
                const auto status=co_await service_callback::call(method(folder,10),{folder,menu->window,count,array,iid,0,slot}); // GetUIObjectOf
                created=failed(status)?0:load(slot);
                menu=lookup();
                if(!menu || menu->child_pidls.size()!=count){if(created)(void)co_await service_callback::call(method(created,2),{created});co_return 0;}
            }
            if(!created){
                prepare(*menu);
                const auto status=co_await service_callback::call(api("shell32.dll","SHCreateDataObject"),{menu->folder_pidl,count,array,0,iid,slot});
                created=failed(status)?0:load(slot);
            }
            menu=lookup();
            if(menu && !menu->data_object){menu->data_object=created;co_return created;}
            if(created)(void)co_await service_callback::call(method(created,2),{created});
            co_return menu?menu->data_object:0;};
        // 呼叫端回呼：IContextMenuCB::CallBack(psf, hwnd, pdtobj, uMsg, wParam, lParam) 或 LPFNDFMCALLBACK；沒有回呼時 E_NOTIMPL。
        const auto callback=[&](std::uint32_t message,std::uint64_t wparam,std::uint64_t lparam)->service_callback::Task<std::uint32_t>{
            auto* menu=lookup();if(!menu || (!menu->callback_object && !menu->callback_function))co_return 0x80004001U;
            const auto data=co_await data_object();menu=lookup();if(!menu)co_return 0x8000ffffU;
            const auto target=menu->callback_object,function=menu->callback_function,folder=menu->folder_object,window=menu->window;
            if(target)co_return co_await service_callback::call(method(target,3),{target,folder,window,data,message,wparam,lparam});
            co_return co_await service_callback::call(function,{folder,window,data,message,wparam,lparam});};
        const auto attributes_of=[&](std::uint32_t requested)->service_callback::Task<std::uint32_t>{
            auto* menu=lookup();if(!menu || menu->child_pidls.empty())co_return 0;
            if(const auto folder=menu->folder_object){
                GuestScratch scratch(*this,m,s);const auto count=menu->child_pidls.size();const auto value=scratch.allocate(4),array=scratch.allocate(count*size);if(!value || !array)co_return 0;
                m.store(GuestAddress{value},32,requested);for(std::size_t i=0;i<count;++i)m.store(GuestAddress{array+i*size},width,menu->child_pidls[i]);
                if(failed(co_await service_callback::call(method(folder,9),{folder,count,array,value})))co_return 0; // IShellFolder::GetAttributesOf
                co_return static_cast<std::uint32_t>(m.load(GuestAddress{value},32))&requested;
            }
            std::uint32_t combined=requested;
            for(const auto& path:menu->items){std::uint32_t masked=0;if(path.empty() || shell_path_attributes(path,requested,masked))co_return 0;combined&=masked;}
            co_return combined;};
        const auto text_of=[&](GuestScratch& scratch,const std::u16string& text)->std::uint64_t{const auto at=scratch.text(text);if(!at)throw std::bad_alloc();return at;};
        // 雙 NUL 結尾的路徑清單（SHFileOperationW 的 pFrom／pTo）。
        const auto path_list=[&](GuestScratch& scratch,const std::vector<std::u16string>& paths)->std::uint64_t{
            std::vector<std::uint8_t> bytes;for(const auto& path:paths){const auto part=utf16_bytes(path);bytes.insert(bytes.end(),part.begin(),part.end());}
            bytes.push_back(0);bytes.push_back(0);if(bytes.size()>16U*1024U*1024U)throw std::bad_alloc();
            const auto at=scratch.allocate(bytes.size());if(!at)throw std::bad_alloc();m.write(GuestAddress{at},bytes);return at;};
        // SHFILEOPSTRUCTW：x64 hwnd 0, wFunc 8, pFrom 16, pTo 24, fFlags 32, fAnyOperationsAborted 36（共 56）；x86 為 1 位元組對齊：0／4／8／12／16／18（共 30）。
        const auto file_operation=[&](std::uint64_t window,std::uint32_t function,const std::vector<std::u16string>& from,const std::u16string& to,std::uint32_t flags)->service_callback::Task<std::uint32_t>{
            GuestScratch scratch(*this,m,s);const unsigned bytes=x86_?30U:56U;const auto op=scratch.allocate(bytes);if(!op)co_return 0x8007000eU;
            m.fill(GuestAddress{op},0,bytes);m.store(GuestAddress{op},width,window);m.store(GuestAddress{op+(x86_?4:8)},32,function);
            m.store(GuestAddress{op+(x86_?8:16)},width,path_list(scratch,from));if(!to.empty())m.store(GuestAddress{op+(x86_?12:24)},width,path_list(scratch,{to}));
            m.store(GuestAddress{op+(x86_?16:32)},16,flags);
            const auto result=co_await service_callback::call(api("shell32.dll","SHFileOperationW"),{op});
            if(result)co_return 0x80070000U|(result&0xffffU);
            co_return m.load(GuestAddress{op+(x86_?18:36)},32)?0x800704c7U:0U;}; // 使用者取消：HRESULT_FROM_WIN32(ERROR_CANCELLED)
        // 在 directory 建立指向 target 的捷徑「名稱 - 捷徑.lnk」（名稱重複時加「 (2)」…）。
        const auto make_link=[&](const std::u16string& target,const std::u16string& directory)->service_callback::Task<std::uint32_t>{
            if(target.empty() || directory.empty())co_return 0x80004005U;
            auto leaf=target;while(leaf.size()>3 && leaf.back()==u'\\')leaf.pop_back();
            if(leaf.size()<=3 && leaf.size()>=2 && leaf[1]==u':')leaf=leaf.substr(0,1);else if(const auto slash=leaf.find_last_of(u'\\');slash!=leaf.npos)leaf=leaf.substr(slash+1);
            const auto prefix=directory+(directory.back()==u'\\'?u"":u"\\")+leaf+u" - 捷徑";std::u16string path;
            for(unsigned n=1;n<=100 && path.empty();++n){const auto candidate=prefix+(n>1?u" ("+utf8_to_utf16(std::to_string(n))+u")":u"")+u".lnk";
                if(filesystem_.information(utf16_to_utf8(candidate)).error==2)path=candidate;}
            if(path.empty())co_return 0x800700b7U; // ERROR_ALREADY_EXISTS
            GuestScratch scratch(*this,m,s);const auto clsid=scratch.allocate(16),iid=scratch.allocate(16),slot=scratch.allocate(8);if(!clsid || !iid || !slot)co_return 0x8007000eU;
            m.write(GuestAddress{clsid},shell_link_clsid);m.write(GuestAddress{iid},shell_link_iid);m.store(GuestAddress{slot},width,0);
            auto status=co_await service_callback::call(api("ole32.dll","CoCreateInstance"),{clsid,0,1,iid,slot}); // CLSCTX_INPROC_SERVER
            if(failed(status))co_return status;
            const auto link=load(slot);
            status=co_await service_callback::call(method(link,20),{link,text_of(scratch,target)}); // IShellLinkW::SetPath
            if(!failed(status)){
                m.write(GuestAddress{iid},persist_file_iid);m.store(GuestAddress{slot},width,0);
                status=co_await service_callback::call(method(link,0),{link,iid,slot});
                if(!failed(status)){const auto file=load(slot);status=co_await service_callback::call(method(file,6),{file,text_of(scratch,path),1});(void)co_await service_callback::call(method(file,2),{file});} // IPersistFile::Save
            }
            (void)co_await service_callback::call(method(link,2),{link});
            co_return failed(status)?status:0U;};
        try{
            if(name=="QueryContextMenu"){
                // (hmenu, indexMenu, idCmdFirst, idCmdLast, uFlags)：回傳 MAKE_HRESULT(SEVERITY_SUCCESS, 0, 最大位移＋1)。
                const auto menu_handle=handle(call(1));const auto index=static_cast<std::uint32_t>(call(2)),first=static_cast<std::uint32_t>(call(3)),last=static_cast<std::uint32_t>(call(4));
                auto flags=static_cast<std::uint32_t>(call(5));
                if(!(nested_service(s,m,"user32.dll","IsMenu",{menu_handle})&UINT32_MAX))co_return finish(invalid);
                if(first>last)co_return finish(0);
                {
                    GuestScratch scratch(*this,m,s);const auto value=scratch.allocate(4);if(!value)co_return finish(no_memory);m.store(GuestAddress{value},32,flags);
                    if(co_await callback(18,flags,value)==0)flags=static_cast<std::uint32_t>(m.load(GuestAddress{value},32)); // DFM_MODIFYQCMFLAGS
                }
                auto* menu=lookup();if(!menu)co_return finish(0x8000ffffU);
                const auto verbs=shell_menu_verbs(s,m,menu->keys,(flags&0x100U)!=0); // CMF_EXTENDEDVERBS
                std::vector<ShellMenuCommand> commands;std::uint32_t next=0,callback_first=0,callback_end=0,bottom_first=0,bottom_end=0;
                std::optional<std::uint32_t> preferred;bool preferred_fixed=false; // 預設項目在選單建好後才決定（DFM_GETDEFSTATICID）
                const bool append=index==UINT32_MAX;std::uint32_t position=index;
                const auto existing=static_cast<std::int32_t>(nested_service(s,m,"user32.dll","GetMenuItemCount",{menu_handle}));
                const bool at_start=append?existing<=0:position==0;bool inserted=false,separator_wanted=false;
                const auto advance=[&](std::uint32_t added){if(!append)position+=added;};
                const auto separate=[&]{if(inserted || !at_start)separator_wanted=true;};
                // MF_BYPOSITION（0x400）｜MF_STRING；ID 為 idCmdFirst＋位移，超出 idCmdLast 時不再加入。
                const auto add=[&](const std::u16string& text,std::uint32_t extra)->std::optional<std::uint32_t>{
                    if(next>=0x7fff || std::uint64_t{first}+next>last)return std::nullopt;
                    GuestScratch scratch(*this,m,s);
                    if(separator_wanted){if(nested_service(s,m,"user32.dll","InsertMenuW",{menu_handle,append?UINT32_MAX:position,0xc00U,0,0})&UINT32_MAX)advance(1);separator_wanted=false;}
                    if(!(nested_service(s,m,"user32.dll","InsertMenuW",{menu_handle,append?UINT32_MAX:position,0x400U|extra,std::uint64_t{first}+next,text_of(scratch,text)})&UINT32_MAX))return std::nullopt;
                    advance(1);inserted=true;return next++;};
                if(!(flags&0x8U)){ // CMF_NOVERBS
                    for(std::size_t i=0;i<verbs.verbs.size();++i){
                        if((flags&0x1U) && (!verbs.preferred || *verbs.preferred!=i))continue; // CMF_DEFAULTONLY：只加入預設動詞
                        const auto& verb=verbs.verbs[i];const auto offset=add(verb.text,0);if(!offset)break;
                        commands.push_back({*offset,0,0,verb.key,verb.name});
                        if(verbs.preferred && *verbs.preferred==i){preferred=*offset;preferred_fixed=verbs.explicit_default || menu_fold(verb.name)==u"open";}
                    }
                }
                {
                    // DFM_MERGECONTEXTMENU：QCMINFO｛hmenu, indexMenu, idCmdFirst, idCmdLast, pIdMap｝（x86 0／4／8／12／16；x64 0／8／12／16／24）。
                    GuestScratch scratch(*this,m,s);const unsigned bytes=x86_?20U:32U;const auto info=scratch.allocate(bytes);if(!info)co_return finish(no_memory);
                    m.fill(GuestAddress{info},0,bytes);m.store(GuestAddress{info},width,menu_handle);m.store(GuestAddress{info+size},32,append?UINT32_MAX:position);
                    m.store(GuestAddress{info+(x86_?8:12)},32,first+next);m.store(GuestAddress{info+(x86_?12:16)},32,last);
                    const auto before=static_cast<std::int32_t>(nested_service(s,m,"user32.dll","GetMenuItemCount",{menu_handle}));
                    (void)co_await callback(1,flags,info);
                    const auto after=static_cast<std::int32_t>(nested_service(s,m,"user32.dll","GetMenuItemCount",{menu_handle}));
                    const auto moved=static_cast<std::uint32_t>(m.load(GuestAddress{info+(x86_?8:12)},32));
                    if(moved>first+next && std::uint64_t{moved}<=std::uint64_t{last}+1){callback_first=next;next=moved-first;callback_end=next;}
                    if(after>before){advance(static_cast<std::uint32_t>(after-before));inserted=true;separator_wanted=false;}
                }
                menu=lookup();if(!menu)co_return finish(0x8000ffffU);
                if(!(flags&0x3U)){ // CMF_DEFAULTONLY／CMF_VERBSONLY 不加標準項目
                    const auto add_standard=[&](std::size_t which,std::uint32_t extra){
                        const auto& command=standard_menu_commands[which];if(const auto offset=add(std::u16string(command.text),extra))
                            commands.push_back({*offset,1,command.dfm,0,std::u16string(command.name)});};
                    if(!menu->child_pidls.empty()){
                        const auto attributes=co_await attributes_of(0x77U); // CANCOPY、CANMOVE、CANLINK、CANRENAME、CANDELETE、HASPROPSHEET
                        separate();
                        if(attributes&0x2U)add_standard(0,0);
                        if(attributes&0x1U)add_standard(1,0);
                        separate();
                        if(attributes&0x4U)add_standard(2,0);
                        if(attributes&0x20U)add_standard(3,0);
                        if((attributes&0x10U) && (flags&0x10U))add_standard(4,0); // CMF_CANRENAME
                        separate();
                        if(attributes&0x40U)add_standard(5,0);
                    }else if(menu->folder){
                        const auto registered=[&]{GuestScratch scratch(*this,m,s);return nested_service(s,m,"user32.dll","RegisterClipboardFormatW",{text_of(scratch,u"Shell IDList Array")})&UINT32_MAX;}();
                        const bool available=(nested_service(s,m,"user32.dll","IsClipboardFormatAvailable",{15})&UINT32_MAX) || // CF_HDROP
                                             (registered && (nested_service(s,m,"user32.dll","IsClipboardFormatAvailable",{registered})&UINT32_MAX));
                        separate();add_standard(6,available?0:1);add_standard(7,available?0:1); // MF_GRAYED
                    }
                }
                {
                    // DFM_MERGECONTEXTMENU_BOTTOM：標準項目之後再讓回呼合併；回呼項目以這次 QCMINFO 的 idCmdFirst 為基準計算相對位移。
                    GuestScratch scratch(*this,m,s);const unsigned bytes=x86_?20U:32U;const auto info=scratch.allocate(bytes);if(!info)co_return finish(no_memory);
                    m.fill(GuestAddress{info},0,bytes);m.store(GuestAddress{info},width,menu_handle);m.store(GuestAddress{info+size},32,append?UINT32_MAX:position);
                    m.store(GuestAddress{info+(x86_?8:12)},32,first+next);m.store(GuestAddress{info+(x86_?12:16)},32,last);
                    const auto before=static_cast<std::int32_t>(nested_service(s,m,"user32.dll","GetMenuItemCount",{menu_handle}));
                    (void)co_await callback(17,flags,info);
                    const auto after=static_cast<std::int32_t>(nested_service(s,m,"user32.dll","GetMenuItemCount",{menu_handle}));
                    const auto moved=static_cast<std::uint32_t>(m.load(GuestAddress{info+(x86_?8:12)},32));
                    if(moved>first+next && std::uint64_t{moved}<=std::uint64_t{last}+1){bottom_first=next;next=moved-first;bottom_end=next;}
                    if(after>before)advance(static_cast<std::uint32_t>(after-before));
                }
                // 預設項目：CMF_NODEFAULT 不設定；回呼（DFM_MERGECONTEXTMENU／_BOTTOM）或呼叫端已設定預設項目時保留不動
                //（GetMenuDefaultItem(GMDI_USEDISABLED) 不是 -1）；CMF_DONOTPICKDEFAULT 只在登錄明確指定時設定。登錄明確指定或 open 直接採用，
                // 否則先問回呼 DFM_GETDEFSTATICID（lParam 指向 INT_PTR，回傳 DFM_CMD_*），找不到才用第一個動詞。
                const bool has_default=(nested_service(s,m,"user32.dll","GetMenuDefaultItem",{menu_handle,0,1})&UINT32_MAX)!=UINT32_MAX;
                if(!has_default && !(flags&0x20U) && (!(flags&0x2000U) || verbs.explicit_default)){
                    std::optional<std::uint32_t> chosen=preferred_fixed?preferred:std::nullopt;
                    if(!chosen && !(flags&0x2000U)){
                        GuestScratch scratch(*this,m,s);const auto id=scratch.allocate(8);if(!id)co_return finish(no_memory);m.store(GuestAddress{id},64,0);
                        if(co_await callback(14,0,id)==0){
                            const auto dfm=static_cast<std::uint32_t>(m.load(GuestAddress{id},32));
                            for(const auto& command:commands)if(command.kind==1 && command.dfm==dfm){chosen=command.offset;break;}
                        }
                    }
                    if(!chosen)chosen=preferred;
                    if(chosen)(void)nested_service(s,m,"user32.dll","SetMenuDefaultItem",{menu_handle,std::uint64_t{first}+*chosen,0});
                }
                menu=lookup();if(!menu)co_return finish(0x8000ffffU);
                menu->commands=std::move(commands);menu->queried=true;menu->first=first;menu->callback_first=callback_first;menu->callback_end=callback_end;
                menu->bottom_first=bottom_first;menu->bottom_end=bottom_end;
                co_return finish(next);
            }
            if(name=="InvokeCommand"){
                // CMINVOKECOMMANDINFO(EX)：cbSize, fMask, hwnd, lpVerb, lpParameters, lpDirectory, nShow…；EX 另有 lpVerbW, lpParametersW, lpDirectoryW
                //（x86 40／44／48、x64 64／72／80，共 64／104）。lpVerb 的高位字為 0 時是選單位移。
                const auto info=call(1);if(!info)co_return finish(invalid);
                const auto bytes=static_cast<std::uint32_t>(m.load(GuestAddress{info},32));if(bytes<(x86_?36U:56U))co_return finish(invalid);
                const auto mask=static_cast<std::uint32_t>(m.load(GuestAddress{info+4},32));const auto window=load(info+8);
                const auto verb_pointer=load(info+(x86_?12:16)),parameters_pointer=load(info+(x86_?16:24)),directory_pointer=load(info+(x86_?20:32));
                const auto show=static_cast<std::uint32_t>(m.load(GuestAddress{info+(x86_?24:40)},32));
                const bool unicode=(mask&0x4000U) && bytes>=(x86_?64U:104U);
                const auto text=[&](std::uint64_t ansi,unsigned wide_at)->std::u16string{
                    if(unicode)if(const auto wide=load(info+wide_at))return read_utf16(m,GuestAddress{wide},32767);
                    return ansi?ansi_to_utf16_lossy(read_ansi(m,ansi,32767)):std::u16string{};};
                const auto parameters=text(parameters_pointer,x86_?44:72),directory=text(directory_pointer,x86_?48:80);
                auto* menu=lookup();if(!menu)co_return finish(0x8000ffffU);
                std::optional<ShellMenuCommand> command;
                if(verb_pointer<0x10000){
                    const auto offset=static_cast<std::uint32_t>(verb_pointer);
                    if(menu->queried && offset>=menu->callback_first && offset<menu->callback_end)
                        co_return finish(co_await callback(2,offset-menu->callback_first,parameters_pointer)); // DFM_INVOKECOMMAND
                    if(menu->queried && offset>=menu->bottom_first && offset<menu->bottom_end)
                        co_return finish(co_await callback(2,offset-menu->bottom_first,parameters_pointer));
                    for(const auto& item:menu->commands)if(item.offset==offset)command=item;
                    if(!command)co_return finish(invalid);
                }else{
                    const auto verb=menu_fold(text(verb_pointer,x86_?40:64));if(verb.empty())co_return finish(invalid);
                    for(const auto& item:menu->commands)if(menu_fold(item.name)==verb){command=item;break;}
                    if(!command){
                        const auto verbs=shell_menu_verbs(s,m,menu->keys,true,true); // 以字串呼叫時 Extended、ProgrammaticAccessOnly 動詞都可呼叫
                        for(const auto& item:verbs.verbs)if(menu_fold(item.name)==verb){command=ShellMenuCommand{0,0,0,item.key,item.name};break;}
                    }
                    if(!command)for(const auto& item:standard_menu_commands){
                        const bool background=item.name==u"paste" || item.name==u"pastelink";
                        if(verb==item.name && background==menu->child_pidls.empty()){command=ShellMenuCommand{0,1,item.dfm,0,std::u16string(item.name)};break;}
                    }
                    if(!command)co_return finish(0x80070483U); // HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION)
                }
                if(command->kind==0){
                    // 登錄動詞：每個項目（背景選單為資料夾本身）以 ShellExecuteExW(SEE_MASK_CLASSKEY｜SEE_MASK_NOASYNC) 執行。
                    if(command->key>=menu->keys.size())co_return finish(0x8000ffffU);
                    const auto key=menu->keys[command->key];
                    std::vector<std::u16string> targets=menu->child_pidls.empty()?std::vector<std::u16string>{menu->folder.value_or(u"")}:menu->items;
                    const auto working=directory.empty()?menu->folder.value_or(u""):directory;
                    for(const auto& target:targets){
                        if(target.empty())co_return finish(0x80004005U); // 非檔案系統項目
                        GuestScratch scratch(*this,m,s);const unsigned info_size=x86_?60U:112U;const auto execute=scratch.allocate(info_size);if(!execute)co_return finish(no_memory);
                        m.fill(GuestAddress{execute},0,info_size);m.store(GuestAddress{execute},32,info_size);
                        m.store(GuestAddress{execute+4},32,3U|0x100U|(mask&(0x400U|0x8000U|0x800000U))); // SEE_MASK_CLASSKEY｜NOASYNC｜呼叫端的 NO_UI／NO_CONSOLE／NOZONECHECKS
                        m.store(GuestAddress{execute+8},width,window);m.store(GuestAddress{execute+(x86_?12:16)},width,text_of(scratch,command->name));
                        m.store(GuestAddress{execute+(x86_?16:24)},width,text_of(scratch,target));
                        if(!parameters.empty())m.store(GuestAddress{execute+(x86_?20:32)},width,text_of(scratch,parameters));
                        if(!working.empty())m.store(GuestAddress{execute+(x86_?24:40)},width,text_of(scratch,working));
                        m.store(GuestAddress{execute+(x86_?28:48)},32,show);m.store(GuestAddress{execute+(x86_?44:80)},width,key);
                        if(!(co_await service_callback::call(api("shell32.dll","ShellExecuteExW"),{execute})&UINT32_MAX))
                            co_return finish(0x80070000U|((last_error_?last_error_:1155U)&0xffffU));
                    }
                    co_return finish(0);
                }
                // 標準項目：先交給回呼（DFM_INVOKECOMMAND，wParam 為 DFM_CMD_*），回 S_OK 表示已處理；否則執行預設動作。
                if(co_await callback(2,command->dfm,parameters_pointer)==0)co_return finish(0);
                menu=lookup();if(!menu)co_return finish(0x8000ffffU);
                const auto items=menu->items;const auto folder=menu->folder;const bool no_ui=(mask&0x400U)!=0;
                const auto& verb=command->name;
                if(verb==u"delete"){
                    for(const auto& path:items)if(path.empty())co_return finish(0x80004005U);
                    co_return finish(co_await file_operation(window,3,items,u"",((mask&0x10000000U)?0U:0x40U)|(no_ui?0x410U:0U))); // FO_DELETE；FOF_ALLOWUNDO、FOF_NOCONFIRMATION｜FOF_NOERRORUI
                }
                if(verb==u"cut" || verb==u"copy"){
                    const auto data=co_await data_object();if(!data)co_return finish(0x80004005U);
                    GuestScratch scratch(*this,m,s);
                    const auto format=static_cast<std::uint32_t>(nested_service(s,m,"user32.dll","RegisterClipboardFormatW",{text_of(scratch,u"Preferred DropEffect")}));
                    if(format){
                        auto global=nested_service(s,m,"kernel32.dll","GlobalAlloc",{2,4});if(x86_)global&=UINT32_MAX; // GMEM_MOVEABLE
                        if(global){
                            auto locked=nested_service(s,m,"kernel32.dll","GlobalLock",{global});if(x86_)locked&=UINT32_MAX;
                            if(locked){m.store(GuestAddress{locked},32,verb==u"cut"?2U:1U);(void)nested_service(s,m,"kernel32.dll","GlobalUnlock",{global});} // DROPEFFECT_MOVE／COPY
                            // FORMATETC（x86 20／x64 32）與 STGMEDIUM（x86 12／x64 24）；SetData 成功後由資料物件擁有 HGLOBAL。
                            const auto etc=scratch.allocate(x86_?20:32),medium=scratch.allocate(x86_?12:24);
                            if(locked && etc && medium){
                                m.fill(GuestAddress{etc},0,x86_?20:32);m.store(GuestAddress{etc},16,format);m.store(GuestAddress{etc+(x86_?8:16)},32,1);
                                m.store(GuestAddress{etc+(x86_?12:20)},32,UINT32_MAX);m.store(GuestAddress{etc+(x86_?16:24)},32,1);
                                m.fill(GuestAddress{medium},0,x86_?12:24);m.store(GuestAddress{medium},32,1);m.store(GuestAddress{medium+size},width,global);
                                if(failed(co_await service_callback::call(method(data,7),{data,etc,medium,1})))(void)nested_service(s,m,"kernel32.dll","GlobalFree",{global});
                            }else (void)nested_service(s,m,"kernel32.dll","GlobalFree",{global});
                        }
                    }
                    co_return finish(co_await service_callback::call(api("ole32.dll","OleSetClipboard"),{data}));
                }
                if(verb==u"link"){
                    for(const auto& path:items){
                        const auto slash=path.find_last_of(u'\\');if(path.empty() || slash==path.npos)co_return finish(0x80004005U);
                        const auto directory_of=slash<3?path.substr(0,3):path.substr(0,slash);
                        if(const auto status=co_await make_link(path,directory_of))co_return finish(status);
                    }
                    co_return finish(0);
                }
                if(verb==u"rename"){
                    // 只能由檢視開始就地編輯：網站的 IShellBrowser→QueryActiveShellView→IShellView::SelectItem(第一個項目, SVSI_EDIT 等 0x1f)。
                    const auto site=menu->site;const auto child=menu->child_pidls.empty()?0:menu->child_pidls.front();if(!site || !child)co_return finish(0x80004005U);
                    GuestScratch scratch(*this,m,s);const auto service_id=scratch.allocate(16),slot=scratch.allocate(8);if(!service_id || !slot)co_return finish(no_memory);
                    m.write(GuestAddress{service_id},shell_browser_iid);m.store(GuestAddress{slot},width,0);
                    auto status=co_await service_callback::call(api("shlwapi.dll","IUnknown_QueryService"),{site,service_id,service_id,slot});
                    if(failed(status))co_return finish(status);
                    const auto browser=load(slot);m.store(GuestAddress{slot},width,0);
                    status=co_await service_callback::call(method(browser,15),{browser,slot}); // IShellBrowser::QueryActiveShellView
                    if(!failed(status)){const auto view=load(slot);status=co_await service_callback::call(method(view,14),{view,child,0x1f});(void)co_await service_callback::call(method(view,2),{view});} // IShellView::SelectItem
                    (void)co_await service_callback::call(method(browser,2),{browser});
                    co_return finish(failed(status)?status:0U);
                }
                if(verb==u"properties"){
                    // 選取項目的資料物件交給 SHMultiFileProperties（另一條執行緒顯示內容表，立即返回）。
                    const auto data=co_await data_object();if(!data)co_return finish(0x80004005U);
                    co_return finish(co_await service_callback::call(api("shell32.dll","SHMultiFileProperties"),{data,0}));
                }
                if(verb==u"paste" || verb==u"pastelink"){
                    std::u16string target=folder.value_or(u"");
                    if(target.empty()){ // 桌面：CSIDL_DESKTOPDIRECTORY
                        GuestScratch scratch(*this,m,s);const auto buffer=scratch.allocate(520);if(!buffer)co_return finish(no_memory);
                        if(nested_service(s,m,"shell32.dll","SHGetFolderPathW",{0,0x10,0,0,buffer})&0x80000000U)co_return finish(0x80004005U);
                        target=read_utf16(m,GuestAddress{buffer},259);
                    }
                    GuestScratch scratch(*this,m,s);const auto slot=scratch.allocate(8),iid=scratch.allocate(16),value=scratch.allocate(8);if(!slot || !iid || !value)co_return finish(no_memory);
                    m.store(GuestAddress{slot},width,0);
                    auto status=co_await service_callback::call(api("ole32.dll","OleGetClipboard"),{slot});if(failed(status))co_return finish(status);
                    const auto data=load(slot);std::vector<std::u16string> sources;std::uint32_t effect=1; // DROPEFFECT_COPY
                    // 項目清單沿用 SHCreateShellItemArrayFromDataObject（Shell IDList Array 或 CF_HDROP），逐一取 SIGDN_FILESYSPATH。
                    m.write(GuestAddress{iid},array_iid);m.store(GuestAddress{slot},width,0);
                    status=co_await service_callback::call(api("shell32.dll","SHCreateShellItemArrayFromDataObject"),{data,iid,slot});
                    if(!failed(status)){
                        const auto array=load(slot);m.store(GuestAddress{value},32,0);
                        if(!failed(co_await service_callback::call(method(array,7),{array,value}))){ // IShellItemArray::GetCount
                            const auto count=std::min<std::uint32_t>(static_cast<std::uint32_t>(m.load(GuestAddress{value},32)),65536);
                            for(std::uint32_t i=0;i<count;++i){
                                m.store(GuestAddress{slot},width,0);
                                if(failed(co_await service_callback::call(method(array,8),{array,i,slot})))continue; // GetItemAt
                                const auto item=load(slot);m.store(GuestAddress{value},width,0);
                                if(!failed(co_await service_callback::call(method(item,5),{item,0x80058000U,value}))){ // IShellItem::GetDisplayName(SIGDN_FILESYSPATH)
                                    const auto path=load(value);if(path){sources.push_back(read_utf16(m,GuestAddress{path},32767));(void)co_await service_callback::call(api("ole32.dll","CoTaskMemFree"),{path});}
                                }
                                (void)co_await service_callback::call(method(item,2),{item});
                            }
                        }
                        (void)co_await service_callback::call(method(array,2),{array});
                    }
                    // Preferred DropEffect 為 DROPEFFECT_MOVE 時移動。
                    {
                        const auto format=static_cast<std::uint32_t>(nested_service(s,m,"user32.dll","RegisterClipboardFormatW",{text_of(scratch,u"Preferred DropEffect")}));
                        const auto etc=scratch.allocate(x86_?20:32),medium=scratch.allocate(x86_?12:24);
                        if(format && etc && medium){
                            m.fill(GuestAddress{etc},0,x86_?20:32);m.store(GuestAddress{etc},16,format);m.store(GuestAddress{etc+(x86_?8:16)},32,1);
                            m.store(GuestAddress{etc+(x86_?12:20)},32,UINT32_MAX);m.store(GuestAddress{etc+(x86_?16:24)},32,1);m.fill(GuestAddress{medium},0,x86_?12:24);
                            if(!failed(co_await service_callback::call(method(data,3),{data,etc,medium}))){ // IDataObject::GetData
                                if(m.load(GuestAddress{medium},32)==1){
                                    auto global=load(medium+size);auto locked=nested_service(s,m,"kernel32.dll","GlobalLock",{global});if(x86_)locked&=UINT32_MAX;
                                    if(locked){if(nested_service(s,m,"kernel32.dll","GlobalSize",{global})>=4)effect=static_cast<std::uint32_t>(m.load(GuestAddress{locked},32));(void)nested_service(s,m,"kernel32.dll","GlobalUnlock",{global});}
                                }
                                (void)co_await service_callback::call(api("ole32.dll","ReleaseStgMedium"),{medium});
                            }
                        }
                    }
                    (void)co_await service_callback::call(method(data,2),{data});
                    if(sources.empty())co_return finish(0x80040064U); // DV_E_FORMATETC
                    if(verb==u"pastelink"){
                        for(const auto& source:sources)if(const auto result=co_await make_link(source,target))co_return finish(result);
                        co_return finish(0);
                    }
                    const bool move=(effect&2U) && !(effect&1U);
                    // 來源依「上層資料夾是否就是目標」分組：同資料夾的移動不做任何變更（與 Windows 相同），同資料夾的複製以
                    // FOF_RENAMEONCOLLISION 產生「- 複本」名稱；其他資料夾的來源照一般衝突處理。
                    auto folded_target=menu_fold(target);while(folded_target.size()>3 && folded_target.back()==u'\\')folded_target.pop_back();
                    std::vector<std::u16string> same_folder,other;
                    for(const auto& source:sources){
                        const auto slash=source.find_last_of(u'\\');
                        const bool same=slash!=source.npos && menu_fold(slash<3?source.substr(0,3):source.substr(0,slash))==folded_target;
                        (same?same_folder:other).push_back(source);
                    }
                    const std::uint32_t quiet=no_ui?0x410U:0U;std::uint32_t result=0;
                    if(!other.empty())result=co_await file_operation(window,move?1U:2U,other,target,quiet); // FO_MOVE／FO_COPY
                    if(!result && !move && !same_folder.empty())result=co_await file_operation(window,2U,same_folder,target,0x8U|quiet);
                    if(!result && move && !other.empty())(void)co_await service_callback::call(api("ole32.dll","OleSetClipboard"),{0}); // 剪下的項目已移走
                    co_return finish(result);
                }
                co_return finish(invalid);
            }
            if(name=="GetCommandString"){
                // 只有回呼合併的項目到這裡：DFM_GETVERBA/W、DFM_GETHELPTEXT/W，wParam 為 MAKEWPARAM(相對位移, cchMax)。
                auto* menu=lookup();if(!menu)co_return finish(0x8000ffffU);
                const auto offset=static_cast<std::uint32_t>(call(1));const auto type=static_cast<std::uint32_t>(call(2));const auto text=call(4);const auto capacity=static_cast<std::uint32_t>(call(5));
                if(type==2 || type==6)co_return finish(0);
                const std::uint32_t message=type==0?16U:type==4?15U:type==1?5U:type==5?11U:0U;if(!message)co_return finish(0x80004001U);
                if(!text || !capacity)co_return finish(invalid);
                const auto base=offset>=menu->bottom_first && offset<menu->bottom_end?menu->bottom_first:menu->callback_first;
                co_return finish(co_await callback(message,(std::uint64_t{capacity&0xffffU}<<16)|((offset-base)&0xffffU),text));
            }
            if(name=="HandleMenuMsg" || name=="HandleMenuMsg2"){
                // WM_INITMENUPOPUP→DFM_WM_INITMENUPOPUP、WM_DRAWITEM→DFM_WM_DRAWITEM、WM_MEASUREITEM→DFM_WM_MEASUREITEM。
                const auto message=static_cast<std::uint32_t>(call(1));const auto mapped=message==0x117?8U:message==0x2b?7U:6U;
                const auto status=co_await callback(mapped,call(2),call(3));
                if(name=="HandleMenuMsg2" && call(4) && status==0 && message!=0x117)m.store(GuestAddress{call(4)},width,1);
                co_return finish(status==0x80004001U?0U:status);
            }
            if(name=="SetSite"){
                const auto site=call(1);if(site)(void)co_await service_callback::call(method(site,1),{site});
                auto* menu=lookup();if(!menu){if(site)(void)co_await service_callback::call(method(site,2),{site});co_return finish(0x8000ffffU);}
                const auto previous=menu->site;menu->site=site;
                if(previous)(void)co_await service_callback::call(method(previous,2),{previous});
                co_return finish(0);
            }
            if(name=="GetSite"){
                const auto riid=call(1),out=call(2);if(!out)co_return finish(pointer_error);m.store(GuestAddress{out},width,0);if(!riid)co_return finish(invalid);
                auto* menu=lookup();if(!menu || !menu->site)co_return finish(0x80004005U);
                const auto site=menu->site;co_return finish(co_await service_callback::call(method(site,0),{site,riid,out}));
            }
            co_return finish(invalid);
        }catch(const std::bad_alloc&){co_return finish(no_memory);}
        catch(const std::invalid_argument&){co_return finish(invalid);}
        catch(const MemoryFault&){co_return finish(invalid);}
    });
}
