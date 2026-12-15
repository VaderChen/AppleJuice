// webservices.dll 服務代理（WS_SERVICE_PROXY）：WsCreateServiceProxy、WsCreateServiceProxyFromTemplate、WsOpenServiceProxy、
// WsCloseServiceProxy、WsAbortServiceProxy、WsResetServiceProxy、WsFreeServiceProxy、WsGetServiceProxyProperty、WsCall。
// 由 windows_webservices.cpp 在 webservices_listeners.inc 之後 #include（同一匿名命名空間）。
//
// 設計：
// - 代理擁有一個內部通道（REQUEST 或 DUPLEX_SESSION），開啟、關閉、中止、重設與釋放都轉給通道；WsCall 直接使用通道的
//   收發流程（webservices_channels.inc），每次呼叫建立請求與回覆訊息，結束時釋放（MAX_CALL_POOL_SIZE 只保存，自訂）。
// - 引數（wsutil 產生的代理程式碼的慣例）：只輸入的參數，arguments[i] 指向值本身；輸出或輸入輸出參數，arguments[i] 指向
//   「指向值的指標」。輸入訊息的本體型別為結構時 inputMessageIndex 是欄位索引；不是結構時只能是 0（整個本體）。
//   WS_PARAMETER_TYPE_ARRAY 對應重複欄位的項目指標，ARRAY_COUNT 對應同一欄位的 countOffset（ULONG）。
//   WS_PARAMETER_TYPE_MESSAGES 尚未支援（WS_E_NOT_SUPPORTED）。索引 0xFFFF 表示不在該訊息中。
// - 呼叫流程：請求以 WS_REQUEST_MESSAGE 初始化並設定 Action → SEND_MESSAGE_CONTEXT 回呼 → 送出；單向操作（沒有輸出描述）
//   在 HTTP 上讀取回應（fault 回 WS_E_ENDPOINT_FAULT_RECEIVED）。有輸出時讀取回覆標頭 → RECEIVE_MESSAGE_CONTEXT 回呼 →
//   fault（FAULTS_AS_ERRORS）→ Action 檢查（不符 WS_E_INVALID_FORMAT）→ mustUnderstand 檢查 → 本體以 heap 讀入 → 複製到輸出參數。
// - mustUnderstand（CHECK_MUST_UNDERSTAND，預設 TRUE）：以本節點為目標、標記 mustUnderstand 的標頭，必須是定址版本的標準
//   標頭，或曾經以 WsGetHeader／WsGetCustomHeader 讀取；否則 WS_E_INVALID_FORMAT（自訂錯誤碼）。
// - 狀態：開啟失敗為 FAULTED（自訂）；關閉在 OPEN／FAULTED 時可用，結束後一律 CLOSED，傳回通道關閉的結果（文件：其他錯誤只是
//   通知）；中止 OPENING→CREATED、OPEN→FAULTED、CLOSING→CLOSED；重設在 CREATED／CLOSED 時可用。呼叫後通道 FAULTED 時代理也 FAULTED。
// - CALL_TIMEOUT 套用到通道沒有明確設定的 SEND／RECEIVE_RESPONSE／RECEIVE 逾時，MAX_CLOSE_TIMEOUT 套用到 CLOSE 逾時（自訂）。
// - 範本：HTTP、HTTP_SSL、TCP 三種；範本與政策描述的通道屬性依「描述、範本」的順序套用（後者覆寫）。其他範本需要訊息層安全性，
//   回 WS_E_NOT_SUPPORTED。

namespace wsp {
constexpr std::uint32_t created=0,opening=1,open=2,closing=3,closed=4,faulted=5;
constexpr std::uint32_t no_index=0xFFFF;
constexpr std::uint32_t p_normal=0,p_array=1,p_array_count=2,p_messages=3;
} // namespace wsp

