// wsdapi 裝置代理（IWSDDeviceProxy、IWSDServiceProxy／IWSDServiceProxyEventing、IWSDEndpointProxy、IWSDAsyncResult）與事件接收；
// 由 windows_wsd_discovery.cpp 引入（狀態與 HTTP 伺服器在 wsd_device_host.inc）。
//
// 設計：
// - WSDCreateDeviceProxy／2／Advanced 建立物件並 Init。裝置位址：Advanced 的 IWSDAddress（序列化為 http URL）；否則 pszDeviceId 為 http
//   URL 時直接使用；其他（urn:uuid 等）以 WS-Discovery Resolve（IPv4 多播，10 秒）取第一個 http XAddrs。Init 以 WS-Transfer Get 取得
//   中繼資料（To 為裝置 ID），以內建型別表解析成 WSD_METADATA_SECTION_LIST（ThisModel／ThisDevice／Relationship 依 Dialect，其他 Dialect
//   依 XML 內容登錄的型別，找不到時留在 Any）。中繼資料屬於代理，最終 Release 時釋放；BeginGetMetadata 重新取得（舊的仍保留到代理釋放，
//   之前傳回的指標不失效）。https、WSDCreateDeviceProxy2 的設定參數為 E_NOTIMPL；pszLocalId、pSponsor 只檢查不使用。
// - 服務代理依 Relationship 的 Hosted（ServiceId 或 Types）建立，位址為第一個 http EPR；GetMetadata 以 mex GetMetadata 取得（屬於服務代理）。
//   服務代理持有裝置代理的參考；端點代理持有其所屬代理的參考。
// - 請求：以作業的 RequestType 序列化（Action 為 RequestType.Uri、To 為服務位址、ReplyTo 匿名），WinHTTP POST（逾時 21 秒）。雙向回應以
//   ResponseType 解析，本體為獨立的連結記憶體根區塊（WSD_SYNCHRONOUS_RESPONSE_CONTEXT.results，呼叫端以 WSDFreeLinkedMemory 釋放；
//   context.hr 為結果、messageParameters 為 NULL、eventHandle 不為 NULL 時 SetEvent）。SOAP 錯誤以內建型別解析，成為 GetFaultInfo 的結果
//   （屬於端點代理），請求回 E_FAIL；GetErrorInfo 為最近錯誤的說明（屬於端點代理）。ProcessFault 複製錯誤成為 GetFaultInfo 的結果。
// - 非同步（SendTwoWayRequestAsync、Begin*）在呼叫執行緒同步完成，傳回已完成的 IWSDAsyncResult 並呼叫 AsyncOperationComplete；
//   SetWaitHandle 對已完成者立即 SetEvent；GetEvent 填 WSD_EVENT（Soap 屬於結果物件，本體由呼叫端釋放）；Abort 對已完成者不做事。
// - 事件：Subscribe 送 Push 傳遞、DPWS Action 篩選（各作業 ResponseType，NULL 時 RequestType 的 Uri）、pExpires（未指定時不送）。NotifyTo
//   與 EndTo 為本程序的事件接收位址 http://<主要 IPv4>:<臨時連接埠>/<GUID>/<編號>（一條客體執行緒接聽全部訂閱，最後一個訂閱移除時停止）。
//   通知依 Action 找作業、以其型別表解析，呼叫 RequestStubFunction(pUnknown, NULL, 事件)；SubscriptionEnd 呼叫 SubscriptionEnded。
//   到期前 20% 自動 Renew（成功 SubscriptionRenewed，失敗 SubscriptionRenewalFailed 並移除）。Unsubscribe／Renew／GetStatus 送往
//   SubscriptionManager（ReferenceParameters 為 SOAP 標頭；UnsubscribeResponse 本體為空，以 Action 辨識）。輸出的 WSD_EVENTING_EXPIRES／Any 為獨立的連結記憶體，呼叫端釋放。

constexpr std::uint64_t resolve_timeout=10000;

// ======== 共用 ========
Task<std::uint32_t> inbound_limit(Ops& o){
    Scratch s(o,8);
    if(failed(static_cast<std::uint32_t>(co_await api(o,"wsdapi.dll","WSDGetConfigurationOption",{1,s.at,4}))))co_return 32768U;
    co_return std::max<std::uint32_t>(o.u32(s.at),1024);
}
struct Exchange {std::uint32_t hr{};std::uint32_t status{};std::optional<Message> msg;std::string error;};
bool is_fault(const Message& m){return m.body.ns==soap_ns && m.body.local=="Fault";}
std::string fault_reason(const Message& m){
    if(const auto* reason=child(m.body,soap_ns,"Reason"))if(const auto* text=child(*reason,soap_ns,"Text"))return trim(content(*text));
    return "SOAP fault";
}
Task<Exchange> soap_call(Ops& o,std::string url,std::string payload){
    Exchange x;
    const auto target=http_url(url);
    if(!target){x.hr=e_invalidarg;x.error="The address is not an HTTP URL.";co_return x;}
    if(target->secure){x.hr=e_notimpl;x.error="HTTPS is not supported.";co_return x;}
    const auto limit=co_await inbound_limit(o);
    std::string body;
    x.hr=co_await http_post(o,*target,payload,limit,body,x.status);
    if(x.hr){x.error="The HTTP request failed.";co_return x;}
    if(!body.empty())x.msg=parse_soap(body);
    if(x.msg && is_fault(*x.msg)){x.hr=e_fail;x.error=fault_reason(*x.msg);co_return x;}
    if(x.status!=200 && x.status!=202){x.hr=e_fail;x.error="HTTP status "+std::to_string(x.status)+".";}
    co_return x;
}
std::string request_envelope(Ops& o,const std::string& to,std::string_view action,const std::string& headers,const std::string& body,const std::string& declarations){
    return dpws_envelope(v2005,to,action,new_id(o),{},true,headers,body,declarations);
}
// IWSDAddress 或 WS-Discovery Resolve 取得的 http 位址。
Task<std::optional<std::string>> resolve_device(Ops& o,std::string id){
    Scratch s(o,640+65536);
    if(static_cast<std::uint32_t>(co_await api(o,"ws2_32.dll","WSAStartup",{0x0202,s.at+64})))co_return std::nullopt;
    std::optional<std::string> found;
    std::uint64_t socket=0;
    if(!co_await open_socket(o,2,false,socket)){
        const auto message=new_id(o);
        const auto payload=envelope(v2005,v2005.to,action_of(v2005,"Resolve"),message,{},std::nullopt,{},"<wsd:Resolve>"+epr_xml(id,{},{})+"</wsd:Resolve>");
        (void)co_await send_to(o,socket,group_address(2),payload);
        const auto deadline=now_ms()+resolve_timeout;
        while(!found && now_ms()<deadline){
            if(!co_await readable(o,socket,std::min<std::uint64_t>(deadline-now_ms(),poll_interval)))continue;
            o.put32(s.at,128);
            const auto got=static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","recvfrom",{socket,s.at+640,65536,0,s.at+128,s.at}));
            if(got<=0)continue;
            const auto data=o.read(s.at+640,static_cast<std::size_t>(got));
            const auto msg=parse_message(std::string(data.begin(),data.end()));
            if(!msg || msg->relates_to!=message || msg->body.local!="ResolveMatches")continue;
            for(const auto& k:msg->body.kids){
                if(k.text || k.local!="ResolveMatch")continue;
                for(const auto& x:parse_entry(k,*msg->version).xaddrs)if(const auto url=http_url(x);url && !found)found=x;
            }
        }
        (void)co_await api(o,"ws2_32.dll","closesocket",{socket});
    }
    (void)co_await api(o,"ws2_32.dll","WSACleanup",{});
    co_return found;
}
// 結構的釋放（WSDFreeLinkedMemory 的根區塊）。
void unlink_all(Ops& o,std::vector<std::uint64_t> roots){for(const auto r:roots)if(r)o.unlink(r);}

