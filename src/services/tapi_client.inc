// tapi32.dll 的電話語音 API（tapi.h，TAPI 2.x）。包含於 invoke_compatibility 開頭。
// 沙盒的實際狀態：TAPI 可初始化，但沒有任何服務提供者，線路裝置與電話裝置都是 0 個，也沒有設定撥號位置。
// 因此：初始化成功並回報 0 個裝置；裝置識別碼一律 BADDEVICEID；線路／通話／電話 handle 一律無效；
// 提供者清單為空；輔助電話請求沒有接收者。應用程式 handle、請求接收登記與應用程式優先順序保存在本程序。
// 限制：lineGetCountry 的國家／地區撥號規則表未內建（OPERATIONFAILED）；lineGetMessage／phoneGetMessage 不等待逾時，沒有訊息時立即回 OPERATIONFAILED。
if(service.family=="tapi32.dll"){
    struct TapiApp{bool phone{};std::uint32_t options{};};
    struct TapiState{std::map<std::uint32_t,TapiApp> apps;std::uint32_t next{0x80000001U};std::map<std::string,std::uint32_t> priorities;};
    static std::mutex tapi_guard;static std::map<const WindowsServices*,TapiState> tapi_states;
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const bool wide=symbol.ends_with('W');const bool suffixed=wide || symbol.ends_with('A');
    const auto base=suffixed?symbol.substr(0,symbol.size()-1):symbol;const bool phone=base.starts_with("phone");
    const auto finish=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto d=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
    const auto one_of=[&](std::initializer_list<std::string_view> names){return std::find(names.begin(),names.end(),base)!=names.end();};
    // LINEERR_*（0x800000xx）與 PHONEERR_*（0x900000xx）
    constexpr std::uint32_t line_bad_device=0x80000002U,line_bad_version=0x8000000cU,line_ini_corrupt=0x8000000eU,line_bad_app=0x80000014U,line_bad_app_name=0x80000015U,
        line_bad_call=0x80000018U,line_bad_line=0x8000002bU,line_bad_location=0x8000002dU,line_bad_param=0x80000032U,line_bad_pointer=0x80000035U,line_mapper_failed=0x80000040U,
        line_no_driver=0x80000043U,line_no_request=0x80000045U,line_failed=0x80000048U,line_small=0x8000004dU,line_uninitialized=0x80000050U;
    constexpr std::uint32_t phone_bad_device=0x90000002U,phone_bad_version=0x90000003U,phone_bad_app=0x90000007U,phone_bad_phone=0x90000013U,phone_bad_pointer=0x90000015U,
        phone_failed=0x9000001cU,phone_uninitialized=0x90000022U;
    const std::lock_guard lock(tapi_guard);auto& tapi=tapi_states[this];
    const auto bad_pointer=phone?phone_bad_pointer:line_bad_pointer;
    // 應用程式 handle 檢查：完全沒有初始化過回 UNINITIALIZED，否則 INVALAPPHANDLE。
    const auto app_error=[&](std::uint32_t handle)->std::uint32_t{
        const auto found=tapi.apps.find(handle);if(found!=tapi.apps.end() && found->second.phone==phone)return 0;
        const bool any=std::any_of(tapi.apps.begin(),tapi.apps.end(),[&](const auto& item){return item.second.phone==phone;});
        return phone?(any?phone_bad_app:phone_uninitialized):(any?line_bad_app:line_uninitialized);};
    try{
        if(one_of({"lineInitialize","lineInitializeEx","phoneInitialize","phoneInitializeEx"})){
            // (lphApp, hInstance, lpfnCallback, lpszAppName, lpdwNumDevs[, lpdwAPIVersion, lpInitExParams])
            const bool extended=base.ends_with("Ex");if(!arg(0) || !arg(4) || (extended && !arg(5)))return finish(bad_pointer);
            memory.check(GuestAddress{arg(0)},4,Access::Write);memory.check(GuestAddress{arg(4)},4,Access::Write);
            std::uint32_t options=1; // 預設使用隱藏視窗傳遞回呼
            if(extended){
                // 可協商的版本 0x00010003～0x00020002。
                const auto requested=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(5)},32));if(requested<0x00010003U)return finish(phone?phone_bad_version:line_bad_version);
                if(arg(6)){
                    // LINEINITIALIZEEXPARAMS｛dwTotalSize, dwNeededSize, dwUsedSize, dwOptions, hEvent｜hCompletionPort, dwCompletionKey｝
                    const unsigned unit=x86_?4U:8U,size=16+unit+(x86_?4U:8U);
                    if(memory.load(GuestAddress{arg(6)},32)<size)return finish(phone?0x90000021U:line_small);
                    options=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(6)+12},32));if(options<1 || options>3)return finish(phone?0x90000012U:line_bad_param);
                    memory.store(GuestAddress{arg(6)+4},32,size);memory.store(GuestAddress{arg(6)+8},32,size);
                    if(options==2){ // USEEVENT：由 TAPI 建立事件，有訊息時觸發
                        const auto event=nested_service(state,memory,"kernel32.dll","CreateEventW",{0,1,0,0});if(!event)return finish(phone?0x9000001aU:0x80000044U);
                        memory.store(GuestAddress{arg(6)+16},static_cast<std::uint8_t>(unit*8),event);}
                }
                memory.store(GuestAddress{arg(5)},32,std::min(requested,0x00020002U));
            }else if(!arg(2))return finish(bad_pointer);
            const auto handle=tapi.next++;tapi.apps.emplace(handle,TapiApp{phone,options});
            memory.store(GuestAddress{arg(0)},32,handle);memory.store(GuestAddress{arg(4)},32,0);return finish(0);
        }
        if(base=="lineShutdown" || base=="phoneShutdown"){if(const auto error=app_error(d(0)))return finish(error);tapi.apps.erase(d(0));return finish(0);}
        // 第一個參數是應用程式 handle、接著是裝置識別碼。
        if(one_of({"lineNegotiateAPIVersion","lineNegotiateExtVersion","lineGetDevCaps","lineGetAddressCaps","lineTranslateAddress","lineTranslateDialog","lineSetTollList",
                   "phoneNegotiateAPIVersion","phoneNegotiateExtVersion","phoneGetDevCaps"})){
            if(const auto error=app_error(d(0)))return finish(error);return finish(phone?phone_bad_device:line_bad_device);
        }
        if(base=="lineOpen" || base=="phoneOpen"){
            // (hApp, dwDeviceID, lphLine｜lphPhone, …)：LINEMAPPER（0xFFFFFFFF）找不到符合的線路。
            if(const auto error=app_error(d(0)))return finish(error);if(!arg(2))return finish(bad_pointer);
            memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,0);
            return finish(phone?phone_bad_device:d(1)==0xffffffffU?line_mapper_failed:line_bad_device);
        }
        if(base=="lineGetMessage" || base=="phoneGetMessage"){
            // (hApp, lpMessage, dwTimeout)：只有以事件或完成埠初始化的應用程式可用。
            if(const auto error=app_error(d(0)))return finish(error);if(tapi.apps.at(d(0)).options==1)return finish(phone?phone_bad_app:line_bad_app);
            if(!arg(1))return finish(bad_pointer);return finish(phone?phone_failed:line_failed);
        }
        if(base=="lineRegisterRequestRecipient"){if(const auto error=app_error(d(0)))return finish(error);return finish(d(2)&~3U || !d(2)?0x80000038U:0U);} // LINEERR_INVALREQUESTMODE
        if(base=="lineGetRequest"){if(const auto error=app_error(d(0)))return finish(error);return finish(arg(2)?line_no_request:line_bad_pointer);}
        if(base=="lineSetCurrentLocation"){if(const auto error=app_error(d(0)))return finish(error);return finish(line_bad_location);}
        // lineGetTranslateCaps(hLineApp 可為 0, dwAPIVersion, lpTranslateCaps)：沒有設定任何撥號位置。
        if(base=="lineGetTranslateCaps")return finish(!arg(2)?line_bad_pointer:memory.load(GuestAddress{arg(2)},32)<44?line_small:line_ini_corrupt);
        if(base=="lineGetCountry")return finish(!arg(2)?line_bad_pointer:memory.load(GuestAddress{arg(2)},32)<24?line_small:line_failed);
        if(base=="lineGetProviderList"){
            // (dwAPIVersion, LINEPROVIDERLIST*｛dwTotalSize, dwNeededSize, dwUsedSize, dwNumProviders, dwProviderListSize, dwProviderListOffset｝)
            if(!arg(1))return finish(line_bad_pointer);if(memory.load(GuestAddress{arg(1)},32)<24)return finish(line_small);
            memory.store(GuestAddress{arg(1)+4},32,24);memory.store(GuestAddress{arg(1)+8},32,24);
            for(unsigned offset=12;offset<24;offset+=4)memory.store(GuestAddress{arg(1)+offset},32,0);return finish(0);
        }
        if(base=="lineAddProvider")return finish(!arg(0) || !arg(2)?line_bad_pointer:line_no_driver); // 沒有可載入的服務提供者 DLL
        if(base=="lineRemoveProvider" || base=="lineConfigProvider")return finish(line_bad_param); // 沒有這個提供者識別碼
        if(base=="lineGetAppPriority" || base=="lineSetAppPriority"){
            // (lpszAppFilename, dwMediaMode, lpExtensionID, dwRequestMode, lpExtensionName｜lpszExtensionName, lpdwPriority｜dwPriority)
            if(!arg(0))return finish(line_bad_app_name);
            auto name=wide?utf16_to_utf8(read_utf16(memory,GuestAddress{arg(0)},260)):read_ansi(memory,arg(0),260);for(auto& c:name)if(c>='A' && c<='Z')c=static_cast<char>(c+32);
            if(name.empty())return finish(line_bad_app_name);
            const auto key=name+"|"+std::to_string(d(1))+"|"+std::to_string(d(3));
            if(base=="lineSetAppPriority"){if(d(5)>1)return finish(line_bad_param);if(d(5))tapi.priorities[key]=1;else tapi.priorities.erase(key);return finish(0);}
            if(!arg(5))return finish(line_bad_pointer);memory.check(GuestAddress{arg(5)},4,Access::Write);
            memory.store(GuestAddress{arg(5)},32,tapi.priorities.contains(key)?1U:0U);return finish(0);
        }
        // 第一個參數是裝置識別碼。
        if(one_of({"lineGetIcon","lineConfigDialog","lineConfigDialogEdit","lineGetDevConfig","lineSetDevConfig"}))return finish(line_bad_device);
        if(one_of({"phoneGetIcon","phoneConfigDialog"}))return finish(phone_bad_device);
        // 輔助電話：沒有登記的請求接收者（TAPIERR_NOREQUESTRECIPIENT −2）；沒有撥號位置（TAPIERR_REQUESTFAILED −16）。
        if(base=="tapiRequestMakeCall")return finish(static_cast<std::uint32_t>(-2));
        // 已淘汰的 tapiRequestMediaCall(hwnd, wRequestID, 裝置類別, 裝置識別碼, dwSize, dwSecure, 目的位址, 程式名稱, 受話方, 註解) 與
        // tapiRequestDrop(hwnd, wRequestID)：同樣沒有登記的請求接收者。
        if(base=="tapiRequestMediaCall" || base=="tapiRequestDrop")return finish(static_cast<std::uint32_t>(-2));
        if(base=="tapiGetLocationInfo")return finish(static_cast<std::uint32_t>(-16));
        // 其餘 phone*：第一個參數是 hPhone。
        if(phone)return finish(phone_bad_phone);
        // 第一個參數是 hLine 的入口；lineSetupConference(hCall, hLine, …) 在 hCall 為 0 時以 hLine 為準。
        if(one_of({"lineClose","lineGetAddressID","lineGetAddressStatus","lineGetLineDevStatus","lineGetNumRings","lineGetStatusMessages","lineSetStatusMessages","lineSetNumRings",
                   "lineMakeCall","lineForward","lineGetNewCalls","linePickup","lineUnpark","lineSetTerminal","lineUncompleteCall","lineSetMediaControl","lineDevSpecific",
                   "lineDevSpecificFeature","lineGetID"}) || (base=="lineSetupConference" && !d(0)))return finish(line_bad_line);
        // 其餘 line*：第一個參數是 hCall。
        return finish(line_bad_call);
    }catch(const MemoryFault&){return finish(bad_pointer);}
}
