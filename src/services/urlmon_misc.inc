// urlmon.dll 的功能控制、繫結內容與雜項（urlmon.h）。包含於 invoke_shell_utilities 的協程內；call／api／text／scratch／finish／unit／bits／name 由外層提供。
// 限制：功能控制只有本程序的設定，不讀登錄的 FeatureControl 覆寫；非同步繫結內容只負責保存回呼與格式列舉器（URL moniker 在 windows_com_monikers.cpp）。
// ---- urlmon 共用：URL 的 scheme（小寫；單一字母視為磁碟機代號）、HKCR 與已登錄通訊協定 ----
const auto urlmon_fold=[](std::u16string value){for(auto& c:value)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return value;};
const auto urlmon_scheme=[&](std::u16string_view url)->std::u16string{
    const auto colon=url.find(u':');if(colon==std::u16string_view::npos || colon<2)return {};
    for(std::size_t i=0;i<colon;++i){const auto c=url[i];const bool alpha=(c>=u'a' && c<=u'z') || (c>=u'A' && c<=u'Z');
        if(!alpha && (i==0 || !((c>=u'0' && c<=u'9') || c==u'+' || c==u'-' || c==u'.')))return {};}
    return urlmon_fold(std::u16string(url.substr(0,colon)));};
const std::uint64_t urlmon_classes_root=x86_?0x80000000ULL:0xffffffff80000000ULL;
const auto urlmon_com=[&](std::uint64_t object,unsigned slot,std::vector<std::uint64_t> arguments)->service_callback::Task<std::uint64_t>{
    const auto entry=m.load(GuestAddress{m.load(GuestAddress{object},bits)+std::uint64_t{slot}*unit},bits);
    arguments.insert(arguments.begin(),object);co_return co_await service_callback::call_value(entry,std::move(arguments));};
