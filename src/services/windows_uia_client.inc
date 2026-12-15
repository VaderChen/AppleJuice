// UI Automation 用戶端節點 API（uiautomationcore.dll；在 invoke_accessible 的共同 ABI／配置／callback 範圍內，先於 windows_uia_provider.inc）。
// - HUIANODE 是本引擎的 COM 物件（IUnknown：QueryInterface／AddRef／Release），所以可以放進 VARIANT 的 VT_UNKNOWN；UiaNodeRelease 等同 Release。
//   節點保存依優先順序排列的提供者（IRawElementProviderSimple，各持一份參考）與所在視窗：屬性依序詢問，第一個不是 VT_EMPTY 的值即結果。
// - 視窗節點（UiaNodeFromHandle、UiaGetRootNode＝桌面視窗）：先以 WM_GETOBJECT(UiaRootObjectId) 向視窗要伺服器端提供者（UiaReturnRawElementProvider
//   登記的權杖對回提供者；視窗回 LresultFromObject 的 MSAA 權杖時以 ObjectFromLresult 取用，該 IAccessible 作為 MSAA 代理的來源）。
//   有 UiaRegisterProviderCallback 登記的回呼時，依序為：主提供者（沒有伺服器端提供者時向回呼要 ProviderType_Proxy）→ NonClientArea → BaseHwnd；
//   沒有回呼時：主提供者（沒有伺服器端提供者時，視窗根 IAccessible 包成的 MSAA 代理）→ 預設 HWND 提供者（UiaHostProviderFromHwnd）。
//   桌面視窗不送 WM_GETOBJECT、也沒有 MSAA 代理。
// - 提供者節點（UiaNodeFromProvider）：提供者本身，加上 get_HostRawElementProvider 傳回的主機提供者；節點視窗取主機的 NativeWindowHandle，
//   沒有主機時取提供者自己的 NativeWindowHandle（須是存在的視窗）。
// - UiaGetPropertyValue：屬性識別碼依 UiaLookupId 的表檢查（未知回 E_INVALIDARG）。RuntimeId 由核心計算：主提供者為片段時用其 GetRuntimeId，
//   開頭為 UiaAppendRuntimeId（3）時以片段根（get_FragmentRoot）主機視窗為前綴 [42, HWND, …]（取不到視窗時不提供）；沒有片段 ID 而有視窗時為
//   [42, HWND]。BoundingRectangle 依序取第一個非空的片段 get_BoundingRectangle。提供者都沒有值時：IsXxxPatternAvailable 以 GetPatternProvider
//   判斷（沒有則為 FALSE），模式屬性以模式介面的 getter 讀取（uia_pattern_properties），其餘傳回 UiaGetReservedNotSupportedValue。
//   提供者傳回的元素（VT_UNKNOWN 或 VT_UNKNOWN|VT_ARRAY 的 IRawElementProviderSimple）換成節點；轉換失敗時清除提供者的值並傳回錯誤。
// - UiaHUiaNodeFromVariant：VT_UNKNOWN 輸出該指標並 AddRef（NULL 輸出 NULL、S_OK）；VT_I4（x86）／VT_I8（x64）只轉型、不增加參考。
// - UiaProviderFromIAccessible：先以 WindowFromAccessibleObject 取所屬視窗（失敗傳回其錯誤，沒有視窗 E_FAIL）；oleacc 標準代理物件回 E_INVALIDARG。
//   產生的 IRawElementProviderSimple（ServerSideProvider｜UseComThreading）由 IAccessible 提供名稱、角色（MSAA→UIA 控制類型對照）、狀態、說明、
//   快速鍵、位置與 LegacyIAccessible 屬性，GetPatternProvider(LegacyIAccessible) 傳回同一物件的 ILegacyIAccessibleProvider 介面。
//   只有視窗 OBJID_CLIENT 的根物件（以 IUnknown 身分比對）有主機提供者與 NativeWindowHandle。
// - HUIAPATTERNOBJECT 是 IUnknown 物件（保存模式提供者的參考，UiaPatternRelease 等同 Release）；HUIATEXTRANGE 保存文字範圍提供者的參考，
//   UiaTextRangeRelease 釋放；未知代碼回 FALSE。
// - 條件（UiaCondition：True／False／Property／And／Or／Not）先解析成主機端的樹，再以節點屬性求值：屬性值與條件值型別須相同（VT_I2／VT_I4／VT_INT
//   互通），字串依 PropertyConditionFlags 忽略大小寫（IgnoreCase）或比對子字串（MatchSubstring），陣列逐項比對，VT_UNKNOWN 比對指標；
//   取不到屬性值時不相等。And 沒有子條件時成立、Or 沒有子條件時不成立。
// - 原始樹：子項為第一個片段提供者（IRawElementProviderFragment）的 FirstChild→NextSibling，再加上節點視窗中尚未由片段子項代表的可見子視窗
//   （桌面為頂層視窗，依 Z 順序）；父項為片段的 Navigate(Parent)，片段根與非片段元素改用父視窗（頂層視窗的父項為桌面）；兄弟先用片段導覽，
//   片段沒有結果時在父項的子項中定位（視窗節點以視窗比對，其餘比對執行階段 ID 或主提供者的 IUnknown）。視圖（條件）採 TreeWalker 語義：
//   不符合條件的元素略過，它的子項遞補到所在層級。沒有實作 MSAA 子項（accChildren）轉成 UIA 子項。
// - UiaGetUpdatedCache／UiaNavigate／UiaFind／UiaNodeFromFocus 傳回的快取是 SAFEARRAY(VT_VARIANT) [元素, 欄]（下界 0）：欄 0 為節點
//   （automationElementMode Full 時 VT_UNKNOWN，None 時 VT_EMPTY），之後依序為 pProperties 的屬性值與 pPatterns 的模式物件（沒有時 VT_EMPTY）；
//   提供者以 E_NOTIMPL 拒絕的屬性存為 NotSupported 保留值。範圍為 Element 加上 Children（視圖子項）／Descendants（視圖子孫），不支援 Parent／
//   Ancestors。樹狀字串以 'P' 進入元素、')' 離開元素（單一元素為 "P)"）。沒有元素時兩個輸出都是 NULL、S_OK。
//   NormalizeState：None 不正規化、View 用快取要求的視圖條件、Custom 用 normalize_cond，節點不符合時取最近符合的祖先，都沒有則沒有元素。
//   UiaNavigate 以 nav_condition 做 TreeWalker 導覽（Parent 取最近符合的祖先；Next／Previous 在兄弟不符合時改找它的視圖子項，這一層找完且父項
//   不符合時，從父項的兄弟繼續）。UiaFind 從起點前序深度優先走訪視圖樹（起點深度 0、MaxDepth 為負不限；ExcludeRoot 排除起點；FindFirst 只取
//   第一個），每個符合 pFindCondition 的元素依快取範圍收集，out_offsets（VT_I4）為各元素在快取陣列的起始列、out_tree_structs（VT_BSTR）為各自的
//   樹狀字串。UiaNodeFromFocus 從系統焦點視窗開始，逐層以片段根（IRawElementProviderFragmentRoot）的 GetFocus 往內找，再以視圖條件正規化。
// - 事件（UiaAddEvent／UiaRemoveEvent／UiaEventAddWindow／UiaEventRemoveWindow）：HUIAEVENT 保存節點參考、回呼、事件 ID、範圍（Element／Children／
//   Descendants 的組合，依原始樹判斷）、屬性清單、解析後的快取要求與視圖條件，以及加入的視窗（其中元素的事件不論範圍都送出）；事件 ID 與
//   UiaRaiseAutomationEvent 相同接受 20000～29999。UiaRaise*（windows_uia_provider.inc）在有登錄需要該事件時，於引發當下由提供者建立來源節點
//   （WindowClosed 另取執行階段 ID：提供者常在 WM_DESTROY 引發，送出時視窗已不存在）並深複製事件資料，以 QueueUserWorkItem 排入；
//   UiaRaiseAutomationEvent 只送 Simple 引數的事件，專用引數的事件須由各自的引發函式提供資料。UiaEvent.Deliver 在執行緒池對每個符合的登錄
//   （以代碼與世代編號確認仍是同一份登錄，並在宿主端同步替登錄節點加參考）以視圖條件正規化（沒有元素時不送）、依快取要求收集後呼叫
//   UiaEventCallback(UiaEventArgs*, SAFEARRAY*, BSTR)；呼叫前再確認登錄未被移除，回呼返回後釋放陣列、字串與引數。
//   UiaClientsAreListening 在本程序有登錄時為 TRUE。
// 限制：UIA 用戶端與提供者在同一程序（跨程序以 UiaReturnRawElementProvider 的權杖對應，不做 COM 封送）；地標類型（LandmarkType）沒有可取得的
// GUID 表，UiaLookupId 對該型別一律回 0；ActiveTextPositionChanged（20036）同樣沒有可核對的 GUID，UiaLookupId 不認得，但可以登錄與引發。樹走訪每個元素最多取 4096 個原始子項（反向時取最後 4096 個），一次呼叫最多 262144 次原始子項／兄弟
// 導覽：提供者的導覽成環或樹過大時，結果在上限處截短。UiaRaiseNotificationEvent 只轉給原生輔助使用（沒有公開的事件引數版面），不送給本程序的
// 用戶端；事件在執行緒池送出，不保證跨事件的順序。
if(name=="UiaLookupId"){
    // (AutomationIdentifierType type, const GUID* guid)：找不到、型別未知或 guid 為 NULL 回 0。
    if(!arg(1))return finish(0);
    const auto wanted=guid(arg(1));const auto type=static_cast<std::uint32_t>(arg(0));
    for(const auto& entry:uia_ids::table){
        if(entry.type!=type)continue;
        Guid value{};
        for(unsigned i=0;i<4;++i)value[i]=static_cast<std::uint8_t>(entry.d1>>(8*i));
        value[4]=static_cast<std::uint8_t>(entry.d2);value[5]=static_cast<std::uint8_t>(entry.d2>>8);
        value[6]=static_cast<std::uint8_t>(entry.d3);value[7]=static_cast<std::uint8_t>(entry.d3>>8);
        std::copy(entry.d4.begin(),entry.d4.end(),value.begin()+8);
        if(value==wanted)return finish(static_cast<std::uint32_t>(entry.id));
    }
    return finish(0);
}
if(name=="UiaRegisterProviderCallback"){bridge.uia_provider_callback=arg(0);return finish(0);} // NULL 恢復預設代理
if(name=="UiaNodeRelease" || name=="UiaNode.Release"){
    // UiaNodeRelease 回 BOOL（未知代碼 FALSE）；Release 回剩餘參考數。最後一份參考釋放時一併釋放所有提供者。
    const bool api=name=="UiaNodeRelease";
    const auto found=bridge.uia_nodes.find(arg(0));if(found==bridge.uia_nodes.end())return finish(0);
    const auto refs=--found->second.references;const std::uint64_t value=api?1U:refs;
    if(refs)return finish(value);
    std::vector<GuestCallback> calls;
    for(const auto provider:found->second.providers){try{calls.push_back({method(provider,2),{provider}});}catch(const MemoryFault&){}}
    bridge.uia_nodes.erase(found);(void)free_heap(memory,arg(0),state);
    if(calls.empty())return finish(value);
    start_callbacks(state,memory,std::move(calls),Continuation::Return,value);return {};
}
if(name=="UiaNode.AddRef"){const auto found=bridge.uia_nodes.find(arg(0));return finish(found==bridge.uia_nodes.end()?0U:++found->second.references);}
if(name=="UiaNode.QueryInterface"){
    if(!arg(2))return finish(pointer_error);put(arg(2),0);if(!arg(1))return finish(invalid);
    const auto found=bridge.uia_nodes.find(arg(0));if(found==bridge.uia_nodes.end())return finish(invalid);
    if(guid(arg(1))!=unknown_iid)return finish(no_interface);
    ++found->second.references;put(arg(2),arg(0));return finish(0);
}
if(name=="UiaPatternRelease" || name=="UiaPattern.Release"){
    // UiaPatternRelease 回 BOOL（未知代碼 FALSE）；Release 回剩餘參考數。最後一份參考釋放時一併釋放模式提供者。
    const bool api=name=="UiaPatternRelease";
    const auto found=bridge.uia_patterns.find(arg(0));if(found==bridge.uia_patterns.end())return finish(0);
    const auto refs=--found->second.references;const std::uint64_t value=api?1U:refs;
    if(refs)return finish(value);
    const auto provider=found->second.provider;std::vector<GuestCallback> calls;
    if(provider){try{calls.push_back({method(provider,2),{provider}});}catch(const MemoryFault&){}}
    bridge.uia_patterns.erase(found);(void)free_heap(memory,arg(0),state);
    if(calls.empty())return finish(value);
    start_callbacks(state,memory,std::move(calls),Continuation::Return,value);return {};
}
if(name=="UiaPattern.AddRef"){const auto found=bridge.uia_patterns.find(arg(0));return finish(found==bridge.uia_patterns.end()?0U:++found->second.references);}
if(name=="UiaPattern.QueryInterface"){
    if(!arg(2))return finish(pointer_error);put(arg(2),0);if(!arg(1))return finish(invalid);
    const auto found=bridge.uia_patterns.find(arg(0));if(found==bridge.uia_patterns.end())return finish(invalid);
    if(guid(arg(1))!=unknown_iid)return finish(no_interface);
    ++found->second.references;put(arg(2),arg(0));return finish(0);
}
if(name=="UiaTextRangeRelease"){
    const auto found=bridge.uia_text_ranges.find(arg(0));if(found==bridge.uia_text_ranges.end())return finish(0);
    std::vector<GuestCallback> calls;
    if(found->second){try{calls.push_back({method(found->second,2),{found->second}});}catch(const MemoryFault&){}}
    bridge.uia_text_ranges.erase(found);(void)free_heap(memory,arg(0),state);
    if(calls.empty())return finish(1);
    start_callbacks(state,memory,std::move(calls),Continuation::Return,1);return {};
}
if(name=="UiaHUiaNodeFromVariant"){
    // (VARIANT* in_val, HUIANODE*)：VT_I4（x86）／VT_I8（x64）的節點代碼只轉型、不增加參考；VT_UNKNOWN 輸出該指標並 AddRef（NULL 輸出 NULL）。
    if(!arg(0) || !arg(1))return finish(invalid);put(arg(1),0);
    const auto type=memory.load(GuestAddress{arg(0)},16);const auto value=memory.load(GuestAddress{arg(0)+8},bits);
    if(type==(x86_?3U:20U)){put(arg(1),value);return finish(0);}
    if(type!=13)return finish(invalid);
    if(!value)return finish(0);
    if(const auto found=bridge.uia_nodes.find(value);found!=bridge.uia_nodes.end()){++found->second.references;put(arg(1),value);return finish(0);}
    const auto add_ref=method(value,1);put(arg(1),value);
    start_callbacks(state,memory,{{add_ref,{value}}},Continuation::Return,0);return {};
}
if(name=="UiaMsaa.QueryInterface" || name=="UiaMsaa.AddRef" || name=="UiaMsaa.Release" || name=="UiaMsaa.ProviderOptions" || name=="UiaMsaa.GetPatternProvider" ||
   name=="UiaLegacy.QueryInterface" || name=="UiaLegacy.AddRef" || name=="UiaLegacy.Release" || name=="UiaLegacy.get_ChildId" || name=="UiaLegacy.GetIAccessible"){
    // 轉接提供者物件：位址 +0 為 IRawElementProviderSimple、+指標寬為 ILegacyIAccessibleProvider，兩者共用參考計數。
    const bool legacy=name.starts_with("UiaLegacy.");const auto base=legacy?arg(0)-unit:arg(0);const auto method_name=name.substr(legacy?10:8);
    const auto found=bridge.uia_msaa.find(base);
    if(found==bridge.uia_msaa.end())return finish(method_name=="AddRef" || method_name=="Release"?0U:invalid);
    auto& object=found->second;
    if(method_name=="QueryInterface"){
        if(!arg(2))return finish(pointer_error);put(arg(2),0);if(!arg(1))return finish(invalid);
        const auto iid=guid(arg(1));std::uint64_t pointer=0;
        if(iid==unknown_iid || iid==uia_simple_iid)pointer=base;else if(iid==uia_legacy_iid)pointer=base+unit;else return finish(no_interface);
        ++object.references;put(arg(2),pointer);return finish(0);
    }
    if(method_name=="AddRef")return finish(++object.references);
    if(method_name=="Release"){
        const auto refs=--object.references;if(refs)return finish(refs);
        const auto accessible=object.accessible;std::vector<GuestCallback> calls;
        try{calls.push_back({method(accessible,2),{accessible}});}catch(const MemoryFault&){}
        bridge.uia_msaa.erase(found);(void)free_heap(memory,base,state);
        if(calls.empty())return finish(0);
        start_callbacks(state,memory,std::move(calls),Continuation::Return,0);return {};
    }
    // Windows 10 起 UiaProviderFromIAccessible 的提供者回報 ServerSideProvider｜UseComThreading
    if(method_name=="ProviderOptions"){if(!arg(1))return finish(pointer_error);memory.store(GuestAddress{arg(1)},32,0x22);return finish(0);}
    if(method_name=="GetPatternProvider"){
        // 只有 LegacyIAccessible 模式（10018）
        if(!arg(2))return finish(pointer_error);put(arg(2),0);
        if(static_cast<std::uint32_t>(arg(1))!=10018)return finish(0);
        ++object.references;put(arg(2),base+unit);return finish(0);
    }
    if(method_name=="get_ChildId"){if(!arg(1))return finish(pointer_error);memory.store(GuestAddress{arg(1)},32,object.child);return finish(0);}
    // GetIAccessible：IAccessible 與 get_ChildId 一起表示這個元素；傳回新的參考
    if(!arg(1))return finish(pointer_error);put(arg(1),0);
    const auto accessible=object.accessible;const auto add_ref=method(accessible,1);put(arg(1),accessible);
    start_callbacks(state,memory,{{add_ref,{accessible}}},Continuation::Return,0);return {};
}
// 本程序是否有 UiaAddEvent 登錄需要這個事件（屬性變更事件須在登錄的 prop_ids 內）；windows_uia_provider.inc 的 UiaRaise* 依此決定是否排入送出
const auto uia_event_wanted=[&](std::uint32_t event_id,std::uint32_t property_id){
    for(const auto& registered:bridge.uia_events){
        const auto& item=registered.second;
        if(static_cast<std::uint32_t>(item.event)!=event_id)continue;
        if(event_id!=20004 || std::find(item.properties.begin(),item.properties.end(),static_cast<std::int32_t>(property_id))!=item.properties.end())return true;
    }
    return false;};
