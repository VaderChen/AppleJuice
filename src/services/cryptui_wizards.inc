// cryptui 的憑證選取、內容檢視、匯出／匯入與數位簽章精靈（由 windows_certificate_ui.cpp 的 invoke_certificate_ui 引入）。
// 物件與存放區操作沿用 crypt32 既有服務（CertSaveStore、PFXExportCertStoreEx、PFXImportCertStore、CryptQueryObject、CertAdd*ContextToStore），
// 數位簽章沿用 CryptSIPCreateIndirectData → CryptMsgOpenToEncode（內層 SPC_INDIRECT_DATA）→ CryptSIPPutSignedDataMsg；檔名與憑證以引擎的
// 通用對話框與清單對話框取得。精靈頁面簡化：未指定 CRYPTUI_WIZ_NO_UI 時只在缺少輸入時開啟對話框，完成後以訊息方塊告知。
// 限制：選取憑證只支援單選（多選時把所選的一張加入 hSelectedCertStore）、不使用 pDisplayCallback 與屬性頁；數位簽章的主體只支援 PE
//（檔案或記憶體中的影像），加密的 PVK 檔需要密碼提示而回 ERROR_NOT_SUPPORTED，時間戳為舊式 Authenticode 協定；PFX 一律使用 3DES。
// PFX 匯入密碼錯誤或匯出未給密碼時，介面模式以 CredUI 對話框詢問。沙箱的 Root 存放區唯讀，自動選擇到 Root 而尚未存在的根憑證無法匯入。
if(service.symbol=="CryptUIWizFreeDigitalSignContext"){
    // (pSignContext)：CryptUIWizDigitalSign 配置的 CRYPTUI_WIZ_DIGITAL_SIGN_CONTEXT 與資料在同一塊引擎堆積。
    if(arg(0) && !free_heap(memory,arg(0),state))return fail(87);
    arg.return_to(state,1);return std::nullopt;
}
if(service.symbol=="SelectionDialog"){
    // internal-cryptui SelectionDialog(hwnd, pwszTitle, pwszDisplayString, dwDontUseColumn, PCCERT_CONTEXT*, count)：憑證清單對話框。
    // 回傳所選項目的索引＋1；取消、關閉或無法建立時回 0（模態建立失敗時為 -1）。CERT_CONTEXT 參照由呼叫端持有，對話框只保存編碼內容。
    const auto array=arg(4),count=arg(5);
    if(count>4096 || (count && !array))return fail(87);
    const auto normalized=dialog_owner(arg(0));if(!normalized.has_value())return fail(1400);
    const auto owner=*normalized;
    if(!native_gui_)return fail(50);
    const auto hidden=static_cast<std::uint32_t>(arg(3));
    const auto title=ui_text(memory,arg(1),1024,u"選取憑證"),prompt=ui_text(memory,arg(2),4096,u"請選取要使用的憑證。");
    std::vector<std::u16string> labels;std::vector<std::vector<std::uint8_t>> certificates;
    for(std::uint64_t i=0;i<count;++i){
        const auto context=memory.load(GuestAddress{array+i*unit},bits);std::vector<std::uint8_t> der;std::u16string friendly;
        if(context){
            const auto encoded=memory.load(GuestAddress{context+unit},bits);const auto size=memory.load(GuestAddress{context+2*unit},32);
            if(encoded && size && size<=1024U*1024U){der.resize(static_cast<std::size_t>(size));memory.read(GuestAddress{encoded},der);}
            if(!(hidden&8U)){
                // CERT_FRIENDLY_NAME_PROP_ID（11）。
                GuestScratch scratch(*this,memory,state);const auto size_slot=scratch.allocate(4);
                if(size_slot){memory.store(GuestAddress{size_slot},32,0);
                    if(nested_service(state,memory,"crypt32.dll","CertGetCertificateContextProperty",{context,11,0,size_slot})&UINT32_MAX){
                        const auto length=memory.load(GuestAddress{size_slot},32);
                        if(length>=2 && length<=2048)if(const auto text=scratch.allocate(static_cast<std::size_t>(length)))
                            if(nested_service(state,memory,"crypt32.dll","CertGetCertificateContextProperty",{context,11,text,size_slot})&UINT32_MAX)
                                friendly=read_utf16_counted(memory,GuestAddress{text},static_cast<std::size_t>(length/2));
                        while(!friendly.empty() && !friendly.back())friendly.pop_back();}}
            }
        }
        labels.push_back(selection_label(der,hidden,friendly));certificates.push_back(std::move(der));
    }
    std::u16string detail=labels.empty()?u"這個存放區沒有憑證。":u"選取憑證後按「檢視」顯示詳細內容。";
    return start_selection_dialog(state,memory,owner,title,prompt,std::move(labels),std::move(certificates),std::move(detail));
}
if(service.symbol=="CryptUIDlgSelectCertificateFromStore"){
    // (hCertStore, hwnd, pwszTitle, pwszDisplayString, dwDontUseColumn, dwFlags, pvReserved)：列出存放區的憑證供選取；「確定」回所選憑證的
    // CERT_CONTEXT（呼叫端以 CertFreeCertificateContext 釋放），取消、關閉或對話框無法建立時回 NULL。dwDontUseColumn 隱藏對應欄位。
    // 參照由這個協程持有，清單對話框只回傳索引；任何路徑都釋放未交出的參照。
    // 續行完成後原 API 會以進入點狀態重入一次：擁有者可能已在對話框期間被銷毀，重入時不可再檢查，否則已完成的續行會殘留並被之後相同堆疊的呼叫誤用。
    if(!service_callback::completed(this,threads_.current,service.symbol,state)){
        if(!arg(0))return fail(0x80070057U);
        if(!dialog_owner(arg(1)).has_value())return fail(1400);
        if(!native_gui_)return fail(50);
        (void)ui_text(memory,arg(2),1024,{});(void)ui_text(memory,arg(3),4096,{}); // 先確認可讀：失敗時尚未取得任何參照
    }
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto handle=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
        std::vector<std::uint64_t> contexts;std::uint64_t held=0,chosen=0;std::uint32_t failure=0;std::exception_ptr unexpected;
        try{
            for(;;){
                // CertEnumCertificatesInStore 會釋放傳入的前一個 context；呼叫前清除 held，避免例外時重複釋放。
                const auto previous=held;held=0;
                const auto next=handle(nested_service(s,m,"crypt32.dll","CertEnumCertificatesInStore",{call(0),previous}));if(!next)break;held=next;
                if(contexts.size()>=4096)break;
                if(const auto copy=handle(nested_service(s,m,"crypt32.dll","CertDuplicateCertificateContext",{next})))contexts.push_back(copy);
            }
            if(held){(void)free_certificate(s,m,held);held=0;}
            GuestScratch scratch(*this,m,s);const auto array=scratch.allocate(std::max<std::size_t>(contexts.size(),1)*unit);if(!array)throw std::bad_alloc();
            for(std::size_t i=0;i<contexts.size();++i)m.store(GuestAddress{array+i*unit},bits,contexts[i]);
            const auto index=handle(co_await service_callback::call_value(resolve("internal-cryptui","SelectionDialog").value,
                {call(1),call(2),call(3),call(4),array,static_cast<std::uint64_t>(contexts.size())}));
            if(index>=1 && index<=contexts.size())chosen=contexts[static_cast<std::size_t>(index-1)];
        }catch(const MemoryFault&){failure=998;}
        catch(const std::bad_alloc&){failure=8;}
        catch(const std::invalid_argument&){failure=87;}
        catch(const HostCallFault&){failure=87;}
        catch(...){unexpected=std::current_exception();}
        if(held)(void)free_certificate(s,m,held);
        for(const auto context:contexts)if(context!=chosen || failure || unexpected)(void)free_certificate(s,m,context);
        if(unexpected)std::rethrow_exception(unexpected);
        if(failure){last_error_=failure;chosen=0;}
        call.return_to(s,chosen);co_return std::nullopt;
    });
}
if(service.symbol=="CryptUIDlgSelectCertificateW" || service.symbol=="CryptUIDlgSelectCertificateA" || service.symbol=="CryptUIDlgViewContext" ||
   service.symbol=="CryptUIWizExport" || service.symbol=="CryptUIWizImport" || service.symbol=="CryptUIWizDigitalSign"){
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto name=service.symbol;
        const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);const std::uint64_t invalid=x86_?UINT32_MAX:UINT64_MAX;
        const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        const auto load=[&](std::uint64_t at){return m.load(GuestAddress{at},bits);};
        const auto dword=[&](std::uint64_t at)->std::uint64_t{return m.load(GuestAddress{at},32);};
        const auto put=[&](std::uint64_t at,std::uint64_t value,std::uint8_t width=32){m.store(GuestAddress{at},width,value);};
        const auto handle=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
        const auto host=[&](std::string_view dll,std::string_view api,std::initializer_list<std::uint64_t> args){return nested_service(s,m,dll,api,args);};
        const auto ok=[&](std::string_view dll,std::string_view api,std::initializer_list<std::uint64_t> args){return (nested_service(s,m,dll,api,args)&UINT32_MAX)!=0;};
        const auto last_or=[&](std::uint32_t fallback){return last_error_?last_error_:fallback;};
        const auto guest=[&](std::string_view dll,std::string_view api,std::vector<std::uint64_t> args)->service_callback::Task<std::uint64_t>{
            const auto target=resolve(dll,api).value;if(!target)throw UiFailure{127};co_return co_await service_callback::call_value(target,std::move(args));};
        GuestScratch scratch(*this,m,s);
        const auto allocate=[&](std::uint64_t size){if(size>64U*1024*1024)throw UiFailure{8};const auto at=scratch.allocate(static_cast<std::size_t>(size?size:1));if(!at)throw UiFailure{8};
            m.fill(GuestAddress{at},0,static_cast<std::size_t>(size?size:1));return at;};
        const auto wide_text=[&](std::u16string_view value){const auto at=scratch.text(value);if(!at)throw UiFailure{8};return at;};
        const auto buffer=[&](std::span<const std::uint8_t> bytes){const auto at=allocate(bytes.size()+2);if(!bytes.empty())m.write(GuestAddress{at},bytes);return at;};
        const auto ansi_copy=[&](std::string_view text){return buffer(std::vector<std::uint8_t>(text.begin(),text.end()));};
        const auto filter_text=[](std::initializer_list<std::u16string_view> parts){std::u16string out;for(const auto part:parts){out+=part;out.push_back(0);}return out;};
        // CERT_CONTEXT／CRL_CONTEXT／CTL_CONTEXT 的編碼內容（三者都是｛類型, pbEncoded, cbEncoded, …｝）。
        const auto context_bytes=[&](std::uint64_t context){const auto at=load(context+unit);const auto size=dword(context+2*unit);
            if(!at || !size || size>16U*1024*1024)throw UiFailure{0x80070057U};std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));m.read(GuestAddress{at},bytes);return bytes;};
        // 以 CRYPT_DATA_BLOB 兩段式取得輸出的 crypt32 呼叫。
        const auto blob_call=[&](auto&& invoke)->std::vector<std::uint8_t>{
            const auto blob=allocate(2*unit);if(!invoke(blob))throw UiFailure{last_or(0x80070057U)};
            const auto size=dword(blob);if(size>64U*1024*1024)throw UiFailure{8};if(!size)return {};
            const auto data=allocate(size);put(blob+unit,data,bits);if(!invoke(blob))throw UiFailure{last_or(0x80070057U)};
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(std::min(dword(blob),size)));m.read(GuestAddress{data},bytes);return bytes;};
        const auto write_file=[&](std::uint64_t path,std::span<const std::uint8_t> bytes){
            // 先配置客體緩衝區：配置失敗時尚未開檔，不截斷既有檔案；開檔後任何例外都關閉控制代碼。
            const auto data=allocate(bytes.size()),written=allocate(4);if(!bytes.empty())m.write(GuestAddress{data},bytes);
            const auto file=handle(host("kernel32.dll","CreateFileW",{path,0x40000000U,0,0,2,0x80,0}));if(!file || file==invalid)throw UiFailure{last_or(5)};
            bool wrote=false;std::uint32_t error=29;
            try{wrote=ok("kernel32.dll","WriteFile",{file,data,bytes.size(),written,0}) && dword(written)==bytes.size();error=last_or(29);}
            catch(...){(void)host("kernel32.dll","CloseHandle",{file});throw;}
            (void)host("kernel32.dll","CloseHandle",{file});if(!wrote)throw UiFailure{error};};
        const auto read_file=[&](std::uint64_t path)->std::vector<std::uint8_t>{
            const auto file=handle(host("kernel32.dll","CreateFileW",{path,0x80000000U,1,0,3,0x80,0}));if(!file || file==invalid)throw UiFailure{last_or(2)};
            std::vector<std::uint8_t> bytes;std::uint32_t error=0;
            const auto size=host("kernel32.dll","GetFileSize",{file,0})&UINT32_MAX;
            if(size==UINT32_MAX || size>64U*1024*1024)error=size==UINT32_MAX?last_or(5):8;
            else if(size){const auto data=scratch.allocate(static_cast<std::size_t>(size)),done=scratch.allocate(4);
                if(!data || !done)error=8;else if(!ok("kernel32.dll","ReadFile",{file,data,size,done,0}))error=last_or(30);
                else{bytes.resize(static_cast<std::size_t>(std::min(dword(done),size)));m.read(GuestAddress{data},bytes);}}
            (void)host("kernel32.dll","CloseHandle",{file});if(error)throw UiFailure{error};return bytes;};
        // OPENFILENAMEW（x86 88／x64 152 位元組）；取消回 0。
        const auto ask_file=[&](bool save,const std::u16string& filter,std::u16string_view extension,std::uint64_t owner)->service_callback::Task<std::uint64_t>{
            const unsigned size=x86_?88:152;const auto info=allocate(size),path=allocate(2*1024);
            // lStructSize 0、hwndOwner unit、lpstrFilter 3*unit、nFilterIndex（x86 24／x64 44）、lpstrFile（28／48）、nMaxFile（32／56）。
            put(info,size);put(info+unit,owner,bits);put(info+3*unit,wide_text(filter),bits);put(info+(x86_?24:44),1);put(info+(x86_?28:48),path,bits);put(info+(x86_?32:56),1024);
            put(info+(x86_?52:96),save?0x806U:0x1804U); // OFN_OVERWRITEPROMPT|OFN_HIDEREADONLY|OFN_PATHMUSTEXIST／OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_HIDEREADONLY
            if(!extension.empty())put(info+(x86_?60:104),wide_text(extension),bits);
            const auto chosen=co_await guest("comdlg32.dll",save?"GetSaveFileNameW":"GetOpenFileNameW",{info});co_return (chosen&UINT32_MAX)?path:0;};
        const auto notify=[&](std::uint64_t owner,std::u16string_view text,std::uint64_t title,std::u16string_view fallback)->service_callback::Task<std::uint64_t>{
            co_return co_await guest("user32.dll","MessageBoxW",{owner,wide_text(text),title?title:wide_text(fallback),0x40});};
        // PFX 密碼：以 CredUIPromptForCredentialsW（CREDUI_FLAGS_GENERIC_CREDENTIALS｜ALWAYS_SHOW_UI｜DO_NOT_PERSIST｜KEEP_USERNAME，
        // 重試時加 INCORRECT_PASSWORD）詢問；取消丟 1223。回傳的密碼緩衝區（512 字元）用完由呼叫端清除。
        const auto ask_password=[&](std::uint64_t owner,std::uint64_t title,std::u16string_view message,std::u16string_view fallback,bool retry)->service_callback::Task<std::uint64_t>{
            const unsigned info_size=x86_?20:40;const auto ui=allocate(info_size);
            put(ui,info_size);put(ui+unit,owner,bits);put(ui+2*unit,wide_text(message),bits);put(ui+3*unit,title?title:wide_text(fallback),bits);
            const auto user=wide_text(u"PFX"),secret=allocate(2*512);
            const auto status=static_cast<std::uint32_t>(co_await guest("credui.dll","CredUIPromptForCredentialsW",
                {ui,wide_text(u"PFX"),0,retry?86U:0U,user,4,secret,512,0,0x40000U|0x80U|0x2U|0x100000U|(retry?1U:0U)}));
            if(status){m.fill(GuestAddress{secret},0,2*512);throw UiFailure{status};}
            co_return secret;};
        const auto enumerate=[&](std::uint64_t store,std::string_view api,std::string_view duplicate,std::vector<std::uint64_t>& out){
            std::uint64_t previous=0;
            for(;;){previous=handle(host("crypt32.dll",api,{store,previous}));if(!previous)break;
                const auto copy=handle(host("crypt32.dll",duplicate,{previous}));if(copy)out.push_back(copy);
                if(out.size()>=4096){(void)host("crypt32.dll",api=="CertEnumCertificatesInStore"?"CertFreeCertificateContext":api=="CertEnumCRLsInStore"?"CertFreeCRLContext":"CertFreeCTLContext",{previous});break;}}};
        const auto has_private_key=[&](std::uint64_t context){const auto size_slot=allocate(4);return ok("crypt32.dll","CertGetCertificateContextProperty",{context,2,0,size_slot});};
        // 清單選取：放進記憶體存放區（連結原憑證，失敗時複製）交給 CryptUIDlgSelectCertificateFromStore；回傳的參照由呼叫端擁有。
        const auto pick=[&](const std::vector<std::uint64_t>& candidates,std::uint64_t owner,std::uint64_t title,std::uint64_t prompt,std::uint64_t hidden)->service_callback::Task<std::uint64_t>{
            const auto store=handle(host("crypt32.dll","CertOpenStore",{2,0,0,0,0}));if(!store)throw UiFailure{last_or(8)};
            for(const auto context:candidates)
                if(!ok("crypt32.dll","CertAddCertificateLinkToStore",{store,context,4,0}))(void)host("crypt32.dll","CertAddCertificateContextToStore",{store,context,4,0});
            std::uint64_t selected=0;std::uint32_t failure=0;std::exception_ptr unexpected;
            try{selected=handle(co_await guest("cryptui.dll","CryptUIDlgSelectCertificateFromStore",{store,owner,title,prompt,hidden,0,0}));}
            catch(const UiFailure& error){failure=error.code;}
            catch(...){unexpected=std::current_exception();}
            (void)host("crypt32.dll","CertCloseStore",{store,0});if(unexpected)std::rethrow_exception(unexpected);if(failure)throw UiFailure{failure};
            if(selected==invalid)selected=0;co_return selected;};
        try{
            if(name=="CryptUIDlgViewContext"){
                // (dwContextType, pvContext, hwnd, pwszTitle, dwFlags, pvReserved)：CERT_STORE_CERTIFICATE_CONTEXT（1）交給 CryptUIDlgViewCertificateW；
                // CERT_STORE_CRL_CONTEXT（2）與 CERT_STORE_CTL_CONTEXT（3）以訊息方塊顯示摘要。
                const auto type=static_cast<std::uint32_t>(call(0));const auto context=call(1),owner=call(2),title=call(3);
                if(!context || type<1 || type>3)throw UiFailure{0x80070057U};
                if(type==1){
                    // CRYPTUI_VIEWCERTIFICATE_STRUCTW（x86 72／x64 120 位元組）：dwSize、hwndParent、dwFlags、szTitle、pCertContext，其餘為 0。
                    const unsigned size=x86_?72:120;const auto info=allocate(size);put(info,size);put(info+unit,owner,bits);put(info+3*unit,title,bits);put(info+4*unit,context,bits);
                    co_return finish(co_await guest("cryptui.dll","CryptUIDlgViewCertificateW",{info,0})&UINT32_MAX);
                }
                const auto der=context_bytes(context);
                (void)co_await notify(owner,type==2?crl_summary(der):ctl_summary(der),title,type==2?u"憑證撤銷清單":u"憑證信任清單");
                co_return finish(1);
            }
            if(name.starts_with("CryptUIDlgSelectCertificate")){
                // CRYPTUI_SELECTCERTIFICATE_STRUCT｛dwSize, hwndParent, dwFlags, szTitle, dwDontUseColumn, szDisplayString, pFilterCallback, pDisplayCallback,
                // pvCallbackData, cDisplayStores, rghDisplayStores, cStores, rghStores, cPropSheetPages, rgPropSheetPages, hSelectedCertStore｝。
                // 顯示存放區中通過 pFilterCallback 的憑證；回呼設定 *pfInitialSelectedCert 的憑證排在最前面（預設選取）。
                const bool wide=name.ends_with('W');const auto info=call(0);
                if(!info || dword(info)<(x86_?44U:88U))throw UiFailure{0x80070057U};
                const auto size=dword(info),owner=load(info+unit),flags=dword(info+2*unit),hidden=dword(info+4*unit);
                const auto filter=load(info+6*unit),callback_data=load(info+8*unit),count=dword(info+9*unit),stores=load(info+10*unit);
                const auto selected_store=size>=16U*unit?load(info+15*unit):0;
                if(count>256 || (count && !stores))throw UiFailure{0x80070057U};
                const auto text_of=[&](std::uint64_t pointer)->std::uint64_t{if(!pointer || wide)return pointer;return wide_text(ansi_to_utf16_lossy(read_ansi(m,pointer,4096)));};
                const auto title=text_of(load(info+3*unit)),prompt=text_of(load(info+5*unit));
                std::vector<std::uint64_t> picked;std::uint64_t selected=0;std::uint32_t failure=0;
                try{
                    const auto initial=allocate(4);std::size_t first=0;
                    for(std::uint64_t i=0;i<count;++i){
                        const auto store=load(stores+i*unit);if(!store)continue;std::uint64_t previous=0;
                        for(;;){
                            previous=handle(host("crypt32.dll","CertEnumCertificatesInStore",{store,previous}));if(!previous)break;
                            put(initial,0);
                            if(filter && !(co_await service_callback::call_value(filter,{previous,initial,callback_data})&UINT32_MAX))continue;
                            const auto copy=handle(host("crypt32.dll","CertDuplicateCertificateContext",{previous}));if(!copy)continue;
                            // 回呼標記為初始選取的憑證依出現順序排在前段（第一張為預設選取的第 0 項）。
                            if(filter && dword(initial))picked.insert(picked.begin()+static_cast<std::ptrdiff_t>(first++),copy);else picked.push_back(copy);
                            if(picked.size()>=4096){(void)host("crypt32.dll","CertFreeCertificateContext",{previous});break;}
                        }
                    }
                    selected=co_await pick(picked,owner,title,prompt,hidden);
                    // CRYPTUI_SELECTCERT_MULTISELECT（0x40000）：所選憑證另加入 hSelectedCertStore。
                    if(selected && selected_store && (flags&0x40000U))(void)host("crypt32.dll","CertAddCertificateContextToStore",{selected_store,selected,2,0});
                }catch(const UiFailure& error){failure=error.code;}
                catch(const MemoryFault&){failure=87;}
                catch(const HostCallFault&){failure=87;}
                catch(const std::invalid_argument&){failure=87;}
                catch(const std::bad_alloc&){failure=8;}
                for(const auto context:picked)(void)host("crypt32.dll","CertFreeCertificateContext",{context});
                if(failure){if(selected)(void)host("crypt32.dll","CertFreeCertificateContext",{selected});throw UiFailure{failure};}
                co_return finish(selected);
            }
            if(name=="CryptUIWizExport"){
                // (dwFlags, hwndParent, pwszWizardTitle, pExportInfo, pvoid)：CRYPTUI_WIZ_EXPORT_INFO｛dwSize, pwszExportFileName, dwSubjectChoice, 物件, cStores, rghStores｝；
                // 憑證的 pvoid 為 CRYPTUI_WIZ_EXPORT_CERTCONTEXT_INFO｛dwSize, dwExportFormat, fExportChain, fExportPrivateKeys, pwszPassword, fStrongEncryption｝。
                // 格式：DER 1、PFX 2、PKCS #7 3、Base64 4、序列化存放區 5；CTL／CRL 以 DER 輸出，存放區預設為序列化存放區（只取憑證時為 PKCS #7）。
                const bool no_ui=call(0)&1U;const auto owner=call(1),title=call(2),info=call(3),options=call(4);
                if(!info || dword(info)<(x86_?24U:48U))throw UiFailure{0x80070057U};
                std::uint64_t path=load(info+unit);const auto subject=dword(info+2*unit),object=load(info+3*unit),store_count=dword(info+4*unit),stores=load(info+5*unit);
                if(!object || subject<1 || subject>5 || store_count>256 || (store_count && !stores))throw UiFailure{0x80070057U};
                std::uint64_t format=subject==1?1:subject==4?5:subject==5?3:1,password=0;bool chain=false,private_keys=false;
                if(options && (subject==1 || subject>=4)){
                    const auto size=dword(options);if(size<8)throw UiFailure{0x80070057U};format=dword(options+4);
                    if(size>=16){chain=dword(options+8)!=0;private_keys=dword(options+12)!=0;}if(size>=16U+unit)password=load(options+16);
                }
                if(format<1 || format>5 || (subject>=4 && (format==1 || format==4)))throw UiFailure{0x80070057U};
                // 單一憑證以 PFX 匯出且要求私密金鑰時，終端憑證必須有 CERT_KEY_PROV_INFO_PROP_ID（2），不輸出只含憑證的 PFX。
                // 鏈上的 CA 憑證本來就沒有私密金鑰，仍由 PFXExportCertStoreEx 略過，所以不加 REPORT_NO_PRIVATE_KEY。
                if(subject==1 && format==2 && private_keys && !has_private_key(object))throw UiFailure{last_or(0x80092004U)};
                if(!path){
                    if(no_ui)throw UiFailure{0x80070057U};
                    const bool list=subject==2 || subject==3;
                    const auto filter=list?(subject==2?filter_text({u"憑證信任清單 (*.stl)",u"*.stl"}):filter_text({u"憑證撤銷清單 (*.crl)",u"*.crl"})):
                        format==2?filter_text({u"個人資訊交換 (*.pfx)",u"*.pfx"}):format==3?filter_text({u"PKCS #7 憑證 (*.p7b)",u"*.p7b"}):
                        format==5?filter_text({u"序列化憑證存放區 (*.sst)",u"*.sst"}):format==4?filter_text({u"Base-64 編碼 X.509 (*.cer)",u"*.cer"}):filter_text({u"DER 編碼二進位 X.509 (*.cer)",u"*.cer"});
                    path=co_await ask_file(true,filter,list?(subject==2?u"stl":u"crl"):format==2?u"pfx":format==3?u"p7b":format==5?u"sst":u"cer",owner);
                    if(!path)throw UiFailure{1223};
                }
                // 選好檔案之後才詢問 PFX 密碼；密碼緩衝區在輸出完成後立即清除。
                std::uint64_t password_secret=0;
                if(format==2 && !password && !no_ui){password_secret=co_await ask_password(owner,title,u"請輸入保護匯出的私密金鑰檔案（PFX）的密碼。",u"憑證匯出精靈",false);password=password_secret;}
                std::vector<std::uint8_t> output;
                if(subject==2 || subject==3 || (subject==1 && format==1))output=context_bytes(object);
                else if(subject==1 && format==4)output=certificate_pem(context_bytes(object));
                else{
                    // 單一憑證（可含憑證路徑）或整個存放區先放進記憶體存放區，再以 PFX／PKCS #7／序列化存放區輸出。
                    std::uint64_t store=0,collection=0,chain_context=0;std::uint32_t failure=0;
                    try{
                        if(subject==4)store=handle(host("crypt32.dll","CertDuplicateStore",{object}));
                        else{
                            store=handle(host("crypt32.dll","CertOpenStore",{2,0,0,0,0}));if(!store)throw UiFailure{last_or(8)};
                            if(subject==1){
                                if(!ok("crypt32.dll","CertAddCertificateContextToStore",{store,object,4,0}))throw UiFailure{last_or(8)};
                                if(chain){
                                    collection=handle(host("crypt32.dll","CertOpenStore",{11,0,0,0,0}));
                                    for(std::uint64_t i=0;collection && i<store_count;++i)if(const auto extra=load(stores+i*unit))(void)host("crypt32.dll","CertAddStoreToCollection",{collection,extra,0,0});
                                    const unsigned para_size=x86_?16:32;const auto para=allocate(para_size),chain_slot=allocate(unit);put(para,para_size);
                                    if(ok("crypt32.dll","CertGetCertificateChain",{0,object,0,collection,para,0,0,chain_slot}) && (chain_context=load(chain_slot)) && dword(chain_context+12)){
                                        const auto simple=load(load(chain_context+16));const auto elements=std::min<std::uint64_t>(dword(simple+12),64),array=load(simple+16);
                                        for(std::uint64_t j=1;j<elements && array;++j)(void)host("crypt32.dll","CertAddCertificateContextToStore",{store,load(load(array+j*unit)+unit),2,0});
                                    }
                                }
                            }else{
                                std::vector<std::uint64_t> certificates;enumerate(object,"CertEnumCertificatesInStore","CertDuplicateCertificateContext",certificates);
                                for(const auto context:certificates){(void)host("crypt32.dll","CertAddCertificateContextToStore",{store,context,4,0});(void)host("crypt32.dll","CertFreeCertificateContext",{context});}
                            }
                        }
                        if(!store)throw UiFailure{last_or(8)};
                        if(format==2){
                            // EXPORT_PRIVATE_KEYS｜REPORT_NOT_ABLE_TO_EXPORT_PRIVATE_KEY：要求匯出私密金鑰而不可匯出時失敗。
                            const std::uint64_t pfx_flags=private_keys?0x6U:0U;
                            output=blob_call([&](std::uint64_t blob){return ok("crypt32.dll","PFXExportCertStoreEx",{store,blob,password,0,pfx_flags});});
                        }else output=blob_call([&](std::uint64_t blob){return ok("crypt32.dll","CertSaveStore",{store,0x10001,format==3?2U:1U,2,blob,0});});
                    }catch(const UiFailure& error){failure=error.code;}
                    catch(const MemoryFault&){failure=87;}
                    catch(const HostCallFault&){failure=87;}
                    catch(const std::bad_alloc&){failure=8;}
                    if(password_secret)m.fill(GuestAddress{password_secret},0,2*512);
                    if(chain_context)(void)host("crypt32.dll","CertFreeCertificateChain",{chain_context});
                    if(collection)(void)host("crypt32.dll","CertCloseStore",{collection,0});
                    if(store)(void)host("crypt32.dll","CertCloseStore",{store,0});
                    if(failure)throw UiFailure{failure};
                }
                if(password_secret)m.fill(GuestAddress{password_secret},0,2*512);
                write_file(path,output);
                if(!no_ui)(void)co_await notify(owner,u"匯出成功。",title,u"憑證匯出精靈");
                co_return finish(1);
            }
            if(name=="CryptUIWizImport"){
                // (dwFlags, hwndParent, pwszWizardTitle, pImportSrc, hDestCertStore)：CRYPTUI_WIZ_IMPORT_SRC_INFO｛dwSize, dwSubjectChoice, 物件, dwFlags, pwszPassword｝。
                // 檔案可為 PFX（PFXImportCertStore，dwFlags 的 CRYPT_EXPORTABLE 等傳給它）或 CryptQueryObject 認得的憑證、CRL、CTL、PKCS #7、序列化存放區。
                // 沒有 hDestCertStore 時自動選擇：有私密金鑰的憑證 My、自簽 Root、CA 憑證 CA、其他 AddressBook、CRL 放 CA、CTL 放 Trust；
                // CRYPTUI_WIZ_IMPORT_TO_LOCALMACHINE 時為本機存放區。CRYPTUI_WIZ_IMPORT_ALLOW_CERT／CRL／CTL 有指定時其他類型回 E_INVALIDARG。
                const auto flags=call(0);const bool no_ui=flags&1U;const auto owner=call(1),title=call(2),source=call(3),destination=call(4);
                const auto allow_mask=flags&0xe0000U;const auto allowed=[&](std::uint64_t bit){return !allow_mask || (allow_mask&bit);};
                std::uint64_t choice=1,object=0,password=0,import_flags=0;
                if(source){if(dword(source)<(x86_?20U:32U))throw UiFailure{0x80070057U};choice=dword(source+4);object=load(source+8);import_flags=dword(source+(x86_?12:16));password=load(source+(x86_?16:24));}
                else{
                    if(no_ui)throw UiFailure{0x80070057U};
                    object=co_await ask_file(false,filter_text({u"憑證與存放區檔案 (*.cer;*.crt;*.der;*.p7b;*.spc;*.sst;*.stl;*.crl;*.pfx;*.p12)",u"*.cer;*.crt;*.der;*.p7b;*.spc;*.sst;*.stl;*.crl;*.pfx;*.p12",u"所有檔案 (*.*)",u"*.*"}),u"",owner);
                    if(!object)throw UiFailure{1223};
                }
                if(!object || choice<1 || choice>5)throw UiFailure{0x80070057U};
                std::vector<std::uint64_t> certificates,crls,ctls;std::map<std::u16string,std::uint64_t> opened;std::uint64_t source_store=0,message=0;std::uint32_t failure=0;
                try{
                    if(choice==1){
                        const auto bytes=read_file(object);const auto blob=allocate(2*unit);put(blob,bytes.size());put(blob+unit,buffer(bytes),bits);
                        if(ok("crypt32.dll","PFXIsPFXBlob",{blob})){
                            const std::uint64_t key_flags=(import_flags&0x1023U)|((flags&0x100000U)?0x20U:0U); // CRYPT_EXPORTABLE、USER_PROTECTED、MACHINE_KEYSET、USER_KEYSET
                            source_store=handle(host("crypt32.dll","PFXImportCertStore",{blob,password,key_flags}));
                            if(!source_store && !password)source_store=handle(host("crypt32.dll","PFXImportCertStore",{blob,wide_text(u""),key_flags}));
                            // 呼叫端沒有給密碼且密碼錯誤（ERROR_INVALID_PASSWORD 86）時，介面模式詢問密碼後重試，直到成功或取消。
                            for(bool retry=false;!source_store && !password && !no_ui && last_error_==86U;retry=true){
                                const auto secret=co_await ask_password(owner,title,u"請輸入保護這個私密金鑰檔案（PFX）的密碼。",u"憑證匯入精靈",retry);
                                source_store=handle(host("crypt32.dll","PFXImportCertStore",{blob,secret,key_flags}));const auto error=last_error_;
                                m.fill(GuestAddress{secret},0,2*512);last_error_=error; // 不在客體記憶體留下明文密碼
                            }
                            if(!source_store)throw UiFailure{last_or(0x80092002U)};
                        }else{
                            // CryptQueryObject(CERT_QUERY_OBJECT_FILE, 路徑, CERT_QUERY_CONTENT_FLAG_ALL, CERT_QUERY_FORMAT_FLAG_ALL, 0, …)。
                            const auto slots=allocate(6*unit);
                            if(!ok("crypt32.dll","CryptQueryObject",{1,object,0x3ffeU,0xeU,0,slots,slots+unit,slots+2*unit,slots+3*unit,slots+4*unit,slots+5*unit}))throw UiFailure{last_or(0x80092009U)};
                            source_store=handle(load(slots+3*unit));message=handle(load(slots+4*unit));
                            if(const auto context=handle(load(slots+5*unit))){const auto content=dword(slots+unit);
                                (void)host("crypt32.dll",content==2 || content==6?"CertFreeCTLContext":content==3 || content==7?"CertFreeCRLContext":"CertFreeCertificateContext",{context});}
                            if(!source_store)throw UiFailure{0x80092009U};
                        }
                    }else if(choice==2){if(const auto copy=handle(host("crypt32.dll","CertDuplicateCertificateContext",{object})))certificates.push_back(copy);}
                    else if(choice==3){if(const auto copy=handle(host("crypt32.dll","CertDuplicateCTLContext",{object})))ctls.push_back(copy);}
                    else if(choice==4){if(const auto copy=handle(host("crypt32.dll","CertDuplicateCRLContext",{object})))crls.push_back(copy);}
                    else source_store=handle(host("crypt32.dll","CertDuplicateStore",{object}));
                    if(source_store){
                        enumerate(source_store,"CertEnumCertificatesInStore","CertDuplicateCertificateContext",certificates);
                        enumerate(source_store,"CertEnumCRLsInStore","CertDuplicateCRLContext",crls);
                        enumerate(source_store,"CertEnumCTLsInStore","CertDuplicateCTLContext",ctls);
                    }
                    if(certificates.empty() && crls.empty() && ctls.empty())throw UiFailure{0x80092004U};
                    if((!certificates.empty() && !allowed(0x20000U)) || (!crls.empty() && !allowed(0x40000U)) || (!ctls.empty() && !allowed(0x80000U)))throw UiFailure{0x80070057U};
                    const std::uint64_t location=(flags&0x100000U)?0x20000U:0x10000U; // CERT_SYSTEM_STORE_LOCAL_MACHINE／CURRENT_USER
                    const auto target=[&](std::u16string_view store_name)->std::uint64_t{
                        if(destination)return destination;auto& slot=opened[std::u16string(store_name)];
                        if(!slot){slot=handle(host("crypt32.dll","CertOpenStore",{10,0,0,location,wide_text(store_name)}));if(!slot)throw UiFailure{last_or(5)};}return slot;};
                    // 先決定每張憑證的目標存放區，再寫入。沙箱的 Root 由宿主根憑證檔提供（唯讀）：自動選擇到 Root 的自簽憑證已存在就略過，
                    // 不存在時在任何寫入之前失敗，不留下部分匯入。
                    std::vector<std::pair<std::uint64_t,std::uint64_t>> plan;
                    for(const auto context:certificates){
                        const auto kind=has_private_key(context)?3:certificate_kind(context_bytes(context));
                        const auto store=target(kind==3?u"My":kind==0?u"Root":kind==1?u"CA":u"AddressBook");
                        if(!destination && kind==0){
                            // CERT_FIND_EXISTING（13<<16）。
                            if(const auto existing=handle(host("crypt32.dll","CertFindCertificateInStore",{store,0x10001U,0,0xd0000U,context,0}))){
                                (void)host("crypt32.dll","CertFreeCertificateContext",{existing});continue;}
                            throw UiFailure{0x80070005U};
                        }
                        plan.emplace_back(context,store);
                    }
                    // 憑證以 CERT_STORE_ADD_REPLACE_EXISTING_INHERIT_PROPERTIES（5）加入，保留既有屬性（含私鑰連結與易記名稱）。
                    for(const auto& [context,store]:plan)if(!ok("crypt32.dll","CertAddCertificateContextToStore",{store,context,5,0}))throw UiFailure{last_or(5)};
                    // CRL／CTL 以 CERT_STORE_ADD_NEWER_INHERIT_PROPERTIES（7）加入：存放區已有較新或相同的版本（CRYPT_E_EXISTS）時保留既有版本並視為成功。
                    const auto add_newer=[&](std::string_view api,std::uint64_t store,std::uint64_t context){
                        last_error_=0;if(ok("crypt32.dll",api,{store,context,7,0}))return;if(last_error_==0x80092005U){last_error_=0;return;}throw UiFailure{last_or(5)};};
                    for(const auto context:crls)add_newer("CertAddCRLContextToStore",target(u"CA"),context);
                    for(const auto context:ctls)add_newer("CertAddCTLContextToStore",target(u"Trust"),context);
                }catch(const UiFailure& error){failure=error.code;}
                catch(const MemoryFault&){failure=87;}
                catch(const HostCallFault&){failure=87;}
                catch(const std::invalid_argument&){failure=87;}
                catch(const std::bad_alloc&){failure=8;}
                for(const auto context:certificates)(void)host("crypt32.dll","CertFreeCertificateContext",{context});
                for(const auto context:crls)(void)host("crypt32.dll","CertFreeCRLContext",{context});
                for(const auto context:ctls)(void)host("crypt32.dll","CertFreeCTLContext",{context});
                for(const auto& [store_name,store]:opened)if(store)(void)host("crypt32.dll","CertCloseStore",{store,0});
                if(source_store)(void)host("crypt32.dll","CertCloseStore",{source_store,0});
                if(message)(void)host("crypt32.dll","CryptMsgClose",{message});
                if(failure)throw UiFailure{failure};
                if(!no_ui)(void)co_await notify(owner,u"匯入成功。",title,u"憑證匯入精靈");
                co_return finish(1);
            }
            // CryptUIWizDigitalSign(dwFlags, hwndParent, pwszWizardTitle, pDigitalSignInfo, ppSignContext)：
            // CRYPTUI_WIZ_DIGITAL_SIGN_INFO｛dwSize, dwSubjectChoice, pwszFileName／pSignBlobInfo, dwSigningCertChoice, 憑證／存放區／PVK, pwszTimestampURL,
            // dwAdditionalCertChoice, pSignExtInfo｝。以 Authenticode 簽署 PE：計算映像雜湊（CryptSIPCreateIndirectData）、編碼 SpcIndirectDataContent，
            // 已驗證屬性為 SpcSpOpusInfo（描述與更多資訊網址）、SpcStatementType（個人／商業）與呼叫端的屬性，簽章取代檔案原有的簽章。
            // ppSignContext 收到 PKCS #7 簽章（BLOB 主體時為已簽署的影像），以 CryptUIWizFreeDigitalSignContext 釋放。
            const bool no_ui=call(0)&1U;const auto owner=call(1),title=call(2),info=call(3),output=call(4);
            if(output)put(output,0,bits);
            std::uint64_t subject_choice=1,subject=0,cert_choice=0,certificate=0,timestamp=0,additional=0,extension=0;
            if(info){
                if(dword(info)<(x86_?32U:56U))throw UiFailure{0x80070057U};
                subject_choice=dword(info+4);subject=load(info+8);cert_choice=dword(info+(x86_?12:16));certificate=load(info+(x86_?16:24));
                timestamp=load(info+(x86_?20:32));additional=dword(info+(x86_?24:40));extension=load(info+(x86_?28:48));
            }else if(no_ui)throw UiFailure{0x80070057U};
            if((subject_choice!=1 && subject_choice!=2) || additional>2 || (no_ui && cert_choice==0))throw UiFailure{0x80070057U};
            // CRYPTUI_WIZ_DIGITAL_SIGN_EXTENDED_INFO｛dwSize, dwAttrFlags, pwszDescription, pwszMoreInfoLocation, pszHashAlg, pwszSigningCertDisplayString,
            // hAdditionalCertStore, psAuthenticated, psUnauthenticated｝。雜湊預設 SHA-1（與 Windows 相同）。
            std::string hash_oid="1.3.14.3.2.26";std::uint64_t attribute_flags=0,description=0,more_info=0,display=0,extra_store=0,authenticated=0,unauthenticated=0;
            if(extension){
                const auto size=dword(extension);if(size<8)throw UiFailure{0x80070057U};attribute_flags=dword(extension+4);
                const auto field=[&](unsigned index)->std::uint64_t{const std::uint64_t at=8+std::uint64_t{index}*unit;return size>=at+unit?load(extension+at):0;};
                description=field(0);more_info=field(1);if(const auto algorithm=field(2))hash_oid=read_ansi(m,algorithm,128);display=field(3);
                extra_store=field(4);authenticated=field(5);unauthenticated=field(6);
            }
            if(hash_oid!="1.3.14.3.2.26" && hash_oid!="2.16.840.1.101.3.4.2.1" && hash_oid!="2.16.840.1.101.3.4.2.2" && hash_oid!="2.16.840.1.101.3.4.2.3" &&
               hash_oid!="1.2.840.113549.2.5")throw UiFailure{0x80090008U}; // NTE_BAD_ALGID
            // 客體字串在取得任何資源、改動檔案之前讀好；Windows 對描述與網址沒有額外長度限制，上限取 32767 字元。
            std::u16string description_text,more_info_text,timestamp_text;
            if(description)description_text=read_utf16(m,GuestAddress{description},32767);
            if(more_info)more_info_text=read_utf16(m,GuestAddress{more_info},32767);
            if(timestamp)timestamp_text=read_utf16(m,GuestAddress{timestamp},32767);
            constexpr std::array<std::uint8_t,16> pe_subject{0xb8,0xaa,0x89,0xc6,0x78,0x8e,0xd0,0x11,0x8c,0x47,0x00,0xc0,0x4f,0xc2,0x95,0xee}; // CRYPT_SUBJTYPE_PE_IMAGE
            std::uint64_t signer=0,temp_path=0,provider=0,key_spec=0,chain_context=0,msg=0,query_store=0,my_store=0,key_store=0;bool free_provider=false;
            std::vector<std::uint64_t> owned;std::u16string container;std::uint64_t container_provider=0,container_type=0;
            std::vector<std::uint8_t> signature,signed_subject;std::uint32_t failure=0;
            try{
                // 主體：檔案或寫到暫存檔的 PE 影像（SIP 以檔案運作）。
                std::uint64_t path=0;
                if(subject_choice==1){
                    path=subject;
                    if(!path){if(no_ui)throw UiFailure{0x80070057U};
                        path=co_await ask_file(false,filter_text({u"可執行檔 (*.exe;*.dll;*.ocx;*.sys;*.scr;*.cpl)",u"*.exe;*.dll;*.ocx;*.sys;*.scr;*.cpl",u"所有檔案 (*.*)",u"*.*"}),u"",owner);
                        if(!path)throw UiFailure{1223};}
                }else{
                    // CRYPTUI_WIZ_DIGITAL_SIGN_BLOB_INFO｛dwSize, pGuidSubject, cbBlob, pbBlob, pwszDisplayName｝。
                    if(!subject || dword(subject)<(x86_?20U:40U))throw UiFailure{0x80070057U};
                    const auto guid_at=load(subject+unit),size=dword(subject+2*unit),data=load(subject+(x86_?12:24));if(!guid_at || !size || !data)throw UiFailure{0x80070057U};
                    std::array<std::uint8_t,16> guid{};m.read(GuestAddress{guid_at},guid);if(guid!=pe_subject)throw UiFailure{0x800b0003U};
                    if(size>64U*1024*1024)throw UiFailure{8};std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));m.read(GuestAddress{data},bytes);
                    const auto folder=allocate(2*261),file=allocate(2*261);
                    if(!ok("kernel32.dll","GetTempPathW",{261,folder}) || !ok("kernel32.dll","GetTempFileNameW",{folder,wide_text(u"SGN"),0,file}))throw UiFailure{last_or(5)};
                    temp_path=file;write_file(file,bytes);path=file;
                }
                // 簽署憑證。
                if(cert_choice==1){if(!certificate)throw UiFailure{0x80070057U};signer=handle(host("crypt32.dll","CertDuplicateCertificateContext",{certificate}));if(!signer)throw UiFailure{last_or(87)};}
                else if(cert_choice==2 || cert_choice==0){
                    // CRYPTUI_WIZ_DIGITAL_SIGN_STORE_INFO｛dwSize, cCertStore, rghCertStore, pFilterCallback, pvCallbackData｝；沒有資訊時取目前使用者的 MY 存放區。
                    // 候選為有私密金鑰且通過篩選的憑證；不顯示介面或只有一張時直接使用第一張，否則讓使用者選取。
                    std::vector<std::uint64_t> stores_list;std::uint64_t filter=0,callback_data=0;
                    if(cert_choice==2){
                        if(!certificate || dword(certificate)<(x86_?20U:32U))throw UiFailure{0x80070057U};
                        const auto count=dword(certificate+4),array=load(certificate+8);filter=load(certificate+(x86_?12:16));callback_data=load(certificate+(x86_?16:24));
                        if(count>256 || (count && !array))throw UiFailure{0x80070057U};for(std::uint64_t i=0;i<count;++i)if(const auto store=load(array+i*unit))stores_list.push_back(store);
                    }else{my_store=handle(host("crypt32.dll","CertOpenStore",{10,0,0,0x10000U|0x8000U|0x4000U,wide_text(u"MY")}));if(my_store)stores_list.push_back(my_store);}
                    const auto initial=allocate(4);
                    for(const auto store:stores_list){
                        std::uint64_t previous=0;
                        for(;;){
                            previous=handle(host("crypt32.dll","CertEnumCertificatesInStore",{store,previous}));if(!previous)break;
                            if(!has_private_key(previous))continue;put(initial,0);
                            if(filter && !(co_await service_callback::call_value(filter,{previous,initial,callback_data})&UINT32_MAX))continue;
                            if(const auto copy=handle(host("crypt32.dll","CertDuplicateCertificateContext",{previous})))owned.push_back(copy);
                            if(owned.size()>=4096){(void)host("crypt32.dll","CertFreeCertificateContext",{previous});break;}
                        }
                    }
                    if(owned.empty())throw UiFailure{0x80092004U};
                    if(no_ui || owned.size()==1)signer=handle(host("crypt32.dll","CertDuplicateCertificateContext",{owned.front()}));
                    else{signer=co_await pick(owned,owner,title,display?display:wide_text(u"請選取簽署用的憑證。"),0);if(!signer)throw UiFailure{1223};}
                }else if(cert_choice==3){
                    // CRYPTUI_WIZ_DIGITAL_SIGN_CERT_PVK_INFO｛dwSize, pwszSigningCertFileName, dwPvkChoice, pPvkFileInfo／pPvkProvInfo｝：憑證檔（CER、SPC、
                    // 序列化存放區）取終端憑證，複製到記憶體存放區後設定 CERT_KEY_PROV_INFO_PROP_ID。PVK 檔（未加密）匯入暫時金鑰容器，簽署後刪除。
                    if(!certificate || dword(certificate)<(x86_?16U:32U))throw UiFailure{0x80070057U};
                    const auto file=load(certificate+unit),pvk_choice=dword(certificate+2*unit),key_info=load(certificate+(x86_?12:24));
                    if(!file || !key_info || (pvk_choice!=1 && pvk_choice!=2))throw UiFailure{0x80070057U};
                    const auto slots=allocate(6*unit);
                    if(!ok("crypt32.dll","CryptQueryObject",{1,file,0x332U,0xeU,0,slots,slots+unit,slots+2*unit,slots+3*unit,slots+4*unit,slots+5*unit}))throw UiFailure{last_or(0x80092009U)};
                    query_store=handle(load(slots+3*unit));if(const auto query_message=handle(load(slots+4*unit)))(void)host("crypt32.dll","CryptMsgClose",{query_message});
                    if(const auto context=handle(load(slots+5*unit)))(void)host("crypt32.dll","CertFreeCertificateContext",{context});
                    if(!query_store)throw UiFailure{0x80092009U};
                    std::vector<std::uint64_t> found;enumerate(query_store,"CertEnumCertificatesInStore","CertDuplicateCertificateContext",found);
                    owned.insert(owned.end(),found.begin(),found.end());if(found.empty())throw UiFailure{0x80092004U};
                    std::uint64_t leaf=found.front();for(const auto context:found)if(certificate_kind(context_bytes(context))==2){leaf=context;break;}
                    key_store=handle(host("crypt32.dll","CertOpenStore",{2,0,0,0,0}));if(!key_store)throw UiFailure{last_or(8)};
                    const auto added=allocate(unit);if(!ok("crypt32.dll","CertAddCertificateContextToStore",{key_store,leaf,4,added}))throw UiFailure{last_or(8)};
                    signer=handle(load(added));
                    // SPC 檔的其他憑證（中繼 CA）也放進簽署者所在的存放區，讓憑證鏈建構找得到並一併放進簽章（CERT_STORE_ADD_USE_EXISTING）。
                    for(const auto context:found)if(context!=leaf)(void)host("crypt32.dll","CertAddCertificateContextToStore",{key_store,context,2,0});
                    std::uint64_t provider_info=key_info;
                    if(pvk_choice==1){
                        // CRYPTUI_WIZ_DIGITAL_SIGN_PVK_FILE_INFO｛dwSize, pwszPvkFileName, pwszProvName, dwProvType｝；PVK 標頭｛magic 0xB0B5F11E, reserved, keytype,
                        // encrypted, saltlen, keylen｝後接 salt 與 PRIVATEKEYBLOB。
                        if(dword(key_info)<(x86_?16U:32U) || !load(key_info+unit))throw UiFailure{0x80070057U};
                        const auto pvk=read_file(load(key_info+unit));
                        const auto field=[&](std::size_t at){if(pvk.size()<at+4)throw UiFailure{0x80090005U};return std::uint32_t{pvk[at]}|std::uint32_t{pvk[at+1]}<<8|std::uint32_t{pvk[at+2]}<<16|std::uint32_t{pvk[at+3]}<<24;};
                        if(field(0)!=0xb0b5f11eU)throw UiFailure{0x80090005U};const auto key_type=field(8),encrypted=field(12),salt=field(16),length=field(20);
                        if(encrypted)throw UiFailure{50};
                        if(std::uint64_t{24}+salt+length>pvk.size() || !length)throw UiFailure{0x80090005U};
                        container_provider=load(key_info+2*unit);container_type=dword(key_info+3*unit);if(!container_type)container_type=1; // 未指定時為 PROV_RSA_FULL
                        container=u"CryptUIWizDigitalSign-"+utf8_to_utf16_lossy(std::to_string(threads_.current)+"-"+std::to_string(runtime_.clock_ticks));
                        const auto prov_slot=allocate(unit),key_slot=allocate(unit);
                        if(!ok("advapi32.dll","CryptAcquireContextW",{prov_slot,wide_text(container),container_provider,container_type,8}))throw UiFailure{last_or(0x80090016U)};
                        const auto imported_provider=load(prov_slot);
                        const bool imported=ok("advapi32.dll","CryptImportKey",{imported_provider,buffer(std::span(pvk).subspan(24+salt,length)),length,0,0,key_slot});
                        const auto import_error=last_or(0x80090005U);
                        if(imported)(void)host("advapi32.dll","CryptDestroyKey",{load(key_slot)});(void)host("advapi32.dll","CryptReleaseContext",{imported_provider,0});
                        if(!imported)throw UiFailure{import_error};
                        // CRYPT_KEY_PROV_INFO｛pwszContainerName, pwszProvName, dwProvType, dwFlags, cProvParam, rgProvParam, dwKeySpec｝。
                        const unsigned info_size=x86_?28:48;provider_info=allocate(info_size);
                        put(provider_info,wide_text(container),bits);put(provider_info+unit,container_provider,bits);put(provider_info+2*unit,container_type);
                        put(provider_info+(x86_?24:40),key_type?key_type:2);
                    }
                    if(!ok("crypt32.dll","CertSetCertificateContextProperty",{signer,2,0,provider_info}))throw UiFailure{last_or(0x80092004U)};
                }else throw UiFailure{0x80070057U};
                // SIP_SUBJECTINFO（x86 80／x64 128）：PE 主體、檔名與雜湊演算法。Authenticode 雜湊不含憑證表，先取得間接資料並完成簽章，
                // 寫入前一刻才移除原有簽章：之前任何一步失敗都不會改動檔案。
                const unsigned info_size=x86_?80:128;const auto subject_info=allocate(info_size);
                put(subject_info,info_size);put(subject_info+unit,buffer(pe_subject),bits);put(subject_info+3*unit,path,bits);
                put(subject_info+(x86_?32:56),ansi_copy(hash_oid),bits);put(subject_info+(x86_?48:84),0x10001);
                const auto size_slot=allocate(4);
                if(!ok("wintrust.dll","CryptSIPCreateIndirectData",{subject_info,size_slot,0}))throw UiFailure{last_or(0x800b0003U)};
                const auto indirect_size=dword(size_slot);const auto indirect_at=allocate(indirect_size);
                if(!ok("wintrust.dll","CryptSIPCreateIndirectData",{subject_info,size_slot,indirect_at}))throw UiFailure{last_or(0x800b0003U)};
                // SIP_INDIRECT_DATA｛Data｛pszObjId, Value｝, DigestAlgorithm｛pszObjId, Parameters｝, Digest｝。
                const auto blob_at=[&](std::uint64_t at){const auto size=dword(at);const auto pointer=load(at+unit);if(size>1024U*1024U || (size && !pointer))throw UiFailure{0x80070057U};
                    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));if(size)m.read(GuestAddress{pointer},bytes);return bytes;};
                catalog_codec::IndirectData indirect{read_ansi(m,load(indirect_at),128),blob_at(indirect_at+unit),read_ansi(m,load(indirect_at+3*unit),128),
                    blob_at(indirect_at+4*unit),blob_at(indirect_at+6*unit)};
                const auto content=catalog_codec::encode_indirect(indirect);
                // 已驗證屬性：SpcSpOpusInfo、SpcStatementType 與 psAuthenticated 的項目（CRYPT_ATTRIBUTES｛cAttr, rgAttr｝；CRYPT_ATTRIBUTE 為 3 個單位）。
                catalog_codec::OpusInfo opus;
                if(description)opus.program=description_text;
                if(more_info){catalog_codec::Link link;link.choice=1;link.text=more_info_text;opus.more=link;}
                const auto opus_value=catalog_codec::encode_opus(opus);if(!opus_value)throw UiFailure{0x80070057U};
                const auto statement=catalog_codec::sequence({catalog_codec::oid((attribute_flags&1U)?"1.3.6.1.4.1.311.2.1.22":"1.3.6.1.4.1.311.2.1.21")});
                std::uint64_t caller_count=0,caller_array=0;
                if(authenticated){caller_count=dword(authenticated);caller_array=load(authenticated+unit);if(caller_count>64 || (caller_count && !caller_array))throw UiFailure{0x80070057U};}
                const auto attributes=allocate((2+caller_count)*3*unit);
                const auto attribute=[&](std::uint64_t at,std::string_view oid,std::span<const std::uint8_t> value){
                    const auto cell=allocate(2*unit);put(cell,value.size());put(cell+unit,buffer(value),bits);
                    put(at,ansi_copy(oid),bits);put(at+unit,1);put(at+2*unit,cell,bits);};
                attribute(attributes,"1.3.6.1.4.1.311.2.1.12",*opus_value);attribute(attributes+3*unit,"1.3.6.1.4.1.311.2.1.11",statement);
                if(caller_count){std::vector<std::uint8_t> raw(static_cast<std::size_t>(caller_count*3*unit));m.read(GuestAddress{caller_array},raw);m.write(GuestAddress{attributes+6*unit},raw);}
                std::uint64_t unauthenticated_count=0,unauthenticated_array=0;
                if(unauthenticated){unauthenticated_count=dword(unauthenticated);unauthenticated_array=load(unauthenticated+unit);
                    if(unauthenticated_count>64 || (unauthenticated_count && !unauthenticated_array))throw UiFailure{0x80070057U};}
                // 私密金鑰（CAPI 或 CNG）。
                const auto prov_slot=allocate(unit),spec_slot=allocate(4),free_slot=allocate(4);
                if(!ok("crypt32.dll","CryptAcquireCertificatePrivateKey",{signer,0x10000U,0,prov_slot,spec_slot,free_slot}))throw UiFailure{last_or(0x8009200bU)};
                provider=load(prov_slot);key_spec=dword(spec_slot);free_provider=dword(free_slot)!=0;
                // 附帶的憑證：簽署者，加上憑證路徑（CRYPTUI_WIZ_DIGITAL_SIGN_ADD_CHAIN；_NO_ROOT 去掉自簽的根）與 hAdditionalCertStore 的憑證。
                std::vector<std::uint64_t> included{signer};
                if(additional){
                    const unsigned para_size=x86_?16:32;const auto para=allocate(para_size),chain_slot=allocate(unit);put(para,para_size);
                    if(ok("crypt32.dll","CertGetCertificateChain",{0,signer,0,extra_store,para,0,0,chain_slot}) && (chain_context=load(chain_slot)) && dword(chain_context+12)){
                        const auto simple=load(load(chain_context+16));const auto elements=std::min<std::uint64_t>(dword(simple+12),64),array=load(simple+16);
                        for(std::uint64_t j=1;j<elements && array;++j){const auto element=load(array+j*unit);
                            if(additional==2 && j+1==elements && (dword(element+2*unit+4)&8U))break; // CERT_TRUST_IS_SELF_SIGNED
                            included.push_back(load(element+unit));}
                    }
                }
                if(extra_store){std::vector<std::uint64_t> extra;enumerate(extra_store,"CertEnumCertificatesInStore","CertDuplicateCertificateContext",extra);
                    owned.insert(owned.end(),extra.begin(),extra.end());included.insert(included.end(),extra.begin(),extra.end());}
                std::vector<std::vector<std::uint8_t>> seen;std::vector<std::uint64_t> blobs;
                for(const auto context:included){auto der=context_bytes(context);if(std::find(seen.begin(),seen.end(),der)!=seen.end())continue;seen.push_back(std::move(der));blobs.push_back(context);}
                const auto certificate_blobs=allocate(blobs.size()*2*unit);
                for(std::size_t i=0;i<blobs.size();++i){put(certificate_blobs+i*2*unit,dword(blobs[i]+2*unit));put(certificate_blobs+i*2*unit+unit,load(blobs[i]+unit),bits);}
                // CMSG_SIGNER_ENCODE_INFO（12 個單位）與 CMSG_SIGNED_ENCODE_INFO。
                const auto signer_info=allocate(12*unit);
                put(signer_info,12*unit);put(signer_info+unit,load(signer+3*unit),bits);put(signer_info+2*unit,provider,bits);put(signer_info+3*unit,key_spec);
                put(signer_info+4*unit,ansi_copy(hash_oid),bits);put(signer_info+8*unit,2+caller_count);put(signer_info+9*unit,attributes,bits);
                put(signer_info+10*unit,unauthenticated_count);put(signer_info+11*unit,unauthenticated_array,bits);
                const unsigned signed_size=x86_?28:48;const auto signed_info=allocate(signed_size);
                put(signed_info,signed_size);put(signed_info+4,1);put(signed_info+8,signer_info,bits);put(signed_info+8+unit,blobs.size());put(signed_info+8+2*unit,certificate_blobs,bits);
                msg=handle(host("crypt32.dll","CryptMsgOpenToEncode",{0x10001,0,2,signed_info,ansi_copy("1.3.6.1.4.1.311.2.1.4"),0}));if(!msg)throw UiFailure{last_or(0x80070057U)};
                if(!ok("crypt32.dll","CryptMsgUpdate",{msg,buffer(content),content.size(),1}))throw UiFailure{last_or(0x80070057U)};
                const auto length_slot=allocate(4);
                if(!ok("crypt32.dll","CryptMsgGetParam",{msg,2,0,0,length_slot}))throw UiFailure{last_or(0x80070057U)};
                const auto signature_size=dword(length_slot);const auto signature_at=allocate(signature_size);
                if(!ok("crypt32.dll","CryptMsgGetParam",{msg,2,0,signature_at,length_slot}))throw UiFailure{last_or(0x80070057U)};
                signature.resize(static_cast<std::size_t>(std::min(dword(length_slot),signature_size)));m.read(GuestAddress{signature_at},signature);
                (void)host("crypt32.dll","CryptMsgClose",{msg});msg=0;
                if(timestamp)signature=add_authenticode_timestamp(signature,utf16_to_utf8_lossy(timestamp_text),filesystem_,runtime_.network.external_io);
                const auto index_slot=allocate(4),signature_at_put=buffer(signature);
                // 新簽章已完整產生，才移除原有簽章（PutSignedDataMsg 是附加）。
                for(int removed=0;removed<16 && ok("wintrust.dll","CryptSIPRemoveSignedDataMsg",{subject_info,0});++removed){}
                last_error_=0;
                if(!ok("wintrust.dll","CryptSIPPutSignedDataMsg",{subject_info,0x10001,index_slot,signature.size(),signature_at_put}))throw UiFailure{last_or(5)};
                if(subject_choice==2)signed_subject=read_file(temp_path);
            }catch(const UiFailure& error){failure=error.code;}
            catch(const MemoryFault&){failure=87;}
            catch(const HostCallFault&){failure=87;}
            catch(const std::invalid_argument&){failure=87;}
            catch(const std::bad_alloc&){failure=8;}
            if(msg)(void)host("crypt32.dll","CryptMsgClose",{msg});
            if(chain_context)(void)host("crypt32.dll","CertFreeCertificateChain",{chain_context});
            if(provider && free_provider)(void)host(key_spec==0xffffffffU?"ncrypt.dll":"advapi32.dll",key_spec==0xffffffffU?"NCryptFreeObject":"CryptReleaseContext",
                key_spec==0xffffffffU?std::initializer_list<std::uint64_t>{provider}:std::initializer_list<std::uint64_t>{provider,0});
            if(signer)(void)host("crypt32.dll","CertFreeCertificateContext",{signer});
            for(const auto context:owned)(void)host("crypt32.dll","CertFreeCertificateContext",{context});
            for(const auto store:{key_store,query_store,my_store})if(store)(void)host("crypt32.dll","CertCloseStore",{store,0});
            if(!container.empty()){const auto slot=allocate(unit);(void)host("advapi32.dll","CryptAcquireContextW",{slot,wide_text(container),container_provider,container_type,0x10});}
            if(temp_path)(void)host("kernel32.dll","DeleteFileW",{temp_path});
            if(failure)throw UiFailure{failure};
            if(output){
                // CRYPTUI_WIZ_DIGITAL_SIGN_CONTEXT｛dwSize, cbBlob, pbBlob｝與資料放在同一塊。
                const auto& blob=subject_choice==2?signed_subject:signature;const unsigned header=x86_?12:16;
                const auto block=allocate_heap(m,header+blob.size());if(!block)throw UiFailure{8};
                put(block,header);put(block+4,blob.size());put(block+8,block+header,bits);if(!blob.empty())m.write(GuestAddress{block+header},blob);put(output,block,bits);
            }
            if(!no_ui)(void)co_await notify(owner,u"數位簽章已完成。",title,u"數位簽章精靈");
            co_return finish(1);
        }catch(const UiFailure& error){last_error_=error.code;}
        catch(const MemoryFault&){last_error_=87;}
        catch(const HostCallFault&){last_error_=87;}
        catch(const std::invalid_argument&){last_error_=87;}
        catch(const std::bad_alloc&){last_error_=8;}
        co_return finish(0);
    });
}