// ======== 裝置代理：中繼資料 ========
struct MetadataResult {std::uint32_t hr{};std::uint64_t root{},sections{};std::string error;};
Task<MetadataResult> fetch_metadata(Ops& o,std::string url,std::string to,std::string action,std::string body,std::shared_ptr<Schema> schema,
                                    std::uint64_t context,std::string expected_body){
    MetadataResult r;
    auto x=co_await soap_call(o,url,request_envelope(o,to,action,{},body,{}));
    if(x.hr){r.hr=x.hr;r.error=x.error;co_return r;}
    if(!x.msg || x.msg->body.ns!=ns_mex || x.msg->body.local!=expected_body){r.hr=e_fail;r.error="The metadata response is not valid.";co_return r;}
    refresh(o,*schema,context);
    XNode parent;parent.kids.push_back(x.msg->body);
    std::uint64_t root=0;std::optional<std::uint32_t> error;
    try{const auto block=read_body(o,*schema,metadata_table(o.u()),parent,root);r.sections=o.ptr(block);}
    catch(const Failure& f){error=f.code;}
    if(error){if(root)o.unlink(root);r.hr=*error;r.error="The metadata could not be parsed.";co_return r;}
    r.root=root;
    co_return r;
}
void index_metadata(Ops& o,DeviceProxy& p){
    const auto u=o.u();p.model=p.device=p.host=0;std::size_t guard=0;
    for(auto list=p.sections;list && guard<list_limit;list=o.ptr(list),++guard){
        const auto section=o.ptr(list+u);if(!section)continue;
        const auto dialect=o.text(o.ptr(section));if(!dialect)continue;
        const auto d=to8(*dialect);const auto data=o.ptr(section+2ULL*u);
        if(d==dialect_model && !p.model)p.model=data;
        else if(d==dialect_device && !p.device)p.device=data;
        else if(d==dialect_relationship && !p.host && data){
            const auto type=o.text(o.ptr(data));
            if(!type || to8(*type)==relationship_host)p.host=o.ptr(data+u);
        }
    }
}
Task<std::uint32_t> device_metadata(Ops& o,std::shared_ptr<DeviceProxy> p,std::vector<std::uint64_t>& retired){
    const auto r=co_await fetch_metadata(o,p->url,p->device_id,std::string(action_get),{},p->schema,p->context,"Metadata");
    if(r.hr)co_return r.hr;
    if(p->metadata)retired.push_back(p->metadata);
    p->metadata=r.root;p->sections=r.sections;
    index_metadata(o,*p);
    co_return 0;
}

// ======== 物件建立 ========
std::uint64_t make_endpoint(Ops& o,std::uint64_t owner,const std::string& url,const std::string& to){
    const auto object=new_object(o,"internal-wsd-endpoint-proxy");
    EndpointProxy ep;ep.owner=owner;ep.url=url;ep.to=to;dev(o).endpoints.emplace(object,std::move(ep));
    return object;
}
// 代理物件的參考（端點代理與非同步結果持有其所屬代理）。
Task<int> hold(Ops& o,std::uint64_t object){if(object)(void)co_await com(o,object,1,{});co_return 0;}
Task<int> drop(Ops& o,std::uint64_t object){if(object)(void)co_await com(o,object,2,{});co_return 0;}
std::shared_ptr<Schema> owner_schema(Ops& o,std::uint64_t owner,std::uint64_t& context){
    auto& d=dev(o);
    if(const auto s=d.services.find(owner);s!=d.services.end()){context=s->second->context;return s->second->schema;}
    if(const auto p=d.devices.find(owner);p!=d.devices.end()){context=p->second->context;return p->second->schema;}
    return nullptr;
}
Task<std::uint64_t> make_result(Ops& o,int kind,std::uint64_t owner,std::uint64_t state,std::uint64_t callback){
    const auto object=new_object(o,"internal-wsd-async-result");
    AsyncResult r;r.kind=kind;r.owner=owner;r.state=state;r.callback=callback;r.completed=true;
    dev(o).results.emplace(object,std::move(r));
    (void)co_await hold(o,owner);(void)co_await hold(o,state);(void)co_await hold(o,callback);
    co_return object;
}
// 完成通知：IWSDAsyncCallback::AsyncOperationComplete(結果, 狀態)。
Task<int> complete(Ops& o,std::uint64_t result){
    const auto found=dev(o).results.find(result);if(found==dev(o).results.end())co_return 0;
    const auto callback=found->second.callback,state=found->second.state;
    if(callback)(void)co_await com(o,callback,3,{result,state});
    co_return 0;
}
// 服務代理（建立或沿用快取；傳回已 AddRef 的物件）。
Task<std::uint64_t> service_proxy(Ops& o,std::uint64_t device,std::shared_ptr<DeviceProxy> p,std::uint64_t sm){
    const auto u=o.u();
    std::string id,url;
    if(const auto t=o.text(o.ptr(sm+2ULL*u)))id=to8(*t);
    std::size_t guard=0;
    for(auto list=o.ptr(sm);list && guard<list_limit;list=o.ptr(list),++guard)
        if(const auto epr=o.ptr(list+u))if(const auto a=o.text(o.ptr(epr))){const auto text=to8(*a);if(http_url(text) && url.empty())url=text;}
    if(url.empty())co_return 0;
    const auto key=id.empty()?url:id;
    if(const auto found=p->services.find(key);found!=p->services.end()){(void)co_await hold(o,found->second);co_return found->second;}
    const auto object=new_object(o,"internal-wsd-service-proxy");
    auto sp=std::make_shared<ServiceProxy>();sp->device=device;sp->id=id;sp->url=url;sp->schema=p->schema;sp->context=p->context;
    dev(o).services.emplace(object,sp);p->services.emplace(key,object);
    (void)co_await hold(o,device);
    co_return object;
}