if(name=="UiaRemoveEvent"){
    // (HUIAEVENT)：移除登錄並釋放它持有的節點參考（之後釋放代碼）；已排入的事件在送出時確認登錄仍存在
    if(!arg(0))return finish(invalid);
    const auto found=bridge.uia_events.find(arg(0));if(found==bridge.uia_events.end())return finish(invalid);
    const auto node=found->second.node;bridge.uia_events.erase(found);
    std::vector<GuestCallback> calls;
    try{calls.push_back({method(node,2),{node}});}catch(const MemoryFault&){}
    if(calls.empty()){(void)free_heap(memory,arg(0),state);return finish(0);}
    start_callbacks(state,memory,std::move(calls),Continuation::ReturnZeroFreeHeap,arg(0));return {};
}
if(name=="UiaEventAddWindow" || name=="UiaEventRemoveWindow"){
    // (HUIAEVENT, HWND)：加入的視窗及其中的元素引發的事件都送給這個登錄（不論登錄範圍）；移除未加入的視窗不是錯誤
    if(!arg(0))return finish(invalid);
    const auto found=bridge.uia_events.find(arg(0));if(found==bridge.uia_events.end())return finish(invalid);
    if(name=="UiaEventRemoveWindow"){found->second.windows.erase(arg(1));return finish(0);}
    if(!arg(1) || (arg(1)!=gui_.desktop && !gui_.windows.contains(arg(1))))return finish(invalid);
    if(found->second.windows.size()>=4096)return finish(0x8007000eU);
    found->second.windows.insert(arg(1));return finish(0);
}
// 用戶端協程：下列 API，以及本程序有登錄需要該事件時由 windows_uia_provider.inc 轉來的 UiaRaise*
const auto uia_client=[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto symbol=service.symbol;
        const unsigned size=x86_?4U:8U,vsize=x86_?16U:24U;const auto width=static_cast<std::uint8_t>(size*8);
        constexpr std::uint32_t e_invalid=0x80070057U,e_pointer=0x80004003U,e_memory=0x8007000eU,e_fail=0x80004005U,element_unavailable=0x80040201U;
        const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        const auto load=[&](std::uint64_t at){return m.load(GuestAddress{at},width);};
        const auto store=[&](std::uint64_t at,std::uint64_t value){m.store(GuestAddress{at},width,value);};
        const auto failed=[](std::uint32_t hr){return (hr&0x80000000U)!=0;};
        const auto method=[&](std::uint64_t object,unsigned index){const auto target=load(load(object)+index*size);if(!handles(GuestAddress{target}))m.check(GuestAddress{target},1,Access::Execute);return target;};
        const auto entry=[&](std::string_view dll,std::string_view target){const auto stub=host_service_stub(dll,target);return stub.value?stub.value:resolve(dll,target).value;};
        GuestScratch scratch(*this,m,s);
        const auto qiid=scratch.allocate(16),qslot=scratch.allocate(size),hslot=scratch.allocate(size),slot=scratch.allocate(size),fslot=scratch.allocate(4),
            pvalue=scratch.allocate(vsize),tvalue=scratch.allocate(vsize),ivalue=scratch.allocate(vsize),child_value=scratch.allocate(vsize),box=scratch.allocate(32),
            cvalue=scratch.allocate(vsize),bounds=scratch.allocate(16),eout=scratch.allocate(2U*size);
        const bool scratch_ready=qiid && qslot && hslot && slot && fslot && pvalue && tvalue && ivalue && child_value && box && cvalue && bounds && eout;
        // UiaEvent.Deliver 沒有暫存空間時仍要取出並釋放待送紀錄（release_record 不使用暫存），其他入口直接失敗
        if(!scratch_ready && symbol!="UiaEvent.Deliver")co_return finish(e_memory);
        if(scratch_ready){m.fill(GuestAddress{pvalue},0,vsize);m.fill(GuestAddress{tvalue},0,vsize);m.fill(GuestAddress{ivalue},0,vsize);m.fill(GuestAddress{cvalue},0,vsize);}
        constexpr Guid fragment_iid{0xa8,0x3d,0x06,0xf7,0x59,0x83,0x9c,0x43,0x92,0x97,0xbb,0xc5,0x29,0x9a,0x7d,0x87};
        const auto query=[&](std::uint64_t object,const Guid& id)->service_callback::Task<std::uint64_t>{
            m.write(GuestAddress{qiid},id);store(qslot,0);
            const auto hr=co_await service_callback::call(method(object,0),{object,qiid,qslot});co_return failed(hr)?0:load(qslot);};
        const auto release=[&](std::uint64_t object)->service_callback::Task<std::uint32_t>{co_return co_await service_callback::call(method(object,2),{object});};
        const auto clear=[&](std::uint64_t at)->service_callback::Task<std::uint32_t>{co_return co_await service_callback::call(entry("oleaut32.dll","VariantClear"),{at});};
        const auto destroy_array=[&](std::uint64_t array)->service_callback::Task<std::uint32_t>{co_return co_await service_callback::call(entry("oleaut32.dll","SafeArrayDestroy"),{array});};
        // 一維 SAFEARRAY：cDims、cbElements、pvData（x86 +12、x64 +16）、rgsabound[0]（x86 +16、x64 +24）
        struct Vector {std::uint64_t data{};std::uint32_t count{};};
        const auto vector_of=[&](std::uint64_t array,std::uint32_t element)->std::optional<Vector>{
            if(!array || m.load(GuestAddress{array},16)!=1 || m.load(GuestAddress{array+4},32)!=element)return std::nullopt;
            const Vector out{load(array+(x86_?12U:16U)),static_cast<std::uint32_t>(m.load(GuestAddress{array+(x86_?16U:24U)},32))};
            if(out.count>65536 || (out.count && !out.data))return std::nullopt;return out;};
        const auto new_vector=[&](std::uint16_t type,std::uint32_t count,std::uint32_t element)->Vector{
            const auto array=nested_service(s,m,"oleaut32.dll","SafeArrayCreateVector",{type,0,count})&(x86_?UINT64_C(0xffffffff):~UINT64_C(0));
            if(!array)throw std::bad_alloc{};const auto out=vector_of(array,element);if(!out)throw std::bad_alloc{};return {array,out->count};};
        const auto array_data=[&](std::uint64_t array){return load(array+(x86_?12U:16U));};
        const auto set_variant=[&](std::uint64_t at,std::uint16_t type,std::uint64_t value,std::uint8_t bits_used){
            m.fill(GuestAddress{at},0,vsize);m.store(GuestAddress{at},16,type);if(type)m.store(GuestAddress{at+8},bits_used,value);};
        const auto rect_array=[&](double left,double top,double right_width,double bottom_height)->std::uint64_t{
            const auto made=new_vector(5,4,8);const auto data=array_data(made.data);
            const double values[]{left,top,right_width,bottom_height};
            for(unsigned i=0;i<4;++i)m.store(GuestAddress{data+8ULL*i},64,std::bit_cast<std::uint64_t>(values[i]));
            return made.data;};
        // 節點物件（vtable 為 UiaNode 的 IUnknown 方法）
        const auto make_node=[&](std::vector<std::uint64_t> providers,std::uint64_t window)->std::uint64_t{
            auto& b=*accessible_;if(b.uia_nodes.size()>=65536)throw std::bad_alloc{};
            if(!b.uia_node_table){
                const auto table=runtime_allocate(m,{},std::size(uia_node_methods)*size);if(!table)throw std::bad_alloc{};
                for(unsigned i=0;i<std::size(uia_node_methods);++i)store(table+i*size,resolve(uia_node_methods[i].family,uia_node_methods[i].symbol).value);
                b.uia_node_table=table;
            }
            const auto at=allocate_heap(m,size);if(!at)throw std::bad_alloc{};
            store(at,b.uia_node_table);b.uia_nodes.emplace(at,AccessibleState::UiaNode{std::move(providers),window,1});return at;};
        // 失敗路徑釋放已取得參考的提供者（個別物件的 vtable 損壞不影響其餘）
        const auto release_all=[&](const std::vector<std::uint64_t>& providers)->service_callback::Task<std::uint32_t>{
            for(const auto provider:providers){try{(void)co_await release(provider);}catch(const MemoryFault&){}}co_return 0;};
        // 提供者的 NativeWindowHandle（VT_I4）；不是存在的視窗（或桌面）時為 0
        const auto window_of=[&](std::uint64_t provider)->service_callback::Task<std::uint64_t>{
            m.fill(GuestAddress{tvalue},0,vsize);
            const auto hr=co_await service_callback::call(method(provider,5),{provider,30020,tvalue});
            std::uint64_t window=0;if(!failed(hr) && m.load(GuestAddress{tvalue},16)==3)window=m.load(GuestAddress{tvalue+8},32);
            (void)co_await clear(tvalue);
            if(window!=gui_.desktop && !gui_.windows.contains(window))window=0;
            co_return window;};
        // 提供者節點：呼叫端轉交 provider 的一份參考；失敗時連同主機提供者一起釋放後重新擲出
        const auto node_from=[&](std::uint64_t provider)->service_callback::Task<std::uint64_t>{
            std::vector<std::uint64_t> providers{provider};std::uint64_t window=0;int fault=0;
            try{
                store(hslot,0);
                if(!failed(co_await service_callback::call(method(provider,6),{provider,hslot}))){
                    if(const auto host=load(hslot)){providers.push_back(host);window=co_await window_of(host);}
                }
                if(!window)window=co_await window_of(provider);
            }catch(const MemoryFault&){fault=1;}
            std::uint64_t node=0;
            if(!fault){try{node=make_node(providers,window);}catch(const std::bad_alloc&){fault=2;}}
            if(fault){(void)co_await release_all(providers);if(fault==2)throw std::bad_alloc{};throw std::invalid_argument("UIA 提供者");}
            co_return node;};
        // IAccessible 轉接提供者：IRawElementProviderSimple 與 ILegacyIAccessibleProvider 兩個介面指標，持有 IAccessible 的一份參考
        const auto make_msaa=[&](std::uint64_t accessible,std::uint32_t child,std::uint64_t window,std::int8_t root)->service_callback::Task<std::uint64_t>{
            const auto add_ref=method(accessible,1);
            auto& b=*accessible_;if(b.uia_msaa.size()>=65536)throw std::bad_alloc{};
            const auto table_for=[&](std::span<const WindowsServiceDescriptor> entries,std::uint64_t& table){
                if(table)return;const auto at=runtime_allocate(m,{},entries.size()*size);if(!at)throw std::bad_alloc{};
                for(std::size_t i=0;i<entries.size();++i)store(at+i*size,resolve(entries[i].family,entries[i].symbol).value);table=at;};
            table_for(uia_msaa_methods,b.uia_msaa_table);table_for(uia_legacy_methods,b.uia_legacy_table);
            const auto at=allocate_heap(m,2*size);if(!at)throw std::bad_alloc{};
            store(at,b.uia_msaa_table);store(at+size,b.uia_legacy_table);
            b.uia_msaa.emplace(at,AccessibleState::UiaMsaa{accessible,window,child,1,root});
            (void)co_await service_callback::call(add_ref,{accessible});
            co_return at;};
        // 視窗回應 WM_GETOBJECT(UiaRootObjectId) 的結果：UIA 伺服器端提供者，或 LresultFromObject 交出的 IAccessible（各一份參考）
        struct Server {std::uint64_t provider{},accessible{};};
        const auto server_provider=[&](std::uint64_t window)->service_callback::Task<Server>{
            Server out;
            auto token=co_await service_callback::call_value(entry("user32.dll","SendMessageW"),{window,0x3d,0,x86_?UINT64_C(0xffffffe7):~UINT64_C(24)});
            if(x86_)token&=UINT32_MAX;if(!token)co_return out;
            for(const auto& [candidate,info]:accessible_->uia_providers)if(info.token==token && info.window==window){out.provider=candidate;break;}
            if(out.provider){(void)co_await service_callback::call(method(out.provider,1),{out.provider});co_return out;}
            std::uint64_t wparam=0;
            {const auto found=accessible_->transfers.find(token);if(found==accessible_->transfers.end())co_return out;wparam=found->second.wparam;}
            m.write(GuestAddress{qiid},accessible_iid);store(hslot,0);
            if(!failed(co_await service_callback::call(entry("oleacc.dll","ObjectFromLresult"),{token,qiid,wparam,hslot})))out.accessible=load(hslot);
            co_return out;};
        const auto hwnd_providers=[&](std::uint64_t window)->service_callback::Task<std::vector<std::uint64_t>>{
            std::vector<std::uint64_t> providers;std::uint64_t array=0,accessible=0;int fault=0;const bool desktop=window==gui_.desktop;
            try{
                Server server;if(!desktop)server=co_await server_provider(window);
                accessible=server.accessible;if(server.provider)providers.push_back(server.provider);
                if(const auto callback=accessible_->uia_provider_callback){
                    // UiaProviderCallback(hwnd, ProviderType)：SAFEARRAY(VT_UNKNOWN)；各元素以 QueryInterface 取得自己的參考，陣列由本端銷毀。
                    // 順序：主提供者（沒有伺服器端提供者時為 Proxy）→ NonClientArea → BaseHwnd。
                    for(const std::uint64_t type:{UINT64_C(1),UINT64_C(2),UINT64_C(0)}){
                        if(type==1 && server.provider)continue;
                        array=co_await service_callback::call_value(callback,{window,type});if(x86_)array&=UINT32_MAX;if(!array)continue;
                        if(const auto items=vector_of(array,size)){
                            for(std::uint32_t i=0;i<items->count;++i){
                                const auto unknown=load(items->data+static_cast<std::uint64_t>(i)*size);if(!unknown)continue;
                                if(const auto provider=co_await query(unknown,uia_simple_iid))providers.push_back(provider);
                            }
                        }
                        const auto finished=array;array=0;(void)co_await destroy_array(finished);
                    }
                }else{
                    if(!server.provider && !desktop){
                        // MSAA 代理：伺服器交出的 IAccessible，否則 OBJID_CLIENT 的 IAccessible（都是視窗的根物件）
                        if(!accessible){
                            m.write(GuestAddress{qiid},accessible_iid);store(slot,0);
                            if(!failed(co_await service_callback::call(entry("oleacc.dll","AccessibleObjectFromWindow"),{window,0xfffffffcU,qiid,slot})))accessible=load(slot);
                        }
                        if(accessible)providers.push_back(co_await make_msaa(accessible,0,window,1));
                    }
                    store(slot,0);
                    if(!failed(co_await service_callback::call(entry("uiautomationcore.dll","UiaHostProviderFromHwnd"),{window,slot})) && load(slot))providers.push_back(load(slot));
                }
            }catch(const MemoryFault&){fault=1;}
            catch(const std::bad_alloc&){fault=2;}
            if(accessible){try{(void)co_await release(accessible);}catch(const MemoryFault&){}}
            if(fault){
                if(array){try{(void)co_await destroy_array(array);}catch(const MemoryFault&){}}
                (void)co_await release_all(providers);
                if(fault==2)throw std::bad_alloc{};throw std::invalid_argument("UIA 提供者");
            }
            co_return providers;};
        const auto hwnd_node=[&](std::uint64_t window)->service_callback::Task<std::uint64_t>{
            auto providers=co_await hwnd_providers(window);
            if(providers.empty())co_return 0;
            std::uint64_t node=0;bool out_of_memory=false;
            try{node=make_node(providers,window);}catch(const std::bad_alloc&){out_of_memory=true;}
            if(out_of_memory){(void)co_await release_all(providers);throw std::bad_alloc{};}
            co_return node;};
        // 片段根（get_FragmentRoot，片段 vtable 槽 8）的主機視窗：根的 get_HostRawElementProvider 之 NativeWindowHandle，沒有主機時取根自己的
        const auto fragment_window=[&](std::uint64_t fragment)->service_callback::Task<std::uint64_t>{
            std::uint64_t root=0,simple=0,host=0,window=0;
            try{
                store(hslot,0);
                if(!failed(co_await service_callback::call(method(fragment,8),{fragment,hslot})))root=load(hslot);
                if(root)simple=co_await query(root,uia_simple_iid);
                if(simple){
                    store(hslot,0);
                    if(!failed(co_await service_callback::call(method(simple,6),{simple,hslot})))host=load(hslot);
                    if(host)window=co_await window_of(host);
                    if(!window)window=co_await window_of(simple);
                }
            }catch(const MemoryFault&){window=0;}
            for(const auto object:{host,simple,root})if(object){try{(void)co_await release(object);}catch(const MemoryFault&){}}
            co_return window;};
        // RuntimeId：主提供者為片段時的 GetRuntimeId（UiaAppendRuntimeId 開頭換成片段根視窗前綴）或視窗的 [42, HWND]；沒有時為空
        const auto runtime_id=[&](std::uint64_t node)->service_callback::Task<std::vector<std::int32_t>>{
            std::vector<std::int32_t> ids;std::uint64_t window=0,main=0;
            {auto& b=*accessible_;const auto found=b.uia_nodes.find(node);if(found==b.uia_nodes.end())co_return ids;
             window=found->second.window;main=found->second.providers.empty()?0:found->second.providers.front();}
            if(main){
                std::uint64_t fragment=0,array=0;bool fault=false;
                try{
                    fragment=co_await query(main,fragment_iid);
                    if(fragment){
                        store(hslot,0);const auto hr=co_await service_callback::call(method(fragment,4),{fragment,hslot});array=failed(hr)?0:load(hslot);
                        if(array)if(const auto items=vector_of(array,4))
                            for(std::uint32_t i=0;i<items->count;++i)ids.push_back(static_cast<std::int32_t>(m.load(GuestAddress{items->data+4ULL*i},32)));
                        if(!ids.empty() && ids.front()==3){
                            auto prefix=co_await fragment_window(fragment);if(!prefix)prefix=window;
                            if(prefix){ids.front()=static_cast<std::int32_t>(static_cast<std::uint32_t>(prefix));ids.insert(ids.begin(),42);}
                            else{ids.clear();window=0;}
                        }
                    }
                }catch(const MemoryFault&){fault=true;ids.clear();}
                if(array){try{(void)co_await destroy_array(array);}catch(const MemoryFault&){}}
                if(fragment){try{(void)co_await release(fragment);}catch(const MemoryFault&){}}
                if(fault)throw std::invalid_argument("UIA RuntimeId");
                if(!ids.empty())co_return ids;
            }
            if(window)ids={42,static_cast<std::int32_t>(static_cast<std::uint32_t>(window))};
            co_return ids;};
        const auto int_array=[&](const std::vector<std::int32_t>& ids)->std::uint64_t{
            const auto made=new_vector(3,static_cast<std::uint32_t>(ids.size()),4);const auto data=array_data(made.data);
            for(std::size_t i=0;i<ids.size();++i)m.store(GuestAddress{data+4*i},32,static_cast<std::uint32_t>(ids[i]));return made.data;};
        // 提供者傳回的元素（IRawElementProviderSimple）換成節點；保留值與節點不變
        const auto element_of=[&](std::uint64_t unknown)->service_callback::Task<std::uint64_t>{
            {auto& b=*accessible_;if(!unknown || unknown==b.uia_reserved[0] || unknown==b.uia_reserved[1] || b.uia_nodes.contains(unknown))co_return unknown;}
            const auto provider=co_await query(unknown,uia_simple_iid);if(!provider)co_return unknown;
            const auto node=co_await node_from(provider);(void)co_await release(unknown);co_return node;};
        const auto convert=[&](std::uint64_t at)->service_callback::Task<std::uint32_t>{
            const auto type=m.load(GuestAddress{at},16);
            if(type==13)store(at+8,co_await element_of(load(at+8)));
            else if(type==(0x2000U|13U)){
                if(const auto items=vector_of(load(at+8),size))
                    for(std::uint32_t i=0;i<items->count;++i){const auto item=items->data+static_cast<std::uint64_t>(i)*size;store(item,co_await element_of(load(item)));}
            }
            co_return 0;};
        // pvalue 的提供者值轉換後交給呼叫端；轉換失敗時清除（已換成節點的元素由 VariantClear 經節點的 Release 釋放），out 保持 VT_EMPTY
        const auto deliver=[&](std::uint64_t out)->service_callback::Task<std::uint32_t>{
            int fault=0;
            try{(void)co_await convert(pvalue);}
            catch(const MemoryFault&){fault=1;}catch(const std::invalid_argument&){fault=1;}catch(const std::bad_alloc&){fault=2;}
            if(fault){(void)co_await clear(pvalue);co_return fault==2?e_memory:e_invalid;}
            std::vector<std::uint8_t> bytes(vsize);m.read(GuestAddress{pvalue},bytes);m.write(GuestAddress{out},bytes);
            m.fill(GuestAddress{pvalue},0,vsize);co_return 0;};
        // IAccessible 的 VARIANT 子項參數：x86 以 16 位元組值傳遞（四個堆疊格），x64 傳指向複本的指標
        const auto child_args=[&](std::uint32_t child){
            set_variant(child_value,3,child,32);
            if(x86_)return std::vector<std::uint64_t>{m.load(GuestAddress{child_value},32),m.load(GuestAddress{child_value+4},32),m.load(GuestAddress{child_value+8},32),m.load(GuestAddress{child_value+12},32)};
            return std::vector<std::uint64_t>{child_value};};
        const auto with_child=[&](std::uint64_t object,std::uint32_t child,std::vector<std::uint64_t> tail,bool child_first){
            std::vector<std::uint64_t> args{object};const auto variant=child_args(child);
            if(child_first){args.insert(args.end(),variant.begin(),variant.end());args.insert(args.end(),tail.begin(),tail.end());}
            else{args.insert(args.end(),tail.begin(),tail.end());args.insert(args.end(),variant.begin(),variant.end());}
            return args;};
        // 轉接提供者是否為所屬視窗 OBJID_CLIENT 的根物件（以 IUnknown 身分比對；結果快取在物件狀態）
        const auto msaa_root=[&](std::uint64_t object)->service_callback::Task<bool>{
            std::uint64_t accessible=0,window=0;
            {auto& b=*accessible_;const auto found=b.uia_msaa.find(object);if(found==b.uia_msaa.end())co_return false;
             if(found->second.root>=0)co_return found->second.root==1;accessible=found->second.accessible;window=found->second.window;}
            std::uint64_t root=0,mine=0,theirs=0;bool same=false;
            try{
                m.write(GuestAddress{qiid},accessible_iid);store(hslot,0);
                if(!failed(co_await service_callback::call(entry("oleacc.dll","AccessibleObjectFromWindow"),{window,0xfffffffcU,qiid,hslot})))root=load(hslot);
                if(root){mine=co_await query(accessible,unknown_iid);theirs=co_await query(root,unknown_iid);same=mine && mine==theirs;}
            }catch(const MemoryFault&){same=false;}
            for(const auto value:{mine,theirs,root})if(value){try{(void)co_await release(value);}catch(const MemoryFault&){}}
            {auto& b=*accessible_;if(const auto found=b.uia_msaa.find(object);found!=b.uia_msaa.end())found->second.root=same?1:0;}
            co_return same;};

        // ---- 條件、原始樹導覽與快取（UiaGetUpdatedCache／UiaNavigate／UiaFind／UiaNodeFromFocus）----
        constexpr Guid fragment_root_iid{0xa5,0xe2,0x0c,0x62,0x8f,0xab,0xa9,0x40,0x86,0xcb,0xde,0x3c,0x75,0x59,0x9b,0x58};
        const auto address_mask=x86_?UINT64_C(0xffffffff):~UINT64_C(0);
        std::uint32_t budget=262144; // 一次呼叫最多建立的原始子項節點數（防止提供者的循環或過大的樹）
        const auto known_id=[](std::uint32_t type,std::int32_t id){
            return std::any_of(uia_ids::table.begin(),uia_ids::table.end(),[&](const auto& item){return item.type==type && item.id==id;});};
        const auto drop=[&](std::uint64_t object)->service_callback::Task<std::uint32_t>{
            if(object){try{(void)co_await release(object);}catch(const MemoryFault&){}}co_return 0;};
        const auto drop_all=[&](std::vector<std::uint64_t>& objects)->service_callback::Task<std::uint32_t>{
            for(auto& object:objects){const auto value=object;object=0;(void)co_await drop(value);}co_return 0;};
        // 模式提供者（GetPatternProvider，提供者 vtable 槽 4）：依序取第一個非 NULL；iid 不為 NULL 時另以 QueryInterface 取模式介面（一份參考）
        const auto pattern_of=[&](const std::vector<std::uint64_t>& providers,std::int32_t pattern,const Guid* iid)->service_callback::Task<std::uint64_t>{
            for(const auto provider:providers){
                store(hslot,0);
                if(failed(co_await service_callback::call(method(provider,4),{provider,static_cast<std::uint32_t>(pattern),hslot})))continue;
                const auto unknown=load(hslot);if(!unknown)continue;
                if(!iid)co_return unknown;
                const auto object=co_await query(unknown,*iid);(void)co_await release(unknown);
                if(object)co_return object;
            }
            co_return 0;};
        // 節點的屬性值寫入 out（呼叫端先清為 VT_EMPTY）並傳回 HRESULT：依序詢問提供者，第一個不是 VT_EMPTY 的值即結果（規則見檔頭）
        const auto property_value=[&](std::uint64_t node,std::int32_t property,std::uint64_t out)->service_callback::Task<std::uint32_t>{
            std::vector<std::uint64_t> providers;
            {const auto found=accessible_->uia_nodes.find(node);if(found==accessible_->uia_nodes.end())co_return e_invalid;providers=found->second.providers;}
            if(property==30000){ // UIA_RuntimeIdPropertyId
                const auto ids=co_await runtime_id(node);
                if(!ids.empty()){set_variant(out,0x2003,int_array(ids),width);co_return 0;}
            }else if(property==30001){ // UIA_BoundingRectanglePropertyId：第一個非空的片段 UiaRect｛left, top, width, height｝
                for(const auto provider:providers){
                    const auto fragment=co_await query(provider,fragment_iid);if(!fragment)continue;
                    m.fill(GuestAddress{box},0,32);std::uint32_t hr=0;bool fault=false;
                    try{hr=static_cast<std::uint32_t>(co_await service_callback::call(method(fragment,5),{fragment,box}));}catch(const MemoryFault&){fault=true;}
                    (void)co_await release(fragment);
                    if(fault)co_return e_invalid;if(failed(hr))co_return hr;
                    double values[4]{};for(unsigned i=0;i<4;++i)values[i]=std::bit_cast<double>(m.load(GuestAddress{box+8ULL*i},64));
                    if(values[2]!=0.0 || values[3]!=0.0){set_variant(out,0x2005,rect_array(values[0],values[1],values[2],values[3]),width);co_return 0;}
                }
            }
            for(const auto provider:providers){
                m.fill(GuestAddress{pvalue},0,vsize);
                const auto hr=co_await service_callback::call(method(provider,5),{provider,static_cast<std::uint32_t>(property),pvalue});
                if(failed(hr)){(void)co_await clear(pvalue);co_return hr;}
                if(!m.load(GuestAddress{pvalue},16))continue;
                co_return co_await deliver(out);
            }
            // 提供者都沒有值：模式可用性與模式屬性改由模式提供者判斷與讀取
            if(const auto available=std::find_if(std::begin(uia_pattern_availability),std::end(uia_pattern_availability),[&](const auto& item){return item.first==property;});
               available!=std::end(uia_pattern_availability)){
                const auto object=co_await pattern_of(providers,available->second,nullptr);if(object)(void)co_await release(object);
                set_variant(out,11,object?0xffffU:0U,16);co_return 0;
            }
            const auto pattern_property=std::find_if(std::begin(uia_pattern_properties),std::end(uia_pattern_properties),[&](const auto& item){return item.property==property;});
            const auto pattern_iface=pattern_property==std::end(uia_pattern_properties)?std::end(uia_pattern_interfaces):
                std::find_if(std::begin(uia_pattern_interfaces),std::end(uia_pattern_interfaces),[&](const auto& item){return item.pattern==pattern_property->pattern;});
            if(pattern_iface!=std::end(uia_pattern_interfaces)){
                if(const auto object=co_await pattern_of(providers,pattern_property->pattern,&pattern_iface->iid)){
                    m.fill(GuestAddress{box},0,32);std::uint32_t hr=0;bool fault=false;
                    try{hr=static_cast<std::uint32_t>(co_await service_callback::call(method(object,pattern_property->slot),{object,box}));}catch(const MemoryFault&){fault=true;}
                    (void)co_await release(object);
                    if(fault)co_return e_invalid;if(failed(hr))co_return hr;
                    m.fill(GuestAddress{pvalue},0,vsize);const auto pointer=load(box);
                    switch(pattern_property->kind){
                    case UiaValueKind::Double:set_variant(pvalue,5,m.load(GuestAddress{box},64),64);break;
                    case UiaValueKind::Bool:set_variant(pvalue,11,m.load(GuestAddress{box},32)?0xffffU:0U,16);break;
                    case UiaValueKind::Int:set_variant(pvalue,3,m.load(GuestAddress{box},32),32);break;
                    case UiaValueKind::Text:set_variant(pvalue,8,pointer,width);break;
                    case UiaValueKind::Element:if(pointer)set_variant(pvalue,13,pointer,width);break;
                    case UiaValueKind::Elements:if(pointer)set_variant(pvalue,0x200d,pointer,width);break;
                    case UiaValueKind::Ints:if(pointer)set_variant(pvalue,0x2003,pointer,width);break;
                    case UiaValueKind::Texts:if(pointer)set_variant(pvalue,0x2008,pointer,width);break;
                    }
                    if(!m.load(GuestAddress{pvalue},16))co_return 0;
                    co_return co_await deliver(out);
                }
            }
            store(slot,0);
            if(failed(static_cast<std::uint32_t>(nested_service(s,m,"uiautomationcore.dll","UiaGetReservedNotSupportedValue",{slot}))))co_return e_memory;
            set_variant(out,13,load(slot),width);co_return 0;
        };
        // VARIANT 的主機端複本；type 0xffff 表示取不到值（不與任何條件相等）
        using Value=AccessibleState::UiaValue;
        const auto read_text=[&](std::uint64_t at){
            std::u16string text;if(!at)return text;
            const auto length=static_cast<std::uint32_t>(m.load(GuestAddress{at-4},32));if(length>(1U<<21))throw std::invalid_argument("BSTR");
            std::vector<std::uint8_t> raw(length&~1U);if(!raw.empty())m.read(GuestAddress{at},raw);
            text.resize(raw.size()/2);
            for(std::size_t i=0;i<text.size();++i)text[i]=static_cast<char16_t>(raw[2*i]|(raw[2*i+1]<<8));
            return text;};
        const auto read_value=[&](std::uint64_t at){
            Value value;value.type=static_cast<std::uint16_t>(m.load(GuestAddress{at},16));const auto payload=at+8;
            switch(value.type){
            case 2:value.integer=static_cast<std::int16_t>(m.load(GuestAddress{payload},16));break;          // VT_I2
            case 3:case 22:value.integer=static_cast<std::int32_t>(m.load(GuestAddress{payload},32));break;  // VT_I4／VT_INT
            case 11:value.integer=m.load(GuestAddress{payload},16)?1:0;break;                               // VT_BOOL
            case 5:value.real=std::bit_cast<double>(m.load(GuestAddress{payload},64));break;                 // VT_R8
            case 8:value.text=read_text(load(payload));break;                                               // VT_BSTR
            case 9:case 13:value.pointer=load(payload);break;                                               // VT_DISPATCH／VT_UNKNOWN
            case 0x2003:
                if(const auto items=vector_of(load(payload),4))
                    for(std::uint32_t i=0;i<items->count;++i)value.integers.push_back(static_cast<std::int32_t>(m.load(GuestAddress{items->data+4ULL*i},32)));
                break;
            case 0x2005:
                if(const auto items=vector_of(load(payload),8))
                    for(std::uint32_t i=0;i<items->count;++i)value.reals.push_back(std::bit_cast<double>(m.load(GuestAddress{items->data+8ULL*i},64)));
                break;
            default:break;
            }
            return value;};
        // UiaCondition 解析成主機端的樹（索引 0 為根；空表示沒有條件，一律符合）。
        // 版面：UiaPropertyCondition｛ConditionType, PropertyId, VARIANT Value（+8）, Flags（x86 +24、x64 +32）｝、
        // UiaAndOrCondition｛ConditionType, ppConditions（+指標寬）, cConditions（+2×指標寬）｝、UiaNotCondition｛ConditionType, pConditions｝。
        using Condition=AccessibleState::UiaCondition;
        using Conditions=std::vector<Condition>;
        const auto parse_condition=[&](std::uint64_t root,Conditions& out)->bool{
            out.clear();if(!root)return true;
            const auto parse=[&](auto&& self,std::uint64_t at,unsigned depth)->std::optional<std::size_t>{
                if(!at || depth>64 || out.size()>=4096)return std::nullopt;
                const auto type=static_cast<std::uint32_t>(m.load(GuestAddress{at},32));if(type>5)return std::nullopt;
                const auto index=out.size();out.push_back({});out[index].type=type;
                if(type==2){
                    const auto property=static_cast<std::int32_t>(m.load(GuestAddress{at+4},32));
                    const auto flags=static_cast<std::uint32_t>(m.load(GuestAddress{at+(x86_?24U:32U)},32));
                    if(!known_id(0,property) || (flags&~3U))return std::nullopt;
                    auto value=read_value(at+8);
                    out[index].property=property;out[index].flags=flags;out[index].value=std::move(value);
                }else if(type==3 || type==4){
                    const auto list=load(at+size);const auto count=static_cast<std::int32_t>(m.load(GuestAddress{at+2*size},32));
                    if(count<0 || count>4096 || (count && !list))return std::nullopt;
                    for(std::int32_t i=0;i<count;++i){
                        const auto child=self(self,load(list+static_cast<std::uint64_t>(i)*size),depth+1);if(!child)return std::nullopt;
                        out[index].children.push_back(*child);
                    }
                }else if(type==5){
                    const auto child=self(self,load(at+size),depth+1);if(!child)return std::nullopt;out[index].children.push_back(*child);
                }
                return index;};
            try{return parse(parse,root,0).has_value();}catch(const std::invalid_argument&){return false;}};
        const auto value_equal=[](const Value& actual,const Condition& condition){
            const auto& wanted=condition.value;const auto integral=[](std::uint16_t type){return type==2 || type==3 || type==22;};
            if(actual.type!=wanted.type && !(integral(actual.type) && integral(wanted.type)))return false;
            switch(wanted.type){
            case 0:return true;
            case 2:case 3:case 11:case 22:return actual.integer==wanted.integer;
            case 5:return actual.real==wanted.real;
            case 8:{
                // PropertyConditionFlags：IgnoreCase 1、MatchSubstring 2
                auto have=actual.text,want=wanted.text;
                if(condition.flags&1U){for(auto& unit:have)unit=unicode_case_unit(unit,true);for(auto& unit:want)unit=unicode_case_unit(unit,true);}
                return (condition.flags&2U)?have.find(want)!=std::u16string::npos:have==want;
            }
            case 9:case 13:return actual.pointer==wanted.pointer;
            case 0x2003:return actual.integers==wanted.integers;
            case 0x2005:return actual.reals==wanted.reals;
            default:return false;
            }};
        // 節點是否符合條件：先取得條件用到的屬性值，再同步求值
        const auto matches=[&](std::uint64_t node,const Conditions& condition)->service_callback::Task<bool>{
            if(condition.empty())co_return true;
            std::map<std::int32_t,Value> values;
            for(const auto& item:condition){
                if(item.type!=2 || values.contains(item.property))continue;
                m.fill(GuestAddress{cvalue},0,vsize);
                const auto hr=co_await property_value(node,item.property,cvalue);
                Value value;value.type=0xffff;
                if(!failed(hr)){try{value=read_value(cvalue);}catch(const MemoryFault&){value.type=0xffff;}catch(const std::invalid_argument&){value.type=0xffff;}}
                (void)co_await clear(cvalue);
                values.emplace(item.property,std::move(value));
            }
            const auto check=[&](auto&& self,std::size_t index)->bool{
                const auto& item=condition[index];
                switch(item.type){
                case 0:return true;
                case 1:return false;
                case 2:return value_equal(values.at(item.property),item);
                case 3:return std::all_of(item.children.begin(),item.children.end(),[&](std::size_t child){return self(self,child);});
                case 4:return std::any_of(item.children.begin(),item.children.end(),[&](std::size_t child){return self(self,child);});
                default:return !self(self,item.children.front());
                }};
            co_return check(check,0);};
        // 快取要求（UiaCacheRequest）：pViewCondition、Scope（x86 +4、x64 +8）、pProperties／cProperties、pPatterns／cPatterns、
        // automationElementMode（x86 +24、x64 +44）；屬性與模式識別碼須是 UiaLookupId 的表中的值
        using Request=AccessibleState::UiaRequest;
        const auto read_ids=[&](std::uint64_t list,std::int32_t count,std::uint32_t type,std::vector<std::int32_t>& out){
            if(count<0 || count>4096 || (count && !list))return false;
            for(std::int32_t i=0;i<count;++i){
                const auto id=static_cast<std::int32_t>(m.load(GuestAddress{list+4ULL*static_cast<std::uint64_t>(i)},32));
                if(!known_id(type,id))return false;out.push_back(id);
            }
            return true;};
        const auto read_request=[&](std::uint64_t at)->std::optional<Request>{
            Request out;out.view=load(at);out.scope=static_cast<std::uint32_t>(m.load(GuestAddress{at+size},32));
            out.mode=static_cast<std::uint32_t>(m.load(GuestAddress{at+(x86_?24U:44U)},32));
            // TreeScope：Element 1、Children 2、Descendants 4；快取不支援 Parent 8／Ancestors 16
            if(!out.scope || (out.scope&~7U) || out.mode>1)return std::nullopt;
            if(!read_ids(load(at+2*size),static_cast<std::int32_t>(m.load(GuestAddress{at+3*size},32)),0,out.properties) ||
               !read_ids(load(at+4*size),static_cast<std::int32_t>(m.load(GuestAddress{at+5*size},32)),1,out.patterns))return std::nullopt;
            return out;};
        // 節點快照：提供者（節點持有參考）與所在視窗
        struct NodeView {std::vector<std::uint64_t> providers;std::uint64_t window{};};
        const auto view_of=[&](std::uint64_t node)->std::optional<NodeView>{
            const auto found=accessible_->uia_nodes.find(node);if(found==accessible_->uia_nodes.end())return std::nullopt;
            return NodeView{found->second.providers,found->second.window};};
        // 第一個支援 IRawElementProviderFragment 的提供者（一份參考）
        const auto fragment_of=[&](const std::vector<std::uint64_t>& providers)->service_callback::Task<std::uint64_t>{
            for(const auto provider:providers){
                std::uint64_t fragment=0;try{fragment=co_await query(provider,fragment_iid);}catch(const MemoryFault&){fragment=0;}
                if(fragment)co_return fragment;
            }
            co_return 0;};
        // IRawElementProviderFragment::Navigate（槽 3：Parent 0、NextSibling 1、PreviousSibling 2、FirstChild 3、LastChild 4）
        // 的結果轉成 IRawElementProviderSimple（一份參考）
        const auto navigate=[&](std::uint64_t fragment,std::uint32_t direction)->service_callback::Task<std::uint64_t>{
            std::uint64_t target=0,simple=0;
            try{
                store(hslot,0);
                if(!failed(co_await service_callback::call(method(fragment,3),{fragment,direction,hslot})))target=load(hslot);
                if(target)simple=co_await query(target,uia_simple_iid);
            }catch(const MemoryFault&){simple=0;}
            (void)co_await drop(target);co_return simple;};
        // 可見的子視窗（桌面為同一桌面物件的頂層視窗），依 Z 順序
        const auto child_windows=[&](std::uint64_t window){
            std::vector<std::uint64_t> out;std::set<std::uint64_t> seen;const auto parent=window==gui_.desktop?0:window;
            auto order=gui_.z_order;for(const auto& [handle,item]:gui_.windows){(void)item;order.push_back(handle);}
            for(const auto handle:order){
                const auto found=gui_.windows.find(handle);
                if(found==gui_.windows.end() || handle==gui_.desktop || found->second.parent!=parent || !(found->second.style&0x10000000U) || !seen.insert(handle).second)continue;
                if(!parent && found->second.desktop_object!=thread_desktop_object(threads_.current))continue;
                out.push_back(handle);
            }
            return out;};
        // 原始子項（各一份節點參考）：第一個片段提供者的子項，再加上節點視窗中尚未由片段子項代表的可見子視窗；最多 4096 個。
        // reverse 時從尾端收集（Navigate(LastChild)→PreviousSibling，倒序的子視窗排在前面），超過上限時截掉的是原始順序的前端，
        // LastChild 與往前導覽因此取得真正的最後幾項
        const auto children_of=[&](std::uint64_t node,bool reverse)->service_callback::Task<std::vector<std::uint64_t>>{
            std::vector<std::uint64_t> out,windows;const auto view=view_of(node);if(!view)co_return out;
            std::uint64_t current=0;int fault=0;
            try{
                if(const auto fragment=co_await fragment_of(view->providers)){
                    current=co_await navigate(fragment,reverse?4U:3U);(void)co_await drop(fragment);
                    while(current && out.size()<4096 && budget){
                        --budget;std::uint64_t next=0;
                        if(const auto sibling=co_await query(current,fragment_iid)){next=co_await navigate(sibling,reverse?2U:1U);(void)co_await drop(sibling);}
                        const auto provider=current;current=next;
                        out.push_back(co_await node_from(provider)); // node_from 接手 provider 的參考
                    }
                }
                if(view->window){
                    std::set<std::uint64_t> claimed;
                    for(const auto child:out)
                        if(const auto found=accessible_->uia_nodes.find(child);found!=accessible_->uia_nodes.end() && found->second.window)claimed.insert(found->second.window);
                    auto handles=child_windows(view->window);if(reverse)std::reverse(handles.begin(),handles.end());
                    for(const auto handle:handles){
                        if(windows.size()>=4096 || !budget)break;
                        if(claimed.contains(handle))continue;
                        --budget;if(const auto child=co_await hwnd_node(handle))windows.push_back(child);
                    }
                }
            }catch(const MemoryFault&){fault=1;}catch(const std::invalid_argument&){fault=1;}catch(const std::bad_alloc&){fault=2;}
            (void)co_await drop(current);
            if(fault){(void)co_await drop_all(out);(void)co_await drop_all(windows);if(fault==2)throw std::bad_alloc{};throw std::invalid_argument("UIA 子項");}
            // 正向：片段子項在前、子視窗在後；反向：倒序的子視窗在前。合併後超過 4096 個時釋放排在後面的項目
            if(reverse)out.insert(out.begin(),windows.begin(),windows.end());else out.insert(out.end(),windows.begin(),windows.end());
            if(out.size()>4096){std::vector<std::uint64_t> excess(out.begin()+4096,out.end());out.resize(4096);(void)co_await drop_all(excess);}
            co_return out;};
        // 原始父項（一份節點參考；桌面沒有父項）：片段的 Navigate(Parent)；片段根與非片段元素改用父視窗，頂層視窗與沒有視窗的片段根的父項為桌面
        const auto parent_of=[&](std::uint64_t node)->service_callback::Task<std::uint64_t>{
            const auto view=view_of(node);if(!view)co_return 0;
            if(const auto fragment=co_await fragment_of(view->providers)){
                const auto up=co_await navigate(fragment,0);(void)co_await drop(fragment);
                if(up)co_return co_await node_from(up);
            }
            if(view->window==gui_.desktop)co_return 0;
            auto parent=gui_.desktop;
            if(const auto found=gui_.windows.find(view->window);found!=gui_.windows.end() && found->second.parent && gui_.windows.contains(found->second.parent))
                parent=found->second.parent;
            co_return co_await hwnd_node(parent);};
        // 同一元素：視窗節點比對視窗；其餘比對執行階段 ID，都沒有 ID 時比對主提供者的 IUnknown 身分
        const auto same_node=[&](std::uint64_t a,std::uint64_t b)->service_callback::Task<bool>{
            if(a==b)co_return true;
            const auto left=view_of(a),right=view_of(b);if(!left || !right)co_return false;
            if(left->window || right->window)co_return left->window==right->window;
            const auto first=co_await runtime_id(a),second=co_await runtime_id(b);
            if(!first.empty() || !second.empty())co_return first==second;
            if(left->providers.empty() || right->providers.empty())co_return false;
            std::uint64_t one=0,two=0;bool same=false;
            try{one=co_await query(left->providers.front(),unknown_iid);two=co_await query(right->providers.front(),unknown_iid);same=one && one==two;}
            catch(const MemoryFault&){same=false;}
            (void)co_await drop(one);(void)co_await drop(two);co_return same;};
        // 原始的下一個／上一個兄弟（一份節點參考）：片段導覽；片段沒有結果時在父項的原始子項中定位後取相鄰項。先找從前進方向尾端收集的清單
        // （片段導覽傳回 NULL 的端點與子視窗都在這一端），相鄰項是清單中的前一項；找不到再找另一方向的清單（相鄰項是後一項）。
        // 每次呼叫扣 budget：提供者的兄弟導覽成環（A→B→A）時，walk 的同層走訪也會結束
        const auto sibling_of=[&](std::uint64_t node,bool next)->service_callback::Task<std::uint64_t>{
            if(!budget)co_return 0;
            --budget;
            const auto view=view_of(node);if(!view)co_return 0;
            if(const auto fragment=co_await fragment_of(view->providers)){
                const auto found=co_await navigate(fragment,next?1U:2U);(void)co_await drop(fragment);
                if(found)co_return co_await node_from(found);
            }
            const auto parent=co_await parent_of(node);if(!parent)co_return 0;
            std::vector<std::uint64_t> siblings;std::uint64_t result=0;int fault=0;
            try{
                bool located=false;
                for(unsigned pass=0;pass<2 && !located;++pass){
                    siblings=co_await children_of(parent,pass==0?next:!next);
                    for(std::size_t i=0;i<siblings.size();++i){
                        if(!co_await same_node(siblings[i],node))continue;
                        located=true;
                        const auto target=pass==0?i-1:i+1; // i 為 0 時減 1 會繞成極大值，不會小於 size
                        if(target<siblings.size()){result=siblings[target];siblings[target]=0;}
                        break;
                    }
                    (void)co_await drop_all(siblings);
                }
            }catch(const MemoryFault&){fault=1;}catch(const std::invalid_argument&){fault=1;}catch(const std::bad_alloc&){fault=2;}
            (void)co_await drop_all(siblings);(void)co_await drop(parent);
            if(fault){(void)co_await drop(result);if(fault==2)throw std::bad_alloc{};throw std::invalid_argument("UIA 兄弟");}
            co_return result;};
        // 視圖子項（各一份參考）：原始子項不符合條件時以它的子項遞補（TreeWalker 語義），reverse 時由後往前；最多 4096 個、遞補 32 層
        const auto view_children=[&](std::uint64_t node,const Conditions& view,bool reverse)->service_callback::Task<std::vector<std::uint64_t>>{
            std::vector<std::uint64_t> out;std::vector<std::pair<std::uint64_t,unsigned>> work;std::uint64_t pending=0;int fault=0;
            try{
                auto first=co_await children_of(node,reverse);
                for(auto it=first.rbegin();it!=first.rend();++it)work.push_back({*it,0U});
                while(!work.empty()){
                    pending=work.back().first;const auto depth=work.back().second;work.pop_back();
                    if(out.size()<4096 && co_await matches(pending,view)){out.push_back(pending);pending=0;continue;}
                    std::vector<std::uint64_t> inner;
                    if(out.size()<4096 && depth<32)inner=co_await children_of(pending,reverse);
                    (void)co_await drop(pending);pending=0;
                    for(auto it=inner.rbegin();it!=inner.rend();++it)work.push_back({*it,depth+1});
                }
            }catch(const MemoryFault&){fault=1;}catch(const std::invalid_argument&){fault=1;}catch(const std::bad_alloc&){fault=2;}
            if(fault){
                (void)co_await drop(pending);for(auto& item:work)(void)co_await drop(item.first);(void)co_await drop_all(out);
                if(fault==2)throw std::bad_alloc{};throw std::invalid_argument("UIA 視圖");
            }
            co_return out;};
        // 正規化（傳入一份參考，傳回一份參考或 0）：節點符合條件即為本身，否則取最近的符合祖先
        const auto normalize_node=[&](std::uint64_t node,const Conditions& condition)->service_callback::Task<std::uint64_t>{
            auto current=node;int fault=0;
            try{
                for(unsigned depth=0;current && depth<256;++depth){
                    if(co_await matches(current,condition))co_return current;
                    const auto parent=co_await parent_of(current);(void)co_await drop(current);current=parent;
                }
            }catch(const MemoryFault&){fault=1;}catch(const std::invalid_argument&){fault=1;}catch(const std::bad_alloc&){fault=2;}
            (void)co_await drop(current);
            if(fault==2)throw std::bad_alloc{};if(fault)throw std::invalid_argument("UIA 正規化");
            co_return 0;};
        // TreeWalker 導覽（傳回一份參考或 0；direction 已檢查為 0～4）
        const auto walk=[&](std::uint64_t node,std::uint32_t direction,const Conditions& condition)->service_callback::Task<std::uint64_t>{
            if(direction==0)co_return co_await normalize_node(co_await parent_of(node),condition);
            if(direction>=3){
                auto children=co_await view_children(node,condition,direction==4);
                std::uint64_t result=0;if(!children.empty()){result=children.front();children.front()=0;}
                (void)co_await drop_all(children);co_return result;
            }
            const bool next=direction==1;
            (void)co_await service_callback::call(method(node,1),{node});
            std::uint64_t current=node,candidate=0,result=0;int fault=0;
            try{
                for(unsigned level=0;current && level<256 && !result;++level){
                    candidate=co_await sibling_of(current,next);
                    while(candidate){
                        if(co_await matches(candidate,condition)){result=candidate;candidate=0;break;}
                        // 不符合的兄弟：它的第一個（往前時最後一個）視圖子項就是結果
                        auto inner=co_await view_children(candidate,condition,!next);
                        if(!inner.empty()){result=inner.front();inner.front()=0;}
                        (void)co_await drop_all(inner);
                        if(result)break;
                        const auto following=co_await sibling_of(candidate,next);(void)co_await drop(candidate);candidate=following;
                    }
                    if(result)break;
                    // 這一層沒有兄弟：父項不在視圖中（不符合條件）時，從父項繼續找它的兄弟
                    const auto parent=co_await parent_of(current);(void)co_await drop(current);current=parent;
                    if(!current || co_await matches(current,condition))break;
                }
            }catch(const MemoryFault&){fault=1;}catch(const std::invalid_argument&){fault=1;}catch(const std::bad_alloc&){fault=2;}
            (void)co_await drop(candidate);(void)co_await drop(current);
            if(fault){(void)co_await drop(result);if(fault==2)throw std::bad_alloc{};throw std::invalid_argument("UIA 導覽");}
            co_return result;};
        // 快取列（每列一份節點參考）、各根的起始列與樹狀字串（'P' 進入元素、')' 離開元素）
        struct Cache {std::vector<std::uint64_t> rows;std::vector<std::size_t> offsets;std::vector<std::u16string> trees;};
        // 收集根（呼叫端轉交一份參考）及其視圖子項（Children）／子孫（Descendants；深度上限 64、總列數 65536）
        const auto collect=[&](std::uint64_t root,const Request& request,const Conditions& view,Cache& cache)->service_callback::Task<std::uint32_t>{
            cache.rows.push_back(root);cache.offsets.push_back(cache.rows.size()-1);cache.trees.emplace_back(u"P");
            auto& tree=cache.trees.back();
            if(!(request.scope&6U)){tree+=u')';co_return 0;}
            const bool descendants=(request.scope&4U)!=0;
            std::vector<std::pair<std::vector<std::uint64_t>,std::size_t>> stack;int fault=0;
            try{
                stack.emplace_back(co_await view_children(root,view,false),std::size_t{0});
                while(!stack.empty()){
                    auto& top=stack.back();
                    if(top.second==top.first.size()){stack.pop_back();tree+=u')';continue;}
                    const auto child=top.first[top.second];top.first[top.second++]=0;
                    cache.rows.push_back(child);tree+=u'P';
                    if(descendants && stack.size()<64 && cache.rows.size()<65536){auto inner=co_await view_children(child,view,false);stack.emplace_back(std::move(inner),std::size_t{0});}
                    else tree+=u')';
                }
            }catch(const MemoryFault&){fault=1;}catch(const std::invalid_argument&){fault=1;}catch(const std::bad_alloc&){fault=2;}
            if(fault){for(auto& frame:stack)(void)co_await drop_all(frame.first);if(fault==2)throw std::bad_alloc{};throw std::invalid_argument("UIA 快取");}
            co_return 0;};
        // HUIAPATTERNOBJECT：IUnknown 物件（vtable 為 UiaPattern 的方法），接手模式提供者的一份參考
        const auto make_pattern=[&](std::uint64_t provider)->std::uint64_t{
            auto& b=*accessible_;if(b.uia_patterns.size()>=65536)throw std::bad_alloc{};
            if(!b.uia_pattern_table){
                const auto table=runtime_allocate(m,{},std::size(uia_pattern_methods)*size);if(!table)throw std::bad_alloc{};
                for(unsigned i=0;i<std::size(uia_pattern_methods);++i)store(table+i*size,resolve(uia_pattern_methods[i].family,uia_pattern_methods[i].symbol).value);
                b.uia_pattern_table=table;
            }
            const auto at=allocate_heap(m,size);if(!at)throw std::bad_alloc{};
            store(at,b.uia_pattern_table);b.uia_patterns.emplace(at,AccessibleState::UiaPattern{provider,1});return at;};
        const auto make_bstr=[&](const std::u16string& text)->std::uint64_t{
            const auto at=nested_service(s,m,"oleaut32.dll","SysAllocStringLen",{0,text.size()})&address_mask;if(!at)throw std::bad_alloc{};
            std::vector<std::uint8_t> bytes(text.size()*2);
            for(std::size_t i=0;i<text.size();++i){bytes[2*i]=static_cast<std::uint8_t>(text[i]);bytes[2*i+1]=static_cast<std::uint8_t>(text[i]>>8);}
            if(!bytes.empty())m.write(GuestAddress{at},bytes);
            return at;};
        // 快取陣列 SAFEARRAY(VT_VARIANT)，SafeArrayCreate 的維度依序為 [列, 欄]（下界皆 0）：元素 (r, c) 位於 pvData + (r + c×列數)×sizeof(VARIANT)
        // （第一個索引變化最快）。成功時 Full 模式把各列的節點參考移入欄 0（rows 對應項清為 0）；失敗時銷毀陣列。
        struct Written {std::uint64_t array{};std::uint32_t status{};};
        const auto write_rows=[&](const Request& request,std::vector<std::uint64_t>& rows)->service_callback::Task<Written>{
            Written out;const auto count=rows.size(),columns=1+request.properties.size()+request.patterns.size();
            m.store(GuestAddress{bounds},32,count);m.store(GuestAddress{bounds+4},32,0);m.store(GuestAddress{bounds+8},32,columns);m.store(GuestAddress{bounds+12},32,0);
            out.array=nested_service(s,m,"oleaut32.dll","SafeArrayCreate",{12,2,bounds})&address_mask;
            if(!out.array){out.status=e_memory;co_return out;}
            const auto data=array_data(out.array);
            const auto cell=[&](std::size_t row,std::size_t column){return data+(row+column*count)*vsize;};
            try{
                for(std::size_t row=0;row<count && !out.status;++row){
                    for(std::size_t i=0;i<request.properties.size();++i){
                        const auto at=cell(row,1+i);
                        const auto hr=co_await property_value(rows[row],request.properties[i],at);
                        if(hr==0x80004001U){ // 提供者以 E_NOTIMPL 拒絕：存為 NotSupported 保留值
                            m.fill(GuestAddress{at},0,vsize);store(slot,0);
                            if(failed(static_cast<std::uint32_t>(nested_service(s,m,"uiautomationcore.dll","UiaGetReservedNotSupportedValue",{slot}))))throw std::bad_alloc{};
                            set_variant(at,13,load(slot),width);
                        }else if(failed(hr)){out.status=hr;break;}
                    }
                    if(out.status)break;
                    const auto view=view_of(rows[row]);if(!view)throw std::invalid_argument("UIA 節點");
                    for(std::size_t i=0;i<request.patterns.size();++i){
                        const auto provider=co_await pattern_of(view->providers,request.patterns[i],nullptr);if(!provider)continue;
                        std::uint64_t made=0;bool out_of_memory=false;
                        try{made=make_pattern(provider);}catch(const std::bad_alloc&){out_of_memory=true;}
                        if(out_of_memory){(void)co_await drop(provider);throw std::bad_alloc{};}
                        set_variant(cell(row,1+request.properties.size()+i),13,made,width);
                    }
                }
            }catch(const MemoryFault&){out.status=e_invalid;}catch(const std::invalid_argument&){out.status=e_invalid;}catch(const std::bad_alloc&){out.status=e_memory;}
            if(out.status){(void)co_await destroy_array(out.array);out.array=0;co_return out;}
            if(request.mode==1)for(std::size_t row=0;row<count;++row){set_variant(cell(row,0),13,rows[row],width);rows[row]=0;}
            co_return out;};
        // 單一根的快取輸出（傳入根的一份參考）：陣列與樹狀字串都成功才寫出
        const auto deliver_single=[&](std::uint64_t root,const Request& request,const Conditions& view,std::uint64_t out_req,std::uint64_t out_tree)->service_callback::Task<std::uint32_t>{
            Cache cache;std::uint32_t result=0;
            try{(void)co_await collect(root,request,view,cache);}
            catch(const MemoryFault&){result=e_invalid;}catch(const std::invalid_argument&){result=e_invalid;}catch(const std::bad_alloc&){result=e_memory;}
            if(cache.rows.empty())(void)co_await drop(root); // 放入快取前就失敗
            if(result){(void)co_await drop_all(cache.rows);co_return result;}
            const auto written=co_await write_rows(request,cache.rows);
            if(written.status){(void)co_await drop_all(cache.rows);co_return written.status;}
            std::uint64_t text=0;
            try{text=make_bstr(cache.trees.front());}catch(const std::bad_alloc&){result=e_memory;}
            if(result){(void)co_await destroy_array(written.array);(void)co_await drop_all(cache.rows);co_return result;}
            (void)co_await drop_all(cache.rows);
            store(out_req,written.array);store(out_tree,text);co_return 0;};

        // ---- 用戶端事件（UiaAddEvent 登錄、UiaRaise* 排入、UiaEvent.Deliver 在執行緒池送出）----
        // 事件來源是否在登錄範圍內（node 不轉交參考）：Element 為登錄的元素本身、Children 為其原始子項、Descendants 為其原始子孫；
        // UiaEventAddWindow 加入的視窗及其中的元素一律符合
        const auto in_scope=[&](std::uint64_t owner,std::uint32_t scope,const std::set<std::uint64_t>& added,std::uint64_t node)->service_callback::Task<bool>{
            (void)co_await service_callback::call(method(node,1),{node});
            std::uint64_t current=node;bool inside=false;int fault=0;
            try{
                for(unsigned level=0;current && level<256 && !inside;++level){
                    if(((level==0 && (scope&1U)) || (level==1 && (scope&2U)) || (level>=1 && (scope&4U))) && co_await same_node(owner,current))inside=true;
                    else if(!added.empty()){if(const auto view=view_of(current);view && added.contains(view->window))inside=true;}
                    if(inside || (added.empty() && ((level==0 && !(scope&6U)) || (level>=1 && !(scope&4U)))))break;
                    const auto parent=co_await parent_of(current);(void)co_await drop(current);current=parent;
                }
            }catch(const MemoryFault&){fault=1;}catch(const std::invalid_argument&){fault=1;}catch(const std::bad_alloc&){fault=2;}
            (void)co_await drop(current);
            if(fault==2)throw std::bad_alloc{};
            if(fault)throw std::invalid_argument("UIA 事件範圍");
            co_return inside;};
        // 事件引數（客體 heap，extra 為另配置的執行階段 ID 陣列；VARIANT、SAFEARRAY 與 UiaChangeInfo 指向待送事件的複本，送完才釋放）。版面：
        // PropertyChanged｛1, id, PropertyId, OldValue +16, NewValue +16+sizeof(VARIANT)｝；StructureChanged｛2, id, StructureChangeType,
        // pRuntimeId（x86 +12、x64 +16）, cRuntimeIdLen（x86 +16、x64 +24）｝；AsyncContentLoaded｛3, id, state, double percentComplete +16｝；
        // WindowClosed｛4, id, pRuntimeId +8, cRuntimeIdLen（x86 +12、x64 +16）｝；TextEditTextChanged｛5, id, TextEditChangeType, SAFEARRAY*（x86 +12、x64 +16）｝；
        // Changes｛6, id, EventIdCount, UiaChangeInfo*（x86 +12、x64 +16）｝；其餘為 Simple｛0, id｝。
        // 先配置執行階段 ID 陣列再配置引數：任一步失敗時已配置者都在 emit 的 extra／args 內，由 emit 釋放。
        const auto event_args=[&](const AccessibleState::UiaPendingEvent& record,std::uint64_t& extra,std::uint64_t& args)->std::uint64_t{
            extra=0;
            const auto block=[&](std::uint64_t bytes){const auto at=allocate_heap(m,bytes);if(!at)throw std::bad_alloc{};m.fill(GuestAddress{at},0,bytes);return at;};
            const auto ints=[&](const std::vector<std::int32_t>& values)->std::uint64_t{
                if(values.empty())return 0;
                const auto at=block(values.size()*4);
                for(std::size_t i=0;i<values.size();++i)m.store(GuestAddress{at+4*i},32,static_cast<std::uint32_t>(values[i]));
                return at;};
            const std::uint64_t tail=x86_?12U:16U;args=0;
            switch(record.event){
            case 20004:{
                args=block(16+2ULL*vsize);m.store(GuestAddress{args},32,1);m.store(GuestAddress{args+8},32,static_cast<std::uint32_t>(record.property));
                std::vector<std::uint8_t> bytes(2ULL*vsize);m.read(GuestAddress{record.values},bytes);m.write(GuestAddress{args+16},bytes);
                break;}
            case 20002:
                extra=ints(record.runtime_id);
                args=block(x86_?20U:32U);m.store(GuestAddress{args},32,2);m.store(GuestAddress{args+8},32,record.detail);
                store(args+tail,extra);m.store(GuestAddress{args+(x86_?16U:24U)},32,record.runtime_id.size());
                break;
            case 20006:
                args=block(24);m.store(GuestAddress{args},32,3);m.store(GuestAddress{args+8},32,record.detail);
                m.store(GuestAddress{args+16},64,std::bit_cast<std::uint64_t>(record.percent));
                break;
            case 20017:
                extra=ints(record.runtime_id);
                args=block(x86_?16U:24U);m.store(GuestAddress{args},32,4);store(args+8,extra);
                m.store(GuestAddress{args+(x86_?12U:16U)},32,record.runtime_id.size());
                break;
            case 20032:
                args=block(x86_?16U:24U);m.store(GuestAddress{args},32,5);m.store(GuestAddress{args+8},32,record.detail);store(args+tail,record.array);
                break;
            case 20034:
                args=block(x86_?16U:24U);m.store(GuestAddress{args},32,6);m.store(GuestAddress{args+8},32,static_cast<std::uint32_t>(record.count));
                store(args+tail,record.changes);
                break;
            default:args=block(8);break;
            }
            m.store(GuestAddress{args+4},32,static_cast<std::uint32_t>(record.event));
            return args;};
        // 送給一個登錄（node 不轉交參考；呼叫端已在宿主端同步替 registration.node 加一份參考，由這裡釋放）：範圍符合時以登錄的視圖條件
        // 正規化來源元素（NormalizeState_View），依登錄的快取要求收集，呼叫 UiaEventCallback(args, requested_data, tree_structure)；
        // 回呼返回後釋放陣列、字串與引數（回呼不擁有這些資料）。正規化後沒有元素，或登錄在準備期間已被移除時不送出。
        const auto emit=[&](std::uint64_t event_handle,const AccessibleState::UiaEvent& registration,const AccessibleState::UiaPendingEvent& record,
                            std::uint64_t node)->service_callback::Task<std::uint32_t>{
            const auto owner=registration.node;
            std::uint64_t args=0,extra=0,array=0,text=0;std::uint32_t result=0;
            try{
                if(co_await in_scope(owner,registration.scope,registration.windows,node)){
                    (void)co_await service_callback::call(method(node,1),{node});
                    if(const auto target=co_await normalize_node(node,registration.view)){
                        store(eout,0);store(eout+size,0);
                        result=co_await deliver_single(target,registration.request,registration.view,eout,eout+size); // 接手 target 的參考
                        if(!result){
                            array=load(eout);text=load(eout+size);
                            const auto still=accessible_->uia_events.find(event_handle);
                            if(still!=accessible_->uia_events.end() && still->second.serial==registration.serial){
                                (void)event_args(record,extra,args);
                                (void)co_await service_callback::call(registration.callback,{args,array,text});
                            }
                        }
                    }
                }
            }catch(const MemoryFault&){result=e_invalid;}catch(const std::invalid_argument&){result=e_invalid;}catch(const std::bad_alloc&){result=e_memory;}
            if(array)(void)co_await destroy_array(array);
            if(text)(void)nested_service(s,m,"oleaut32.dll","SysFreeString",{text});
            for(const auto allocated:{args,extra})if(allocated)(void)free_heap(m,allocated,s);
            (void)co_await drop(owner);
            co_return result;};
        // 釋放待送事件：來源節點參考、VARIANT 複本、SAFEARRAY 複本與 UiaChangeInfo 陣列（各項的兩個 VARIANT 先清除）
        const auto release_record=[&](AccessibleState::UiaPendingEvent& record)->service_callback::Task<std::uint32_t>{
            const auto source=record.node;record.node=0;(void)co_await drop(source);
            if(record.values){for(unsigned i=0;i<2;++i)(void)co_await clear(record.values+i*vsize);(void)free_heap(m,record.values,s);record.values=0;}
            if(record.array){(void)co_await destroy_array(record.array);record.array=0;}
            if(record.changes){
                const std::uint64_t info=8U+2U*vsize;
                for(std::int32_t i=0;i<record.count;++i){const auto at=record.changes+static_cast<std::uint64_t>(i)*info;(void)co_await clear(at+8);(void)co_await clear(at+8+vsize);}
                (void)free_heap(m,record.changes,s);record.changes=0;
            }
            co_return 0;};

        std::uint32_t status=0;
        try{
            if(symbol=="UiaAddEvent"){
                // (HUIANODE, EVENTID, UiaEventCallback*, TreeScope, PROPERTYID* prop_ids, int prop_ids_count, UiaCacheRequest*, HUIAEVENT*)：
                // 範圍只接受 Element／Children／Descendants 的組合；屬性變更事件只送 prop_ids 列出的屬性。登錄持有節點的一份參考，
                // 並保存解析後的快取要求與視圖條件（呼叫端的條件樹在返回後即可釋放）。
                const auto node=call(0),callback=call(2),out=call(7);const auto event_id=static_cast<std::int32_t>(call(1));
                const auto scope=static_cast<std::uint32_t>(call(3));const auto count=static_cast<std::int32_t>(call(5));
                if(out)store(out,0);
                if(!node || !callback || !call(6) || !out || !accessible_->uia_nodes.contains(node))co_return finish(e_invalid);
                if(event_id<20000 || event_id>29999 || !scope || (scope&~7U))co_return finish(e_invalid); // 與 UiaRaiseAutomationEvent 的範圍一致
                if(!handles(GuestAddress{callback}))m.check(GuestAddress{callback},1,Access::Execute);
                std::vector<std::int32_t> properties;const auto request=read_request(call(6));Conditions view;
                if(!read_ids(call(4),count,0,properties) || !request || !parse_condition(request->view,view))co_return finish(e_invalid);
                if(accessible_->uia_events.size()>=65536)co_return finish(e_memory);
                if(!accessible_->uia_nodes.contains(node))co_return finish(e_invalid);
                const auto handle=allocate_heap(m,size);if(!handle)co_return finish(e_memory);
                store(handle,0);
                // 登錄一公開就持有節點的一份參考：在宿主端同步加參考（不經客體回呼，避免與送出／移除交錯）
                bool registered=false;
                try{
                    accessible_->uia_events.emplace(handle,AccessibleState::UiaEvent{node,callback,event_id,scope,std::move(properties),*request,std::move(view),{},
                                                                                     ++accessible_->uia_registration_serial});
                    registered=true;
                }catch(const std::bad_alloc&){registered=false;}
                if(!registered){(void)free_heap(m,handle,s);co_return finish(e_memory);}
                ++accessible_->uia_nodes.at(node).references;
                store(out,handle);co_return finish(0);
            }
            if(symbol.starts_with("UiaRaise")){
                // windows_uia_provider.inc 已檢查引數，且本程序有登錄需要這個事件：引發當下由提供者建立來源節點（視窗歸屬反映引發時的狀態；
                // WindowClosed 另取執行階段 ID），深複製事件資料（VARIANT 以 VariantCopy、SAFEARRAY 以 SafeArrayCopy、UiaChangeInfo 逐項），
                // 以 QueueUserWorkItem 排入，UiaEvent.Deliver 在執行緒池送出；之後照常轉給原生輔助使用。排入成功時傳回 S_OK，
                // 否則傳回原生轉送的結果（兩者都失敗時以複製的錯誤優先）。
                AccessibleState::UiaPendingEvent record;std::uint32_t copied=0;
                const auto provider=call(0),first=call(1);
                // 事件欄位在建立來源節點之前設定：node_from 失敗時仍以正確的事件／屬性 ID 轉給原生輔助使用
                if(symbol=="UiaRaiseAutomationEvent")record.event=static_cast<std::int32_t>(first);
                else if(symbol=="UiaRaiseAutomationPropertyChangedEvent"){record.event=20004;record.property=static_cast<std::int32_t>(first);}
                else if(symbol=="UiaRaiseAsyncContentLoadedEvent"){record.event=20006;record.detail=static_cast<std::uint32_t>(first);}
                else if(symbol=="UiaRaiseTextEditTextChangedEvent"){record.event=20032;record.detail=static_cast<std::uint32_t>(first);}
                else if(symbol=="UiaRaiseChangesEvent"){record.event=20034;record.count=static_cast<std::int32_t>(first);}
                else {record.event=20002;record.detail=static_cast<std::uint32_t>(first);}
                (void)co_await service_callback::call(method(provider,1),{provider});
                try{
                    record.node=co_await node_from(provider); // 接手提供者的參考（失敗時已釋放）
                    if(symbol=="UiaRaiseAutomationEvent"){
                        if(record.event==20017)record.runtime_id=co_await runtime_id(record.node);
                    }
                    else if(symbol=="UiaRaiseAutomationPropertyChangedEvent"){
                        // (provider, PROPERTYID, VARIANT oldValue, VARIANT newValue)：兩個 VARIANT 按值傳入，call(2)／call(3) 是它們的位址
                        record.values=allocate_heap(m,2ULL*vsize);if(!record.values)throw std::bad_alloc{};
                        m.fill(GuestAddress{record.values},0,2ULL*vsize);
                        for(unsigned i=0;i<2 && !failed(copied);++i)copied=co_await service_callback::call(entry("oleaut32.dll","VariantCopy"),{record.values+i*vsize,call(2+i)});
                    }else if(symbol=="UiaRaiseAsyncContentLoadedEvent"){
                        // (provider, AsyncContentLoadedState, double percentComplete)：x86 在堆疊（8 位元組），x64 在 XMM2
                        std::uint64_t raw=0;
                        if(x86_)raw=call(2);else for(unsigned i=0;i<8;++i)raw|=std::uint64_t{s.xmm[2][i]}<<(8*i);
                        record.percent=std::bit_cast<double>(raw);
                    }else if(symbol=="UiaRaiseTextEditTextChangedEvent"){
                        store(slot,0);
                        copied=co_await service_callback::call(entry("oleaut32.dll","SafeArrayCopy"),{call(2),slot});
                        if(!failed(copied))record.array=load(slot);
                    }else if(symbol=="UiaRaiseChangesEvent"){
                        // (provider, int eventIdCount, UiaChangeInfo*)：UiaChangeInfo｛int uiaId; VARIANT payload +8; VARIANT extraInfo +8+sizeof(VARIANT)｝
                        const std::uint64_t info=8U+2U*vsize,bytes=info*static_cast<std::uint64_t>(record.count);
                        record.changes=allocate_heap(m,bytes);if(!record.changes)throw std::bad_alloc{};
                        m.fill(GuestAddress{record.changes},0,bytes);
                        for(std::int32_t i=0;i<record.count && !failed(copied);++i){
                            const auto from=call(2)+static_cast<std::uint64_t>(i)*info,to=record.changes+static_cast<std::uint64_t>(i)*info;
                            m.store(GuestAddress{to},32,m.load(GuestAddress{from},32));
                            for(unsigned v=0;v<2 && !failed(copied);++v)
                                copied=co_await service_callback::call(entry("oleaut32.dll","VariantCopy"),{to+8+v*vsize,from+8+v*vsize});
                        }
                    }else{
                        // UiaRaiseStructureChangedEvent (provider, StructureChangeType, int* runtimeId, int runtimeIdLen)
                        const auto count=static_cast<std::int32_t>(call(3));
                        for(std::int32_t i=0;i<count;++i)record.runtime_id.push_back(static_cast<std::int32_t>(m.load(GuestAddress{call(2)+4*static_cast<std::uint64_t>(i)},32)));
                    }
                }catch(const MemoryFault&){copied=e_invalid;}catch(const std::invalid_argument&){copied=e_invalid;}catch(const std::bad_alloc&){copied=e_memory;}
                const auto event_id=static_cast<std::uint32_t>(record.event),property_id=static_cast<std::uint32_t>(record.property);
                bool queued=false;std::exception_ptr failure;
                if(!failed(copied) && accessible_->uia_pending_events.size()<65536){
                    auto& pending=accessible_->uia_pending_events;std::uint64_t id=0;
                    do{id=(++accessible_->uia_event_serial)&address_mask;}while(!id || pending.contains(id));
                    // 放入或排入失敗（含擲出）時把紀錄移回並釋放，例外在釋放後重新擲出；處理常式內不 co_await
                    try{
                        pending.emplace(id,std::move(record));
                        queued=(nested_service(s,m,"kernel32.dll","QueueUserWorkItem",{resolve("internal-accessible","UiaEvent.Deliver").value,id,0})&0xffffffffU)!=0;
                    }catch(...){queued=false;failure=std::current_exception();}
                    if(queued)record=AccessibleState::UiaPendingEvent{};
                    else if(const auto back=pending.find(id);back!=pending.end()){record=std::move(back->second);pending.erase(back);}
                }
                if(!queued)(void)co_await release_record(record);
                if(failure)std::rethrow_exception(failure);
                std::uint32_t native=element_unavailable;
                if(const auto found=accessible_->uia_providers.find(provider);found!=accessible_->uia_providers.end() && gui_.windows.contains(found->second.window))
                    native=native_gui_ && native_gui_->accessibility_event(found->second.window,event_id,property_id)?0U:0x80070032U;
                co_return finish(queued || !native?0U:(failed(copied)?copied:native));
            }
            if(symbol=="UiaEvent.Deliver"){
                // 執行緒池工作項目（LPTHREAD_START_ROUTINE，引數為待送事件代碼）：送給每個事件 ID 相同的登錄（屬性變更事件只送 prop_ids 列出
                // 該屬性的登錄）。回呼期間登錄可以被移除、代碼可以被新登錄重用，所以先取 (代碼, 世代編號) 清單，逐一確認仍是同一份登錄後，
                // 在宿主端同步替登錄節點加參考，以複本送出。
                AccessibleState::UiaPendingEvent record;
                {
                    auto& pending=accessible_->uia_pending_events;const auto found=pending.find(call(0));if(found==pending.end())co_return finish(0);
                    record=std::move(found->second);pending.erase(found);
                }
                // 沒有暫存空間就無法送出，只釋放紀錄；例外（bad_alloc 等）時也先釋放紀錄再重新擲出（處理常式內不 co_await）
                std::exception_ptr failure;
                if(const auto node=record.node;node && scratch_ready){
                    try{
                        std::vector<std::pair<std::uint64_t,std::uint64_t>> matched;
                        for(const auto& [handle,item]:accessible_->uia_events)
                            if(item.event==record.event && (record.event!=20004 ||
                               std::find(item.properties.begin(),item.properties.end(),record.property)!=item.properties.end()))matched.emplace_back(handle,item.serial);
                        for(const auto& [handle,generation]:matched){
                            const auto found=accessible_->uia_events.find(handle);
                            if(found==accessible_->uia_events.end() || found->second.serial!=generation)continue;
                            const auto owner=accessible_->uia_nodes.find(found->second.node);if(owner==accessible_->uia_nodes.end())continue;
                            const auto registration=found->second; // 複本：回呼期間可能移除登錄；先複製（可能擲出）再加參考
                            ++owner->second.references; // 由 emit 結尾的 drop 釋放
                            (void)co_await emit(handle,registration,record,node);
                        }
                    }catch(...){failure=std::current_exception();}
                }
                (void)co_await release_record(record); // 釋放來源節點與事件資料
                if(failure)std::rethrow_exception(failure);
                co_return finish(0);
            }
            if(symbol=="UiaNodeFromProvider"){
                // (IRawElementProviderSimple*, HUIANODE*)
                if(!call(0) || !call(1))co_return finish(e_invalid);store(call(1),0);
                const auto provider=call(0);(void)co_await service_callback::call(method(provider,1),{provider});
                store(call(1),co_await node_from(provider));co_return finish(0);
            }
            if(symbol=="UiaNodeFromHandle" || symbol=="UiaGetRootNode"){
                // (HWND, HUIANODE*)／(HUIANODE*)：根節點為桌面視窗
                const bool root=symbol=="UiaGetRootNode";const auto out=call(root?0:1);if(!out)co_return finish(e_invalid);store(out,0);
                const auto window=root?gui_.desktop:call(0);
                if(!root && window!=gui_.desktop && !gui_.windows.contains(window))co_return finish(element_unavailable);
                const auto node=co_await hwnd_node(window);if(!node)co_return finish(element_unavailable);
                store(out,node);co_return finish(0);
            }
            if(symbol=="UiaHasServerSideProvider"){
                // 只有 UIA 伺服器端提供者算數；視窗交出的 MSAA 物件取用後釋放
                if(call(0)==gui_.desktop || !gui_.windows.contains(call(0)))co_return finish(0);
                const auto server=co_await server_provider(call(0));
                if(server.accessible)(void)co_await release(server.accessible);
                if(!server.provider)co_return finish(0);
                (void)co_await release(server.provider);co_return finish(1);
            }
            if(symbol=="UiaGetRuntimeId"){
                // (HUIANODE, SAFEARRAY**)：沒有執行階段 ID 時 *runtime_id 為 NULL、S_OK
                if(!call(0) || !call(1))co_return finish(e_invalid);store(call(1),0);
                if(!accessible_->uia_nodes.contains(call(0)))co_return finish(e_invalid);
                const auto ids=co_await runtime_id(call(0));if(!ids.empty())store(call(1),int_array(ids));
                co_return finish(0);
            }
            if(symbol=="UiaProviderFromIAccessible"){
                // (IAccessible* acc, LONG child_id, DWORD flags, IRawElementProviderSimple**)：flags 只接受 UIA_PFIA_DEFAULT／UIA_PFIA_UNWRAP_BRIDGE
                // （本引擎不產生 UIA→MSAA 橋接物件，沒有可拆開的橋接）。oleacc 標準代理物件不接受（改用 HWND 取得元素）。
                const auto out=call(3);if(out)store(out,0);
                if(!call(0) || !out || (static_cast<std::uint32_t>(call(2))&~1U))co_return finish(e_invalid);
                if(accessible_->objects.contains(call(0)))co_return finish(e_invalid);
                store(slot,0);
                const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(entry("oleacc.dll","WindowFromAccessibleObject"),{call(0),slot}));
                if(failed(hr))co_return finish(hr);
                const auto window=x86_?load(slot)&UINT32_MAX:load(slot);if(!window)co_return finish(e_fail);
                const auto child=static_cast<std::uint32_t>(call(1));
                store(out,co_await make_msaa(call(0),child,window,static_cast<std::int8_t>(child?0:-1)));co_return finish(0);
            }
            if(symbol=="UiaGetPropertyValue"){
                // (HUIANODE, PROPERTYID, VARIANT*)
                const auto node=call(0),out=call(2);const auto property=static_cast<std::int32_t>(call(1));
                if(!node || !out)co_return finish(e_invalid);
                m.check(GuestAddress{out},vsize,Access::Write);m.fill(GuestAddress{out},0,vsize);
                if(!accessible_->uia_nodes.contains(node))co_return finish(e_invalid);
                if(!known_id(0,property))co_return finish(e_invalid);
                co_return finish(co_await property_value(node,property,out));
            }
            if(symbol=="UiaGetUpdatedCache"){
                // (HUIANODE, UiaCacheRequest*, NormalizeState, UiaCondition* normalize_cond, SAFEARRAY** out_req, BSTR* tree_struct)
                const auto node=call(0),out_req=call(4),out_tree=call(5);
                if(out_req)store(out_req,0);if(out_tree)store(out_tree,0);
                if(!node || !call(1) || !out_req || !out_tree || !accessible_->uia_nodes.contains(node))co_return finish(e_invalid);
                const auto request=read_request(call(1));const auto normalize_state=static_cast<std::uint32_t>(call(2));
                Conditions view,custom;
                if(!request || normalize_state>2 || !parse_condition(request->view,view) || (normalize_state==2 && !parse_condition(call(3),custom)))
                    co_return finish(e_invalid);
                // NormalizeState：None 0 不正規化、View 1 用視圖條件、Custom 2 用 normalize_cond（NULL 則不正規化）
                const Conditions none;const auto& condition=normalize_state==1?view:normalize_state==2?custom:none;
                (void)co_await service_callback::call(method(node,1),{node});
                const auto target=co_await normalize_node(node,condition);
                if(!target)co_return finish(0);
                co_return finish(co_await deliver_single(target,*request,view,out_req,out_tree));
            }
            if(symbol=="UiaNavigate"){
                // (HUIANODE, NavigateDirection, UiaCondition* nav_condition, UiaCacheRequest*, SAFEARRAY** out_req, BSTR* tree_struct)
                const auto node=call(0),out_req=call(4),out_tree=call(5);const auto direction=static_cast<std::uint32_t>(call(1));
                if(out_req)store(out_req,0);if(out_tree)store(out_tree,0);
                if(!node || !call(2) || !call(3) || !out_req || !out_tree || !accessible_->uia_nodes.contains(node))co_return finish(e_invalid);
                const auto request=read_request(call(3));Conditions condition,view;
                if(!request || direction>4 || !parse_condition(call(2),condition) || !parse_condition(request->view,view))co_return finish(e_invalid);
                const auto target=co_await walk(node,direction,condition);
                if(!target)co_return finish(0); // 該方向沒有符合的元素
                co_return finish(co_await deliver_single(target,*request,view,out_req,out_tree));
            }
            if(symbol=="UiaFind"){
                // (HUIANODE, UiaFindParams*, UiaCacheRequest*, SAFEARRAY** out_req, SAFEARRAY** out_offsets, SAFEARRAY** out_tree_structs)
                // UiaFindParams｛int MaxDepth, BOOL FindFirst, BOOL ExcludeRoot, UiaCondition* pFindCondition（x86 +12、x64 +16）｝
                const auto node=call(0),params=call(1),out_req=call(3),out_offsets=call(4),out_trees=call(5);
                for(const auto out:{out_req,out_offsets,out_trees})if(out)store(out,0);
                if(!node || !params || !call(2) || !out_req || !out_offsets || !out_trees || !accessible_->uia_nodes.contains(node))co_return finish(e_invalid);
                const auto request=read_request(call(2));Conditions view,wanted;
                const auto max_depth=static_cast<std::int32_t>(m.load(GuestAddress{params},32));
                const bool find_first=m.load(GuestAddress{params+4},32)!=0,exclude_root=m.load(GuestAddress{params+8},32)!=0;
                const auto find_condition=load(params+(x86_?12U:16U));
                if(!request || !find_condition || !parse_condition(find_condition,wanted) || !parse_condition(request->view,view))co_return finish(e_invalid);
                // 前序深度優先走訪視圖樹（起點深度 0，子項依序）；符合尋找條件的元素各自依快取範圍收集
                Cache cache;std::vector<std::pair<std::uint64_t,std::int32_t>> stack;std::uint64_t pending=0;int fault=0;
                (void)co_await service_callback::call(method(node,1),{node});stack.push_back({node,0});
                try{
                    while(!stack.empty() && cache.rows.size()<65536){
                        pending=stack.back().first;const auto depth=stack.back().second;stack.pop_back();
                        if((depth || !exclude_root) && co_await matches(pending,wanted)){
                            (void)co_await service_callback::call(method(pending,1),{pending}); // 快取取得自己的一份參考
                            (void)co_await collect(pending,*request,view,cache);
                            if(find_first)break;
                        }
                        if(max_depth<0 || depth<max_depth){
                            auto children=co_await view_children(pending,view,false);
                            for(auto it=children.rbegin();it!=children.rend();++it)stack.push_back({*it,depth+1});
                        }
                        (void)co_await drop(pending);pending=0;
                    }
                }catch(const MemoryFault&){fault=1;}catch(const std::invalid_argument&){fault=1;}catch(const std::bad_alloc&){fault=2;}
                (void)co_await drop(pending);for(auto& item:stack)(void)co_await drop(item.first);
                if(fault){(void)co_await drop_all(cache.rows);co_return finish(fault==2?e_memory:e_invalid);}
                if(cache.offsets.empty())co_return finish(0); // 沒有符合的元素：三個輸出都是 NULL
                const auto written=co_await write_rows(*request,cache.rows);
                if(written.status){(void)co_await drop_all(cache.rows);co_return finish(written.status);}
                std::uint64_t offsets=0,trees=0;bool out_of_memory=false;
                try{
                    const auto count=static_cast<std::uint32_t>(cache.offsets.size());
                    offsets=new_vector(3,count,4).data;const auto offset_data=array_data(offsets);
                    for(std::uint32_t i=0;i<count;++i)m.store(GuestAddress{offset_data+4ULL*i},32,cache.offsets[i]);
                    trees=new_vector(8,count,size).data;const auto tree_data=array_data(trees);
                    for(std::uint32_t i=0;i<count;++i)store(tree_data+static_cast<std::uint64_t>(i)*size,make_bstr(cache.trees[i]));
                }catch(const std::bad_alloc&){out_of_memory=true;}
                if(out_of_memory){
                    for(const auto array:{written.array,offsets,trees})if(array)(void)co_await destroy_array(array);
                    (void)co_await drop_all(cache.rows);co_return finish(e_memory);
                }
                (void)co_await drop_all(cache.rows);
                store(out_req,written.array);store(out_offsets,offsets);store(out_trees,trees);co_return finish(0);
            }
            if(symbol=="UiaNodeFromFocus"){
                // (UiaCacheRequest*, SAFEARRAY** out_req, BSTR* tree_struct)：從系統焦點視窗（沒有時為使用中視窗，再沒有則為桌面）開始，
                // 逐層以片段根（IRawElementProviderFragmentRoot 槽 4 GetFocus）往內找，最後以視圖條件正規化（NormalizeState_View）
                const auto out_req=call(1),out_tree=call(2);if(out_req)store(out_req,0);if(out_tree)store(out_tree,0);
                if(!call(0) || !out_req || !out_tree)co_return finish(e_invalid);
                const auto request=read_request(call(0));Conditions view;
                if(!request || !parse_condition(request->view,view))co_return finish(e_invalid);
                auto window=gui_.focus;
                if(!gui_.windows.contains(window))window=gui_.windows.contains(gui_.active)?gui_.active:gui_.desktop;
                auto current=co_await hwnd_node(window);
                if(!current && window!=gui_.desktop)current=co_await hwnd_node(gui_.desktop);
                if(!current)co_return finish(element_unavailable);
                std::uint64_t root=0,fragment=0,inner=0;int fault=0;
                try{
                    for(unsigned level=0;level<32;++level){
                        const auto view_now=view_of(current);if(!view_now)break;
                        std::uint64_t focused=0;
                        for(const auto provider:view_now->providers){
                            root=co_await query(provider,fragment_root_iid);if(!root)continue;
                            store(hslot,0);
                            if(!failed(co_await service_callback::call(method(root,4),{root,hslot})))fragment=load(hslot);
                            {const auto finished=root;root=0;(void)co_await drop(finished);}
                            if(fragment){focused=co_await query(fragment,uia_simple_iid);const auto finished=fragment;fragment=0;(void)co_await drop(finished);}
                            if(focused)break;
                        }
                        if(!focused)break;
                        inner=co_await node_from(focused);
                        if(co_await same_node(inner,current))break; // 片段根回報自己：焦點就在這裡
                        (void)co_await drop(current);current=inner;inner=0;
                    }
                }catch(const MemoryFault&){fault=1;}catch(const std::invalid_argument&){fault=1;}catch(const std::bad_alloc&){fault=2;}
                (void)co_await drop(root);(void)co_await drop(fragment);(void)co_await drop(inner);
                if(fault){(void)co_await drop(current);co_return finish(fault==2?e_memory:e_invalid);}
                const auto target=co_await normalize_node(current,view);
                if(!target)co_return finish(0);
                co_return finish(co_await deliver_single(target,*request,view,out_req,out_tree));
            }
            if(symbol=="UiaMsaa.HostRawElementProvider"){
                // 只有視窗 OBJID_CLIENT 的根物件（子項 ID 0）的主機提供者是所屬視窗的預設 HWND 提供者
                if(!call(1))co_return finish(e_pointer);store(call(1),0);
                std::uint64_t window=0;
                {const auto found=accessible_->uia_msaa.find(call(0));if(found==accessible_->uia_msaa.end())co_return finish(e_invalid);
                 if(found->second.child)co_return finish(0);window=found->second.window;}
                if(!gui_.windows.contains(window) || !co_await msaa_root(call(0)))co_return finish(0);
                co_return finish(co_await service_callback::call(entry("uiautomationcore.dll","UiaHostProviderFromHwnd"),{window,call(1)}));
            }
            if(symbol=="UiaMsaa.GetPropertyValue"){
                // (this, PROPERTYID, VARIANT*)：IAccessible 方法失敗視為沒有值（VT_EMPTY）
                const auto out=call(2);if(!out)co_return finish(e_pointer);m.check(GuestAddress{out},vsize,Access::Write);m.fill(GuestAddress{out},0,vsize);
                const auto found=accessible_->uia_msaa.find(call(0));if(found==accessible_->uia_msaa.end())co_return finish(e_invalid);
                const auto accessible=found->second.accessible,window=found->second.window;const auto child=found->second.child;const auto property=static_cast<std::uint32_t>(call(1));
                // 字串屬性：get_accName 10、get_accValue 11、get_accDescription 12、get_accHelp 15、get_accKeyboardShortcut 17、get_accDefaultAction 20
                const auto text=[&](unsigned slot_index,bool empty_string)->service_callback::Task<std::uint32_t>{
                    store(slot,0);const auto hr=co_await service_callback::call(method(accessible,slot_index),with_child(accessible,child,{slot},true));
                    auto value=failed(hr)?0:load(slot);
                    if(!value && empty_string)value=nested_service(s,m,"oleaut32.dll","SysAllocStringLen",{0,0})&(x86_?UINT64_C(0xffffffff):~UINT64_C(0));
                    if(value)set_variant(out,8,value,width);co_return 0;};
                // VARIANT 屬性：get_accRole 13、get_accState 14（VT_I4 才採用）
                const auto number=[&](unsigned slot_index)->service_callback::Task<std::optional<std::uint32_t>>{
                    m.fill(GuestAddress{tvalue},0,vsize);
                    const auto hr=co_await service_callback::call(method(accessible,slot_index),with_child(accessible,child,{tvalue},true));
                    std::optional<std::uint32_t> value;if(!failed(hr) && m.load(GuestAddress{tvalue},16)==3)value=static_cast<std::uint32_t>(m.load(GuestAddress{tvalue+8},32));
                    (void)co_await clear(tvalue);co_return value;};
                const auto state_flag=[&](std::uint32_t flag,bool inverted)->service_callback::Task<std::uint32_t>{
                    const auto value=co_await number(14);if(value)set_variant(out,11,((*value&flag)!=0)!=inverted?0xffffU:0U,16);co_return 0;};
                switch(property){
                case 30005:case 30092:(void)co_await text(10,property==30092);break;                   // Name／LegacyIAccessibleName
                case 30093:(void)co_await text(11,true);break;                                         // LegacyIAccessibleValue
                case 30094:(void)co_await text(12,true);break;                                         // LegacyIAccessibleDescription
                case 30013:case 30097:(void)co_await text(15,property==30097);break;                   // HelpText／LegacyIAccessibleHelp
                case 30007:case 30098:(void)co_await text(17,property==30098);break;                   // AccessKey／LegacyIAccessibleKeyboardShortcut
                case 30100:(void)co_await text(20,true);break;                                         // LegacyIAccessibleDefaultAction
                case 30003:{const auto role=co_await number(13);if(role)set_variant(out,3,uia_control_type(*role),32);break;} // ControlType
                case 30095:{const auto role=co_await number(13);if(role)set_variant(out,3,*role,32);break;}                    // LegacyIAccessibleRole
                case 30096:{const auto value=co_await number(14);if(value)set_variant(out,3,*value,32);break;}               // LegacyIAccessibleState
                case 30008:(void)co_await state_flag(0x4,false);break;                                 // HasKeyboardFocus：STATE_SYSTEM_FOCUSED
                case 30009:(void)co_await state_flag(0x100000,false);break;                            // IsKeyboardFocusable：STATE_SYSTEM_FOCUSABLE
                case 30010:(void)co_await state_flag(0x1,true);break;                                  // IsEnabled：沒有 STATE_SYSTEM_UNAVAILABLE
                case 30019:(void)co_await state_flag(0x20000000,false);break;                          // IsPassword：STATE_SYSTEM_PROTECTED
                case 30022:(void)co_await state_flag(0x10000,false);break;                             // IsOffscreen：STATE_SYSTEM_OFFSCREEN
                case 30090:set_variant(out,11,0xffff,16);break;                                        // IsLegacyIAccessiblePatternAvailable（GetPatternProvider 提供）
                case 30091:set_variant(out,3,child,32);break;                                          // LegacyIAccessibleChildId
                case 30001:{ // BoundingRectangle：accLocation(pxLeft, pyTop, pcxWidth, pcyHeight, varChild)
                    m.fill(GuestAddress{box},0,16);
                    const auto hr=co_await service_callback::call(method(accessible,22),with_child(accessible,child,{box,box+4,box+8,box+12},false));
                    if(!failed(hr)){
                        const auto at=[&](unsigned i){return static_cast<double>(static_cast<std::int32_t>(m.load(GuestAddress{box+4ULL*i},32)));};
                        set_variant(out,0x2005,rect_array(at(0),at(1),at(2),at(3)),width);
                    }
                    break;
                }
                case 30020:{ // NativeWindowHandle：只有視窗 OBJID_CLIENT 的根物件
                    if(!child && gui_.windows.contains(window) && co_await msaa_root(call(0)))set_variant(out,3,window&UINT32_MAX,32);
                    break;
                }
                default:break;
                }
                co_return finish(0);
            }
            if(symbol.starts_with("UiaLegacy.")){
                // ILegacyIAccessibleProvider：this 為轉接物件位址＋一個指標寬；方法對應到 IAccessible（子項 ID 為 varChild）
                const auto base=call(0)-size;std::uint64_t accessible=0,window=0;std::uint32_t child=0;
                {const auto found=accessible_->uia_msaa.find(base);if(found==accessible_->uia_msaa.end())co_return finish(e_invalid);
                 accessible=found->second.accessible;window=found->second.window;child=found->second.child;}
                const auto method_name=symbol.substr(10);
                if(method_name=="Select") // accSelect(flagsSelect, varChild)
                    co_return finish(co_await service_callback::call(method(accessible,21),with_child(accessible,child,{call(1)&UINT32_MAX},false)));
                if(method_name=="DoDefaultAction") // accDoDefaultAction(varChild)
                    co_return finish(co_await service_callback::call(method(accessible,25),with_child(accessible,child,{},true)));
                if(method_name=="SetValue"){
                    // LPCWSTR 轉成 BSTR 後以 put_accValue(varChild, BSTR) 設定
                    const auto target=method(accessible,27);
                    const auto value=call(1)?nested_service(s,m,"oleaut32.dll","SysAllocString",{call(1)})&(x86_?UINT64_C(0xffffffff):~UINT64_C(0)):0;
                    if(call(1) && !value)co_return finish(e_memory);
                    std::uint32_t hr=0;bool fault=false;
                    try{hr=static_cast<std::uint32_t>(co_await service_callback::call(target,with_child(accessible,child,{value},true)));}catch(const MemoryFault&){fault=true;}
                    if(value)(void)nested_service(s,m,"oleaut32.dll","SysFreeString",{value});
                    co_return finish(fault?e_invalid:hr);
                }
                const unsigned text_slot=method_name=="get_Name"?10U:method_name=="get_Value"?11U:method_name=="get_Description"?12U:
                    method_name=="get_Help"?15U:method_name=="get_KeyboardShortcut"?17U:method_name=="get_DefaultAction"?20U:0U;
                if(text_slot){
                    // IAccessible 失敗視為沒有值（NULL BSTR、S_OK）
                    const auto out=call(1);if(!out)co_return finish(e_pointer);store(out,0);
                    store(slot,0);const auto hr=co_await service_callback::call(method(accessible,text_slot),with_child(accessible,child,{slot},true));
                    if(!failed(hr))store(out,load(slot));
                    co_return finish(0);
                }
                if(method_name=="get_Role" || method_name=="get_State"){
                    const auto out=call(1);if(!out)co_return finish(e_pointer);m.store(GuestAddress{out},32,0);
                    m.fill(GuestAddress{tvalue},0,vsize);
                    const auto hr=co_await service_callback::call(method(accessible,method_name=="get_Role"?13U:14U),with_child(accessible,child,{tvalue},true));
                    if(!failed(hr) && m.load(GuestAddress{tvalue},16)==3)m.store(GuestAddress{out},32,m.load(GuestAddress{tvalue+8},32));
                    (void)co_await clear(tvalue);co_return finish(0);
                }
                if(method_name=="GetSelection"){
                    // get_accSelection：VT_I4 子項 ID、VT_DISPATCH 子物件，或 VT_UNKNOWN 的 IEnumVARIANT（逐項讀取，最多 4096 項）；
                    // 每個選取項目包成轉接提供者，放進 SAFEARRAY(VT_UNKNOWN)。
                    const auto out=call(1);if(!out)co_return finish(e_pointer);store(out,0);
                    std::vector<std::uint64_t> elements;std::uint64_t enumerator=0;int fault=0;
                    const auto add=[&](std::uint64_t at)->service_callback::Task<std::uint32_t>{
                        const auto type=m.load(GuestAddress{at},16);
                        if(type==3){const auto id=static_cast<std::uint32_t>(m.load(GuestAddress{at+8},32));
                            elements.push_back(co_await make_msaa(accessible,id,window,static_cast<std::int8_t>(id?0:-1)));}
                        else if(type==9 && load(at+8)){
                            const auto object=co_await query(load(at+8),accessible_iid);
                            if(object){
                                std::uint64_t made=0;bool out_of_memory=false;
                                try{made=co_await make_msaa(object,0,window,-1);}catch(const std::bad_alloc&){out_of_memory=true;}
                                (void)co_await release(object);if(out_of_memory)throw std::bad_alloc{};elements.push_back(made);
                            }
                        }
                        co_return 0;};
                    try{
                        m.fill(GuestAddress{tvalue},0,vsize);
                        const auto hr=co_await service_callback::call(method(accessible,19),{accessible,tvalue});
                        if(!failed(hr)){
                            if(m.load(GuestAddress{tvalue},16)==13 && load(tvalue+8)){
                                enumerator=co_await query(load(tvalue+8),enum_variant_iid);
                                for(unsigned count=0;enumerator && count<4096;++count){
                                    m.fill(GuestAddress{ivalue},0,vsize);m.store(GuestAddress{fslot},32,0);
                                    const auto next=co_await service_callback::call(method(enumerator,3),{enumerator,1,ivalue,fslot});
                                    if(failed(next) || !m.load(GuestAddress{fslot},32))break;
                                    (void)co_await add(ivalue);(void)co_await clear(ivalue);
                                }
                            }else (void)co_await add(tvalue);
                        }
                    }catch(const MemoryFault&){fault=1;}
                    catch(const std::bad_alloc&){fault=2;}
                    if(enumerator){try{(void)co_await release(enumerator);}catch(const MemoryFault&){}}
                    (void)co_await clear(ivalue);(void)co_await clear(tvalue);
                    std::uint64_t array=0;
                    if(!fault){
                        try{
                            array=new_vector(13,static_cast<std::uint32_t>(elements.size()),size).data;const auto data=array_data(array);
                            for(std::size_t i=0;i<elements.size();++i)store(data+i*size,elements[i]);
                        }catch(const std::bad_alloc&){fault=2;}
                    }
                    if(fault){(void)co_await release_all(elements);co_return finish(fault==2?e_memory:e_invalid);}
                    store(out,array);co_return finish(0);
                }
                co_return finish(0x80004001U);
            }
        }catch(const MemoryFault&){status=e_invalid;}
        catch(const std::bad_alloc&){status=e_memory;}
        catch(const std::invalid_argument&){status=e_invalid;}
        co_return finish(status?status:e_invalid);
    };
if(name=="UiaNodeFromProvider" || name=="UiaNodeFromHandle" || name=="UiaGetRootNode" || name=="UiaGetPropertyValue" || name=="UiaGetRuntimeId" ||
   name=="UiaHasServerSideProvider" || name=="UiaProviderFromIAccessible" || name=="UiaMsaa.GetPropertyValue" || name=="UiaMsaa.HostRawElementProvider" ||
   name.starts_with("UiaLegacy.") || name=="UiaGetUpdatedCache" || name=="UiaNavigate" || name=="UiaFind" || name=="UiaNodeFromFocus" ||
   name=="UiaAddEvent" || name=="UiaEvent.Deliver")
    return nested_continuation(state,memory,name,uia_client);