State::Proxy& proxy_of(State& st,std::uint64_t handle){
    const auto found=st.proxies.find(handle);if(found==st.proxies.end())wsx::fail(e_invalid_argument);return found->second;
}
State::Proxy& alive_proxy(State& st,std::uint64_t handle){
    const auto found=st.proxies.find(handle);if(found==st.proxies.end())wsx::fail(wsch::operation_aborted);return found->second;
}
Task<std::uint32_t> nested_channel(TypeCodec& c,std::string_view symbol,std::vector<std::uint64_t> args){
    Nested n(c);
    co_return co_await channel_call(n.inner,symbol,std::move(args));
}
void retire_proxy_blocks(State& st,State::Proxy& p){
    for(const auto block:p.blocks)st.garbage.push_back(block);
    p.blocks.clear();p.message_properties=0;p.message_property_count=0;
}
// 屬性陣列｛id, value, size｝的複本（陣列與各值放在代理擁有的客體區塊）。message 為真時是 WS_MESSAGE_PROPERTY：
// HEAP_PROPERTIES（9）、XML_READER_PROPERTIES（10）、XML_WRITER_PROPERTIES（11）的值是｛屬性陣列, 數量｝，內層陣列與其值也一併複製。
std::uint64_t copy_property_array(TypeCodec& c,State::Proxy& p,std::uint64_t list,std::uint32_t count,bool message){
    const auto& G=c.g();const auto u=c.unit();
    if(count>64 || (count && !list))wsx::fail(e_invalid_argument);
    if(!count)return 0;
    const auto array=c.ops.allocate(std::uint64_t{count}*3*u);if(!array)wsx::fail(e_out_of_memory);
    p.blocks.push_back(array);
    for(std::uint32_t i=0;i<count;++i){
        const auto at=list+std::uint64_t{i}*3*u;const auto id=G.u32(at);const auto source=G.ptr(at+u);const auto size=G.u32(at+2*u);
        if(size>4096 || (size && !source))wsx::fail(e_invalid_argument);
        std::uint64_t copy=0;
        if(size){
            copy=c.ops.allocate(size);if(!copy)wsx::fail(e_out_of_memory);p.blocks.push_back(copy);G.write(copy,G.bytes(source,size));
            if(message && (id==9 || id==10 || id==11)){
                if(size!=2*u)wsx::fail(e_invalid_argument);
                c.store_ptr(copy,copy_property_array(c,p,G.ptr(source),G.u32(source+u),false));
            }
        }
        const auto out=array+std::uint64_t{i}*3*u;c.zero(out,3*u);
        c.ops.memory.store(GuestAddress{out},32,id);c.store_ptr(out+u,copy);c.ops.memory.store(GuestAddress{out+2*u},32,size);
    }
    return array;
}
// WS_MESSAGE_PROPERTIES 的複本。
void copy_message_properties(TypeCodec& c,State::Proxy& p,std::uint64_t value){
    const auto& G=c.g();const auto u=c.unit();
    const auto count=G.u32(value+u);
    const auto array=copy_property_array(c,p,G.ptr(value),count,true);
    p.message_properties=array;p.message_property_count=array?count:0;
}
void apply_proxy_property(TypeCodec& c,State::Proxy& p,std::uint32_t id,std::uint64_t value,std::uint32_t size){
    const auto& G=c.g();
    if(!value)wsx::fail(e_invalid_argument);
    switch(id){
    case 0:if(size!=4)wsx::fail(e_invalid_argument);p.call_timeout=G.u32(value);break;
    case 1:if(size!=2*c.unit())wsx::fail(e_invalid_argument);retire_proxy_blocks(c.ops.st,p);copy_message_properties(c,p,value);break;
    case 2:if(size!=2)wsx::fail(e_invalid_argument);p.max_pool=G.u16(value);break;
    case 4:{if(size!=4)wsx::fail(e_invalid_argument);const auto v=G.u32(value);if(!v)wsx::fail(e_invalid_argument);p.max_pending=v;break;}
    case 5:if(size!=4)wsx::fail(e_invalid_argument);p.close_timeout=G.u32(value);break;
    case 6:if(size!=2)wsx::fail(e_invalid_argument);p.lang=G.u16(value);p.lang_set=true;break;
    default:wsx::fail(e_invalid_argument); // STATE 唯讀
    }
}
// 建立代理：內部通道、逾時套用、以一則測試訊息檢查 MESSAGE_PROPERTIES。
Task<int> create_proxy(TypeCodec& c,std::uint32_t type,std::uint32_t binding,std::uint64_t security,std::uint64_t properties,std::uint32_t count,
                       std::uint64_t channel_properties,std::uint32_t channel_count,std::uint64_t out){
    auto& st=c.ops.st;const auto& G=c.g();const auto u=c.unit();
    if(!out || count>16 || (count && !properties))wsx::fail(e_invalid_argument);
    c.ops.memory.check(GuestAddress{out},u,Access::Write);
    if(type!=wsch::t_request && type!=wsch::t_duplex_session)wsx::fail(e_invalid_argument);
    State::Proxy p;
    try{
        for(std::uint32_t i=0;i<count;++i){
            const auto at=properties+std::uint64_t{i}*3*u;
            apply_proxy_property(c,p,G.u32(at),G.ptr(at+u),G.u32(at+2*u));
        }
    }catch(...){retire_proxy_blocks(st,p);throw;}
    std::exception_ptr failure;std::uint64_t channel=0;
    try{
        const auto slot=c.scratch_block(u);c.store_ptr(slot,0);
        check(co_await nested_channel(c,"WsCreateChannel",{type,binding,channel_properties,channel_count,security,slot,c.error}));
        channel=G.ptr(slot);
        if(auto found=st.channels.find(channel);found!=st.channels.end() && found->second.binding!=wsch::custom){
            auto& ch=found->second;
            for(const auto slot_index:{wsch::send_timeout,wsch::response_timeout,wsch::receive_timeout})
                if(!((ch.explicit_timeouts>>slot_index)&1U))ch.timeouts[slot_index]=p.call_timeout;
            if(!((ch.explicit_timeouts>>wsch::close_timeout)&1U))ch.timeouts[wsch::close_timeout]=p.close_timeout;
        }
        // MESSAGE_PROPERTIES 的檢查
        const auto message=c.scratch_block(u);c.store_ptr(message,0);
        check(co_await nested_channel(c,"WsCreateMessageForChannel",{channel,p.message_properties,p.message_property_count,message,c.error}));
        (void)co_await nested_message(c,"WsFreeMessage",{G.ptr(message)});
    }catch(...){failure=std::current_exception();}
    if(failure){
        if(channel)(void)co_await nested_channel(c,"WsFreeChannel",{channel});
        retire_proxy_blocks(st,p);
        std::rethrow_exception(failure);
    }
    const auto handle=c.ops.allocate(16);
    if(!handle){(void)co_await nested_channel(c,"WsFreeChannel",{channel});retire_proxy_blocks(st,p);wsx::fail(e_out_of_memory);}
    p.channel=channel;
    st.proxies.emplace(handle,std::move(p));
    c.store_ptr(out,handle);
    co_return 0;
}
// WS_CHANNEL_PROPERTIES｛properties, count｝串接到 out（每項 3 個指標寬）。
void append_channel_properties(const Guest& G,std::uint64_t value,std::vector<std::string>& out){
    const auto u=G.unit();
    const auto list=G.ptr(value);const auto count=G.u32(value+u);
    if(count>64 || (count && !list))wsx::fail(e_invalid_argument);
    for(std::uint32_t i=0;i<count;++i)out.push_back(G.bytes(list+std::uint64_t{i}*3*u,3*u));
}
std::uint64_t guest_property_list(TypeCodec& c,const std::vector<std::string>& items){
    std::string all;for(const auto& item:items)all+=item;
    return items.empty()?0:guest_bytes(c,all);
}

