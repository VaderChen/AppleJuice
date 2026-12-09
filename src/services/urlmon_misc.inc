// urlmon.dll 的功能控制、繫結內容與雜項（urlmon.h）。包含於 invoke_shell_utilities 的協程內；call／api／text／scratch／finish／unit／bits／name 由外層提供。
// 限制：功能控制只有本程序的設定，不讀登錄的 FeatureControl 覆寫；URL moniker 尚未提供，非同步繫結內容只負責保存回呼與格式列舉器。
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
    const auto method=[&](std::uint64_t object,unsigned slot){return m.load(GuestAddress{m.load(GuestAddress{object},bits)+slot*unit},bits);};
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