// ======== IWSDDeviceProxy ========
Task<std::uint32_t> device_init(Ops& o,std::uint64_t object,std::shared_ptr<DeviceProxy> p,std::uint64_t device_id,std::uint64_t address,
                                std::uint64_t local,std::uint64_t context){
    if(p->initialized)co_return invalid_state;
    const auto id=o.text(device_id);if(!id || id->empty())co_return e_invalidarg;
    if(local){const auto l=o.text(local);if(!l)co_return e_invalidarg;}
    p->device_id=to8(*id);
    std::optional<std::string> url;
    if(address){url=co_await address_url(o,address);if(!url || !http_url(*url))co_return e_invalidarg;}
    else if(http_url(p->device_id))url=p->device_id;
    else url=co_await resolve_device(o,p->device_id);
    if(!url)co_return 0x80070002U;   // HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)：找不到裝置
    if(http_url(*url)->secure)co_return e_notimpl;
    p->url=*url;
    if(context)(void)co_await com(o,context,1,{});
    else{
        Scratch s(o,16);
        const auto hr=co_await service_callback::call(o.entry("wsdapi.dll","WSDXMLCreateContext"),{s.at});
        if(failed(hr))co_return hr;
        context=o.ptr(s.at);if(!context)co_return e_outofmemory;
    }
    p->context=context;
    std::vector<std::uint64_t> retired;
    const auto hr=co_await device_metadata(o,p,retired);
    unlink_all(o,retired);
    if(hr)co_return hr;
    p->initialized=true;(void)object;
    co_return 0;
}
Task<int> release_device(Ops& o,std::uint64_t object,std::shared_ptr<DeviceProxy> p){
    dev(o).devices.erase(object);o.release_heap(object);
    if(p->metadata)o.unlink(p->metadata);
    unlink_all(o,std::exchange(p->retired,{}));
    if(p->context)(void)co_await com(o,p->context,2,{});
    co_return 0;
}
Task<std::uint32_t> device_proxy_call(Ops& o,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();const auto object=a[0]&mask;const auto u=o.u();
    auto& d=dev(o);
    const auto found=d.devices.find(object);
    if(found==d.devices.end())co_return name=="AddRef" || name=="Release"?0U:e_invalidarg;
    const auto p=found->second;
    if(name=="QueryInterface")co_return query_of(o,object,a[1]&mask,a[2]&mask,{iid_device_proxy},p->references);
    if(name=="AddRef")co_return ++p->references;
    if(name=="Release"){if(--p->references)co_return p->references;(void)co_await release_device(o,object,p);co_return 0;}
    if(name=="Init")co_return co_await device_init(o,object,p,a[1]&mask,a[2]&mask,a[3]&mask,a[4]&mask);
    if(!p->initialized)co_return e_abort;
    const auto out=a[1]&mask;
    if(name=="BeginGetMetadata"){
        if(!out)co_return e_pointer;
        o.put(out,0);
        std::vector<std::uint64_t> retired;
        const auto hr=co_await device_metadata(o,p,retired);
        p->retired.insert(p->retired.end(),retired.begin(),retired.end());   // 舊中繼資料保留到代理釋放（先前傳回的指標仍指向它）
        const auto result=co_await make_result(o,1,object,0,0);
        dev(o).results.at(result).hr=hr;
        o.put(out,result);
        co_return 0;
    }
    if(name=="EndGetMetadata"){
        const auto found_result=d.results.find(out);
        if(found_result==d.results.end() || found_result->second.kind!=1 || found_result->second.owner!=object)co_return e_invalidarg;
        co_return found_result->second.hr;
    }
    if(!out)co_return e_pointer;
    if(name=="GetHostMetadata"){o.put(out,p->host);co_return p->host?0U:e_fail;}
    if(name=="GetThisModelMetadata"){o.put(out,p->model);co_return p->model?0U:e_fail;}
    if(name=="GetThisDeviceMetadata"){o.put(out,p->device);co_return p->device?0U:e_fail;}
    if(name=="GetAllMetadata"){o.put(out,p->sections);co_return 0;}
    if(name=="GetEndpointProxy"){
        if(!p->endpoint){p->endpoint=make_endpoint(o,object,p->url,p->device_id);(void)co_await hold(o,object);}
        else ++d.endpoints.at(p->endpoint).references;
        o.put(out,p->endpoint);
        co_return 0;
    }
    if(name=="GetServiceProxyById" || name=="GetServiceProxyByType"){
        // (pszServiceId／pType, ppServiceProxy)
        const auto result=a[2]&mask;if(!result)co_return e_pointer;
        o.put(result,0);
        std::optional<std::string> id;std::optional<QName> type;
        if(name=="GetServiceProxyById"){const auto t=o.text(out);if(!t || t->empty())co_return e_invalidarg;id=to8(*t);}
        else type=read_name(o,out);
        if(!p->host)co_return e_fail;
        std::size_t guard=0;
        for(auto list=o.ptr(p->host+u);list && guard<list_limit;list=o.ptr(list),++guard){
            const auto sm=o.ptr(list+u);if(!sm)continue;
            bool match=false;
            if(id){if(const auto t=o.text(o.ptr(sm+2ULL*u)))match=to8(*t)==*id;}
            else for(const auto& t:read_names(o,o.ptr(sm+u)))if(same(t,*type))match=true;
            if(!match)continue;
            const auto sp=co_await service_proxy(o,object,p,sm);
            if(!sp)continue;
            o.put(result,sp);
            co_return 0;
        }
        co_return e_fail;
    }
    co_return e_notimpl;
}