// ======== WsCall ========
struct CallParameter {std::uint32_t type{},in{},out{};std::uint64_t argument{};};
struct CallBody {std::uint64_t element{},buffer{};std::uint32_t type{},size{};std::uint64_t description{};};
// 訊息描述的本體元素與值緩衝區（大小依型別）。
CallBody call_body(TypeCodec& c,std::uint64_t message_description){
    CallBody b;
    if(!message_description)return b;
    const auto& G=c.g();
    b.element=G.ptr(message_description+c.unit());
    if(!b.element)return b;
    b.type=G.u32(b.element+(G.x86?8:16));b.description=G.ptr(b.element+(G.x86?12:24));
    b.size=type_size(G,b.type,b.description);
    b.buffer=c.scratch_block(std::max<std::uint32_t>(b.size,1));c.zero(b.buffer,std::max<std::uint32_t>(b.size,1));
    return b;
}
// 參數對應到本體值中的位置與大小。
struct Slot {std::uint64_t offset{};std::uint32_t size{};};
Slot parameter_slot(TypeCodec& c,const CallBody& b,const CallParameter& p,std::uint32_t index){
    const auto& G=c.g();const auto u=c.unit();
    if(p.type==wsp::p_messages)wsx::fail(e_not_supported);
    if(p.type>wsp::p_messages || !b.element)wsx::fail(e_invalid_argument);
    if(b.type!=wst::t_struct){
        if(index || p.type!=wsp::p_normal)wsx::fail(e_invalid_argument);
        return {0,pointer_type(b.type)?u:b.size};
    }
    const auto s=struct_desc(G,b.description);
    if(index>=s.count)wsx::fail(e_invalid_argument);
    const auto f=struct_field(G,s,index);
    const bool repeating=f.mapping==wst::f_repeating || f.mapping==wst::f_repeating_choice || f.mapping==wst::f_repeating_any;
    Slot slot;
    if(p.type==wsp::p_normal){
        if(repeating)wsx::fail(e_invalid_argument);
        slot={f.offset,(f.options&wst::o_pointer) || pointer_type(f.type)?u:type_size(G,f.type,f.description)};
    }else if(p.type==wsp::p_array){
        if(!repeating)wsx::fail(e_invalid_argument);
        slot={f.offset,u};
    }else{
        if(!repeating)wsx::fail(e_invalid_argument);
        slot={f.count_offset,4};
    }
    if(slot.offset+slot.size>s.size)wsx::fail(e_invalid_argument);
    return slot;
}
// 回覆中未被理解的 mustUnderstand 標頭。
void check_understood(State& st,const State::Message& m){
    const auto ns=addressing_namespace(m.addressing);
    for(const auto it:header_elements(st,m)){
        if(!targeted(it->node,m.envelope) || !(header_flags(it->node,m.envelope)&1U))continue;
        const bool standard=!ns.empty() && it->node.ns.bytes==ns &&
            std::find(wsm::standard.begin()+1,wsm::standard.end(),it->node.local.bytes)!=wsm::standard.end();
        if(!standard && !m.understood.count(it->id))wsx::fail(e_invalid_format);
    }
}
// 進行中的呼叫數（MAX_PENDING_CALLS）。
struct PendingCall {
    State& st;std::uint64_t h;
    PendingCall(State& state,std::uint64_t handle):st(state),h(handle){++proxy_of(st,h).pending;}
    PendingCall(const PendingCall&)=delete;PendingCall& operator=(const PendingCall&)=delete;
    ~PendingCall(){if(const auto found=st.proxies.find(h);found!=st.proxies.end() && found->second.pending)--found->second.pending;}
};
Task<int> proxy_call(TypeCodec& c,std::uint64_t h,std::uint64_t operation,std::uint64_t arguments,std::uint64_t heap,
                     std::uint64_t properties,std::uint32_t property_count){
    auto& st=c.ops.st;const auto& G=c.g();const auto u=c.unit();
    const auto o=[&](unsigned x64,unsigned x86){return operation+(G.x86?x86:x64);};
    if(!operation || property_count>16 || (property_count && !properties))wsx::fail(e_invalid_argument);
    if(heap && !st.heaps.count(heap))wsx::fail(e_invalid_argument);
    // 呼叫屬性
    bool must_understand=true;std::uint64_t send_callback=0,send_state=0,receive_callback=0,receive_state=0;
    for(std::uint32_t i=0;i<property_count;++i){
        const auto at=properties+std::uint64_t{i}*3*u;const auto id=G.u32(at);const auto value=G.ptr(at+u);const auto size=G.u32(at+2*u);
        if(!value)wsx::fail(e_invalid_argument);
        switch(id){
        case 0:if(size!=4)wsx::fail(e_invalid_argument);must_understand=G.u32(value)!=0;break;
        case 1:if(size!=2*u)wsx::fail(e_invalid_argument);send_callback=G.ptr(value);send_state=G.ptr(value+u);break;
        case 2:if(size!=2*u)wsx::fail(e_invalid_argument);receive_callback=G.ptr(value);receive_state=G.ptr(value+u);break;
        case 3:if(size!=4)wsx::fail(e_invalid_argument);break; // CALL_ID：WsAbandonCall 才使用
        default:wsx::fail(e_invalid_argument);
        }
    }
    // 操作描述
    if(G.u32(operation)!=1)wsx::fail(e_invalid_argument);
    const auto input=G.ptr(o(8,4)),output=G.ptr(o(16,8));
    const auto count=G.u16(o(32,20));const auto list=G.ptr(o(40,24));
    if(!input || (count && !list) || (count && !arguments))wsx::fail(e_invalid_argument);
    std::vector<CallParameter> params;
    for(std::uint32_t i=0;i<count;++i){
        const auto at=list+8ULL*i;
        CallParameter p{G.u32(at),G.u16(at+4),G.u16(at+6),G.ptr(arguments+std::uint64_t{i}*u)};
        if(!p.argument)wsx::fail(e_invalid_argument);
        if(p.out!=wsp::no_index && (!output || !G.ptr(p.argument)))wsx::fail(e_invalid_argument);
        params.push_back(p);
    }
    {
        auto& p=proxy_of(st,h);
        if(p.state!=wsp::open)wsx::fail(e_invalid_operation);
        if(p.pending>=p.max_pending)wsx::fail(e_quota_exceeded);
    }
    PendingCall pending(st,h);
    // 同一代理的呼叫依序進行：通道一次只有一組請求與回覆（回覆不依 RelatesTo 對應），後到的呼叫在送出任何資料前等候，
    // 前一個呼叫結束時以事件喚醒（另有 50 毫秒的輪詢上限）。等候期間代理不再 OPEN 時回 WS_E_OPERATION_ABORTED。
    while(alive_proxy(st,h).calling){
        if(!alive_proxy(st,h).call_event){
            const auto event=(co_await api(c,"kernel32.dll","CreateEventW",{0,0,0,0}))&c.ops.mask();
            if(auto& again=alive_proxy(st,h);!again.call_event)again.call_event=event;
            else if(event)(void)co_await api(c,"kernel32.dll","CloseHandle",{event});
        }
        if(const auto event=alive_proxy(st,h).call_event)(void)co_await api(c,"kernel32.dll","WaitForSingleObject",{event,50});
        else (void)co_await api(c,"kernel32.dll","Sleep",{10});
        if(alive_proxy(st,h).state!=wsp::open)wsx::fail(wsch::operation_aborted);
    }
    // 例外路徑以 RAII 清除占用；正常結束時先明確清除並解除 armed，之後被喚醒的呼叫設下的占用不會被解構子清掉。
    struct Calling {State& st;std::uint64_t h;bool armed{true};
        ~Calling(){if(!armed)return;if(const auto found=st.proxies.find(h);found!=st.proxies.end())found->second.calling=false;}};
    alive_proxy(st,h).calling=true;Calling calling{st,h};
    // 請求本體
    const auto request_body=call_body(c,input);
    const auto reply_body=call_body(c,output);
    if(reply_body.element && !heap)wsx::fail(e_invalid_argument);
    std::vector<Slot> in_slots(params.size()),out_slots(params.size());
    for(std::size_t i=0;i<params.size();++i){
        const auto& p=params[i];
        if(p.in!=wsp::no_index){
            in_slots[i]=parameter_slot(c,request_body,p,p.in);
            const auto source=p.out!=wsp::no_index?G.ptr(p.argument):p.argument; // 輸入輸出參數多一層間接
            if(in_slots[i].size)G.write(request_body.buffer+in_slots[i].offset,G.bytes(source,in_slots[i].size));
        }
        if(p.out!=wsp::no_index)out_slots[i]=parameter_slot(c,reply_body,p,p.out);
    }
    const auto channel=alive_proxy(st,h).channel;
    const auto properties_list=alive_proxy(st,h).message_properties;const auto properties_count=alive_proxy(st,h).message_property_count;
    // 訊息
    std::uint64_t request=0,reply=0;
    std::exception_ptr failure;
    try{
        const auto slot=c.scratch_block(u);
        c.store_ptr(slot,0);
        check(co_await nested_channel(c,"WsCreateMessageForChannel",{channel,properties_list,properties_count,slot,c.error}));
        request=G.ptr(slot);
        check(co_await nested_message(c,"WsInitializeMessage",{request,2,0,c.error})); // WS_REQUEST_MESSAGE
        co_await set_action(c,request,input);
        if(send_callback)check(static_cast<std::uint32_t>(co_await service_callback::call(send_callback,{request,heap,send_state,c.error})));
        co_await write_start(c,channel,request);
        if(request_body.element){
            const auto option=pointer_type(request_body.type)?wst::w_pointer:wst::w_value;
            const auto size=pointer_type(request_body.type)?u:request_body.size;
            const auto hr=co_await nested_message(c,"WsWriteBody",{request,request_body.element,option,request_body.buffer,size,c.error});
            if(static_cast<std::int32_t>(hr)<0){abandon_write(st,channel);wsx::fail(hr);}
        }
        co_await write_end(c,channel,request);
        if(!output)co_await finish_one_way(c,channel);
        else{
            c.store_ptr(slot,0);
            check(co_await nested_channel(c,"WsCreateMessageForChannel",{channel,properties_list,properties_count,slot,c.error}));
            reply=G.ptr(slot);
            if(!co_await read_start(c,channel,reply))wsx::fail(wsch::endpoint_failure);
            bool reading=true;
            try{
                if(receive_callback)
                    check(static_cast<std::uint32_t>(co_await service_callback::call(receive_callback,{reply,heap,receive_state,c.error})));
                if(message_of(st,reply).fault && co_await faults_as_errors(c,channel)){
                    co_await store_received_fault(c,reply);wsx::fail(wsch::fault_received);
                }
                if(const auto expected=G.name(G.ptr(output));expected && !reply_action_matches(st,reply,expected->bytes))
                    wsx::fail(e_invalid_format);
                if(must_understand)check_understood(st,message_of(st,reply));
                if(reply_body.element){
                    const auto option=pointer_type(reply_body.type)?wst::r_pointer:wst::r_value;
                    const auto size=pointer_type(reply_body.type)?u:reply_body.size;
                    check(co_await nested_message(c,"WsReadBody",{reply,reply_body.element,option,heap,reply_body.buffer,size,c.error}));
                }
                reading=false;
                co_await read_end(c,channel,reply);
            }catch(...){
                if(reading)abandon_read(st,channel); // 讀取失敗：結束進行中的訊息，通道可繼續使用
                throw;
            }
            // 輸出參數
            for(std::size_t i=0;i<params.size();++i){
                const auto& p=params[i];if(p.out==wsp::no_index || !out_slots[i].size)continue;
                const auto target=G.ptr(p.argument);
                G.write(target,G.bytes(reply_body.buffer+out_slots[i].offset,out_slots[i].size));
            }
        }
    }catch(...){failure=std::current_exception();}
    if(request)(void)co_await nested_message(c,"WsFreeMessage",{request});
    if(reply)(void)co_await nested_message(c,"WsFreeMessage",{reply});
    if(const auto found=st.proxies.find(h);found!=st.proxies.end()){
        if(const auto ch=st.channels.find(channel);ch!=st.channels.end() && ch->second.state==wsch::faulted && found->second.state==wsp::open)
            found->second.state=wsp::faulted;
    }
    std::uint64_t wake=0;
    if(const auto found=st.proxies.find(h);found!=st.proxies.end()){found->second.calling=false;wake=found->second.call_event;}
    calling.armed=false;
    if(wake)(void)co_await api(c,"kernel32.dll","SetEvent",{wake});
    if(failure)std::rethrow_exception(failure);
    co_return 0;
}

