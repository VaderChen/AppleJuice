// WinINet 的對話框與憑證／安全性資訊入口（在 invoke_certificate_ui 的服務續行內展開；s／m 是續行的客體狀態與記憶體）。
// 對話框以客體 user32／credui／crypt32 的正式入口呈現，與 cryptui 憑證檢視共用 describe()。
const WindowsCall call(s,m,service);const auto name=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
const bool wide=name.ends_with('W');
const auto d=[&](unsigned n){return static_cast<std::uint32_t>(call(n));};
const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
const auto fail=[&](std::uint32_t error){last_error_=error;return finish(0);};
const auto entry=[&](std::string_view dll,std::string_view target){const auto stub=host_service_stub(dll,target);return stub.value?stub.value:resolve(dll,target).value;};
const auto string=[&](std::uint64_t at){return wide?read_utf16(m,GuestAddress{at},32768):ansi_to_utf16_lossy(read_ansi(m,at,32768));};
GuestScratch temporary(*this,m,s);
// MessageBoxW：回傳按下的按鈕（IDOK 1、IDCANCEL 2、IDYES 6、IDNO 7），記憶體不足時為 0。
const auto box=[&](std::uint64_t owner,std::u16string_view body,std::u16string_view caption,std::uint32_t flags)->service_callback::Task<std::uint32_t>{
    const auto text=temporary.text(body),title=temporary.text(caption);if(!text || !title)co_return 0U;
    co_return co_await service_callback::call(entry("user32.dll","MessageBoxW"),{owner && gui_.windows.contains(owner)?owner:0,text,title,flags});
};
// HTTPS URL 對應的伺服器憑證（本程序先前的傳輸所記下者）。
const auto peer=[&](const std::u16string& url)->std::optional<HttpPeerCertificate>{
    auto text=utf16_to_utf8_lossy(url);const auto scheme=text.find("://");if(scheme==text.npos)return std::nullopt;
    std::string prefix=text.substr(0,scheme);for(auto& c:prefix)if(c>='A' && c<='Z')c=static_cast<char>(c+32);if(prefix!="https")return std::nullopt;
    std::string_view authority(text);authority.remove_prefix(scheme+3);authority=authority.substr(0,authority.find_first_of("/?#"));
    if(const auto user=authority.rfind('@');user!=authority.npos)authority.remove_prefix(user+1);
    std::string_view port="443";const auto colon=authority.rfind(':');
    if(colon!=authority.npos && authority.find(']',colon)==authority.npos){if(colon+1<authority.size())port=authority.substr(colon+1);authority=authority.substr(0,colon);}
    if(authority.empty())return std::nullopt;
    return http_peer_certificate(authority,port);
};
const auto connection_text=[&](const HttpPeerCertificate& info){
    return u"\n\n連線：\n  "+utf8_to_utf16_lossy(info.protocol.empty()?std::string("TLS"):info.protocol)+u"，"+utf8_to_utf16_lossy(info.cipher)+u"（"+utf8_to_utf16_lossy(std::to_string(info.strength))+u" 位元）"+
        (info.verified?u"\n  憑證鏈已通過驗證。":u"\n  憑證鏈未通過驗證。");
};
if(name.starts_with("InternetGetSecurityInfoByURL")){
    // (lpszURL, ppCertChain, pdwSecureFlags)：回傳該伺服器連線的憑證鏈（呼叫端以 CertFreeCertificateChain 釋放）與 SECURITY_FLAG_*。
    // 本程序尚未與該伺服器建立 HTTPS 連線時為 ERROR_INTERNET_ITEM_NOT_FOUND。
    if(!call(0))co_return fail(87);
    if(call(1))m.check(GuestAddress{call(1)},unit,Access::Write);if(call(2))m.check(GuestAddress{call(2)},4,Access::Write);
    const auto info=peer(string(call(0)));if(!info)co_return fail(12028);
    if(call(1)){
        const auto der=temporary.allocate(info->der.size()),para=temporary.allocate(x86_?16U:32U),slot=temporary.allocate(unit);if(!der || !para || !slot)co_return fail(8);
        m.write(GuestAddress{der},info->der);m.fill(GuestAddress{para},0,x86_?16U:32U);m.store(GuestAddress{para},32,x86_?16U:32U);m.store(GuestAddress{slot},bits,0);
        const auto context=co_await service_callback::call_value(entry("crypt32.dll","CertCreateCertificateContext"),{1,der,info->der.size()});
        if(!(x86_?context&UINT32_MAX:context))co_return fail(last_error_?last_error_:0x80092002U);
        // CertGetCertificateChain(hChainEngine, pCertContext, pTime, hAdditionalStore, pChainPara, dwFlags, pvReserved, ppChainContext)
        const auto built=co_await service_callback::call(entry("crypt32.dll","CertGetCertificateChain"),{0,context,0,0,para,0,0,slot});const auto chain_error=last_error_;
        (void)co_await service_callback::call(entry("crypt32.dll","CertFreeCertificateContext"),{context});
        if(!built)co_return fail(chain_error?chain_error:8);
        m.store(GuestAddress{call(1)},bits,m.load(GuestAddress{slot},bits));
    }
    // SECURITY_FLAG_SECURE 1；強度 STRONG 0x20000000（128 位元以上）、MEDIUM 0x40000000（56 位元以上）、WEAK 0x10000000。
    if(call(2))m.store(GuestAddress{call(2)},32,1U|(info->strength>=128?0x20000000U:info->strength>=56?0x40000000U:0x10000000U));
    last_error_=0;co_return finish(1);
}
if(name.starts_with("InternetShowSecurityInfoByURL")){
    // (lpszURL, hwndParent)：顯示該伺服器連線的憑證與連線參數。
    if(!call(0))co_return fail(87);
    const auto info=peer(string(call(0)));if(!info)co_return fail(12028);
    const auto text=describe(info->der);if(!text)co_return fail(0x80092002U);
    if(!native_gui_)co_return fail(50);
    if(!co_await box(call(1),*text+connection_text(*info),u"安全性資訊",0x40U))co_return fail(8);
    last_error_=0;co_return finish(1);
}
if(name.starts_with("InternetGetCertByURL")){
    // (lpszURL, lpszCertText, dwcbCertText)：把該伺服器憑證的文字說明（簽發對象、簽發者、有效期間、指紋）寫入 ANSI 緩衝區。
    if(!call(0) || !call(1))co_return fail(87);
    const auto info=peer(string(call(0)));if(!info)co_return fail(12028);
    const auto text=describe(info->der);if(!text)co_return fail(0x80092002U);
    const auto bytes=utf16_to_ansi(*text);if(d(2)<=bytes.size())co_return fail(122);
    m.check(GuestAddress{call(1)},bytes.size()+1,Access::Write);
    m.write(GuestAddress{call(1)},std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()));m.store(GuestAddress{call(1)+bytes.size()},8,0);
    last_error_=0;co_return finish(1);
}
const auto read_der=[&](std::uint64_t at,std::uint32_t size){std::vector<std::uint8_t> der;if(at && size && size<=1024U*1024U){der.resize(size);m.read(GuestAddress{at},der);}return der;};
if(name=="ShowX509EncodedCertificate"){
    // (hwndParent, lpCert, cbCert)：顯示 DER 編碼的 X.509 憑證；回傳 Win32 錯誤碼。
    const auto der=read_der(call(1),d(2));if(der.empty())co_return finish(87);
    const auto text=describe(der);if(!text)co_return finish(0x80092002U); // CRYPT_E_BAD_ENCODE
    if(!native_gui_)co_return finish(50);
    co_return finish(co_await box(call(0),*text,u"憑證",0x40U)?0U:8U);
}
if(name=="ParseX509EncodedCertificateForListBoxEntry"){
    // (lpCert, cbCert, lpszListBoxEntry, lpdwListBoxEntry)：產生憑證在清單方塊中的一列文字（簽發對象與簽發者的一般名稱，ANSI）。
    // 緩衝區不足時把需要的位元組數（含結尾 NUL）寫回並回傳 ERROR_INSUFFICIENT_BUFFER。
    if(!call(3))co_return finish(87);m.check(GuestAddress{call(3)},4,Access::Write);
    const auto der=read_der(call(0),d(1));if(der.empty())co_return finish(87);
    const auto label=list_entry(der);if(!label)co_return finish(0x80092002U);
    const auto bytes=utf16_to_ansi(*label);const auto needed=static_cast<std::uint32_t>(bytes.size()+1),capacity=static_cast<std::uint32_t>(m.load(GuestAddress{call(3)},32));
    m.store(GuestAddress{call(3)},32,needed);if(!call(2) || capacity<needed)co_return finish(122);
    m.check(GuestAddress{call(2)},needed,Access::Write);
    m.write(GuestAddress{call(2)},std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()));m.store(GuestAddress{call(2)+bytes.size()},8,0);
    co_return finish(0);
}
if(name=="ShowClientAuthCerts"){
    // (hwndParent)：列出目前使用者「個人」（MY）存放區中可用於用戶端驗證的憑證；回傳 Win32 錯誤碼。
    if(!native_gui_)co_return finish(50);
    const auto store_name=temporary.text(u"MY");if(!store_name)co_return finish(8);
    auto store=co_await service_callback::call_value(entry("crypt32.dll","CertOpenSystemStoreW"),{0,store_name});if(x86_)store&=UINT32_MAX;
    if(!store)co_return finish(last_error_?last_error_:2);
    std::u16string listing;unsigned count=0;std::uint64_t context=0;
    for(;count<256;){
        context=co_await service_callback::call_value(entry("crypt32.dll","CertEnumCertificatesInStore"),{store,context});if(x86_)context&=UINT32_MAX;if(!context)break;
        // CERT_CONTEXT：dwCertEncodingType、pbCertEncoded、cbCertEncoded。
        const auto der=read_der(m.load(GuestAddress{context+unit},bits),static_cast<std::uint32_t>(m.load(GuestAddress{context+2*unit},32)));
        const auto label=der.empty()?std::nullopt:list_entry(der);listing+=u"\n  "+(label?*label:std::u16string(u"（無法解碼的憑證）"));++count;
    }
    // 列舉到上限時最後一個 context 仍由呼叫端持有。
    if(context)(void)co_await service_callback::call(entry("crypt32.dll","CertFreeCertificateContext"),{context});
    (void)co_await service_callback::call(entry("crypt32.dll","CertCloseStore"),{store,0});
    const auto body=count?u"可用於用戶端驗證的憑證（"+utf8_to_utf16_lossy(std::to_string(count))+u" 張）："+listing:std::u16string(u"個人憑證存放區中沒有可用於用戶端驗證的憑證。");
    co_return finish(co_await box(call(0),body,u"用戶端驗證",0x40U)?0U:8U);
}
if(name=="ShowSecurityInfo"){
    // (hwndParent, pSecurityInfo)：INTERNET_SECURITY_INFO｛dwSize、pCertificate、pcCertChain、SecPkgContext_ConnectionInfo｛dwProtocol、aiCipher、
    // dwCipherStrength、aiHash、dwHashStrength、aiExch、dwExchStrength｝……｝。顯示憑證與連線參數；回傳 Win32 錯誤碼。
    const auto info=call(1);if(!info)co_return finish(87);const std::uint64_t connection=3*unit;
    if(m.load(GuestAddress{info},32)<connection+28)co_return finish(87);
    const auto certificate=m.load(GuestAddress{info+unit},bits);if(!certificate)co_return finish(87);
    const auto der=read_der(m.load(GuestAddress{certificate+unit},bits),static_cast<std::uint32_t>(m.load(GuestAddress{certificate+2*unit},32)));if(der.empty())co_return finish(87);
    auto text=describe(der);if(!text)co_return finish(0x80092002U);
    const auto field=[&](unsigned index){return static_cast<std::uint32_t>(m.load(GuestAddress{info+connection+index*4},32));};
    // SP_PROT_*：用戶端與伺服器端位元成對。
    const auto protocol=field(0);const char16_t* version=(protocol&0x3000U)?u"TLS 1.3":(protocol&0xc00U)?u"TLS 1.2":(protocol&0x300U)?u"TLS 1.1":(protocol&0xc0U)?u"TLS 1.0":(protocol&0x30U)?u"SSL 3.0":(protocol&0xcU)?u"SSL 2.0":u"未知的通訊協定";
    const auto number=[](std::uint32_t value){return utf8_to_utf16_lossy(std::to_string(value));};
    *text+=u"\n\n連線：\n  "+std::u16string(version)+u"\n  加密強度 "+number(field(2))+u" 位元、雜湊 "+number(field(4))+u" 位元、金鑰交換 "+number(field(6))+u" 位元";
    if(!native_gui_)co_return finish(50);
    co_return finish(co_await box(call(0),*text,u"安全性資訊",0x40U)?0U:8U);
}
if(name=="ShowCertificate"){
    // (hwndParent, lpCert)：lpCert 是 INTERNET_CERTIFICATE_INFOA｛ftExpiry、ftStart、lpszSubjectInfo、lpszIssuerInfo、lpszProtocolName、
    // lpszSignatureAlgName、lpszEncryptionAlgName、dwKeySize｝（InternetQueryOption 的 INTERNET_OPTION_SECURITY_CERTIFICATE_STRUCT）。回傳 Win32 錯誤碼。
    const auto info=call(1);if(!info)co_return finish(87);m.check(GuestAddress{info},16+5*unit+4,Access::Read);
    const auto date=[&](std::uint64_t at){
        // FILETIME（100 ns，自 1601-01-01）換成西元日期。
        const auto days=static_cast<std::int64_t>(m.load(GuestAddress{at},64)/UINT64_C(864000000000))-134774; // 1601-01-01 到 1970-01-01
        const auto z=days+719468;const auto era=(z>=0?z:z-146096)/146097;const auto doe=static_cast<unsigned>(z-era*146097);
        const auto yoe=(doe-doe/1460+doe/36524-doe/146096)/365;const auto doy=doe-(365*yoe+yoe/4-yoe/100);const auto mp=(5*doy+2)/153;
        const auto day=doy-(153*mp+2)/5+1,month=mp<10?mp+3:mp-9;const auto year=static_cast<std::int64_t>(yoe)+era*400+(month<=2?1:0);
        char buffer[40];std::snprintf(buffer,sizeof buffer,"%lld-%02u-%02u",static_cast<long long>(year),month,day);return utf8_to_utf16_lossy(buffer);
    };
    const auto item=[&](unsigned index){const auto at=m.load(GuestAddress{info+16+index*unit},bits);return at?ansi_to_utf16_lossy(read_ansi(m,at,8192)):std::u16string{};};
    const auto body=u"簽發對象：\n  "+item(0)+u"\n\n簽發者：\n  "+item(1)+u"\n\n有效期間：\n  "+date(info+8)+u"\n  至 "+date(info)+u"\n\n通訊協定：\n  "+item(2)+
        u"\n\n簽章演算法：\n  "+item(3)+u"\n\n加密演算法：\n  "+item(4)+u"（"+utf8_to_utf16_lossy(std::to_string(m.load(GuestAddress{info+16+5*unit},32)))+u" 位元）";
    if(!native_gui_)co_return finish(50);
    co_return finish(co_await box(call(0),body,u"憑證",0x40U)?0U:8U);
}
if(name.starts_with("InternetConfirmZoneCrossing")){
    // (hWnd, szUrlPrev, szUrlNew, bPost)：在安全（HTTPS）與不安全的 URL 之間切換時要求確認；回傳 ERROR_SUCCESS 或 ERROR_CANCELLED。
    // 是否提示依 Internet Settings 的 WarnOnZoneCrossing（預設關閉）；張貼資料到不安全的 URL 另依 WarnOnPost。
    if(!call(1) || !call(2))co_return finish(87);
    const auto secure=[&](std::uint64_t at){auto url=utf16_to_utf8_lossy(string(at));for(auto& c:url)if(c>='A' && c<='Z')c=static_cast<char>(c+32);return url.starts_with("https:");};
    const bool before=secure(call(1)),after=secure(call(2));if(before==after)co_return finish(0);
    const auto setting=[&](std::u16string_view value){
        RegistryTransaction view(runtime_.registry,registry_file_,&registry_store_cache_,true);if(view.error)return false;
        const auto key=runtime_.registry.keys.find(std::u16string(1,u'\1')+u"\\software\\microsoft\\windows\\currentversion\\internet settings");if(key==runtime_.registry.keys.end())return false;
        const auto found=key->second.find(std::u16string(value));
        return found!=key->second.end() && (found->second.type==3 || found->second.type==4) && std::any_of(found->second.bytes.begin(),found->second.bytes.end(),[](auto byte){return byte!=0;});
    };
    const bool posting=d(3)!=0 && !after;
    if(!(setting(u"warnonzonecrossing") || (posting && setting(u"warnonpost"))) || !native_gui_)co_return finish(0);
    const auto body=after?std::u16string(u"您即將透過安全連線檢視網頁。\n\n您與這個網站交換的資訊，網路上的其他人無法檢視。"):
        posting?std::u16string(u"您即將離開安全連線，並把資料傳送到不安全的位置。\n\n傳送的資訊可能被網路上的其他人看到。要繼續嗎？"):
                std::u16string(u"您即將離開安全連線。\n\n您傳送的資訊可能被網路上的其他人看到。要繼續嗎？");
    const auto pressed=co_await box(call(0),body,u"安全性警訊",after?0x41U:0x31U); // MB_OKCANCEL｜資訊或警告圖示
    co_return finish(!pressed?8U:pressed==1?0U:1223U);
}
if(name=="InternetErrorDlg"){
    // (hWnd, hRequest, dwError, dwFlags, lppvData)：依錯誤顯示對話框並回傳 ERROR_SUCCESS、ERROR_CANCELLED 或 ERROR_INTERNET_FORCE_RETRY。
    // dwFlags：FILTER_FOR_ERRORS 1（檢查回應的 401／407）、CHANGE_OPTIONS 2（把使用者的選擇寫回請求）、GENERATE_DATA 4、NO_UI 8。
    const auto flags=d(3);auto error=d(2);const auto handle=call(1);
    const auto request=[&]()->HttpHandle*{const auto found=runtime_.http.handles.find(handle);return found!=runtime_.http.handles.end() && found->second.inet && found->second.kind==HttpHandle::Kind::Request?&found->second:nullptr;};
    if(handle && !request())co_return finish(6);
    bool proxy=false;
    if(flags&1U){
        if(!request())co_return finish(6);
        const auto status=request()->received?request()->response.status:0U;
        if(status==401 || status==407){error=12014;proxy=status==407;} // ERROR_INTERNET_INCORRECT_PASSWORD
        else if(!error)co_return finish(0);
    }
    const bool silent=(flags&8U)!=0 || !native_gui_;
    if(error==12014){
        // 認證：以 CredUI 提示帳號密碼，寫入請求後由呼叫端重送。
        if(!request())co_return finish(6);if(silent)co_return finish(1223);
        if(request()->received && request()->response.status==407)proxy=true;
        const auto url=request()->response.effective_url.empty()?request()->input.url:request()->response.effective_url;
        auto host=proxy && !request()->input.proxy.empty()?request()->input.proxy:url;
        if(const auto begin=host.find("://");begin!=host.npos)host.erase(0,begin+3);host=host.substr(0,host.find_first_of("/?#"));
        constexpr std::uint32_t user_capacity=514,password_capacity=257;const std::uint32_t info_size=x86_?20U:40U;
        const auto info=temporary.allocate(info_size),user=temporary.allocate(user_capacity*2),password=temporary.allocate(password_capacity*2),save=temporary.allocate(4);
        const auto target=temporary.text(utf8_to_utf16_lossy(host)),message=temporary.text((proxy?u"Proxy 伺服器 ":u"伺服器 ")+utf8_to_utf16_lossy(host)+u" 要求使用者名稱與密碼。"),caption=temporary.text(u"Windows 安全性");
        if(!info || !user || !password || !save || !target || !message || !caption)co_return finish(8);
        m.fill(GuestAddress{info},0,info_size);m.store(GuestAddress{info},32,info_size);m.store(GuestAddress{info+unit},bits,call(0) && gui_.windows.contains(call(0))?call(0):0);
        m.store(GuestAddress{info+2*unit},bits,message);m.store(GuestAddress{info+3*unit},bits,caption);
        m.fill(GuestAddress{user},0,user_capacity*2);m.fill(GuestAddress{password},0,password_capacity*2);m.store(GuestAddress{save},32,0);
        {const auto existing=utf8_to_utf16_lossy(proxy?request()->input.proxy_username:request()->input.username);
            if(existing.size()<user_capacity)for(std::size_t i=0;i<existing.size();++i)m.store(GuestAddress{user+i*2},16,existing[i]);}
        // CREDUI_FLAGS_DO_NOT_PERSIST 2｜ALWAYS_SHOW_UI 0x80｜GENERIC_CREDENTIALS 0x40000。
        const auto prompted=co_await service_callback::call(entry("credui.dll","CredUIPromptForCredentialsW"),{info,target,0,0,user,user_capacity,password,password_capacity,save,0x40082U});
        std::string entered_user,entered_password;
        if(!prompted){entered_user=utf16_to_utf8_lossy(read_utf16(m,GuestAddress{user},user_capacity));entered_password=utf16_to_utf8_lossy(read_utf16(m,GuestAddress{password},password_capacity));}
        m.fill(GuestAddress{password},0,password_capacity*2);
        if(prompted)co_return finish(prompted==1223?1223U:prompted);
        auto* target_request=request();if(!target_request)co_return finish(6);
        if(proxy){target_request->input.proxy_username=std::move(entered_user);target_request->input.proxy_password=std::move(entered_password);target_request->input.proxy_credentials_set=true;}
        else{target_request->input.username=std::move(entered_user);target_request->input.password=std::move(entered_password);target_request->input.credentials_set=true;}
        co_return finish(12032); // ERROR_INTERNET_FORCE_RETRY
    }
    // 憑證錯誤：使用者同意後把對應的 SECURITY_FLAG_IGNORE_* 寫回請求（CHANGE_OPTIONS），由呼叫端重送。
    std::uint32_t ignore=0;const char16_t* reason=nullptr;
    switch(error){
    case 12037:ignore=0x2000U;reason=u"這個網站的安全性憑證已過期或尚未生效。";break;              // ERROR_INTERNET_SEC_CERT_DATE_INVALID
    case 12038:ignore=0x1000U;reason=u"安全性憑證上的名稱與網站名稱不符。";break;                    // ERROR_INTERNET_SEC_CERT_CN_INVALID
    case 12045:ignore=0x100U;reason=u"安全性憑證是由您未選擇信任的單位所簽發。";break;               // ERROR_INTERNET_INVALID_CA
    case 12057:case 12056:ignore=0x80U;reason=u"無法確認這個網站的安全性憑證是否已被撤銷。";break;   // SEC_CERT_REV_FAILED／SEC_CERT_NO_REV
    case 12179:ignore=0x200U;reason=u"安全性憑證的用途不適用於這個網站。";break;                     // ERROR_INTERNET_SEC_CERT_WRONG_USAGE
    case 12055:case 12169:ignore=0x3380U;reason=u"這個網站的安全性憑證有問題。";break;               // SEC_CERT_ERRORS／SEC_INVALID_CERT
    default:break;
    }
    if(ignore){
        if(silent)co_return finish(1223);
        const auto pressed=co_await box(call(0),std::u16string(reason)+u"\n\n安全性憑證的問題可能表示有人企圖欺騙您，或攔截您傳送到伺服器的資料。\n\n要繼續嗎？",u"安全性警訊",0x134U); // MB_YESNO｜警告｜預設「否」
        if(!pressed)co_return finish(8);if(pressed!=6)co_return finish(1223);
        if(flags&2U)if(auto* target_request=request())target_request->input.certificate_exceptions|=ignore;
        co_return finish(0);
    }
    const char16_t* notice=nullptr;bool question=true;
    switch(error){
    case 12170:notice=u"這個網站的安全性憑證已被撤銷，無法繼續連線。";question=false;break;              // ERROR_INTERNET_SEC_CERT_REVOKED
    case 12044:notice=u"伺服器要求用戶端憑證，但目前沒有可提供的憑證，無法繼續連線。";question=false;break; // ERROR_INTERNET_CLIENT_AUTH_CERT_NEEDED
    case 12039:notice=u"您即將被重新導向到安全連線。";break;                                           // HTTP_TO_HTTPS_ON_REDIR
    case 12040:notice=u"您即將被重新導向到不安全的連線。\n\n您傳送的資訊可能被其他人看到。要繼續嗎？";break; // HTTPS_TO_HTTP_ON_REDIR
    case 12041:notice=u"這個網頁同時包含安全與不安全的項目。\n\n要顯示不安全的項目嗎？";break;          // MIXED_SECURITY
    case 12042:case 12043:notice=u"您即將透過不安全的連線傳送資料。\n\n傳送的資訊可能被其他人看到。要繼續嗎？";break; // CHG_POST_IS_NON_SECURE／POST_IS_NON_SECURE
    case 12052:notice=u"您傳送的資料即將被重新導向到不安全的位置。要繼續嗎？";break;                    // HTTPS_HTTP_SUBMIT_REDIR
    default:co_return finish(50); // ERROR_NOT_SUPPORTED：這個錯誤沒有對應的對話框
    }
    if(!question){if(!silent && !co_await box(call(0),notice,u"安全性警訊",0x10U))co_return finish(8);co_return finish(1223);}
    if(silent)co_return finish(0);
    const auto pressed=co_await box(call(0),notice,u"安全性警訊",0x31U);
    co_return finish(!pressed?8U:pressed==1?0U:1223U);
}
co_return finish(50);