// IInternetSession：每程序一個靜態物件（AddRef／Release 不釋放）；暫時命名空間與 MIME 篩選器保存已 AddRef 的類別工廠，最新登錄者優先。
if(service.family=="internal-urlmon-session"){
    constexpr std::array<std::uint8_t,16> unknown_iid{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    constexpr std::array<std::uint8_t,16> session_iid{0xe7,0xc9,0xea,0x79,0xf9,0xba,0xce,0x11,0x8c,0x82,0x00,0xaa,0x00,0x4b,0xa9,0x0b};
    if(!urlmon_session_ || call(0)!=urlmon_session_)co_return finish(0x8000ffffU);
    if(name=="QueryInterface"){
        if(!call(2))co_return finish(e_pointer);m.store(GuestAddress{call(2)},bits,0);if(!call(1))co_return finish(e_invalidarg);
        std::array<std::uint8_t,16> iid{};m.read(GuestAddress{call(1)},iid);if(iid!=unknown_iid && iid!=session_iid)co_return finish(0x80004002U);
        m.store(GuestAddress{call(2)},bits,call(0));co_return finish(0);
    }
    if(name=="AddRef")co_return finish(2);
    if(name=="Release")co_return finish(1);
    if(name=="RegisterNameSpace" || name=="RegisterMimeFilter"){
        // RegisterNameSpace(pCF, rclsid, pwzProtocol, cPatterns, ppwzPatterns, dwReserved)、RegisterMimeFilter(pCF, rclsid, pwzType)
        const bool space=name=="RegisterNameSpace";if(!call(1) || !call(3))co_return finish(e_invalidarg);
        UrlmonNamespace entry;entry.factory=call(1);if(call(2))m.read(GuestAddress{call(2)},entry.clsid);
        entry.protocol=urlmon_fold(read_utf16(m,GuestAddress{call(3)},256));if(entry.protocol.empty())co_return finish(e_invalidarg);
        if(space){const auto count=static_cast<std::uint32_t>(call(4));if(count>1024 || (count && !call(5)))co_return finish(e_invalidarg);
            for(std::uint32_t i=0;i<count;++i)if(const auto pattern=m.load(GuestAddress{call(5)+std::uint64_t{i}*unit},bits))entry.patterns.push_back(read_utf16(m,GuestAddress{pattern},2048));}
        auto& list=space?urlmon_namespaces_:urlmon_mime_filters_;if(list.size()>=1024)co_return finish(0x8007000eU);
        (void)co_await urlmon_com(entry.factory,1,{});list.insert(list.begin(),std::move(entry));co_return finish(0);
    }
    if(name=="UnregisterNameSpace" || name=="UnregisterMimeFilter"){
        // (pCF, pszProtocol／pwzType)：移除最新的相符登錄並釋放類別工廠；沒有相符項目仍回 S_OK。
        auto& list=name=="UnregisterNameSpace"?urlmon_namespaces_:urlmon_mime_filters_;
        const auto key=call(2)?urlmon_fold(read_utf16(m,GuestAddress{call(2)},256)):std::u16string{};const auto factory=call(1);
        const auto found=std::find_if(list.begin(),list.end(),[&](const UrlmonNamespace& item){return item.factory==factory && item.protocol==key;});
        if(found!=list.end()){list.erase(found);(void)co_await urlmon_com(factory,2,{});}
        co_return finish(0);
    }
    // 官方文件註明 CreateBinding、SetSessionOption、GetSessionOption 目前未實作。
    co_return finish(0x80004001U);
}
if(service.family=="urlmon.dll"){
    constexpr std::uint32_t not_implemented=0x80004001U,failed=0x80004005U;
    if(name=="CoInternetIsFeatureEnabled" || name=="CoInternetSetFeatureEnabled" || name=="CoInternetIsFeatureEnabledForUrl"){
        // INTERNETFEATURELIST 0～27 的預設值（非瀏覽器程序）；S_OK＝啟用、S_FALSE＝停用。只支援程序範圍（GET_FEATURE_FROM_PROCESS／SET_FEATURE_ON_PROCESS＝2）。
        static constexpr std::array<bool,28> defaults{true,false,false,false,false,false,true,true,false,false,false,false,false,false,false,false,false,false,true,false,false,false,true,false,true,false,false,false};
        static std::mutex guard;static std::map<std::pair<const WindowsServices*,std::uint32_t>,bool> overrides;
        const auto entry=static_cast<std::uint32_t>(call(0)),flags=static_cast<std::uint32_t>(call(1));
        if(entry>=defaults.size())co_return finish(failed);if(flags!=2)co_return finish(not_implemented);
        const std::lock_guard lock(guard);
        if(name=="CoInternetSetFeatureEnabled"){overrides[{this,entry}]=static_cast<std::uint32_t>(call(2))!=0;co_return finish(0);}
        const auto found=overrides.find({this,entry});co_return finish((found!=overrides.end()?found->second:defaults[entry])?0U:1U);
    }
    // 沒有點擊記錄（hit logging）與內部網路警告列。
    if(name=="IsLoggingEnabledA" || name=="IsLoggingEnabledW" || name=="ShouldShowIntranetWarningSecband")co_return finish(0);
    if(name=="CompareSecurityIds"){
        // (BYTE* id1, DWORD cb1, BYTE* id2, DWORD cb2, DWORD reserved)：S_OK 相同、S_FALSE 不同。
        // 限制：逐位元組比較，不做「同網域的子網域視為相同」的網域比對。
        const auto first=static_cast<std::uint32_t>(call(1)),second=static_cast<std::uint32_t>(call(3));
        if(!call(0) || !call(2) || !first || !second || static_cast<std::uint32_t>(call(4)) || first>4096 || second>4096)co_return finish(e_invalidarg);
        if(first!=second)co_return finish(1);
        std::vector<std::uint8_t> left(first),right(second);m.read(GuestAddress{call(0)},left);m.read(GuestAddress{call(2)},right);co_return finish(left==right?0U:1U);
    }
    if(name=="CoInternetGetSecurityUrl"){
        // (PCWSTR url, PWSTR* securityUrl, PSUACTION, reserved)：沒有可外掛的通訊協定處理常式可改寫，安全性 URL 就是原 URL（CoTaskMemAlloc 的副本）。
        if(!call(0) || !call(1))co_return finish(e_invalidarg);
        const auto url=read_utf16(m,GuestAddress{call(0)},32768);const auto bytes=utf16_bytes(url);
        const auto copy=co_await api("ole32.dll","CoTaskMemAlloc",{bytes.size()});if(!copy){m.store(GuestAddress{call(1)},bits,0);co_return finish(0x8007000eU);}
        m.write(GuestAddress{copy},bytes);m.store(GuestAddress{call(1)},bits,copy);co_return finish(0);
    }
    if(name=="HlinkSimpleNavigateToString" || name=="HlinkNavigateString"){
        // HlinkSimpleNavigateToString(target, location, frameName, punk, bindctx, callback, grfHLNF, reserved)、HlinkNavigateString(punk, target)。
        // 限制：沒有超連結框架可在原容器內瀏覽，一律交給外殼以預設程式開啟；不使用框架名稱、繫結內容與狀態回呼。
        const bool simple=name=="HlinkSimpleNavigateToString";auto target=read_utf16(m,GuestAddress{call(simple?0U:1U)},32768);
        if(simple && call(1)){const auto location=read_utf16(m,GuestAddress{call(1)},32768);if(!location.empty()){if(location.front()!=u'#')target.push_back(u'#');target+=location;}}
        if(target.empty())co_return finish(e_invalidarg);
        const auto result=co_await api("shell32.dll","ShellExecuteW",{0,text(u"open"),text(target),0,0,1});
        co_return finish((result&0xffffffffULL)>32?0U:failed);
    }
    const auto method=[&](std::uint64_t object,unsigned slot){return m.load(GuestAddress{m.load(GuestAddress{object},bits)+slot*unit},bits);};
    // 已登錄的通訊協定：內建處理常式、IInternetSession 暫時命名空間或 HKCR\PROTOCOLS\Handler\<scheme>。
    const auto urlmon_registered=[&](const std::u16string& scheme)->service_callback::Task<bool>{
        if(scheme.empty())co_return false;
        static constexpr std::array<std::u16string_view,15> builtin{u"about",u"cdl",u"file",u"ftp",u"http",u"https",u"its",u"javascript",u"local",u"mailto",u"mhtml",u"mk",u"ms-its",u"res",u"vbscript"};
        if(std::find(builtin.begin(),builtin.end(),scheme)!=builtin.end())co_return true;
        for(const auto& entry:urlmon_namespaces_)if(entry.protocol==scheme)co_return true;
        const auto key=scratch(unit);
        if(co_await api("advapi32.dll","RegOpenKeyExW",{urlmon_classes_root,text(u"PROTOCOLS\\Handler\\"+scheme),0,0x20019,key}))co_return false;
        (void)co_await api("advapi32.dll","RegCloseKey",{m.load(GuestAddress{key},bits)});co_return true;
    };
    // 外掛通訊協定的 IInternetProtocolInfo：暫時命名空間的類別工廠優先，其次 HKCR\PROTOCOLS\Handler\<scheme> 的 CLSID；先 QueryInterface，再 CreateInstance。
    const auto urlmon_protocol_info=[&](const std::u16string& scheme)->service_callback::Task<std::uint64_t>{
        constexpr std::array<std::uint8_t,16> info_iid{0xec,0xc9,0xea,0x79,0xf9,0xba,0xce,0x11,0x8c,0x82,0x00,0xaa,0x00,0x4b,0xa9,0x0b};
        constexpr std::array<std::uint8_t,16> factory_iid{1,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
        if(scheme.empty())co_return 0;
        const auto cell=scratch(unit);std::uint64_t factory=0;bool owned=false;
        for(const auto& entry:urlmon_namespaces_)if(entry.protocol==scheme){factory=entry.factory;break;}
        if(!factory){
            const auto data=scratch(80),size=scratch(4);m.store(GuestAddress{size},32,80);
            if(co_await api("advapi32.dll","RegGetValueW",{urlmon_classes_root,text(u"PROTOCOLS\\Handler\\"+scheme),text(u"CLSID"),2,0,data,size}))co_return 0;
            const auto clsid=scratch(16);if(static_cast<std::uint32_t>(co_await api("ole32.dll","CLSIDFromString",{data,clsid}))&0x80000000U)co_return 0;
            const auto wanted=scratch(16);m.write(GuestAddress{wanted},factory_iid);
            if(static_cast<std::uint32_t>(co_await api("ole32.dll","CoGetClassObject",{clsid,1,0,wanted,cell}))&0x80000000U)co_return 0;
            factory=m.load(GuestAddress{cell},bits);owned=true;
        }
        const auto iid=scratch(16);m.write(GuestAddress{iid},info_iid);m.store(GuestAddress{cell},bits,0);
        auto status=static_cast<std::uint32_t>(co_await urlmon_com(factory,0,{iid,cell}));
        if(status&0x80000000U){m.store(GuestAddress{cell},bits,0);status=static_cast<std::uint32_t>(co_await urlmon_com(factory,3,{0,iid,cell}));}
        if(owned)(void)co_await urlmon_com(factory,2,{});
        co_return status&0x80000000U?0:m.load(GuestAddress{cell},bits);
    };
    if(name=="BindAsyncMoniker"){
        // (pmk, grfOpt, pbsc, riid, ppvResult)：建立含狀態回呼的繫結內容（沒有回呼時一般繫結內容）後 IMoniker::BindToObject（第 8 槽）。
        if(!call(0) || !call(3) || !call(4))co_return finish(e_invalidarg);m.store(GuestAddress{call(4)},bits,0);
        const auto slot=scratch(unit);std::uint32_t created=0;
        if(call(2))created=static_cast<std::uint32_t>(co_await api("urlmon.dll","CreateAsyncBindCtx",{0,call(2),0,slot}));
        else created=static_cast<std::uint32_t>(co_await api("ole32.dll","CreateBindCtx",{0,slot}));
        if(created&0x80000000U)co_return finish(created);const auto context=m.load(GuestAddress{slot},bits);
        const auto result=co_await urlmon_com(call(0),8,{context,0,call(3),call(4)});(void)co_await urlmon_com(context,2,{});co_return finish(result);
    }
    if(name=="MkParseDisplayNameEx"){
        // (pbc, szDisplayName, pchEaten, ppmk)：已登錄通訊協定的 URL 建立 URL moniker（整個字串視為已解析），其他交給 MkParseDisplayName。
        if(!call(0) || !call(1) || !call(2) || !call(3))co_return finish(e_invalidarg);
        const auto display=read_utf16(m,GuestAddress{call(1)},32768);if(display.empty())co_return finish(e_invalidarg);
        m.store(GuestAddress{call(3)},bits,0);m.store(GuestAddress{call(2)},32,0);
        if(co_await urlmon_registered(urlmon_scheme(display))){
            const auto result=static_cast<std::uint32_t>(co_await api("urlmon.dll","CreateURLMoniker",{0,call(1),call(3)}));
            if(!(result&0x80000000U))m.store(GuestAddress{call(2)},32,display.size());co_return finish(result);
        }
        co_return finish(co_await api("ole32.dll","MkParseDisplayName",{call(0),call(1),call(2),call(3)}));
    }
    if(name=="CoInternetGetSession"){
        // (dwSessionMode＝0, IInternetSession**, dwReserved＝0)
        if(!call(1))co_return finish(e_invalidarg);m.store(GuestAddress{call(1)},bits,0);if(static_cast<std::uint32_t>(call(0)) || static_cast<std::uint32_t>(call(2)))co_return finish(e_invalidarg);
        if(!urlmon_session_){
            static constexpr std::array<std::string_view,10> methods{"QueryInterface","AddRef","Release","RegisterNameSpace","UnregisterNameSpace",
                "RegisterMimeFilter","UnregisterMimeFilter","CreateBinding","SetSessionOption","GetSessionOption"};
            if(!urlmon_session_table_){const auto table=runtime_allocate(m,{},methods.size()*unit);
                for(std::size_t i=0;i<methods.size();++i)m.store(GuestAddress{table+i*unit},bits,resolve("internal-urlmon-session",methods[i]).value);urlmon_session_table_=table;}
            const auto object=runtime_allocate(m,{},unit);m.store(GuestAddress{object},bits,urlmon_session_table_);urlmon_session_=object;
        }
        m.store(GuestAddress{call(1)},bits,urlmon_session_);co_return finish(0);
    }
    if(name=="CoInternetQueryInfo"){
        // (pwzUrl, QueryOption, dwQueryFlags, pvBuffer, cbBuffer, pcbBuffer, dwReserved)：外掛通訊協定的 QueryInfo（第 6 槽）先回答，
        // INET_E_DEFAULT_ACTION 時依內建通訊協定回答布林選項；到期日、內容類型等需要實際連線的資訊回 INET_E_QUERYOPTION_UNKNOWN。
        if(!call(0))co_return finish(e_invalidarg);
        const auto url=read_utf16(m,GuestAddress{call(0)},32768);const auto scheme=urlmon_scheme(url);const auto option=static_cast<std::uint32_t>(call(1));
        if(const auto info=co_await urlmon_protocol_info(scheme)){
            const auto result=static_cast<std::uint32_t>(co_await urlmon_com(info,6,{call(0),option,call(2),call(3),call(4),call(5),0}));(void)co_await urlmon_com(info,2,{});
            if(result!=0x800c0011U)co_return finish(result);
        }
        const bool network=scheme==u"http" || scheme==u"https" || scheme==u"ftp";
        std::optional<bool> answer;
        if(option==6 || option==10)answer=false;                                  // QUERY_RECOMBINE、QUERY_IS_INSTALLEDENTRY
        else if(option==7)answer=co_await urlmon_registered(scheme);              // QUERY_CAN_NAVIGATE
        else if(option==8 || option==12 || option==15)answer=network;             // USES_NETWORK、USES_CACHE、USES_HISTORYFOLDER
        else if(option==13)answer=scheme==u"https";                               // QUERY_IS_SECURE
        else if(option==14)answer=scheme==u"about" || scheme==u"res";             // QUERY_IS_SAFE
        else if(option==9 || option==11 || option==16){                           // IS_CACHED、IS_CACHED_OR_MAPPED（file: 直接對應）、IS_CACHED_AND_USABLE_OFFLINE
            if(option==11 && scheme==u"file")answer=true;
            else{const auto size=scratch(4);bool cached=static_cast<std::uint32_t>(co_await api("wininet.dll","GetUrlCacheEntryInfoW",{call(0),0,size}))!=0;
                if(!cached)cached=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}))==122; // ERROR_INSUFFICIENT_BUFFER：項目存在
                answer=cached;}
        }
        if(!answer)co_return finish(0x800c0013U);
        if(!call(3) || static_cast<std::uint32_t>(call(4))<4)co_return finish(failed);
        m.store(GuestAddress{call(3)},32,*answer?1U:0U);if(call(5))m.store(GuestAddress{call(5)},32,4);co_return finish(0);
    }
    if(name=="GetClassFileOrMime"){
        // (pBC, szFilename, pBuffer, cbSize, szMime, dwReserved, pclsid)：MIME 類型 → HKCR\MIME\Database\Content Type\<mime> 的 CLSID；
        // 其次 GetClassFile（檔案樣式與副檔名）；再以 FindMimeFromData 依內容或副檔名判定 MIME 類型後對應。都沒有時 REGDB_E_CLASSNOTREG。
        if(!call(6))co_return finish(e_invalidarg);
        const auto from_mime=[&](std::uint64_t mime)->service_callback::Task<bool>{
            if(!mime)co_return false;const auto data=scratch(80),size=scratch(4);m.store(GuestAddress{size},32,80);
            const auto path=u"MIME\\Database\\Content Type\\"+read_utf16(m,GuestAddress{mime},256);
            if(co_await api("advapi32.dll","RegGetValueW",{urlmon_classes_root,text(path),text(u"CLSID"),2,0,data,size}))co_return false;
            co_return !(static_cast<std::uint32_t>(co_await api("ole32.dll","CLSIDFromString",{data,call(6)}))&0x80000000U);};
        if(co_await from_mime(call(4)))co_return finish(0);
        if(call(1) && !(static_cast<std::uint32_t>(co_await api("ole32.dll","GetClassFile",{call(1),call(6)}))&0x80000000U))co_return finish(0);
        const auto length=static_cast<std::uint32_t>(call(3));
        if(call(1) || (call(2) && length)){
            const auto mime=scratch(unit);
            if(!(static_cast<std::uint32_t>(co_await api("urlmon.dll","FindMimeFromData",{call(0),call(1),length?call(2):0,length,0,0,mime,0}))&0x80000000U)){
                const auto found=m.load(GuestAddress{mime},bits);const bool mapped=co_await from_mime(found);if(found)(void)co_await api("ole32.dll","CoTaskMemFree",{found});
                if(mapped)co_return finish(0);
            }
        }
        m.fill(GuestAddress{call(6)},0,16);co_return finish(0x80040154U);
    }
    if(name=="CoGetClassObjectFromURL"){
        // (rclsid, szCodeURL, dwFileVersionMS, dwFileVersionLS, szContentType, pBindCtx, dwClsContext, pvReserved, riid, ppv)：
        // 已安裝的類別以 CoGetClassObject 取得；CLSID 未指定時依內容類型對應。限制：不從 szCodeURL 下載安裝程式碼（沙箱不提供 ActiveX 程式碼下載），也不比對版本。
        if(!call(8) || !call(9))co_return finish(e_invalidarg);m.store(GuestAddress{call(9)},bits,0);
        std::array<std::uint8_t,16> requested{};if(call(0))m.read(GuestAddress{call(0)},requested);
        const auto clsid=scratch(16);m.write(GuestAddress{clsid},requested);
        if(std::all_of(requested.begin(),requested.end(),[](std::uint8_t b){return b==0;})){
            if(!call(4))co_return finish(e_invalidarg);
            const auto mapped=static_cast<std::uint32_t>(co_await api("urlmon.dll","GetClassFileOrMime",{call(5),0,0,0,call(4),0,clsid}));if(mapped&0x80000000U)co_return finish(mapped);
        }
        const auto context=static_cast<std::uint32_t>(call(6))?static_cast<std::uint32_t>(call(6)):0x17U;
        co_return finish(co_await api("ole32.dll","CoGetClassObject",{clsid,context,0,call(8),call(9)}));
    }
    if(name=="CoInternetGetSecurityUrlEx"){
        // (IUri*, IUri** ppSecUri, PSUACTION, dwReserved)：與 CoInternetGetSecurityUrl 相同，沒有外掛通訊協定改寫時安全性 URL 就是原 URL（IUri 不可變，回傳同一物件並 AddRef）。
        if(!call(0) || !call(1))co_return finish(e_invalidarg);(void)co_await urlmon_com(call(0),1,{});m.store(GuestAddress{call(1)},bits,call(0));co_return finish(0);
    }
    if(name=="CoInternetIsFeatureZoneElevationEnabled"){
        // (szFromURL, szToURL, pSecMgr, dwFlags)：FEATURE_ZONE_ELEVATION（1）停用時 S_FALSE；啟用時以安全管理員判斷目的 URL 的 URLACTION_FEATURE_ZONE_ELEVATION（0x2101）：
        // 允許回 S_FALSE（可以瀏覽），其他回 S_OK（阻擋區域提升）。
        const auto enabled=static_cast<std::uint32_t>(co_await api("urlmon.dll","CoInternetIsFeatureEnabled",{1,call(3)}));
        if(!call(1) || !call(2) || enabled!=0)co_return finish(enabled);
        const auto policy=scratch(4);
        const auto result=static_cast<std::uint32_t>(co_await urlmon_com(call(2),7,{call(1),0x2101,policy,4,0,0,1,0})); // ProcessUrlAction，PUAF_NOUI
        if(result&0x80000000U)co_return finish(0);
        co_return finish(m.load(GuestAddress{policy},32)==0?1U:0U);
    }
    // uCLSSPEC 指定的元件（類別、副檔名、MIME 類型、檔案或 ProgID）是否已安裝；不支援的種類回 nullopt。
    const auto urlmon_spec_installed=[&](std::uint64_t spec)->service_callback::Task<std::optional<bool>>{
        const auto kind=static_cast<std::uint32_t>(m.load(GuestAddress{spec},32));const auto data=spec+(x86_?4U:8U); // x64 的聯集含指標，8 位元組對齊
        if(kind==3){ // TYSPEC_FILENAME
            const auto file=m.load(GuestAddress{data},bits);if(!file)co_return std::nullopt;
            co_return static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileAttributesW",{file}))!=0xffffffffU;
        }
        std::u16string path;
        if(kind==0){ // TYSPEC_CLSID
            std::array<std::uint8_t,16> g{};m.read(GuestAddress{data},g);char buffer[48];
            std::snprintf(buffer,sizeof buffer,"CLSID\\{%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X}",g[3],g[2],g[1],g[0],g[5],g[4],g[7],g[6],g[8],g[9],g[10],g[11],g[12],g[13],g[14],g[15]);
            path=utf8_to_utf16(buffer);
        }else if(kind==1 || kind==2 || kind==4){ // TYSPEC_FILEEXT、MIMETYPE、PROGID
            const auto pointer=m.load(GuestAddress{data},bits);if(!pointer)co_return std::nullopt;
            const auto value=read_utf16(m,GuestAddress{pointer},1024);path=kind==2?u"MIME\\Database\\Content Type\\"+value:value;
        }else co_return std::nullopt;
        const auto key=scratch(unit);
        if(co_await api("advapi32.dll","RegOpenKeyExW",{urlmon_classes_root,text(path),0,0x20019,key}))co_return false;
        (void)co_await api("advapi32.dll","RegCloseKey",{m.load(GuestAddress{key},bits)});co_return true;
    };
    if(name=="FaultInIEFeature"){
        // (hwnd, uCLSSPEC*, QUERYCONTEXT*, dwFlags)：功能已安裝回 S_OK；沒有隨選安裝（JIT）元件可下載，未安裝視同使用者取消（HRESULT_FROM_WIN32(ERROR_CANCELLED)）。
        if(!call(1))co_return finish(e_invalidarg);
        const auto installed=co_await urlmon_spec_installed(call(1));if(!installed)co_return finish(e_invalidarg);
        co_return finish(*installed?0U:0x800704c7U);
    }
    if(name=="CoInstall"){
        // (pbc, dwFlags, uCLSSPEC*, QUERYCONTEXT*, pszCodeBase)：元件已安裝回 S_OK；沙箱不下載安裝程式碼，未安裝回 INET_E_CODE_DOWNLOAD_DECLINED。
        if(!call(2))co_return finish(e_invalidarg);
        const auto installed=co_await urlmon_spec_installed(call(2));if(!installed)co_return finish(e_invalidarg);
        co_return finish(*installed?0U:0x800c0100U);
    }
    if(name=="AsyncGetClassBits"){
        // (rclsid, pszTYPE, pszExt, dwFileVersionMS, dwFileVersionLS, pszCodeBase, pbc, dwClassContext, riid, flags)：
        // 類別已登錄（HKCR\CLSID\{…}）回 S_OK；未登錄時依 MIME 類型或副檔名判定，仍沒有就不下載（INET_E_CODE_DOWNLOAD_DECLINED）。
        const auto spec=scratch(x86_?24U:32U);std::uint32_t kind=0;std::array<std::uint8_t,16> clsid{};if(call(0))m.read(GuestAddress{call(0)},clsid);
        const bool empty=std::all_of(clsid.begin(),clsid.end(),[](std::uint8_t b){return b==0;});
        std::uint64_t pointer=0;if(empty){if(call(1)){kind=2;pointer=call(1);}else if(call(2)){kind=1;pointer=call(2);}else co_return finish(e_invalidarg);}
        m.store(GuestAddress{spec},32,kind);if(kind)m.store(GuestAddress{spec+(x86_?4U:8U)},bits,pointer);else m.write(GuestAddress{spec+(x86_?4U:8U)},clsid);
        const auto installed=co_await urlmon_spec_installed(spec);co_return finish(installed && *installed?0U:0x800c0100U);
    }
    if(name=="HlinkGoBack" || name=="HlinkGoForward"){
        // (pUnk)：由 pUnk 取得 IHlinkFrame（QueryInterface，其次 IServiceProvider::QueryService(SID_SHlinkFrame)），
        // 自瀏覽內容取出上一個／下一個超連結（IHlinkBrowseContext::GetHlink(HLID_PREVIOUS／HLID_NEXT)）後以 IHlinkFrame::Navigate 瀏覽。沒有框架回 E_NOINTERFACE。
        if(!call(0))co_return finish(e_invalidarg);
        constexpr std::array<std::uint8_t,16> frame_iid{0xc5,0xc9,0xea,0x79,0xf9,0xba,0xce,0x11,0x8c,0x82,0x00,0xaa,0x00,0x4b,0xa9,0x0b};
        constexpr std::array<std::uint8_t,16> provider_iid{0xc1,0x40,0x51,0x6d,0x36,0x74,0xce,0x11,0x80,0x34,0x00,0xaa,0x00,0x60,0x09,0xfa}; // IServiceProvider {6D5140C1-7436-11CE-8034-00AA006009FA}
        const auto iid=scratch(16),cell=scratch(unit);m.write(GuestAddress{iid},frame_iid);
        std::uint32_t got=static_cast<std::uint32_t>(co_await urlmon_com(call(0),0,{iid,cell}));
        if(got&0x80000000U){
            const auto provider_at=scratch(16),provider_cell=scratch(unit);m.write(GuestAddress{provider_at},provider_iid);
            if(!(static_cast<std::uint32_t>(co_await urlmon_com(call(0),0,{provider_at,provider_cell}))&0x80000000U)){
                const auto provider=m.load(GuestAddress{provider_cell},bits);m.store(GuestAddress{cell},bits,0);
                got=static_cast<std::uint32_t>(co_await urlmon_com(provider,3,{iid,iid,cell}));(void)co_await urlmon_com(provider,2,{});
            }
        }
        if(got&0x80000000U)co_return finish(0x80004002U);
        const auto frame=m.load(GuestAddress{cell},bits);const auto context_cell=scratch(unit),link_cell=scratch(unit);
        auto result=static_cast<std::uint32_t>(co_await urlmon_com(frame,4,{context_cell})); // GetBrowseContext
        if(!(result&0x80000000U)){
            const auto context=m.load(GuestAddress{context_cell},bits);const bool back=name=="HlinkGoBack";
            result=context?static_cast<std::uint32_t>(co_await urlmon_com(context,13,{back?0xffffffffU:0xfffffffeU,link_cell})):0x80004005U; // GetHlink
            if(!(result&0x80000000U)){const auto link=m.load(GuestAddress{link_cell},bits);
                result=static_cast<std::uint32_t>(co_await urlmon_com(frame,5,{back?4U:8U,0,0,link})); // Navigate(HLNF_NAVIGATINGBACK／FORWARD)
                if(link)(void)co_await urlmon_com(link,2,{});}
            if(context)(void)co_await urlmon_com(context,2,{});
        }
        (void)co_await urlmon_com(frame,2,{});co_return finish(result);
    }
    if(name=="HlinkNavigateMoniker"){
        // (pUnk, pmkTarget)：取得 moniker 的顯示名稱後與 HlinkNavigateString 相同處理。
        if(!call(1))co_return finish(e_invalidarg);
        const auto slot=scratch(unit);const auto created=static_cast<std::uint32_t>(co_await api("ole32.dll","CreateBindCtx",{0,slot}));if(created&0x80000000U)co_return finish(created);
        const auto context=m.load(GuestAddress{slot},bits);const auto cell=scratch(unit);
        const auto got=static_cast<std::uint32_t>(co_await urlmon_com(call(1),20,{context,0,cell}));(void)co_await urlmon_com(context,2,{});
        if(got&0x80000000U)co_return finish(got);const auto display=m.load(GuestAddress{cell},bits);if(!display)co_return finish(e_invalidarg);
        const auto result=co_await api("urlmon.dll","HlinkNavigateString",{call(0),display});(void)co_await api("ole32.dll","CoTaskMemFree",{display});co_return finish(result);
    }
    // (LPHIT_LOGGING_INFO)：點擊記錄停用（IsLoggingEnabledA／W 為 FALSE），沒有記錄可寫入。
    if(name=="WriteHitLogging")co_return finish(0);
    if(name=="IEInstallScope"){
        // (LPDWORD pdwScope)：沙箱沒有 IE 的每使用者 ActiveX 安裝程式，註冊範圍為整部電腦（INSTALL_SCOPE_MACHINE＝1）。
        if(!call(0))co_return finish(e_invalidarg);m.store(GuestAddress{call(0)},32,1);co_return finish(0);
    }
    // 官方文件列為未實作：CoInternetGetProtocolFlags(pwzUrl, pdwFlags, dwReserved)、GetClassURL(szURL, pClsID)。
    if(name=="CoInternetGetProtocolFlags" || name=="GetClassURL")co_return finish(0x80004001U);
    // (szDistUnit, dwAdState, dwAdvertisedVersionMS, dwAdvertisedVersionLS)：沒有 CDF 軟體更新頻道可設定通告狀態（與 GetSoftwareUpdateInfo 一致）。
    if(name=="SetSoftwareUpdateAdvertisementState")co_return finish(call(0) && static_cast<std::uint32_t>(call(1))<=3U?failed:e_invalidarg);
    if(name=="HlinkSimpleNavigateToMoniker"){
        // (pmkTarget, szLocation, szTargetFrameName, pUnk, pbc, pbsc, grfHLNF, dwReserved)：取得 moniker 的顯示名稱後與 HlinkSimpleNavigateToString 相同處理。
        if(!call(0))co_return finish(e_invalidarg);
        std::uint64_t context=call(4);bool owned=false;
        if(!context){const auto slot=scratch(unit);const auto created=static_cast<std::uint32_t>(co_await api("ole32.dll","CreateBindCtx",{0,slot}));
            if(created&0x80000000U)co_return finish(created);context=m.load(GuestAddress{slot},bits);owned=true;}
        const auto cell=scratch(unit);const auto got=static_cast<std::uint32_t>(co_await urlmon_com(call(0),20,{context,0,cell}));
        if(owned)(void)co_await urlmon_com(context,2,{});
        if(got&0x80000000U)co_return finish(got);
        const auto display=m.load(GuestAddress{cell},bits);if(!display)co_return finish(e_invalidarg);
        const auto result=co_await api("urlmon.dll","HlinkSimpleNavigateToString",{display,call(1),call(2),call(3),call(4),call(5),call(6),call(7)});
        (void)co_await api("ole32.dll","CoTaskMemFree",{display});co_return finish(result);
    }
    if(name=="AsyncInstallDistributionUnit"){
        // (szDistUnit, szTYPE, szExt, dwFileVersionMS, dwFileVersionLS, szURL, pbc, pvReserved, flags)：已安裝且版本不低於要求時 S_OK
        //（HKLM\Software\Microsoft\Code Store Database\Distribution Units\<名稱>\InstalledVersion 的預設值 "a,b,c,d"）；沙箱不下載安裝程式碼，其他情況 INET_E_CODE_DOWNLOAD_DECLINED。
        if(!call(0))co_return finish(e_invalidarg);
        const auto distribution=read_utf16(m,GuestAddress{call(0)},1024);
        const auto data=scratch(128),size=scratch(4);m.store(GuestAddress{size},32,128);
        const std::uint64_t machine=x86_?0x80000002ULL:0xffffffff80000002ULL;
        if(!co_await api("advapi32.dll","RegGetValueW",{machine,text(u"Software\\Microsoft\\Code Store Database\\Distribution Units\\"+distribution+u"\\InstalledVersion"),0,2,0,data,size})){
            const auto version=read_utf16(m,GuestAddress{data},64);std::array<std::uint32_t,4> parts{};std::size_t index=0;
            for(const auto c:version){if(c==u','){if(++index>=parts.size())break;continue;}if(c>=u'0' && c<=u'9')parts[index]=parts[index]*10+static_cast<std::uint32_t>(c-u'0');}
            const auto installed=(std::uint64_t{(parts[0]<<16)|(parts[1]&0xffffU)}<<32)|((parts[2]<<16)|(parts[3]&0xffffU));
            const auto wanted=(std::uint64_t{static_cast<std::uint32_t>(call(3))}<<32)|static_cast<std::uint32_t>(call(4));
            if(installed>=wanted)co_return finish(0);
        }
        co_return finish(0x800c0100U);
    }
    // (szDistUnit, LPSOFTDISTINFO)：沙箱不處理 CDF 軟體更新頻道，沒有可用的更新資訊（E_FAIL）。
    if(name=="GetSoftwareUpdateInfo")co_return finish(call(0)?failed:e_invalidarg);
    if(name=="DllCanUnloadNow")co_return finish(1); // 內建 DLL 不卸載
    if(name=="DllRegisterServer" || name=="DllRegisterServerEx" || name=="DllUnregisterServer" || name=="DllInstall")co_return finish(0); // 類別內建，不依登錄啟用
    if(name=="DllGetClassObject"){
        // (rclsid, riid, ppv)：urlmon 自己的類別（URL moniker、安全管理員、區域管理員）交給同一條 CoGetClassObject 分派。
        if(!call(2))co_return finish(e_pointer);m.store(GuestAddress{call(2)},bits,0);if(!call(0) || !call(1))co_return finish(e_invalidarg);
        std::array<std::uint8_t,16> clsid{};m.read(GuestAddress{call(0)},clsid);
        static constexpr std::array<std::uint8_t,16> url_moniker{0xe0,0xc9,0xea,0x79,0xf9,0xba,0xce,0x11,0x8c,0x82,0x00,0xaa,0x00,0x4b,0xa9,0x0b};
        static constexpr std::array<std::uint8_t,16> security{0x94,0x2d,0x8a,0x7b,0xc9,0x0a,0xd1,0x11,0x89,0x6c,0x00,0xc0,0x4f,0xb6,0xbf,0xc4};
        static constexpr std::array<std::uint8_t,16> zone{0x95,0x2d,0x8a,0x7b,0xc9,0x0a,0xd1,0x11,0x89,0x6c,0x00,0xc0,0x4f,0xb6,0xbf,0xc4};
        if(clsid!=url_moniker && clsid!=security && clsid!=zone)co_return finish(0x80040111U); // CLASS_E_CLASSNOTAVAILABLE
        co_return finish(co_await api("ole32.dll","CoGetClassObject",{call(0),1,0,call(1),call(2)}));
    }
    if(name=="GetIUriPriv"){ // (IUri*, void**)：內建 IUri 沒有私用介面
        if(!call(0) || !call(1))co_return finish(e_invalidarg);m.store(GuestAddress{call(1)},bits,0);co_return finish(0x80004002U);}
    if(name=="IsInternetESCEnabledLocal")co_return finish(0); // 序號 108：沒有 IE 增強式安全性設定
    if(name=="IsProtectedModeURL"){ // 序號 111 (url)：保護模式只用於網際網路與限制的網站區域
        if(!call(0))co_return finish(0);const auto zone=url_zone(read_utf16(m,GuestAddress{call(0)},2084));co_return finish(zone==3 || zone==4?1U:0U);}
    // 序號 410／414／423 的 SQM 使用量記錄（沙箱沒有遙測）、455 FlushUrlmonZonesCache（區域判定每次讀登錄，沒有快取）。
    if(name=="LogSqmBits" || name=="LogSqmIncrement" || name=="LogSqmUXCommandOffsetInternal" || name=="FlushUrlmonZonesCache")co_return finish(0);
    if(name=="IsAsyncMoniker"){
        // (IMoniker*)：支援 IAsyncMoniker｛79EAC9D3-BAF9-11CE-8C82-00AA004BA90B｝回 S_OK，否則 S_FALSE。
        if(!call(0))co_return finish(e_invalidarg);
        static constexpr std::array<std::uint8_t,16> async_moniker{0xd3,0xc9,0xea,0x79,0xf9,0xba,0xce,0x11,0x8c,0x82,0x00,0xaa,0x00,0x4b,0xa9,0x0b};
        const auto iid=scratch(16),slot=scratch(unit);m.write(GuestAddress{iid},async_moniker);
        const auto status=static_cast<std::uint32_t>(co_await service_callback::call_value(method(call(0),0),{call(0),iid,slot}));
        const auto queried=m.load(GuestAddress{slot},bits);if(status&0x80000000U || !queried)co_return finish(1);
        (void)co_await service_callback::call_value(method(queried,2),{queried});co_return finish(0);
    }
    if(name=="RegisterBindStatusCallback" || name=="RevokeBindStatusCallback" || name=="CreateAsyncBindCtx" || name=="CreateAsyncBindCtxEx"){
        // IBindCtx 的物件參數 "_BSCB_Holder_" 保存繫結狀態回呼：RegisterObjectParam 9、GetObjectParam 10、RevokeObjectParam 12。
        const auto key=text(u"_BSCB_Holder_");
        std::uint64_t context=0,callback=0,previous_out=0,enumerator=0,created_out=0;
        if(name=="CreateAsyncBindCtx"){
            // (reserved, IBindStatusCallback*, IEnumFORMATETC*, IBindCtx**)
            callback=call(1);enumerator=call(2);created_out=call(3);if(!created_out || !callback)co_return finish(e_invalidarg);
        }else if(name=="CreateAsyncBindCtxEx"){
            // (IBindCtx* 既有內容, dwOptions, IBindStatusCallback*, IEnumFORMATETC*, IBindCtx**, reserved)：包裝既有內容的形式未提供。
            callback=call(2);enumerator=call(3);created_out=call(4);if(!created_out)co_return finish(e_invalidarg);if(call(0))co_return finish(not_implemented);
        }else{
            // Register(IBindCtx*, IBindStatusCallback*, IBindStatusCallback** 前一個, reserved)；Revoke(IBindCtx*, IBindStatusCallback*)
            context=call(0);callback=call(1);if(!context || !callback)co_return finish(e_invalidarg);
            if(name=="RegisterBindStatusCallback")previous_out=call(2);
        }
        if(created_out){
            m.check(GuestAddress{created_out},unit,Access::Write);m.store(GuestAddress{created_out},bits,0);
            const auto slot=scratch(unit);const auto status=static_cast<std::uint32_t>(co_await api("ole32.dll","CreateBindCtx",{0,slot}));
            if(status&0x80000000U)co_return finish(status);context=m.load(GuestAddress{slot},bits);
        }
        const auto slot=scratch(unit);
        const auto queried=static_cast<std::uint32_t>(co_await service_callback::call_value(method(context,10),{context,key,slot}));
        const auto previous=queried&0x80000000U?0:m.load(GuestAddress{slot},bits);
        std::uint32_t result=0;
        if(name=="RevokeBindStatusCallback"){
            // 只有登記的就是這個回呼時才移除。
            if(previous==callback)(void)co_await service_callback::call_value(method(context,12),{context,key});
            if(previous)(void)co_await service_callback::call_value(method(previous,2),{previous});
            co_return finish(0);
        }
        if(callback)result=static_cast<std::uint32_t>(co_await service_callback::call_value(method(context,9),{context,key,callback}));
        if(previous_out){m.check(GuestAddress{previous_out},unit,Access::Write);m.store(GuestAddress{previous_out},bits,previous);} // 參考交給呼叫端
        else if(previous)(void)co_await service_callback::call_value(method(previous,2),{previous});
        if(!(result&0x80000000U) && enumerator)(void)co_await api("urlmon.dll","RegisterFormatEnumerator",{context,enumerator,0});
        if(created_out){
            if(result&0x80000000U)(void)co_await service_callback::call_value(method(context,2),{context});
            else m.store(GuestAddress{created_out},bits,context);
        }
        co_return finish(result&0x80000000U?result:0U);
    }
}
// riched20：RichEditANSIWndProc／RichEdit10ANSIWndProc，user32：EditWndProc（ANSI 版）。(hwnd, msg, wParam, lParam)：把訊息交給內建 RichEdit20A／RICHEDIT／Edit 類別的視窗程序（ANSI 呼叫）。
if((service.family=="riched20.dll" && (name=="RichEditANSIWndProc" || name=="RichEdit10ANSIWndProc")) || (service.family=="user32.dll" && name=="EditWndProc")){
    const unsigned class_size=x86_?48U:80U;const auto info=scratch(class_size);m.store(GuestAddress{info},32,class_size);
    if(!static_cast<std::uint32_t>(co_await api("user32.dll","GetClassInfoExW",{0,text(name=="EditWndProc"?u"Edit":name=="RichEditANSIWndProc"?u"RichEdit20A":u"RICHEDIT"),info})))
        co_return finish(co_await api("user32.dll","DefWindowProcA",{call(0),call(1),call(2),call(3)}));
    co_return finish(co_await api("user32.dll","CallWindowProcA",{m.load(GuestAddress{info+8},bits),call(0),call(1),call(2),call(3)}));
}