// ======== 入口 ========
bool proxy_symbol(std::string_view s){
    static constexpr std::string_view names[]{"WsCreateServiceProxy","WsCreateServiceProxyFromTemplate","WsOpenServiceProxy","WsCloseServiceProxy",
        "WsAbortServiceProxy","WsResetServiceProxy","WsFreeServiceProxy","WsGetServiceProxyProperty","WsCall"};
    return std::find(std::begin(names),std::end(names),s)!=std::end(names);
}
unsigned proxy_argument_count(std::string_view s){
    if(s=="WsCreateServiceProxy")return 9;
    if(s=="WsCreateServiceProxyFromTemplate")return 10;
    if(s=="WsOpenServiceProxy")return 4;
    if(s=="WsCloseServiceProxy")return 3;
    if(s=="WsAbortServiceProxy" || s=="WsResetServiceProxy")return 2;
    if(s=="WsFreeServiceProxy")return 1;
    if(s=="WsGetServiceProxyProperty")return 5;
    if(s=="WsCall")return 8;
    return 0;
}
Task<std::uint32_t> proxy_call_entry(TypeCodec& c,std::string_view symbol,std::vector<std::uint64_t> a){
    auto& st=c.ops.st;const auto& G=c.g();const auto mask=c.ops.mask();const auto u=c.unit();
    const auto d=[&](std::size_t i){return static_cast<std::uint32_t>(a[i]);};
    const auto p=[&](std::size_t i){return a[i]&mask;};
    const auto h=p(0);
    std::uint32_t result=0;
    try{
        if(symbol=="WsCreateServiceProxy"){
            // (channelType, channelBinding, security, proxyProperties, count, channelProperties, count, WS_SERVICE_PROXY**, error)
            co_await create_proxy(c,d(0),d(1),p(2),p(3),d(4),p(5),d(6),p(7));
            co_return 0;
        }
        if(symbol=="WsCreateServiceProxyFromTemplate"){
            // (channelType, properties, count, templateType, templateValue, templateSize, templateDescription, descriptionSize, proxy**, error)
            const auto template_type=d(3);const auto value=p(4);const auto value_size=d(5);const auto description=p(6);const auto description_size=d(7);
            std::uint32_t binding=0,expected_value=0,expected_description=0;
            switch(template_type){
            case 0:binding=wsch::http;expected_value=expected_description=2*u;break;                   // HTTP
            case 1:binding=wsch::http;expected_value=7*u;expected_description=6*u;break;              // HTTP_SSL
            case 6:binding=wsch::tcp;expected_value=expected_description=2*u;break;                   // TCP
            default:
                if(template_type>13)wsx::fail(e_invalid_argument);
                wsx::fail(e_not_supported); // 標頭驗證、使用者名稱、Kerberos、SSPI 與安全性內容
            }
            if(!description || description_size!=expected_description)wsx::fail(e_invalid_argument);
            if(value ? value_size!=expected_value : value_size!=0)wsx::fail(e_invalid_argument);
            std::vector<std::string> channel_properties;
            append_channel_properties(G,description,channel_properties);
            if(value)append_channel_properties(G,value,channel_properties);
            std::uint64_t security=0;
            if(template_type==1){
                // WS_SSL_TRANSPORT_SECURITY_BINDING｛type, properties, count, localCertCredential｝與 WS_SECURITY_DESCRIPTION
                std::vector<std::string> binding_properties;
                const auto collect=[&](std::uint64_t at){
                    const auto list=G.ptr(at);const auto n=G.u32(at+u);
                    if(n>16 || (n && !list))wsx::fail(e_invalid_argument);
                    for(std::uint32_t k=0;k<n;++k)binding_properties.push_back(G.bytes(list+std::uint64_t{k}*3*u,3*u));
                };
                collect(description+4*u);
                if(value){collect(value+4*u);if(G.ptr(value+6*u))wsx::fail(e_not_supported);} // 用戶端憑證
                const auto ssl=c.scratch_block(4*u);c.zero(ssl,4*u);
                c.ops.memory.store(GuestAddress{ssl},32,1);c.store_ptr(ssl+u,guest_property_list(c,binding_properties));
                c.ops.memory.store(GuestAddress{ssl+2*u},32,static_cast<std::uint32_t>(binding_properties.size()));
                const auto bindings=c.scratch_block(u);c.store_ptr(bindings,ssl);
                security=c.scratch_block(4*u);c.zero(security,4*u);
                c.store_ptr(security,bindings);c.ops.memory.store(GuestAddress{security+u},32,1);
            }
            co_await create_proxy(c,d(0),binding,security,p(1),d(2),guest_property_list(c,channel_properties),
                static_cast<std::uint32_t>(channel_properties.size()),p(8));
            co_return 0;
        }
        if(symbol=="WsFreeServiceProxy"){
            if(!st.proxies.count(h))co_return 0;
            const auto channel=proxy_of(st,h).channel;const auto event=proxy_of(st,h).call_event;
            retire_proxy_blocks(st,proxy_of(st,h));
            st.proxies.erase(h);st.garbage.push_back(h);
            (void)co_await nested_channel(c,"WsFreeChannel",{channel});
            if(event)(void)co_await api(c,"kernel32.dll","CloseHandle",{event});
            co_return 0;
        }
        auto& p0=proxy_of(st,h);
        const auto channel=p0.channel;
        if(symbol=="WsGetServiceProxyProperty"){
            // (proxy, id, value, valueSize, error)
            const auto id=d(1);const auto value=p(2);const auto size=d(3);
            if(!value)wsx::fail(e_invalid_argument);
            c.ops.memory.check(GuestAddress{value},size,Access::Write);
            const auto put=[&](std::uint32_t expected,std::uint64_t v){
                if(size!=expected)wsx::fail(e_invalid_argument);
                c.ops.memory.store(GuestAddress{value},static_cast<std::uint8_t>(expected*8),v);};
            switch(id){
            case 0:put(4,p0.call_timeout);break;
            case 1:if(size!=2*u)wsx::fail(e_invalid_argument);c.store_ptr(value,p0.message_properties);
                   c.ops.memory.store(GuestAddress{value+u},32,p0.message_property_count);if(u==8)c.ops.memory.store(GuestAddress{value+12},32,0);break;
            case 2:put(2,p0.max_pool);break;
            case 3:put(4,p0.state);break;
            case 4:put(4,p0.max_pending);break;
            case 5:put(4,p0.close_timeout);break;
            case 6:{
                if(size!=2)wsx::fail(e_invalid_argument);
                std::uint32_t lang=p0.lang;
                if(!p0.lang_set)lang=static_cast<std::uint32_t>(co_await api(c,"kernel32.dll","GetUserDefaultLangID",{}))&0xFFFFU;
                c.ops.memory.store(GuestAddress{value},16,lang);break;
            }
            default:wsx::fail(e_invalid_argument);
            }
            co_return 0;
        }
        if(symbol=="WsOpenServiceProxy"){
            // (proxy, const WS_ENDPOINT_ADDRESS*, asyncContext, error)
            if(p0.state!=wsp::created)wsx::fail(e_invalid_operation);
            if(!p(1))wsx::fail(e_invalid_argument);
            p0.state=wsp::opening;const auto generation=p0.generation;
            const auto hr=co_await nested_channel(c,"WsOpenChannel",{channel,p(1),0,c.error});
            auto& again=alive_proxy(st,h);
            if(again.generation!=generation)wsx::fail(wsch::operation_aborted); // 開啟期間被中止（之後可能已重新開啟）
            if(again.state==wsp::opening)again.state=static_cast<std::int32_t>(hr)<0?wsp::faulted:wsp::open;
            check(hr);
            co_return 0;
        }
        if(symbol=="WsCloseServiceProxy"){
            if(p0.state!=wsp::open && p0.state!=wsp::faulted)wsx::fail(e_invalid_operation);
            p0.state=wsp::closing;
            std::uint32_t hr=0;
            if(const auto found=st.channels.find(channel);found!=st.channels.end()){
                const auto state=found->second.state;
                if(state==wsch::open || state==wsch::faulted)hr=co_await nested_channel(c,"WsCloseChannel",{channel,0,c.error});
                else if(state!=wsch::closed && state!=wsch::created)hr=co_await nested_channel(c,"WsAbortChannel",{channel,c.error});
            }
            alive_proxy(st,h).state=wsp::closed;
            co_return hr;
        }
        if(symbol=="WsAbortServiceProxy"){
            const auto previous=p0.state;++p0.generation;
            (void)co_await nested_channel(c,"WsAbortChannel",{channel,c.error});
            if(previous==wsp::opening){
                // 中止開啟：代理回到 CREATED，內部通道（中止後為 FAULTED）一併經 CLOSED 回到 CREATED，之後可直接重新開啟。
                if(const auto found=st.channels.find(channel);found!=st.channels.end() && found->second.state==wsch::faulted)
                    (void)co_await nested_channel(c,"WsCloseChannel",{channel,0,0});
                if(const auto found=st.channels.find(channel);found!=st.channels.end() && found->second.state==wsch::closed)
                    (void)co_await nested_channel(c,"WsResetChannel",{channel,0});
            }
            auto& again=alive_proxy(st,h);
            if(previous==wsp::opening)again.state=wsp::created;
            else if(previous==wsp::open)again.state=wsp::faulted;
            else if(previous==wsp::closing)again.state=wsp::closed;
            co_return 0;
        }
        if(symbol=="WsResetServiceProxy"){
            if(p0.state!=wsp::created && p0.state!=wsp::closed)wsx::fail(e_invalid_operation);
            if(const auto found=st.channels.find(channel);found!=st.channels.end() && found->second.state!=wsch::created)
                check(co_await nested_channel(c,"WsResetChannel",{channel,c.error}));
            {auto& reset=alive_proxy(st,h);reset.state=wsp::created;++reset.generation;}
            co_return 0;
        }
        if(symbol=="WsCall"){
            // (proxy, operation, arguments, heap, callProperties, count, asyncContext, error)
            co_await proxy_call(c,h,p(1),p(2),p(3),p(4),d(5));
            co_return 0;
        }
        wsx::fail(e_invalid_operation);
    }catch(const MemoryFault&){result=e_invalid_argument;}
    catch(const wsxml::Failure& f){result=f.code;}
    co_return result;
}