// ======== IWSDEndpointProxy ========
struct Outcome {std::uint32_t hr{};std::uint64_t body{},soap{};};
void set_error(Ops& o,EndpointProxy& ep,const std::string& text){
    ep.error=to16(text);
    if(ep.error_text)o.release_heap(std::exchange(ep.error_text,0));
    if(!text.empty())ep.error_text=o.heap_string(ep.error);
}
Task<Outcome> endpoint_request(Ops& o,std::uint64_t endpoint,std::uint64_t body,std::uint64_t op,bool two_way){
    Outcome r;const auto u=o.u();
    auto& d=dev(o);
    const auto found=d.endpoints.find(endpoint);if(found==d.endpoints.end()){r.hr=e_abort;co_return r;}
    const auto url=found->second.url,to=found->second.to;const auto owner=found->second.owner;
    std::uint64_t context=0;const auto schema=owner_schema(o,owner,context);
    if(!schema){r.hr=e_abort;co_return r;}
    if(!op){r.hr=e_invalidarg;co_return r;}
    const auto request_type=o.ptr(op),response_type=o.ptr(op+u);const auto action=type_uri(o,request_type);
    if(!request_type || !action){r.hr=e_invalidarg;co_return r;}
    refresh(o,*schema,context);
    std::string xml,declarations;
    {
        std::optional<std::uint32_t> error;
        try{Writer w(o,*schema,v2005.wsa);xml=w.body(*xml_type(o,*schema,request_type),body);declarations=w.declarations();}
        catch(const Failure& f){error=f.code;}
        if(error){r.hr=*error;co_return r;}
    }
    auto x=co_await soap_call(o,url,request_envelope(o,to,*action,{},xml,declarations));
    const auto again=dev(o).endpoints.find(endpoint);
    if(again==dev(o).endpoints.end()){r.hr=e_abort;co_return r;}
    auto& ep=again->second;
    set_error(o,ep,x.error);
    if(x.msg && is_fault(*x.msg)){
        XNode parent;parent.kids.push_back(x.msg->body);std::uint64_t root=0;
        try{(void)read_body(o,*schema,*builtin_type(o,*schema,8),parent,root);}catch(const Failure&){if(root)o.unlink(root);root=0;}
        if(ep.fault)o.unlink(ep.fault);
        ep.fault=root;
    }
    if(x.hr){r.hr=x.hr;co_return r;}
    if(!two_way || !response_type)co_return r;
    if(!x.msg || x.status!=200){r.hr=e_fail;set_error(o,ep,"The response is missing.");co_return r;}
    XNode parent;if(!x.msg->body.local.empty())parent.kids.push_back(x.msg->body);
    std::uint64_t root=0;std::optional<std::uint32_t> error;
    try{
        r.body=read_body(o,*schema,*xml_type(o,*schema,response_type),parent,root);
        r.soap=o.alloc(0,12ULL*u);soap_header(o,r.soap,*x.msg);o.put(r.soap+10ULL*u,r.body);o.put(r.soap+11ULL*u,response_type);
    }catch(const Failure& f){error=f.code;}
    if(error){
        if(root)o.unlink(root);
        if(r.soap)o.unlink(r.soap);
        r={};r.hr=*error;set_error(o,ep,"The response does not match the operation.");co_return r;
    }
    if(r.body!=root && root){o.unlink(root);r.body=0;}   // 本體不是根區塊（不應發生）時不交出
    co_return r;
}
Task<std::uint32_t> endpoint_proxy_call(Ops& o,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();const auto object=a[0]&mask;const auto u=o.u();
    auto& d=dev(o);
    const auto found=d.endpoints.find(object);
    if(found==d.endpoints.end())co_return name=="AddRef" || name=="Release"?0U:e_invalidarg;
    auto& ep=found->second;
    if(name=="QueryInterface")co_return query_of(o,object,a[1]&mask,a[2]&mask,{iid_endpoint_proxy},ep.references);
    if(name=="AddRef")co_return ++ep.references;
    if(name=="Release"){
        if(--ep.references)co_return ep.references;
        const auto owner=ep.owner;
        if(ep.fault)o.unlink(ep.fault);
        if(ep.error_text)o.release_heap(ep.error_text);
        d.endpoints.erase(found);o.release_heap(object);
        if(const auto s=d.services.find(owner);s!=d.services.end() && s->second->endpoint==object)s->second->endpoint=0;
        if(const auto p=d.devices.find(owner);p!=d.devices.end() && p->second->endpoint==object)p->second->endpoint=0;
        (void)co_await drop(o,owner);
        co_return 0;
    }
    if(name=="SendOneWayRequest"){
        ++ep.references;
        const auto r=co_await endpoint_request(o,object,a[1]&mask,a[2]&mask,false);
        (void)co_await endpoint_proxy_call(o,"Release",{object});
        co_return r.hr;
    }
    if(name=="SendTwoWayRequest"){
        const auto context=a[3]&mask;
        ++ep.references;
        const auto r=co_await endpoint_request(o,object,a[1]&mask,a[2]&mask,true);
        (void)co_await endpoint_proxy_call(o,"Release",{object});
        if(r.soap)o.unlink(r.soap);
        if(context){
            o.put32(context,r.hr);o.put(context+2ULL*u,0);o.put(context+3ULL*u,r.body);
            if(const auto event=o.ptr(context+u))(void)co_await api(o,"kernel32.dll","SetEvent",{event});
        }else if(r.body)o.unlink(r.body);
        co_return r.hr;
    }
    if(name=="SendTwoWayRequestAsync"){
        // (pBody, pOperation, pAsyncState, pCallback, ppResult)
        const auto out=a[5]&mask;if(!out)co_return e_pointer;
        o.put(out,0);
        ++ep.references;
        const auto r=co_await endpoint_request(o,object,a[1]&mask,a[2]&mask,true);
        const auto result=co_await make_result(o,0,object,a[3]&mask,a[4]&mask);
        (void)co_await endpoint_proxy_call(o,"Release",{object});
        auto& res=dev(o).results.at(result);res.hr=r.hr;res.root=r.soap;res.endpoint=object;
        if(r.soap){
            res.event=o.alloc(r.soap,8+7ULL*u);
            o.put32(res.event,r.hr);o.put32(res.event+4,1);o.put(res.event+8+4ULL*u,r.soap);o.put(res.event+8+5ULL*u,a[2]&mask);
        }
        o.put(out,result);
        (void)co_await complete(o,result);
        co_return 0;
    }
    if(name=="AbortAsyncOperation"){const auto r=d.results.find(a[1]&mask);co_return r==d.results.end()?e_invalidarg:0U;}
    if(name=="ProcessFault"){
        const auto fault=a[1]&mask;if(!fault)co_return e_invalidarg;
        std::uint64_t context=0;const auto schema=owner_schema(o,ep.owner,context);if(!schema)co_return e_abort;
        refresh(o,*schema,context);
        std::uint64_t root=0;std::optional<std::uint32_t> error;
        try{
            Writer w(o,*schema,v2005.wsa);
            const auto xml=w.body(*builtin_type(o,*schema,8),fault);
            const auto doc=parse_xml("<r"+all_declarations(w)+">"+xml+"</r>");
            if(!doc)fail(e_invalidarg);
            (void)read_body(o,*schema,*builtin_type(o,*schema,8),*doc,root);
        }catch(const Failure& f){error=f.code;}
        if(error){if(root)o.unlink(root);co_return *error;}
        auto& again=dev(o).endpoints.at(object);
        if(again.fault)o.unlink(again.fault);
        again.fault=root;
        co_return 0;
    }
    const auto out=a[1]&mask;if(!out)co_return e_pointer;
    if(name=="GetErrorInfo"){o.put(out,ep.error_text);co_return ep.error_text?0U:e_fail;}
    if(name=="GetFaultInfo"){o.put(out,ep.fault);co_return ep.fault?0U:e_fail;}
    co_return e_notimpl;
}

