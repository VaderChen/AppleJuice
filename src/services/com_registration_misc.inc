// ole32／combase 的程序層級登記入口（objbase.h）。包含於 invoke_com_context，沿用 arg、name、unit、bits、done、with_callbacks、pointer、context_method。
// 登記的物件由本程序持有一份參考（AddRef），撤銷或被取代時 Release。
// 限制：COM 呼叫在本程序內直接進行，不經 RPC 通道，通道掛鉤與代理程序介面不會被呼叫（與 Windows 同 apartment 內的呼叫相同）；
// 配置器監看（IMallocSpy）與啟動篩選（IActivationFilter）的回呼尚未接到 CoTaskMem 配置器與 CoCreateInstance。
if(name=="CoRegisterMallocSpy" || name=="CoRevokeMallocSpy" || name=="CoRegisterChannelHook" || name=="CoRegisterSurrogate" || name=="CoRegisterSurrogateEx" ||
   name=="CoRegisterActivationFilter" || name=="CoGetCallerTID" || name=="CoGetCallState" || name=="DllDebugObjectRPCHook"){
    struct Registrations{std::uint64_t malloc_spy{},surrogate{},activation_filter{};std::map<std::array<std::uint8_t,16>,std::uint64_t> channel_hooks;};
    static std::mutex guard;static std::map<const WindowsServices*,Registrations> all;
    const std::lock_guard lock(guard);auto& slots=all[this];
    const auto hold=[&](std::uint64_t object){return GuestCallback{context_method(memory,object,1),{object}};};
    const auto drop=[&](std::uint64_t object){return GuestCallback{context_method(memory,object,2),{object}};};
    constexpr std::uint32_t invalid_argument=0x80070057U,not_implemented=0x80004001U;
    if(name=="CoRegisterMallocSpy"){
        // (LPMALLOCSPY)：同時只能有一個；已登記回 CO_E_OBJISREG。
        if(!arg(0))return done(invalid_argument);if(slots.malloc_spy)return done(0x800401fcU);
        auto callback=hold(arg(0));slots.malloc_spy=arg(0);return with_callbacks({std::move(callback)},0);
    }
    if(name=="CoRevokeMallocSpy"){
        if(!slots.malloc_spy)return done(0x800401fbU); // CO_E_OBJNOTREG
        auto callback=drop(slots.malloc_spy);slots.malloc_spy=0;return with_callbacks({std::move(callback)},0);
    }
    if(name=="CoRegisterChannelHook"){
        // (REFGUID ExtensionUuid, IChannelHook*)：每個擴充識別碼一個掛鉤。
        if(!arg(0) || !arg(1))return done(invalid_argument);std::array<std::uint8_t,16> id{};memory.read(GuestAddress{arg(0)},id);
        if(slots.channel_hooks.contains(id))return done(0x800401fcU);
        auto callback=hold(arg(1));slots.channel_hooks.emplace(id,arg(1));return with_callbacks({std::move(callback)},0);
    }
    if(name=="CoRegisterSurrogate" || name=="CoRegisterActivationFilter"){
        // (LPSURROGATE)／(IActivationFilter*)：程序內各一個；再次登記取代前一個。
        if(!arg(0))return done(invalid_argument);auto& slot=name=="CoRegisterSurrogate"?slots.surrogate:slots.activation_filter;
        std::vector<GuestCallback> callbacks;callbacks.push_back(hold(arg(0)));if(slot)callbacks.push_back(drop(slot));
        slot=arg(0);return with_callbacks(std::move(callbacks),0);
    }
    // (REFGUID rguidProcessID, ISurrogate*)：需要由系統啟動的代理程序身分，沙盒沒有 COM 服務控制管理員。
    if(name=="CoRegisterSurrogateEx")return done(not_implemented);
    if(name=="CoGetCallerTID"){
        // (LPDWORD lpdwTID)：呼叫端與被呼叫端同程序時回 S_OK 與呼叫端執行緒；程序內直接呼叫，呼叫端就是目前執行緒。
        pointer(arg(0),4);memory.store(GuestAddress{arg(0)},32,static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetCurrentThreadId",{})));return done(0);
    }
    if(name=="CoGetCallState"){
        // (int, ULONG*)：未公開的呼叫狀態查詢；沒有進行中的跨 apartment 呼叫。
        if(arg(1)){pointer(arg(1),4);memory.store(GuestAddress{arg(1)},32,0);}return done(0x80004002U); // E_NOINTERFACE
    }
    // DllDebugObjectRPCHook(BOOL fTrace, LPORPC_INIT_ARGS)：沒有 COM 偵錯器掛鉤可啟用，回 TRUE 表示已接受設定。
    return done(1);
}
