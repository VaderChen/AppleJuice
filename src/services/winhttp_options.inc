// WinHTTP 的選項直接更新共用傳輸狀態；子 handle 在建立時取得快照。
const bool setting=symbol=="WinHttpSetOption";const auto option=d(1);
// 不走共用緩衝區驗證的選項（session／request，WinHTTP handle）：
//   47 CLIENT_CERT_CONTEXT（只能設定，request）：緩衝區 NULL、長度 0 即 WINHTTP_NO_CLIENT_CERT_CONTEXT——伺服器要求用戶端憑證時不提供、
//      照常繼續，與傳輸層不帶用戶端憑證的行為一致。指定憑證需要把沙箱憑證的私鑰交給 TLS 傳輸，尚未提供。
//   133 ENABLE_HTTP_PROTOCOL（HTTP2=1、HTTP3=2）、140 IPV6_FAST_FALLBACK（BOOL）：只能設定。兩者都是「允許」而非要求：
//      傳輸層固定以 HTTP/1.1 送出並由 libcurl 並行嘗試 IPv6／IPv4，設定只驗證參數。
//   94 CLIENT_CERT_ISSUER_LIST（只能查詢）：只在請求以 ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED 失敗後有效，本實作不會進入該狀態。
if(option==47 || option==94 || option==133 || option==140){
    if(object.inet)throw HttpError{12018};
    if(option==47 || option==94)require(HttpHandle::Kind::Request);
    else if(object.kind!=HttpHandle::Kind::Session && object.kind!=HttpHandle::Kind::Request)throw HttpError{12018};
    if(option==94){if(setting)throw HttpError{12011};throw HttpError{12019};}
    if(!setting)throw HttpError{12009};
    if(option==47){
        if(object.sent)throw HttpError{12019};
        if(arg(2) || d(3)){if(!arg(2) || d(3)<(x86_?20U:40U))throw HttpError{122};throw HttpError{50};}
    }else{
        if(!arg(2))throw HttpError{87};if(d(3)!=4)throw HttpError{122};
        const auto value=memory.load(GuestAddress{arg(2)},32);
        if(option==133 && (value&~3U))throw HttpError{87};
    }
}else{
const bool timeout=option==2 || option==3 || option==5 || option==6;
const unsigned timeout_index=option==2?0:option==3?1:option==5?2:3;
// 34 WINHTTP_OPTION_URL（唯讀，request）：請求的完整 URL；收到回應後是重新導向後的最終 URL。
const bool string=option==34 || option==41 || (option>=0x1000 && option<=0x1003);
const bool pointer=option==1 || option==21 || option==45;
const bool readonly=option==1 || option==9 || option==21 || option==34;
if(!winhttp_handle_option(option))throw HttpError{12009};
if(object.inet)throw HttpError{12018};
// WebSocket handle 只接受 context、關閉等待與保活間隔；其他 WebSocket 選項須在升級前設定於 session／request。
if(!readonly && option!=45 && object.kind!=HttpHandle::Kind::Session && object.kind!=HttpHandle::Kind::Request &&
   !(object.kind==HttpHandle::Kind::WebSocket && (option==115 || option==116)))throw HttpError{12018};
if(option==31 || option==34 || option==63 || option==114 || (option>=0x1000 && option<=0x1003))require(HttpHandle::Kind::Request);
// WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET：只能設定、不帶緩衝區，須在送出請求前；查詢視為無效選項。
if(option==114){if(!setting)throw HttpError{12009};if(object.pending || object.sent)throw HttpError{12019};object.input.websocket=true;}
else {
if(setting){
    if(readonly)throw HttpError{12011};
    if(object.pending && option!=45)throw HttpError{12019};
    if(option==63 && object.sent)throw HttpError{12019};
    if(!arg(2))throw HttpError{87};
    if(string){
        if(d(3)&1U)throw HttpError{122};
        auto value=text(arg(2),d(3)/2);if(!value.empty() && !value.back())value.pop_back();
        if(value.find(u'\0')!=value.npos || value.find_first_of(u"\r\n")!=value.npos)throw HttpError{87};
        if(option==41){
            auto agent=latin(value);
            if(object.kind==HttpHandle::Kind::Request){auto headers=object.input.headers;
                std::erase_if(headers,[](const auto& h){return lower(h.first)=="user-agent";});
                if(!agent.empty())headers.emplace_back("User-Agent",agent);object.input.headers=std::move(headers);}
            object.agent=std::move(agent);
        }else (option==0x1000?object.input.username:option==0x1001?object.input.password:option==0x1002?object.input.proxy_username:object.input.proxy_password)=utf16_to_utf8(value);
    }else if(option==38){
        if(d(3)!=unit*3)throw HttpError{122};memory.check(GuestAddress{arg(2)},unit*3,Access::Read);
        const auto access=memory.load(GuestAddress{arg(2)},32);
        http_proxy::Configuration config;
        if(access==0){
            if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)throw HttpError{transaction.error};
            const auto path=http_proxy::key(x86_);if(runtime_.registry.keys.contains(path))(void)registry_security_access(path,1);
            config=http_proxy::read(runtime_.registry,x86_);
        }else if(access==3){
            const auto proxy=memory.load(GuestAddress{arg(2)+unit},pointer_bits),bypass=memory.load(GuestAddress{arg(2)+unit*2},pointer_bits);
            config.proxy=latin(text(proxy));config.bypass=latin(text(bypass));
            if(config.proxy.empty() || config.proxy.find_first_of("\r\n")!=std::string::npos || config.bypass.find_first_of("\r\n")!=std::string::npos)throw HttpError{87};
        }else if(access!=1)throw HttpError{87};
        object.input.proxy=std::move(config.proxy);object.input.bypass=std::move(config.bypass);
    }else{
        const auto width=pointer?unit:4U;if(d(3)!=width)throw HttpError{122};
        const auto value=memory.load(GuestAddress{arg(2)},static_cast<std::uint8_t>(width*8));
        if(timeout){if(value>INT32_MAX && value!=UINT32_MAX)throw HttpError{87};object.input.timeouts[timeout_index]=static_cast<std::int32_t>(value);}
        else if(option==45)object.context=value;
        else if(option==31){if(value&~0x70003301U)throw HttpError{87};object.input.certificate_exceptions=static_cast<std::uint32_t>(value)&0x3300U;}
        else if(option==88){if(value>2)throw HttpError{87};object.input.redirect_policy=static_cast<std::uint32_t>(value);}
        else if(option==89)object.input.max_redirects=static_cast<std::uint32_t>(value);
        else if(option==63){if(value&~15U)throw HttpError{87};object.input.disabled_features|=static_cast<std::uint32_t>(value);}
        else if(option==118){if(value&~3U)throw HttpError{87};object.input.decompression=static_cast<std::uint32_t>(value);}
        else if(option==115)object.input.websocket_close_timeout=static_cast<std::uint32_t>(value);
        else if(option==116){
            // 保活間隔下限 15000 毫秒（WINHTTP_WEB_SOCKET_MIN_KEEPALIVE_VALUE），0 停用；已升級的連線立即套用。
            if(value && value<15000)throw HttpError{160};object.input.websocket_keepalive=static_cast<std::uint32_t>(value);if(object.websocket)object.websocket->set_keepalive(object.input.websocket_keepalive);
        }else if(option==122 || option==123){if(!value)throw HttpError{87};(option==122?object.input.websocket_receive_buffer:object.input.websocket_send_buffer)=static_cast<std::uint32_t>(value);}
        else if(option==84){
            // curl 以最小／最大版本表達協定集合；不擴大不連續集合或接受無法提供的 SSL2/3。
            if(!value || (value&~0x2a80U))throw HttpError{87};
            // 以 WINHTTP_FLAG_SECURE_DEFAULTS 建立的 session（含其子 handle）不能啟用 TLS 1.2 之前的版本：ERROR_ACCESS_DENIED。
            if(value&0x280U){
                auto root=arg(0);
                for(auto at=handles.find(root);at!=handles.end() && at->second.parent;at=handles.find(root))root=at->second.parent;
                if(secure_default_sessions().contains(root))throw HttpError{5};
            }
            constexpr unsigned protocols[]{0x80,0x200,0x800,0x2000};bool begun=false,gap=false;
            for(auto flag:protocols){if(value&flag){if(gap)throw HttpError{50};begun=true;}else if(begun)gap=true;}
            object.input.secure_protocols=static_cast<std::uint32_t>(value);
        }
    }
}else{
    if(!arg(3))throw HttpError{87};const auto capacity=memory.load(GuestAddress{arg(3)},32);memory.check(GuestAddress{arg(3)},4,Access::Write);
    std::vector<std::uint8_t> bytes;
    if(option==34)bytes=utf16_bytes(utf8_to_utf16(object.received && !object.response.effective_url.empty()?object.response.effective_url:object.input.url));
    else if(string){const auto& value=option==41?object.agent:option==0x1000?object.input.username:option==0x1001?object.input.password:option==0x1002?object.input.proxy_username:object.input.proxy_password;
        bytes=utf16_bytes(option==41?wide_latin(value):utf8_to_utf16(value));}
    else if(option==38)bytes.resize(unit*3);
    else{
        const auto value=timeout?static_cast<std::uint32_t>(object.input.timeouts[timeout_index]):option==45?object.context:option==21?object.parent:option==1?object.callback:
            option==9?(object.kind==HttpHandle::Kind::Session?1U:object.kind==HttpHandle::Kind::Connection?2U:object.kind==HttpHandle::Kind::WebSocket?5U:3U):
            option==115?object.input.websocket_close_timeout:option==116?object.input.websocket_keepalive:option==122?object.input.websocket_receive_buffer:option==123?object.input.websocket_send_buffer:
            option==31?object.input.certificate_exceptions|(object.secure?1U:0U):option==63?object.input.disabled_features:option==84?object.input.secure_protocols:option==88?object.input.redirect_policy:option==89?object.input.max_redirects:object.input.decompression;
        bytes.resize(pointer?unit:4U);for(unsigned i=0;i<bytes.size();++i)bytes[i]=static_cast<std::uint8_t>(value>>(i*8));
    }
    if(!arg(2) || capacity<bytes.size()){memory.store(GuestAddress{arg(3)},32,bytes.size());throw HttpError{122};}
    memory.check(GuestAddress{arg(2)},bytes.size(),Access::Write);
    if(option==38){
        // WINHTTP_PROXY_INFO 的字串由呼叫者以 GlobalFree 釋放，不能回傳宿主指標。
        std::uint64_t proxy=0,bypass=0;
        const auto copy=[&](const std::string& value){if(value.empty())return UINT64_C(0);const auto data=utf16_bytes(wide_latin(value));
            const auto address=allocate_heap(memory,data.size());if(!address)throw HttpError{8};
            try{memory.write(GuestAddress{address},data);gui_.global_memory.emplace(address,GuiGlobalMemory{address,data.size(),0,0,false});}
            catch(...){(void)free_heap(memory,address,state);throw;}return address;};
        try{proxy=copy(object.input.proxy);bypass=copy(object.input.bypass);}
        catch(...){for(auto address:{proxy,bypass})if(address){gui_.global_memory.erase(address);(void)free_heap(memory,address,state);}throw;}
        bytes[0]=proxy?3:1;for(unsigned i=0;i<unit;++i){bytes[unit+i]=static_cast<std::uint8_t>(proxy>>(i*8));bytes[unit*2+i]=static_cast<std::uint8_t>(bypass>>(i*8));}
    }
    memory.write(GuestAddress{arg(2)},bytes);memory.store(GuestAddress{arg(3)},32,bytes.size()-(string?2U:0U));
}
}
}
result=1;