// ======== IWSDAsyncResult ========
Task<std::uint32_t> async_result_call(Ops& o,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();const auto object=a[0]&mask;const auto u=o.u();
    auto& d=dev(o);
    const auto found=d.results.find(object);
    if(found==d.results.end())co_return name=="AddRef" || name=="Release"?0U:e_invalidarg;
    auto& r=found->second;
    if(name=="QueryInterface")co_return query_of(o,object,a[1]&mask,a[2]&mask,{iid_async_result},r.references);
    if(name=="AddRef")co_return ++r.references;
    if(name=="Release"){
        if(--r.references)co_return r.references;
        const auto held=std::vector<std::uint64_t>{r.owner,r.state,r.callback};
        if(r.root)o.unlink(r.root);
        for(const auto x:{r.expires,r.any})if(x)o.unlink(x);
        d.results.erase(found);o.release_heap(object);
        for(const auto x:held)(void)co_await drop(o,x);
        co_return 0;
    }
    if(name=="SetCallback"){
        const auto callback=a[1]&mask,state=a[2]&mask;
        (void)co_await hold(o,callback);(void)co_await hold(o,state);
        auto& again=dev(o).results.at(object);
        const auto old_callback=std::exchange(again.callback,callback),old_state=std::exchange(again.state,state);
        (void)co_await drop(o,old_callback);(void)co_await drop(o,old_state);
        if(callback)(void)co_await complete(o,object);
        co_return 0;
    }
    if(name=="SetWaitHandle"){
        const auto handle=a[1]&mask;r.wait=handle;
        if(handle)(void)co_await api(o,"kernel32.dll","SetEvent",{handle});
        co_return 0;
    }
    if(name=="HasCompleted")co_return r.completed?0U:s_false;
    if(name=="Abort"){r.aborted=true;co_return 0;}
    const auto out=a[1]&mask;if(!out)co_return e_pointer;
    if(name=="GetAsyncState"){o.put(out,r.state);if(r.state)(void)co_await com(o,r.state,1,{});co_return r.state?0U:e_fail;}
    if(name=="GetEvent"){
        o.write(out,Bytes(static_cast<std::size_t>(8+7ULL*u),0));
        o.put32(out,r.hr);
        if(r.event)o.write(out,o.read(r.event,static_cast<std::size_t>(8+7ULL*u)));
        co_return r.event?0U:(r.hr?r.hr:e_fail);
    }
    if(name=="GetEndpointProxy"){
        o.put(out,r.endpoint);
        if(r.endpoint)(void)co_await com(o,r.endpoint,1,{});
        co_return r.endpoint?0U:e_fail;
    }
    co_return e_notimpl;
}

// ======== 事件接收 ========
Task<std::uint32_t> sink_start(Ops& o){
    auto& sk=dev(o).sink;
    while(sk.starting)(void)co_await api(o,"kernel32.dll","Sleep",{10});
    if(sk.running)co_return 0;
    sk.starting=true;
    struct Starting {EventSink& s;~Starting(){s.starting=false;}} guard{sk};
    Scratch s(o,640);
    if(const auto code=co_await api(o,"ws2_32.dll","WSAStartup",{0x0202,s.at+64});static_cast<std::uint32_t>(code))co_return win32(code);
    const auto ip=co_await primary_ip(o);
    std::uint64_t listener=0;std::uint16_t port=0;
    auto hr=co_await tcp_listen(o,0,listener,port);
    if(!hr){
        sk.base="http://"+ip+":"+std::to_string(port)+"/"+new_id(o).substr(9)+"/";
        sk.running=true;const auto generation=++sk.generation;
        Job job{nullptr,generation,{Sock{listener,2,true}},false,{},{},{},1,true};
        hr=co_await start_server(o,std::move(job),sk.thread,sk.thread_id);
        if(hr)sk.running=false;
    }
    if(hr){
        if(listener)(void)co_await api(o,"ws2_32.dll","closesocket",{listener});
        (void)co_await api(o,"ws2_32.dll","WSACleanup",{});
    }
    co_return hr;
}
Task<int> sink_stop_if_idle(Ops& o){
    auto& d=dev(o);
    if(!d.subscribers.empty() || d.sink.pending || !d.sink.running)co_return 0;
    d.sink.running=false;++d.sink.generation;
    (void)co_await join_server(o,std::exchange(d.sink.thread,0),d.sink.thread_id);
    co_return 0;
}
std::string event_action(Ops& o,std::uint64_t op){
    const auto u=o.u();const auto type=o.ptr(op+u)?o.ptr(op+u):o.ptr(op);
    return type_uri(o,type).value_or(std::string());
}
// IWSDEventingStatus 回呼（slot 3 SubscriptionRenewed(action)、4 SubscriptionRenewalFailed(action, hr)、5 SubscriptionEnded(action)）。
Task<int> eventing_status(Ops& o,Subscriber sub,unsigned slot,std::uint32_t hr){
    const auto s=dev(o).services.find(sub.service);if(s==dev(o).services.end())co_return 0;
    const auto status=s->second->status;if(!status)co_return 0;
    (void)co_await com(o,status,1,{});
    for(std::uint32_t i=0;i<sub.count;++i){
        const auto action=event_action(o,sub.operations+std::uint64_t{i}*3*o.u());if(action.empty())continue;
        const auto text=o.heap_string(to16(action));
        if(slot==4)(void)co_await com(o,status,slot,{text,hr});else (void)co_await com(o,status,slot,{text});
        o.release_heap(text);
    }
    (void)co_await com(o,status,2,{});
    co_return 0;
}
Task<int> forget(Ops& o,std::string key){
    auto& d=dev(o);
    const auto found=d.subscribers.find(key);if(found==d.subscribers.end())co_return 0;
    const auto sink=found->second.sink;
    d.subscribers.erase(found);
    (void)co_await drop(o,sink);
    (void)co_await sink_stop_if_idle(o);
    co_return 0;
}
// 訂閱管理請求（Renew／GetStatus／Unsubscribe）；回應本體在 response。
Task<std::uint32_t> manage(Ops& o,Subscriber sub,std::string name,std::string inner,XNode& response){
    std::string headers;for(const auto& p:sub.parameters)headers+=node_xml(p);
    const auto body="<wse:"+name+" xmlns:wse=\""+std::string(ns_wse)+"\">"+inner+"</wse:"+name+">";
    auto x=co_await soap_call(o,sub.manager,request_envelope(o,sub.manager,std::string(ns_wse)+"/"+name,headers,body,{}));
    if(x.hr)co_return x.hr;
    if(!x.msg)co_return e_fail;
    const bool by_body=x.msg->body.ns==ns_wse && x.msg->body.local==name+"Response";
    // WS-Eventing 2004/08：UnsubscribeResponse 的本體是空的，以 Action 辨識。
    const bool by_action=x.msg->body.local.empty() && x.msg->action==std::string(ns_wse)+"/"+name+"Response";
    if(!by_body && !(name=="Unsubscribe" && by_action))co_return e_fail;
    response=x.msg->body;
    co_return 0;
}
std::uint64_t expiry_of(const XNode* e){
    if(!e)return 0;
    const auto d=duration_value(trim(content(*e)));return d && le32(*d,0)?duration_ms(*d):0;
}
Task<int> sink_tick(Ops& o,std::uint64_t generation){
    auto& d=dev(o);const auto now=now_ms();
    std::vector<std::string> due;
    for(auto& [key,sub]:d.subscribers)if(sub.duration && !sub.renewing && now+sub.duration/5>=sub.expires){sub.renewing=true;due.push_back(key);}
    for(const auto& key:due){
        if(!d.sink.running || d.sink.generation!=generation)break;
        const auto found=d.subscribers.find(key);if(found==d.subscribers.end())continue;
        const auto sub=found->second;
        XNode response;
        const auto hr=co_await manage(o,sub,"Renew","<wse:Expires>"+duration_of(sub.duration)+"</wse:Expires>",response);
        const auto again=dev(o).subscribers.find(key);if(again==dev(o).subscribers.end())continue;
        again->second.renewing=false;
        if(!hr){
            const auto granted=expiry_of(child(response,ns_wse,"Expires"));
            if(granted)again->second.duration=granted;
            again->second.expires=now_ms()+(granted?granted:sub.duration);
            (void)co_await eventing_status(o,sub,3,0);
        }else{
            (void)co_await eventing_status(o,sub,4,hr);
            (void)co_await forget(o,key);
        }
    }
    co_return 0;
}
Task<HttpReply> sink_request(Ops& o,std::uint64_t generation,HttpRequest req){
    auto& d=dev(o);
    if(!d.sink.running || d.sink.generation!=generation)co_return HttpReply{503,{}};
    if(req.method!="POST")co_return HttpReply{405,{}};
    auto path=req.path.substr(0,req.path.find('?'));
    std::string key;
    for(const auto& [k,sub]:d.subscribers){
        const auto url=http_url(sub.path);
        if(url && to8(url->path)==path)key=k;
    }
    if(key.empty())co_return HttpReply{404,{}};
    const auto msg=parse_soap(req.body);if(!msg)co_return HttpReply{400,{}};
    const auto sub=d.subscribers.at(key);
    if(msg->action==std::string(ns_wse)+"/SubscriptionEnd"){
        (void)co_await eventing_status(o,sub,5,0);
        (void)co_await forget(o,key);
        co_return HttpReply{202,{}};
    }
    const auto u=o.u();
    std::uint64_t op=0,type=0;
    for(std::uint32_t i=0;i<sub.count && !op;++i){
        const auto candidate=sub.operations+std::uint64_t{i}*3*u;
        for(const auto t:{o.ptr(candidate+u),o.ptr(candidate)})if(t && type_uri(o,t)==msg->action){op=candidate;type=t;break;}
    }
    if(!op)co_return soap_fault(o,*msg,true,qn(msg->version->wsa,"ActionNotSupported"),"The event action is not subscribed.");
    const auto stub=o.ptr(op+2ULL*u);
    std::uint64_t context=0;const auto schema=owner_schema(o,sub.service,context);
    if(!schema || !stub)co_return HttpReply{202,{}};
    refresh(o,*schema,context);
    std::uint64_t body_root=0,root=0,body=0,params=0;std::exception_ptr error;
    try{
        XNode parent;if(!msg->body.local.empty())parent.kids.push_back(msg->body);
        body=read_body(o,*schema,*xml_type(o,*schema,type),parent,body_root);
        root=o.alloc(0,12ULL*u);soap_header(o,root,*msg);o.put(root+10ULL*u,body);o.put(root+11ULL*u,type);
    }catch(...){error=std::current_exception();}
    if(!error){
        params=co_await http_parameters(o,req.peer);
        try{
            const auto event=o.alloc(root,8+7ULL*u);
            o.put32(event+4,1);o.put(event+8+4ULL*u,root);o.put(event+8+5ULL*u,op);o.put(event+8+6ULL*u,params);
            if(sub.sink)(void)co_await com(o,sub.sink,1,{});
            (void)co_await service_callback::call(stub,{sub.sink,0,event});
            if(sub.sink)(void)co_await com(o,sub.sink,2,{});
        }catch(...){error=std::current_exception();}
        if(params)(void)co_await com(o,params,2,{});
    }
    if(root)o.unlink(root);
    if(body_root)o.unlink(body_root);
    if(error)co_return soap_fault(o,*msg,true,{},"The notification does not match the operation.");
    co_return HttpReply{202,{}};
}

// ======== IWSDServiceProxy／IWSDServiceProxyEventing ========
std::string expires_xml(Ops& o,Schema& s,std::uint64_t expires){
    if(!expires)return {};
    Writer w(o,s,v2005.wsa);
    const auto text=w.body(*builtin_type(o,s,28),expires);
    return text.empty()?std::string():"<wse:Expires>"+text+"</wse:Expires>";
}
// 回應中的 Expires → WSD_EVENTING_EXPIRES（獨立的根區塊）；Any（Expires／SubscriptionManager 以外的元素）→ WSDXML 元素鏈。
void eventing_outputs(Ops& o,Schema& s,const XNode& response,std::uint64_t out_expires,std::uint64_t out_any){
    if(out_expires){
        o.put(out_expires,0);
        if(const auto* e=child(response,ns_wse,"Expires")){
            std::uint64_t root=0;
            try{o.put(out_expires,read_body(o,s,*builtin_type(o,s,28),*e,root));}catch(const Failure&){if(root)o.unlink(root);o.put(out_expires,0);}
        }
    }
    if(out_any){
        std::vector<XNode> rest;
        for(const auto& k:response.kids)if(!k.text && !(k.ns==ns_wse && (k.local=="Expires" || k.local=="SubscriptionManager")))rest.push_back(k);
        std::uint64_t owner=0;std::size_t budget=element_limit;
        o.put(out_any,rest.empty()?0:elements(o,owner,0,rest,budget));
    }
}
Task<std::uint32_t> subscribe(Ops& o,std::uint64_t service,std::shared_ptr<ServiceProxy> sp,std::uint64_t ops,std::uint32_t count,std::uint64_t sink,
                              std::uint64_t expires,std::uint64_t any,std::uint64_t out_expires,std::uint64_t out_any){
    if(!ops || !count || count>256 || !sink)co_return e_invalidarg;
    auto& d=dev(o);
    for(const auto& [k,x]:d.subscribers)if(x.service==service && x.operations==ops && x.count==count)co_return invalid_state;
    std::vector<std::string> actions;
    for(std::uint32_t i=0;i<count;++i){const auto a=event_action(o,ops+std::uint64_t{i}*3*o.u());if(a.empty())co_return e_invalidarg;actions.push_back(a);}
    refresh(o,*sp->schema,sp->context);
    const auto expires_text=expires_xml(o,*sp->schema,expires);
    const auto any_text=any_xml(o,any);
    // 登錄訂閱之前（sink_start、Subscribe 請求、AddRef）不讓 sink_stop_if_idle 停止接收器。
    struct Pending {
        EventSink& s;bool held{true};
        explicit Pending(EventSink& sink):s(sink){++s.pending;}
        Pending(const Pending&)=delete;Pending& operator=(const Pending&)=delete;
        void release(){if(held){held=false;--s.pending;}}
        ~Pending(){release();}
    } pending{dev(o).sink};
    if(const auto hr=co_await sink_start(o))co_return hr;
    Subscriber sub;sub.service=service;sub.sink=sink;sub.operations=ops;sub.count=count;sub.actions=actions;
    sub.path=dev(o).sink.base+std::to_string(dev(o).next_path++);
    std::string list;for(const auto& a:actions){if(!list.empty())list+=' ';list+=escape(a);}
    const auto address="<wa:Address xmlns:wa=\""+std::string(ns_wsa04)+"\">"+escape(sub.path)+"</wa:Address>";
    const auto body="<wse:Subscribe xmlns:wse=\""+std::string(ns_wse)+"\"><wse:EndTo>"+address+"</wse:EndTo><wse:Delivery><wse:NotifyTo>"+
        address+"</wse:NotifyTo></wse:Delivery>"+expires_text+"<wse:Filter Dialect=\""+std::string(filter_action)+"\">"+list+
        "</wse:Filter>"+any_text+"</wse:Subscribe>";
    auto x=co_await soap_call(o,sp->url,request_envelope(o,sp->url,std::string(ns_wse)+"/Subscribe",{},body,{}));
    if(!x.hr && (!x.msg || x.msg->body.ns!=ns_wse || x.msg->body.local!="SubscribeResponse"))x.hr=e_fail;
    if(x.hr){pending.release();(void)co_await sink_stop_if_idle(o);co_return x.hr;}
    const auto& response=x.msg->body;
    if(const auto* manager=child(response,ns_wse,"SubscriptionManager")){
        const auto epr=parse_epr(*manager,v2005);sub.manager=epr.address;sub.parameters=epr.parameters;
    }
    if(sub.manager.empty())sub.manager=sp->url;
    sub.duration=expiry_of(child(response,ns_wse,"Expires"));sub.expires=now_ms()+sub.duration;
    (void)co_await hold(o,sink);
    sub.id=sub.path;
    dev(o).subscribers.emplace(sub.path,sub);
    eventing_outputs(o,*sp->schema,response,out_expires,out_any);
    co_return 0;
}
std::optional<std::string> subscriber_of(Ops& o,std::uint64_t service,std::uint64_t ops,std::uint32_t count){
    for(const auto& [k,x]:dev(o).subscribers)if(x.service==service && x.operations==ops && x.count==count)return k;
    return std::nullopt;
}
// Unsubscribe（kind 0）、Renew（1）、GetStatus（2）。
Task<std::uint32_t> manage_call(Ops& o,std::uint64_t service,std::shared_ptr<ServiceProxy> sp,int kind,std::uint64_t ops,std::uint32_t count,
                                std::uint64_t expires,std::uint64_t any,std::uint64_t out_expires,std::uint64_t out_any){
    if(!ops || !count)co_return e_invalidarg;
    const auto key=subscriber_of(o,service,ops,count);if(!key)co_return e_invalidarg;
    const auto sub=dev(o).subscribers.at(*key);
    refresh(o,*sp->schema,sp->context);
    const auto inner=(kind==1?expires_xml(o,*sp->schema,expires):std::string())+any_xml(o,any);
    XNode response;
    const auto hr=co_await manage(o,sub,kind==0?"Unsubscribe":kind==1?"Renew":"GetStatus",inner,response);
    if(kind==0){(void)co_await forget(o,*key);co_return hr;}
    if(hr)co_return hr;
    if(kind==1)if(const auto found=dev(o).subscribers.find(*key);found!=dev(o).subscribers.end()){
        const auto granted=expiry_of(child(response,ns_wse,"Expires"));
        if(granted){found->second.duration=granted;found->second.expires=now_ms()+granted;}
    }
    eventing_outputs(o,*sp->schema,response,out_expires,out_any);
    co_return 0;
}
Task<int> release_service_proxy(Ops& o,std::uint64_t object,std::shared_ptr<ServiceProxy> sp){
    auto& d=dev(o);
    std::vector<std::string> owned;for(const auto& [k,x]:d.subscribers)if(x.service==object)owned.push_back(k);
    for(const auto& k:owned){
        const auto found=dev(o).subscribers.find(k);if(found==dev(o).subscribers.end())continue;
        XNode response;(void)co_await manage(o,found->second,"Unsubscribe",{},response);
        (void)co_await forget(o,k);
    }
    if(const auto p=d.devices.find(sp->device);p!=d.devices.end())
        for(auto it=p->second->services.begin();it!=p->second->services.end();)it=it->second==object?p->second->services.erase(it):std::next(it);
    unlink_all(o,std::exchange(sp->roots,{}));
    const auto status=sp->status,device=sp->device;
    dev(o).services.erase(object);o.release_heap(object);
    (void)co_await drop(o,status);
    (void)co_await drop(o,device);
    co_return 0;
}
Task<std::uint32_t> service_proxy_call(Ops& o,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();const auto object=a[0]&mask;
    auto& d=dev(o);
    const auto found=d.services.find(object);
    if(found==d.services.end())co_return name=="AddRef" || name=="Release"?0U:e_invalidarg;
    const auto sp=found->second;
    if(name=="QueryInterface")
        co_return query_of(o,object,a[1]&mask,a[2]&mask,{iid_metadata_exchange,iid_service_proxy,iid_service_proxy_eventing},sp->references);
    if(name=="AddRef")co_return ++sp->references;
    if(name=="Release"){if(--sp->references)co_return sp->references;(void)co_await release_service_proxy(o,object,sp);co_return 0;}
    const auto arg=[&](std::size_t i){return i<a.size()?a[i]&mask:0;};
    if(name=="GetMetadata" || name=="BeginGetMetadata"){
        const auto out=arg(1);if(!out)co_return e_pointer;
        o.put(out,0);
        const auto r=co_await fetch_metadata(o,sp->url,sp->url,std::string(action_mex),"<mex:GetMetadata xmlns:mex=\""+std::string(ns_mex)+"\"/>",
                                             sp->schema,sp->context,"Metadata");
        if(!r.hr){
            // 先前傳回的區段仍有效：根區塊都保留到服務代理釋放
            if(const auto again=dev(o).services.find(object);again!=dev(o).services.end()){again->second->roots.push_back(r.root);again->second->sections=r.sections;}
            else o.unlink(r.root);
        }
        if(name=="GetMetadata"){if(!r.hr)o.put(out,r.sections);co_return r.hr;}
        const auto result=co_await make_result(o,2,object,0,0);
        auto& res=dev(o).results.at(result);res.hr=r.hr;res.metadata=r.hr?0:r.sections;
        o.put(out,result);
        co_return 0;
    }
    if(name=="EndGetMetadata"){
        const auto r=d.results.find(arg(1));const auto out=arg(2);
        if(r==d.results.end() || r->second.kind!=2 || r->second.owner!=object)co_return e_invalidarg;
        if(!out)co_return e_pointer;
        o.put(out,r->second.hr?0:r->second.metadata);
        co_return r->second.hr;
    }
    if(name=="GetServiceMetadata"){
        const auto out=arg(1);if(!out)co_return e_pointer;
        o.put(out,0);
        const auto p=d.devices.find(sp->device);if(p==d.devices.end() || !p->second->host)co_return e_fail;
        const auto u=o.u();std::size_t guard=0;
        for(auto list=o.ptr(p->second->host+u);list && guard<list_limit;list=o.ptr(list),++guard){
            const auto sm=o.ptr(list+u);if(!sm)continue;
            if(const auto t=o.text(o.ptr(sm+2ULL*u));t && to8(*t)==sp->id){o.put(out,sm);co_return 0;}
        }
        co_return e_fail;
    }
    if(name=="GetEndpointProxy"){
        const auto out=arg(1);if(!out)co_return e_pointer;
        if(!sp->endpoint){sp->endpoint=make_endpoint(o,object,sp->url,sp->url);(void)co_await hold(o,object);}
        else ++d.endpoints.at(sp->endpoint).references;
        o.put(out,sp->endpoint);
        co_return 0;
    }
    if(name=="SetEventingStatusCallback"){
        const auto status=arg(1);(void)co_await hold(o,status);
        (void)co_await drop(o,std::exchange(sp->status,status));
        co_return 0;
    }
    // IWSDServiceProxy::SubscribeToOperation(pOperation, pUnknown, pAny, ppAny)／UnsubscribeToOperation(pOperation)
    if(name=="SubscribeToOperation"){
        if(arg(4))o.put(arg(4),0);
        co_return co_await subscribe(o,object,sp,arg(1),1,arg(2),0,arg(3),0,arg(4));
    }
    if(name=="UnsubscribeToOperation")co_return co_await manage_call(o,object,sp,0,arg(1),1,0,0,0,0);
    // IWSDServiceProxyEventing（pOperations, dwOperationCount, …）
    const auto ops=arg(1);const auto count=static_cast<std::uint32_t>(a.size()>2?a[2]:0);
    const auto async=name.starts_with("Begin");
    if(name.starts_with("End")){
        const auto r=d.results.find(arg(3));
        if(r==d.results.end() || r->second.kind<3 || r->second.owner!=object)co_return e_invalidarg;
        auto& res=r->second;
        if(name!="EndUnsubscribeToMultipleOperations"){
            // 結果的輸出交給呼叫端（之後由呼叫端釋放）
            if(arg(4)){o.put(arg(4),res.expires);res.expires=0;}
            if(arg(5)){o.put(arg(5),res.any);res.any=0;}
        }
        co_return res.hr;
    }
    std::uint32_t hr=0;std::uint64_t expires_out=0,any_out=0;
    Scratch slots(o,16);o.put(slots.at,0);o.put(slots.at+8,0);
    int kind=0;std::uint64_t state=0,callback=0,result_out=0;
    // Begin*：ppResult 為 NULL 時，不產生任何副作用就回 E_POINTER。
    if(async){
        const auto at=name.ends_with("UnsubscribeToMultipleOperations") || name.ends_with("GetStatusForMultipleOperations")?6U:
                      name.ends_with("RenewMultipleOperations")?7U:8U;
        if(!arg(at))co_return e_pointer;
    }
    if(name.ends_with("SubscribeToMultipleOperations") && !name.ends_with("UnsubscribeToMultipleOperations")){
        // (ops, count, pUnknown, pExpires, pAny, [ppExpires, ppAny] | [pAsyncState, pCallback, ppResult])
        kind=3;
        if(async){state=arg(6);callback=arg(7);result_out=arg(8);}else{expires_out=arg(6);any_out=arg(7);}
        hr=co_await subscribe(o,object,sp,ops,count,arg(3),arg(4),arg(5),async?slots.at:expires_out,async?slots.at+8:any_out);
    }else if(name.ends_with("UnsubscribeToMultipleOperations")){
        // (ops, count, pAny, [pAsyncState, pCallback, ppResult])
        kind=4;
        if(async){state=arg(4);callback=arg(5);result_out=arg(6);}
        hr=co_await manage_call(o,object,sp,0,ops,count,0,arg(3),0,0);
    }else if(name.ends_with("RenewMultipleOperations")){
        // (ops, count, pExpires, pAny, [ppExpires, ppAny] | [pAsyncState, pCallback, ppResult])
        kind=5;
        if(async){state=arg(5);callback=arg(6);result_out=arg(7);}else{expires_out=arg(5);any_out=arg(6);}
        hr=co_await manage_call(o,object,sp,1,ops,count,arg(3),arg(4),async?slots.at:expires_out,async?slots.at+8:any_out);
    }else if(name.ends_with("GetStatusForMultipleOperations")){
        // (ops, count, pAny, [ppExpires, ppAny] | [pAsyncState, pCallback, ppResult])
        kind=6;
        if(async){state=arg(4);callback=arg(5);result_out=arg(6);}else{expires_out=arg(4);any_out=arg(5);}
        hr=co_await manage_call(o,object,sp,2,ops,count,0,arg(3),async?slots.at:expires_out,async?slots.at+8:any_out);
    }else co_return e_notimpl;
    if(!async)co_return hr;
    if(!result_out){
        for(const auto x:{o.ptr(slots.at),o.ptr(slots.at+8)})if(x)o.unlink(x);
        co_return e_pointer;
    }
    const auto result=co_await make_result(o,kind,object,state,callback);
    auto& res=dev(o).results.at(result);res.hr=hr;res.expires=o.ptr(slots.at);res.any=o.ptr(slots.at+8);
    o.put(result_out,result);
    (void)co_await complete(o,result);
    co_return 0;
}

// ======== 建立 ========
// WSDCreateDeviceProxy(pszDeviceId, pszLocalId, pContext, ppDeviceProxy)／WSDCreateDeviceProxyAdvanced(pszDeviceId, pDeviceAddress,
// pszLocalId, pContext, ppDeviceProxy)／WSDCreateDeviceProxy2(pszDeviceId, pszLocalId, pContext, pConfigParams, dwConfigParamCount, ppDeviceProxy)。
Task<std::uint32_t> create_proxy(Ops& o,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();
    const bool advanced=name=="WSDCreateDeviceProxyAdvanced",second=name=="WSDCreateDeviceProxy2";
    const auto out=(second?a[5]:advanced?a[4]:a[3])&mask;
    if(!out)co_return e_pointer;
    o.put(out,0);
    if(second){
        if(static_cast<std::uint32_t>(a[4]) && !(a[3]&mask))co_return e_invalidarg;
        if(static_cast<std::uint32_t>(a[4]))co_return e_notimpl;
    }
    const auto object=new_object(o,"internal-wsd-device-proxy");
    auto p=std::make_shared<DeviceProxy>();
    dev(o).devices.emplace(object,p);
    const auto hr=co_await device_init(o,object,p,a[0]&mask,advanced?a[1]&mask:0,(advanced?a[2]:a[1])&mask,(advanced?a[3]:a[2])&mask);
    if(hr){(void)co_await release_device(o,object,p);co_return hr;}
    o.put(out,object);
    co_return 0;
}
// 裝置主機／代理的入口分派（discovery_call 轉入）。
Task<std::uint32_t> device_call(Ops& o,std::string_view family,std::string_view name,std::vector<std::uint64_t> a){
    if(family=="wsdapi.dll"){
        if(name.starts_with("WSDCreateDeviceHost"))co_return co_await create_host(o,name,std::move(a));
        co_return co_await create_proxy(o,name,std::move(a));
    }
    if(family=="internal-wsd-device-host")co_return co_await device_host_call(o,name,std::move(a));
    if(family=="internal-wsd-host-sink")co_return co_await host_sink_call(o,name,std::move(a));
    if(family=="internal-wsd-messaging")co_return co_await messaging_call(o,name,std::move(a));
    if(family=="internal-wsd-device-proxy")co_return co_await device_proxy_call(o,name,std::move(a));
    if(family=="internal-wsd-service-proxy")co_return co_await service_proxy_call(o,name,std::move(a));
    if(family=="internal-wsd-endpoint-proxy")co_return co_await endpoint_proxy_call(o,name,std::move(a));
    co_return co_await async_result_call(o,name,std::move(a));
}
