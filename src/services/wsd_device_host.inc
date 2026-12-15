// wsdapi 裝置主機（IWSDDeviceHost、IWSDServiceMessaging）、裝置主機與代理共用的狀態及 HTTP 伺服器；由 windows_wsd_discovery.cpp 引入。
//
// 設計（DPWS 2006/02：SOAP 1.2、WS-Addressing 2004/08、WS-Eventing 2004/08、WS-MetadataExchange 2004/09；收到 WS-Addressing 2005/08
// 的請求時以相同版本回覆，中繼資料與事件仍用 2006/02 的命名空間）：
// - WSDCreateDeviceHost／2／Advanced 建立物件並 Init。pszLocalId 是裝置 ID（EPR 位址）：urn:uuid 或其他 URI 時主機在
//   http://<主要 IPv4>:5357/<GUID>/ 接聽（5357 被占用時改用臨時連接埠；GUID 取自 urn:uuid，否則隨機）；http URL 時以該 URL 接聽；
//   https 為 E_NOTIMPL（沒有 TLS 伺服器）。Advanced 的位址只接受序列化為 http URL 的 IWSDAddress（其他忽略），取代預設位址。
//   WSDCreateDeviceHost2 的設定參數（簽章、TLS 憑證等）未支援，有設定時回 E_NOTIMPL。pContext 為 NULL 時自建 XML 內容。
// - Start：接聽（IPv4 TCP），以內部 IWSDiscoveryPublisher 送 Hello 並回答 Probe／Resolve（MatchProbe／MatchResolve；型別為 wsdp:Device
//   與 Host 中繼資料的型別、範圍為 pScopes、XAddrs 為裝置位址）；SetServiceDiscoverable 為 TRUE 的服務另外發布（ID 與 XAddrs 為服務
//   位址、型別為其 Types）。Stop 送 Bye、對有 EndTo 的訂閱送 SubscriptionEnd（SourceShuttingDown），停止接聽；可再 Start。
//   Terminate（或最終 Release）放開服務、通知介面與 XML 內容，之後的呼叫為 E_ABORT。
// - HTTP：一條客體執行緒以 select 接聽、依序處理連線（Connection: close；讀取逾時 10 秒；Content-Length、chunked 與 100-continue；
//   大小上限為 WSDAPI_OPTION_MAX_INBOUND_MESSAGE_SIZE）。裝置位址回答 WS-Transfer Get（ThisModel、ThisDevice、Relationship 與自訂區段）；
//   服務位址為裝置位址加隨機 GUID 路徑，回答 GetMetadata（Relationship：Host 與本服務）、WS-Eventing 與作業請求。
// - 作業：依 Action 在服務的連接埠型別（Hosted 的 Types 對應 RegisterPortType 登錄者；沒有 Hosted 中繼資料時查全部；動態服務為其
//   WSD_PORT_TYPE）中找 RequestType.Uri 相同的作業，以其型別表解析本體，建立 WSD_EVENT（INCOMING_MESSAGE；Soap 的 BodyType 為
//   RequestType；訊息參數為 IWSDHttpMessageParameters，遠端位址為對方 IP）後呼叫 RequestStubFunction(服務, IWSDServiceMessaging, 事件)。
//   服務物件為 RegisterService／AddDynamicService 登錄者，否則經 IWSDDeviceHostNotify::GetService 取得。SendResponse 以 ResponseType
//   序列化（RelatesTo 為請求的 MessageID）；FaultRequest 回 SOAP 錯誤（Code 為 Sender 時 HTTP 400，否則 500）。stub 返回時沒有回應：
//   ResponseType 為 NULL 的單向作業回 202，否則回 Receiver 錯誤。stub 返回後再呼叫 SendResponse／FaultRequest 為 E_ABORT。
//   請求本體與 WSD_SOAP_MESSAGE 在 stub 返回後釋放。
// - 事件：Subscribe 只接受 Push 傳遞與 DPWS Action 篩選（其他回 DeliveryModeRequestedUnavailable／FilteringRequestedUnavailable），
//   Expires 只接受 duration（未指定時 1 小時，上限 1 天）。SignalEvent 以作業的 ResponseType（NULL 時 RequestType）序列化本體，以 WinHTTP
//   逐一 POST 給 Action 符合篩選（沒有篩選時全部）且未逾期的訂閱者，NotifyTo 的 ReferenceParameters 加為 SOAP 標頭；傳送失敗者移除。
// - 中繼資料：SetMetadata 當下以內建型別表序列化 ThisModel／ThisDevice 與自訂區段（依 Dialect 找登錄的型別），Host／Hosted 讀入主機
//   模型；回應時 Hosted 的 EPR 位址為本機服務位址，Host 的 EPR 為裝置 ID、Types 為 wsdp:Device 加 Host 的型別。MetadataVersion 從 1 起，
//   Start 後再 SetMetadata 時加 1。動態服務不列入中繼資料。
// - 未支援：HTTPS、IPv6 接聽、MTOM／附件、簽章、HTTP 上的 directed Probe、DPWS 1.1（2009/01）中繼資料命名空間。

constexpr std::string_view action_get="http://schemas.xmlsoap.org/ws/2004/09/transfer/Get",
    action_get_response="http://schemas.xmlsoap.org/ws/2004/09/transfer/GetResponse",
    action_mex="http://schemas.xmlsoap.org/ws/2004/09/mex/GetMetadata/Request",
    action_mex_response="http://schemas.xmlsoap.org/ws/2004/09/mex/GetMetadata/Response",
    delivery_push="http://schemas.xmlsoap.org/ws/2004/08/eventing/DeliveryModes/Push",
    filter_action="http://schemas.xmlsoap.org/ws/2006/02/devprof/Action",
    shutting_down="http://schemas.xmlsoap.org/ws/2004/08/eventing/SourceShuttingDown";
constexpr std::uint16_t wsd_http_port=5357;
constexpr std::uint64_t request_timeout=10000,default_expiry=3600000,max_expiry=86400000;
constexpr std::uint32_t invalid_state=0x8007139FU;   // HRESULT_FROM_WIN32(ERROR_INVALID_STATE)
constexpr Iid iid_device_host=guid(0x917fe891U,0x3d13,0x4138,{0x98,0x09,0x93,0x4c,0x8a,0xbe,0xb1,0x2c});
constexpr Iid iid_messaging=guid(0x94974cf4U,0x0cab,0x460d,{0xa3,0xf6,0x7a,0x0a,0xd6,0x23,0xc0,0xe6});
constexpr Iid iid_publisher_notify=guid(0xe67651b0U,0x337a,0x4b3c,{0x97,0x58,0x73,0x33,0x88,0x56,0x82,0x51});
constexpr Iid iid_device_proxy=guid(0xeee0c031U,0xc578,0x4c0e,{0x9a,0x3b,0x97,0x3c,0x35,0xf4,0x09,0xdb});
constexpr Iid iid_service_proxy=guid(0xd4c7fb9cU,0x03ab,0x4175,{0x9d,0x67,0x09,0x4f,0xaf,0xeb,0xf4,0x87});
constexpr Iid iid_service_proxy_eventing=guid(0xf9279d6dU,0x1012,0x4a94,{0xb8,0xcc,0xfd,0x35,0xd2,0x20,0x2b,0xfe});
constexpr Iid iid_endpoint_proxy=guid(0x1860d430U,0xb24c,0x4975,{0x9f,0x90,0xdb,0xb3,0x9b,0xaa,0x24,0xec});
constexpr Iid iid_async_result=guid(0x11a9852aU,0x8dd8,0x423e,{0xb5,0x37,0x93,0x56,0xdb,0x4f,0xbf,0xb8});
constexpr Iid iid_metadata_exchange=guid(0x06996d57U,0x1d67,0x4928,{0x93,0x07,0x3d,0x78,0x33,0xfd,0xb8,0x46});
constexpr Iid iid_http_address=guid(0xd09ac7bdU,0x2a3e,0x4b85,{0x86,0x05,0x27,0x37,0xff,0x3e,0x4e,0xa0});

// ======== 狀態 ========
struct Hosted {std::string id;std::vector<QName> types;std::vector<std::string> eprs;std::string any;};
struct HostService {std::uint64_t object{},port_type{};bool dynamic{},discoverable{};std::string path;};
struct HostSubscription {
    std::u16string service;std::string notify,end_to;std::vector<XNode> parameters,end_parameters;std::vector<std::string> actions;
    std::uint64_t expires{};const Version* version{};
};
struct Host {
    std::uint32_t references{1};bool initialized{},started{},terminated{},busy{};
    std::string device_id,uuid;std::uint64_t context{},notify{};
    std::vector<HttpUrl> urls;bool default_url{};std::string ip;std::uint16_t port{};
    std::uint64_t instance{},message_number{},metadata_version{1},generation{},thread{};std::uint32_t thread_id{};
    std::vector<std::string> scopes;
    std::string model_xml,device_xml;std::vector<std::string> custom_xml;std::optional<Hosted> host;std::vector<Hosted> hosted;
    std::vector<std::uint64_t> port_types;std::map<std::u16string,HostService> services;std::map<std::u16string,std::string> paths;
    std::map<std::string,HostSubscription> subscriptions;
    std::shared_ptr<Schema> schema{std::make_shared<Schema>()};
    std::uint64_t publisher{},sink{},lists{};
    std::vector<std::uint64_t> retired;   // 已替換的發布清單（進行中的 co_await 仍可能讀取），最終 Release 時才釋放
    struct Published {std::u16string service;std::uint64_t id{},types{},scopes{},xaddrs{};};
    std::vector<Published> published;
};
struct Reply {std::uint32_t references{1};bool open{true};const Version* version{};std::string relates;std::uint64_t host{};
    std::optional<std::string> payload;unsigned status{200};};
// 裝置代理端
struct AsyncResult {
    std::uint32_t references{1};int kind{};bool completed{},aborted{};std::uint32_t hr{};
    std::uint64_t callback{},state{},wait{},endpoint{},owner{};       // owner：發出操作的代理物件（持有參考）
    std::uint64_t root{},event{},expires{},any{};                      // 結果（連結記憶體；root 屬於此物件，expires／any 交給 End* 的呼叫端）
    std::uint64_t metadata{};                                          // 服務代理 BeginGetMetadata 的結果（屬於服務代理）
};
struct EndpointProxy {std::uint32_t references{1};std::uint64_t owner{};std::string url,to;std::u16string error;std::uint64_t error_text{},fault{};};
struct Subscriber {
    std::uint64_t service{},sink{},operations{};std::uint32_t count{};std::string id,manager,path,actions_text;
    std::vector<std::string> actions;std::vector<XNode> parameters;std::uint64_t expires{},duration{};bool renewing{};
};
struct ServiceProxy {
    std::uint32_t references{1};std::uint64_t device{},endpoint{},status{},sections{};std::vector<std::uint64_t> roots;   // roots：取得過的中繼資料（代理釋放時一起釋放）
    std::string id,url;std::shared_ptr<Schema> schema;std::uint64_t context{};
};
struct DeviceProxy {
    std::uint32_t references{1};bool initialized{};std::string device_id,url;std::uint64_t context{},metadata{},sections{},model{},device{},host{},endpoint{};
    std::shared_ptr<Schema> schema{std::make_shared<Schema>()};std::map<std::string,std::uint64_t> services;
    std::vector<std::uint64_t> retired;   // 重新取得前的中繼資料（先前傳回的指標仍有效，代理釋放時一起釋放）
};
struct EventSink {std::vector<std::uint64_t> listeners;std::uint64_t generation{},thread{};std::uint32_t thread_id{},pending{};std::string base;bool running{},starting{};};
} // namespace

struct WsdDeviceState {
    std::map<std::uint64_t,std::shared_ptr<Host>> hosts;std::map<std::uint64_t,std::uint64_t> host_sinks;std::map<std::uint64_t,Reply> replies;
    std::map<std::uint64_t,std::shared_ptr<DeviceProxy>> devices;std::map<std::uint64_t,std::shared_ptr<ServiceProxy>> services;
    std::map<std::uint64_t,EndpointProxy> endpoints;std::map<std::uint64_t,AsyncResult> results;
    std::map<std::string,Subscriber> subscribers;EventSink sink;std::uint64_t next_path{1};
};

namespace {
WsdDeviceState& dev(Ops& o){if(!o.st.devices)o.st.devices=std::make_shared<WsdDeviceState>();return *o.st.devices;}
std::uint32_t query_of(Ops& o,std::uint64_t object,std::uint64_t riid,std::uint64_t out,std::initializer_list<Iid> own,std::uint32_t& references){
    if(!out)return e_pointer;
    o.put(out,0);if(!riid)return e_invalidarg;
    Iid iid{};o.m.read(GuestAddress{riid},iid);
    if(iid!=iid_unknown && std::find(own.begin(),own.end(),iid)==own.end())return e_nointerface;
    ++references;o.put(out,object);return 0;
}
std::uint64_t new_object(Ops& o,std::string_view family){
    const auto table=o.vtable(family);if(!table)fail(e_outofmemory);
    const auto object=o.heap(o.u());if(!object)fail(e_outofmemory);
    o.put(object,table);return object;
}
void refresh(Ops& o,Schema& s,std::uint64_t context){s.t=o.tables(context);}
std::string strip_uuid(const std::string& id){return id.size()==45 && lower(id.substr(0,9))=="urn:uuid:"?lower(id.substr(9)):std::string();}
std::string with_declarations(std::string xml,const std::string& declarations){
    if(xml.size()<2 || xml[0]!='<')return xml;
    const auto at=xml.find_first_of(" />",1);if(at==std::string::npos)return xml;
    xml.insert(at,declarations);return xml;
}
std::string all_declarations(const Writer& w){
    std::string d;for(const auto& [uri,prefix]:w.spaces)d+=" xmlns:"+prefix+"=\""+escape(uri,true)+"\"";return d;
}
// 收到的 XML 節點寫回文字（每個元素自行宣告命名空間；最外層另宣告其位置的前綴，供 QName 內容使用）。
std::string node_xml(const XNode& n,unsigned depth=0){
    if(depth>depth_limit)fail(e_invalidarg);
    if(n.text)return escape(n.value);
    std::string declarations,attributes,tag=n.local;
    if(!n.ns.empty()){tag="e:"+n.local;declarations=" xmlns:e=\""+escape(n.ns,true)+"\"";}
    unsigned next=0;
    for(const auto& a:n.attrs){
        if(a.ns.empty()){attributes+=" "+a.local+"=\""+escape(a.value,true)+"\"";continue;}
        if(a.ns==ns_xml){attributes+=" xml:"+a.local+"=\""+escape(a.value,true)+"\"";continue;}
        const auto p="a"+std::to_string(next++);
        declarations+=" xmlns:"+p+"=\""+escape(a.ns,true)+"\"";attributes+=" "+p+":"+a.local+"=\""+escape(a.value,true)+"\"";
    }
    if(!depth){
        std::vector<std::string> seen;
        for(auto it=n.scope.rbegin();it!=n.scope.rend();++it){
            const auto& [prefix,uri]=*it;
            if(prefix.empty() || prefix=="e" || prefix=="xml" || (prefix[0]=='a' && prefix.size()>1 && prefix.find_first_not_of("0123456789",1)==std::string::npos))continue;
            if(std::find(seen.begin(),seen.end(),prefix)!=seen.end())continue;
            seen.push_back(prefix);declarations+=" xmlns:"+prefix+"=\""+escape(uri,true)+"\"";
        }
    }
    std::string inner;for(const auto& k:n.kids)inner+=node_xml(k,depth+1);
    return "<"+tag+declarations+attributes+(inner.empty()?std::string("/>"):">"+inner+"</"+tag+">");
}
const XNode* child(const XNode& e,std::string_view ns,std::string_view local){
    for(const auto& k:e.kids)if(!k.text && k.ns==ns && k.local==local)return &k;
    return nullptr;
}
// SOAP 1.2 封包；declarations 為本體用到的命名空間（宣告在 Envelope）。
std::string dpws_envelope(const Version& v,std::string_view to,std::string_view action,std::string_view id,std::string_view relates,bool reply_to,
                          const std::string& headers,const std::string& body,const std::string& declarations){
    std::string out="<?xml version=\"1.0\" encoding=\"utf-8\"?><soap:Envelope xmlns:soap=\""+std::string(soap_ns)+"\" xmlns:wsa=\""+std::string(v.wsa)+"\""+
        declarations+"><soap:Header>";
    if(!to.empty())out+="<wsa:To>"+escape(to)+"</wsa:To>";
    out+="<wsa:Action>"+escape(action)+"</wsa:Action><wsa:MessageID>"+escape(id)+"</wsa:MessageID>";
    if(!relates.empty())out+="<wsa:RelatesTo>"+escape(relates)+"</wsa:RelatesTo>";
    if(reply_to)out+="<wsa:ReplyTo><wsa:Address>"+std::string(v.anonymous)+"</wsa:Address></wsa:ReplyTo>";
    return out+headers+"</soap:Header><soap:Body>"+body+"</soap:Body></soap:Envelope>";
}
std::string fault_action(const Version& v){return std::string(v.wsa)+"/fault";}
std::string fault_xml(bool sender,const QName& subcode,std::string_view reason){
    std::string sub;
    if(!subcode.local.empty())sub="<soap:Subcode><soap:Value xmlns:f=\""+escape(subcode.ns,true)+"\">f:"+subcode.local+"</soap:Value></soap:Subcode>";
    return "<soap:Fault><soap:Code><soap:Value>soap:"+std::string(sender?"Sender":"Receiver")+"</soap:Value>"+sub+
        "</soap:Code><soap:Reason><soap:Text xml:lang=\"en-US\">"+escape(reason)+"</soap:Text></soap:Reason></soap:Fault>";
}
std::uint64_t duration_ms(const Bytes& d){
    const auto f=[&](unsigned i){return static_cast<unsigned __int128>(le32(d,4*i));};
    const auto days=f(1)*365+f(2)*30+f(3);
    const auto total=((days*24+f(4))*60+f(5))*60000+f(6)*1000+f(7);
    return total>UINT64_MAX?UINT64_MAX:static_cast<std::uint64_t>(total);
}
std::string duration_of(std::uint64_t ms){return "PT"+std::to_string(std::max<std::uint64_t>(ms/1000,1))+"S";}

// ======== HTTP ========
struct HttpRequest {std::string method,path,body,peer;};
struct HttpReply {unsigned status{200};std::string body;};
Task<bool> readable(Ops& o,std::uint64_t socket,std::uint64_t ms){
    const std::uint64_t offset=o.u()==8?8U:4U;
    Scratch s(o,64);
    const auto set=s.at,wait=s.at+32;
    o.put32(set,1);o.put(set+offset,socket);o.put32(wait,static_cast<std::uint32_t>(ms/1000));o.put32(wait+4,static_cast<std::uint32_t>(ms%1000*1000));
    co_return static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","select",{0,set,0,0,wait}))>0;
}
Task<std::uint32_t> send_all(Ops& o,std::uint64_t socket,std::string data){
    Scratch s(o,std::max<std::uint64_t>(data.size(),1));o.write(s.at,data);
    std::size_t done=0;
    while(done<data.size()){
        const auto n=static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","send",{socket,s.at+done,data.size()-done,0}));
        if(n<=0)co_return co_await socket_error(o);
        done+=static_cast<std::size_t>(n);
    }
    co_return 0;
}
// chunked 解碼：資料不完整時 complete 為假（傳回目前解出的部分）；格式錯誤為 nullopt。
std::optional<std::string> dechunk(std::string_view data,bool& complete){
    std::string out;std::size_t at=0;complete=false;
    for(;;){
        const auto end=data.find("\r\n",at);if(end==std::string_view::npos)return out;
        auto size_text=data.substr(at,end-at);size_text=size_text.substr(0,size_text.find(';'));
        while(!size_text.empty() && xml_space(size_text.back()))size_text.remove_suffix(1);
        if(size_text.empty() || size_text.size()>8)return std::nullopt;
        std::uint64_t size=0;
        for(const char c:size_text){
            unsigned d;
            if(c>='0' && c<='9')d=static_cast<unsigned>(c-'0');else if(c>='a' && c<='f')d=static_cast<unsigned>(c-'a'+10);
            else if(c>='A' && c<='F')d=static_cast<unsigned>(c-'A'+10);else return std::nullopt;
            size=size*16+d;
        }
        if(!size){complete=data.find("\r\n\r\n",end)!=std::string_view::npos;return out;}
        if(data.size()<end+2+size+2)return out;
        out.append(data.substr(end+2,size));
        if(data.substr(end+2+size,2)!="\r\n")return std::nullopt;
        at=end+4+size;
    }
}
Task<std::optional<HttpRequest>> read_request(Ops& o,std::uint64_t socket,std::uint32_t limit){
    constexpr std::size_t chunk=16384;
    Scratch s(o,chunk);
    std::string data;std::size_t header_end=std::string::npos;
    while((header_end=data.find("\r\n\r\n"))==std::string::npos){
        if(data.size()>chunk || !co_await readable(o,socket,request_timeout))co_return std::nullopt;
        const auto got=static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","recv",{socket,s.at,chunk,0}));
        if(got<=0)co_return std::nullopt;
        const auto b=o.read(s.at,static_cast<std::size_t>(got));data.append(b.begin(),b.end());
    }
    HttpRequest r;
    const std::string head=data.substr(0,header_end);
    const auto line_end=std::min(head.find("\r\n"),head.size());
    const auto line=std::string_view(head).substr(0,line_end);
    const auto sp1=line.find(' '),sp2=line.rfind(' ');
    if(sp1==std::string_view::npos || sp2<=sp1)co_return std::nullopt;
    r.method=std::string(line.substr(0,sp1));r.path=std::string(line.substr(sp1+1,sp2-sp1-1));
    std::optional<std::uint64_t> length;bool chunked=false,expect=false;
    for(std::size_t at=line_end+2;at<head.size();){
        auto end=head.find("\r\n",at);if(end==std::string::npos)end=head.size();
        const auto field=std::string_view(head).substr(at,end-at);at=end+2;
        const auto colon=field.find(':');if(colon==std::string_view::npos)continue;
        const auto name=lower(trim(field.substr(0,colon)));const auto value=lower(trim(field.substr(colon+1)));
        if(name=="content-length"){length=decimal(value);if(!length || *length>limit)co_return std::nullopt;}
        else if(name=="transfer-encoding")chunked=value.find("chunked")!=std::string::npos;
        else if(name=="expect")expect=value=="100-continue";
    }
    std::string body=data.substr(header_end+4);
    if(expect && (chunked || (length && body.size()<*length)))(void)co_await send_all(o,socket,"HTTP/1.1 100 Continue\r\n\r\n");
    for(;;){
        if(chunked){
            bool complete=false;auto decoded=dechunk(body,complete);
            if(!decoded || decoded->size()>limit)co_return std::nullopt;
            if(complete){r.body=std::move(*decoded);break;}
        }else{
            const auto want=length.value_or(0);
            if(body.size()>=want){body.resize(static_cast<std::size_t>(want));r.body=std::move(body);break;}
        }
        if(body.size()>static_cast<std::size_t>(limit)*2+chunk || !co_await readable(o,socket,request_timeout))co_return std::nullopt;
        const auto got=static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","recv",{socket,s.at,chunk,0}));
        if(got<=0)co_return std::nullopt;
        const auto b=o.read(s.at,static_cast<std::size_t>(got));body.append(b.begin(),b.end());
    }
    co_return r;
}
std::string http_reply(const HttpReply& r){
    const char* reason=r.status==200?"OK":r.status==202?"Accepted":r.status==400?"Bad Request":r.status==404?"Not Found":
        r.status==405?"Method Not Allowed":r.status==503?"Service Unavailable":"Internal Server Error";
    std::string head="HTTP/1.1 "+std::to_string(r.status)+" "+reason+"\r\nContent-Length: "+std::to_string(r.body.size())+"\r\nConnection: close\r\n";
    if(!r.body.empty())head+="Content-Type: application/soap+xml; charset=utf-8\r\n";
    return head+"\r\n"+r.body;
}
Task<std::uint32_t> tcp_listen(Ops& o,std::uint16_t port,std::uint64_t& out,std::uint16_t& bound){
    Scratch s(o,64);
    const auto socket=co_await api(o,"ws2_32.dll","socket",{2,1,6});
    if(socket==o.mask())co_return co_await socket_error(o);
    const auto any=socket_address(2,nullptr,port);o.write(s.at+16,any);
    std::uint32_t hr=0;
    if(static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","bind",{socket,s.at+16,any.size()}))!=0 ||
       static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","listen",{socket,16}))!=0)hr=co_await socket_error(o);
    if(!hr){
        o.put32(s.at,16);
        if(static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","getsockname",{socket,s.at+16,s.at}))!=0)hr=co_await socket_error(o);
        else{const auto b=o.read(s.at+16,4);bound=static_cast<std::uint16_t>(b[2]<<8|b[3]);}
    }
    if(hr){(void)co_await api(o,"ws2_32.dll","closesocket",{socket});co_return hr;}
    out=socket;
    co_return 0;
}
// 主要 IPv4 位址：UDP socket 連到多播群組後的本機位址（沒有時 127.0.0.1）。
Task<std::string> primary_ip(Ops& o){
    Scratch s(o,64);
    std::string ip;
    const auto socket=co_await api(o,"ws2_32.dll","socket",{2,2,17});
    if(socket!=o.mask()){
        const auto group=group_address(2);o.write(s.at+16,group);
        if(static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","connect",{socket,s.at+16,group.size()}))==0){
            o.put32(s.at,16);
            if(static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","getsockname",{socket,s.at+16,s.at}))==0)ip=address_text(o.read(s.at+16,16),true);
        }
        (void)co_await api(o,"ws2_32.dll","closesocket",{socket});
    }
    co_return ip.empty()?std::string("127.0.0.1"):ip;
}
// 啟動 HTTP 伺服器執行緒（job.server／job.sink 已設定）。
Task<std::uint32_t> start_server(Ops& o,Job job,std::uint64_t& thread,std::uint32_t& thread_id){
    Scratch s(o,16);
    const auto token=o.st.next_token++;
    o.st.starting.emplace(token,std::move(job));
    thread=co_await api(o,"kernel32.dll","CreateThread",{0,0,o.method("internal-wsd-discovery-thread","Run"),token,0,s.at});
    if(!thread){o.st.starting.erase(token);co_return e_outofmemory;}
    thread_id=o.u32(s.at);
    co_return 0;
}
// 停止 HTTP 伺服器：呼叫者已遞增 generation；等執行緒結束（呼叫者就是它時不等）。
Task<int> join_server(Ops& o,std::uint64_t thread,std::uint32_t thread_id){
    if(!thread)co_return 0;
    if(thread_id!=co_await current_thread(o))(void)co_await api(o,"kernel32.dll","WaitForSingleObject",{thread,0xFFFFFFFFU});
    (void)co_await api(o,"kernel32.dll","CloseHandle",{thread});
    co_return 0;
}
Task<HttpReply> host_request(Ops& o,std::uint64_t object,std::uint64_t generation,HttpRequest req);
Task<HttpReply> sink_request(Ops& o,std::uint64_t generation,HttpRequest req);
Task<int> sink_tick(Ops& o,std::uint64_t generation);
bool server_alive(Ops& o,const Job& job){
    auto& d=dev(o);
    if(job.sink)return d.sink.running && d.sink.generation==job.generation;
    const auto found=d.hosts.find(job.server);
    return found!=d.hosts.end() && found->second->started && found->second->generation==job.generation;
}
Task<int> server_loop(Ops& o,Job job){
    const auto u=o.u();const std::uint64_t offset=u==8?8U:4U;
    // fd_set 依實際接聽 socket 數配置（host_init 最多 256 個位址）。
    const std::uint64_t count=std::max<std::size_t>(job.sockets.size(),1);
    Scratch s(o,64+offset+count*u+128);
    const auto set=s.at+64,wait=s.at,from=s.at+64+offset+count*u;
    std::uint32_t limit=32768;
    if(!failed(static_cast<std::uint32_t>(co_await api(o,"wsdapi.dll","WSDGetConfigurationOption",{1,s.at+16,4}))))limit=std::max<std::uint32_t>(o.u32(s.at+16),1024);
    while(server_alive(o,job)){
        // 單次處理的例外（客體記憶體錯誤、資源不足）不結束伺服器；socket 一律在 try 之外關閉。
        std::exception_ptr round_error;
        std::vector<std::uint64_t> listeners;
        try{
            if(job.sink)(void)co_await sink_tick(o,job.generation);
            if(server_alive(o,job)){
                o.put32(set,static_cast<std::uint32_t>(job.sockets.size()));
                for(std::size_t i=0;i<job.sockets.size();++i)o.put(set+offset+i*u,job.sockets[i].handle);
                o.put32(wait,0);o.put32(wait+4,static_cast<std::uint32_t>(poll_interval*1000));
                const auto ready=static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","select",{0,set,0,0,wait}));
                if(ready<0)(void)co_await api(o,"kernel32.dll","Sleep",{poll_interval});
                else if(ready>0)
                    for(std::uint32_t i=0;i<std::min<std::uint64_t>(o.u32(set),count);++i)listeners.push_back(o.ptr(set+offset+i*u));
            }
        }catch(...){round_error=std::current_exception();}
        if(round_error){(void)co_await api(o,"kernel32.dll","Sleep",{poll_interval});continue;}
        for(const auto listener:listeners){
            if(!server_alive(o,job))break;
            o.put32(s.at+8,128);
            const auto client=co_await api(o,"ws2_32.dll","accept",{listener,from,s.at+8});
            if(client==o.mask() || !client)continue;
            try{
                auto request=co_await read_request(o,client,limit);
                HttpReply reply{400,{}};
                if(request && server_alive(o,job)){
                    request->peer=address_text(o.read(from,std::min<std::uint32_t>(o.u32(s.at+8),128)),true);
                    std::exception_ptr handler_error;
                    try{reply=job.sink?co_await sink_request(o,job.generation,std::move(*request)):co_await host_request(o,job.server,job.generation,std::move(*request));}
                    catch(...){handler_error=std::current_exception();}
                    if(handler_error)reply={500,{}};
                }
                (void)co_await send_all(o,client,http_reply(reply));
            }catch(...){}  // 讀取或回覆失敗只放棄這個連線
            (void)co_await api(o,"ws2_32.dll","shutdown",{client,1});
            (void)co_await api(o,"ws2_32.dll","closesocket",{client});
        }
    }
    for(const auto& x:job.sockets)(void)co_await api(o,"ws2_32.dll","closesocket",{x.handle});
    (void)co_await api(o,"ws2_32.dll","WSACleanup",{});
    co_return 0;
}
// IWSDAddress::Serialize（slot 3，cchLength 以位元組計）。
Task<std::optional<std::string>> address_url(Ops& o,std::uint64_t address){
    Scratch s(o,4096);
    if(failed(co_await com(o,address,3,{s.at,4096,1})))co_return std::nullopt;
    const auto t=o.text(s.at,2047);if(!t)co_return std::nullopt;
    co_return to8(*t);
}
// IWSDHttpMessageParameters，遠端位址為 IWSDHttpAddress（TransportAddress 為 IP 文字）。
Task<std::uint64_t> http_parameters(Ops& o,const std::string& peer){
    Scratch s(o,16);
    if(failed(co_await service_callback::call(o.entry("wsdapi.dll","WSDCreateHttpMessageParameters"),{s.at})))co_return 0;
    const auto params=o.ptr(s.at);if(!params)co_return 0;
    if(!peer.empty() && !failed(co_await service_callback::call(o.entry("wsdapi.dll","WSDCreateHttpAddress"),{s.at+8}))){
        const auto address=o.ptr(s.at+8);
        if(address){
            const auto text=o.heap_string(to16(peer));
            if(!failed(co_await com(o,address,9,{text})))(void)co_await com(o,params,6,{address});   // SetTransportAddress／SetRemoteAddress
            o.release_heap(text);
            (void)co_await com(o,address,2,{});
        }
    }
    co_return params;
}

// ======== 裝置主機：中繼資料 ========
Hosted read_hosted(Ops& o,std::uint64_t sm){
    const auto u=o.u();Hosted h;std::size_t guard=0;
    for(auto list=o.ptr(sm);list;list=o.ptr(list)){
        if(++guard>list_limit)fail(e_invalidarg);
        if(const auto epr=o.ptr(list+u))if(const auto a=o.text(o.ptr(epr)))h.eprs.push_back(to8(*a));
    }
    h.types=read_names(o,o.ptr(sm+u));
    if(const auto id=o.text(o.ptr(sm+2ULL*u)))h.id=to8(*id);
    h.any=any_xml(o,o.ptr(sm+3ULL*u));
    return h;
}
std::string host_text(const Host& h,const HttpUrl& url){
    if(h.default_url)return h.ip+":"+std::to_string(h.port);
    const auto host=to8(url.host);
    const auto bracketed=host.find(':')!=std::string::npos?"["+host+"]":host;
    return url.port==80?bracketed:bracketed+":"+std::to_string(url.port);
}
std::string base_path(const Host& h){
    auto p=h.urls.empty()?std::string("/"):to8(h.urls.front().path);
    p=p.substr(0,p.find('?'));if(p.empty() || p.back()!='/')p+='/';return p;
}
std::string service_url(const Host& h,const std::string& path){return h.urls.empty()?std::string():"http://"+host_text(h,h.urls.front())+path;}
std::string& service_path(Ops& o,Host& h,const std::u16string& id){
    auto& p=h.paths[id];
    if(p.empty())p=base_path(h)+new_id(o).substr(9)+"/";
    return p;
}
std::string hosted_xml(Writer& w,const Hosted& h,const std::vector<std::string>& addresses,std::string_view element){
    const auto tag=w.qname(qn(ns_dpws,element));
    std::string out="<"+tag+">";
    for(const auto& a:addresses)
        out+="<"+w.qname(qn(ns_wsa04,"EndpointReference"))+"><"+w.qname(qn(ns_wsa04,"Address"))+">"+escape(a)+"</"+w.qname(qn(ns_wsa04,"Address"))+"></"+
            w.qname(qn(ns_wsa04,"EndpointReference"))+">";
    if(!h.types.empty()){
        std::string list;for(const auto& t:h.types){if(!list.empty())list+=' ';list+=w.qname(t);}
        out+="<"+w.qname(qn(ns_dpws,"Types"))+">"+list+"</"+w.qname(qn(ns_dpws,"Types"))+">";
    }
    if(!h.id.empty())out+="<"+w.qname(qn(ns_dpws,"ServiceId"))+">"+escape(h.id)+"</"+w.qname(qn(ns_dpws,"ServiceId"))+">";
    return out+h.any+"</"+tag+">";
}
std::vector<QName> device_types(const Host& h){
    std::vector<QName> types{qn(ns_dpws,"Device")};
    if(h.host)for(const auto& t:h.host->types)if(std::none_of(types.begin(),types.end(),[&](const QName& x){return same(x,t);}))types.push_back(t);
    return types;
}
// mex:Metadata：only 為空時是裝置的完整中繼資料，否則為服務的 Relationship（Host 與該服務）。
std::string metadata_xml(Ops& o,Host& h,Writer& w,const std::optional<std::u16string>& only){
    const auto section=[&](std::string_view dialect,const std::string& inner){
        return "<"+w.qname(qn(ns_mex,"MetadataSection"))+" Dialect=\""+escape(dialect,true)+"\">"+inner+"</"+w.qname(qn(ns_mex,"MetadataSection"))+">";};
    std::string out="<"+w.qname(qn(ns_mex,"Metadata"))+">";
    if(!only){
        if(!h.model_xml.empty())out+=section(dialect_model,h.model_xml);
        if(!h.device_xml.empty())out+=section(dialect_device,h.device_xml);
    }
    Hosted host_entry;host_entry.types=device_types(h);
    std::string relationship=hosted_xml(w,host_entry,{h.device_id},"Host");
    for(const auto& x:h.hosted){
        if(only && to16(x.id)!=*only)continue;
        std::vector<std::string> addresses;
        const auto id=to16(x.id);
        if(!x.id.empty())addresses.push_back(service_url(h,service_path(o,h,id)));else addresses=x.eprs;
        relationship+=hosted_xml(w,x,addresses,"Hosted");
    }
    const auto rel=w.qname(qn(ns_dpws,"Relationship"));
    out+=section(dialect_relationship,"<"+rel+" Type=\""+std::string(relationship_host)+"\">"+relationship+"</"+rel+">");
    if(!only)for(const auto& x:h.custom_xml)out+=x;
    return out+"</"+w.qname(qn(ns_mex,"Metadata"))+">";
}

// ======== 裝置主機：探索 ========
// 探索用的串列（連結記憶體，主機持有；Stop 時釋放）。
void build_published(Ops& o,Host& h){
    if(h.lists)h.retired.push_back(std::exchange(h.lists,0));
    h.published.clear();
    std::uint64_t owner=o.alloc(0,8);h.lists=owner;
    Host::Published device;
    device.id=o.string(owner,to16(h.device_id));device.types=name_list(o,owner,device_types(h));
    device.scopes=uri_list(o,owner,h.scopes);
    std::vector<std::string> xaddrs;for(const auto& url:h.urls)xaddrs.push_back("http://"+host_text(h,url)+to8(url.path));
    device.xaddrs=uri_list(o,owner,xaddrs);
    h.published.push_back(device);
    for(auto& [id,svc]:h.services){
        if(!svc.discoverable)continue;
        Host::Published p;p.service=id;
        const auto url=service_url(h,svc.dynamic && !svc.path.empty()?svc.path:service_path(o,h,id));
        p.id=o.string(owner,to16(url));p.xaddrs=uri_list(o,owner,{url});
        for(const auto& x:h.hosted)if(to16(x.id)==id)p.types=name_list(o,owner,x.types);
        h.published.push_back(p);
    }
}
// 內部發布者（IWSDiscoveryPublisher）的方法，引數依描述表（ULONGLONG 各佔一項）。
Task<std::uint32_t> publisher_method(Ops& o,std::string_view name,std::vector<std::uint64_t> a){co_return co_await endpoint_call(o,false,name,std::move(a));}
Task<std::uint32_t> publish(Ops& o,std::shared_ptr<Host> h,Host::Published p,bool hello){
    if(!h->publisher)co_return 0;
    if(hello)co_return co_await publisher_method(o,"Publish",{h->publisher,p.id,h->metadata_version,h->instance,++h->message_number,0,p.types,p.scopes,p.xaddrs});
    co_return co_await publisher_method(o,"UnPublish",{h->publisher,p.id,h->instance,++h->message_number,0,0});
}
Task<std::uint32_t> host_sink_call(Ops& o,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();const auto object=a[0]&mask;
    auto& d=dev(o);
    const auto found=d.host_sinks.find(object);
    if(name=="QueryInterface"){std::uint32_t refs=1;co_return query_of(o,object,a[1]&mask,a[2]&mask,{iid_publisher_notify},refs);}
    if(name=="AddRef" || name=="Release")co_return 1;
    if(found==d.host_sinks.end())co_return e_abort;
    const auto host=d.hosts.find(found->second);
    if(host==d.hosts.end() || !host->second->started)co_return 0;
    const auto h=host->second;const auto soap=a[1]&mask,params=a[2]&mask;
    const auto published=h->published;
    for(const auto& p:published){
        if(!h->publisher)break;
        (void)co_await publisher_method(o,name=="ProbeHandler"?"MatchProbe":"MatchResolve",{h->publisher,soap,params,p.id,h->metadata_version,
            h->instance,++h->message_number,0,p.types,p.scopes,p.xaddrs});
    }
    co_return 0;
}

// ======== 裝置主機：開始與停止 ========
Task<std::uint32_t> host_start(Ops& o,std::uint64_t object,std::shared_ptr<Host> h){
    Scratch s(o,640);
    if(const auto code=co_await api(o,"ws2_32.dll","WSAStartup",{0x0202,s.at+64});static_cast<std::uint32_t>(code))co_return win32(code);
    std::vector<Sock> sockets;std::uint32_t hr=0;
    if(h->default_url){
        h->ip=co_await primary_ip(o);
        std::uint64_t listener=0;std::uint16_t bound=0;
        hr=co_await tcp_listen(o,wsd_http_port,listener,bound);
        if(hr)hr=co_await tcp_listen(o,0,listener,bound);
        if(!hr){sockets.push_back({listener,2,true});h->port=bound;}
    }else{
        std::vector<std::uint16_t> ports;
        for(const auto& url:h->urls)if(std::find(ports.begin(),ports.end(),url.port)==ports.end())ports.push_back(url.port);
        for(const auto port:ports){
            std::uint64_t listener=0;std::uint16_t bound=0;
            if((hr=co_await tcp_listen(o,port,listener,bound)))break;
            sockets.push_back({listener,2,true});
        }
    }
    std::uint64_t thread=0;std::uint32_t thread_id=0;
    if(!hr){
        h->started=true;const auto generation=++h->generation;
        Job job{nullptr,generation,sockets,false,{},{},{},object,false};
        hr=co_await start_server(o,std::move(job),thread,thread_id);
        if(hr)h->started=false;
    }
    if(hr){
        for(const auto& x:sockets)(void)co_await api(o,"ws2_32.dll","closesocket",{x.handle});
        (void)co_await api(o,"ws2_32.dll","WSACleanup",{});
        co_return hr;
    }
    h->thread=thread;h->thread_id=thread_id;
    // 探索：內部發布者與通知接收器
    build_published(o,*h);
    if(!h->sink){h->sink=new_object(o,"internal-wsd-host-sink");dev(o).host_sinks[h->sink]=object;}
    o.put(s.at,0);
    if(!failed(co_await create_endpoint(o,false,false,{h->context,s.at})))h->publisher=o.ptr(s.at);
    if(h->publisher){
        if(failed(co_await publisher_method(o,"RegisterNotificationSink",{h->publisher,h->sink})))
            (void)co_await publisher_method(o,"Release",{std::exchange(h->publisher,0)});
    }
    const auto published=h->published;
    for(const auto& p:published)(void)co_await publish(o,h,p,true);
    co_return 0;
}
Task<int> host_stop(Ops& o,std::shared_ptr<Host> h){
    if(!h->started)co_return 0;
    // 訂閱結束通知
    const auto subscriptions=std::exchange(h->subscriptions,{});
    for(const auto& [id,sub]:subscriptions){
        if(sub.end_to.empty())continue;
        const auto url=http_url(sub.end_to);if(!url || url->secure)continue;
        std::string headers;for(const auto& p:sub.end_parameters)headers+=node_xml(p);
        const auto body="<wse:SubscriptionEnd xmlns:wse=\""+std::string(ns_wse)+"\"><wse:SubscriptionManager><wa:Address xmlns:wa=\""+
            std::string(ns_wsa04)+"\">"+escape(service_url(*h,h->paths[sub.service]))+"</wa:Address><wa:ReferenceParameters xmlns:wa=\""+
            std::string(ns_wsa04)+"\"><wse:Identifier>"+escape(id)+"</wse:Identifier></wa:ReferenceParameters></wse:SubscriptionManager><wse:Status>"+
            std::string(shutting_down)+"</wse:Status></wse:SubscriptionEnd>";
        std::string response;std::uint32_t status=0;
        (void)co_await http_post(o,*url,dpws_envelope(*sub.version,sub.end_to,std::string(ns_wse)+"/SubscriptionEnd",new_id(o),{},false,headers,body,{}),
                                 32768,response,status);
    }
    const auto published=h->published;
    for(const auto& p:published)(void)co_await publish(o,h,p,false);
    if(const auto publisher=std::exchange(h->publisher,0))(void)co_await publisher_method(o,"Release",{publisher});
    h->started=false;++h->generation;
    (void)co_await join_server(o,std::exchange(h->thread,0),h->thread_id);
    if(h->lists)h->retired.push_back(std::exchange(h->lists,0));
    h->published.clear();
    co_return 0;
}
Task<int> host_terminate(Ops& o,std::uint64_t object,std::shared_ptr<Host> h){
    (void)co_await host_stop(o,h);
    h->terminated=true;
    std::vector<std::uint64_t> held;
    for(auto& [id,svc]:h->services)if(svc.object)held.push_back(svc.object);
    h->services.clear();
    if(h->notify)held.push_back(std::exchange(h->notify,0));
    if(h->context)held.push_back(std::exchange(h->context,0));
    if(h->sink){dev(o).host_sinks.erase(h->sink);o.release_heap(std::exchange(h->sink,0));}
    (void)object;
    for(const auto x:held)(void)co_await com(o,x,2,{});
    co_return 0;
}

// ======== 裝置主機：請求 ========
HttpReply soap_fault(Ops& o,const Message& msg,bool sender,const QName& subcode,std::string_view reason){
    const auto& v=*msg.version;
    return {sender?400U:500U,dpws_envelope(v,v.anonymous,fault_action(v),new_id(o),msg.id,false,{},fault_xml(sender,subcode,reason),{})};
}
HttpReply soap_reply(Ops& o,const Message& msg,std::string_view action,const std::string& body,const std::string& declarations){
    const auto& v=*msg.version;
    return {200,dpws_envelope(v,v.anonymous,action,new_id(o),msg.id,false,{},body,declarations)};
}
// 服務可用的作業：連接埠型別中 RequestType.Uri 與 action 相同者（WSD_OPERATION 指標）。
std::uint64_t find_operation(Ops& o,Host& h,const std::u16string& id,std::string_view action){
    const auto u=o.u();
    std::vector<std::uint64_t> ports;
    const auto svc=h.services.find(id);
    if(svc!=h.services.end() && svc->second.dynamic){if(svc->second.port_type)ports.push_back(svc->second.port_type);}
    else{
        const Hosted* meta=nullptr;for(const auto& x:h.hosted)if(to16(x.id)==id)meta=&x;
        for(const auto pt:h.port_types){
            if(meta && !meta->types.empty()){
                QName name;
                try{name=encoded_name(o,h.schema->t,o.u32(pt));}catch(const Failure&){continue;}
                if(std::none_of(meta->types.begin(),meta->types.end(),[&](const QName& t){return same(t,name);}))continue;
            }
            ports.push_back(pt);
        }
    }
    for(const auto pt:ports){
        const auto count=std::min<std::uint32_t>(o.u32(pt+4),4096);const auto ops=o.ptr(pt+8);
        for(std::uint32_t i=0;ops && i<count;++i){
            const auto op=ops+i*3ULL*u;
            if(type_uri(o,o.ptr(op))==action)return op;
        }
    }
    return 0;
}
Task<HttpReply> host_operation(Ops& o,std::shared_ptr<Host> h,std::u16string id,Message msg,std::string peer){
    const auto u=o.u();
    refresh(o,*h->schema,h->context);
    const auto op=find_operation(o,*h,id,msg.action);
    if(!op)co_return soap_fault(o,msg,true,qn(msg.version->wsa,"ActionNotSupported"),"The action is not supported by this service.");
    const auto request_type=o.ptr(op);const auto stub=o.ptr(op+2ULL*u);
    std::uint64_t body_root=0,body=0,root=0;
    {
        XNode parent;if(!msg.body.local.empty())parent.kids.push_back(msg.body);
        std::optional<std::uint32_t> error;
        try{body=read_body(o,*h->schema,*xml_type(o,*h->schema,request_type),parent,body_root);}
        catch(const Failure& f){error=f.code;}
        if(error){if(body_root)o.unlink(body_root);co_return soap_fault(o,msg,true,{},"The message body does not match the operation.");}
    }
    // 服務物件
    std::uint64_t server=0;
    if(const auto svc=h->services.find(id);svc!=h->services.end() && svc->second.object){server=svc->second.object;(void)co_await com(o,server,1,{});}
    else if(h->notify){
        Scratch s(o,16);const auto text=o.heap_string(id);
        const auto hr=co_await com(o,h->notify,3,{text,s.at});
        o.release_heap(text);
        if(!failed(hr))server=o.ptr(s.at);
    }
    if(!server || !stub){
        if(body_root)o.unlink(body_root);
        if(server)(void)co_await com(o,server,2,{});
        co_return soap_fault(o,msg,false,{},"The service is not available.");
    }
    std::exception_ptr error;std::uint32_t hr=0;
    const auto params=co_await http_parameters(o,peer);
    std::uint64_t messaging=0;
    try{
        root=o.alloc(0,12ULL*u);soap_header(o,root,msg);o.put(root+10ULL*u,body);o.put(root+11ULL*u,request_type);
        const auto event=o.alloc(root,8+7ULL*u);
        o.put32(event+4,1);o.put(event+8+4ULL*u,root);o.put(event+8+5ULL*u,op);o.put(event+8+6ULL*u,params);
        messaging=new_object(o,"internal-wsd-messaging");
        auto& reply=dev(o).replies[messaging];reply.version=msg.version;reply.relates=msg.id;
        for(const auto& [key,value]:dev(o).hosts)if(value==h)reply.host=key;
        hr=co_await service_callback::call(stub,{server,messaging,event});
    }catch(...){error=std::current_exception();}
    std::optional<std::string> payload;unsigned status=200;
    if(messaging){
        auto& d=dev(o);
        if(const auto r=d.replies.find(messaging);r!=d.replies.end()){
            r->second.open=false;payload=std::move(r->second.payload);status=r->second.status;
            if(!--r->second.references){d.replies.erase(r);o.release_heap(messaging);}
        }
    }
    (void)co_await com(o,server,2,{});
    if(params)(void)co_await com(o,params,2,{});
    if(root)o.unlink(root);
    if(body_root)o.unlink(body_root);
    if(error)std::rethrow_exception(error);
    if(payload)co_return HttpReply{status,std::move(*payload)};
    if(!o.ptr(op+u) && !failed(hr))co_return HttpReply{202,{}};
    co_return soap_fault(o,msg,false,{},"The service could not process the request (0x"+[&]{char b[16];std::snprintf(b,sizeof b,"%08X",hr);return std::string(b);}()+").");
}
std::optional<std::uint64_t> requested_expiry(const XNode* e){
    if(!e)return default_expiry;
    const auto d=duration_value(trim(content(*e)));if(!d || !le32(*d,0))return std::nullopt;
    const auto ms=duration_ms(*d);if(!ms)return std::nullopt;
    return std::min(ms,max_expiry);
}
Task<HttpReply> host_eventing(Ops& o,std::shared_ptr<Host> h,std::u16string id,Message msg){
    const auto name=msg.action.substr(ns_wse.size()+1);
    const auto fault=[&](std::string_view code,std::string_view reason){return soap_fault(o,msg,true,qn(ns_wse,code),reason);};
    const std::string open="<wse:",decl=" xmlns:wse=\""+std::string(ns_wse)+"\"";
    const auto url=service_url(*h,service_path(o,*h,id));
    if(name=="Subscribe"){
        const auto& b=msg.body;
        if(b.ns!=ns_wse || b.local!="Subscribe")co_return fault("InvalidMessage","Subscribe body is missing.");
        HostSubscription sub;sub.service=id;sub.version=msg.version;
        const auto* delivery=child(b,ns_wse,"Delivery");
        if(!delivery)co_return fault("InvalidMessage","Delivery is missing.");
        for(const auto& a:delivery->attrs)if(a.ns.empty() && a.local=="Mode" && trim(a.value)!=delivery_push)
            co_return fault("DeliveryModeRequestedUnavailable","Only push delivery is supported.");
        const auto* notify=child(*delivery,ns_wse,"NotifyTo");
        if(!notify)co_return fault("InvalidMessage","NotifyTo is missing.");
        const auto notify_epr=parse_epr(*notify,*msg.version);
        if(notify_epr.address.empty() || !http_url(notify_epr.address))co_return fault("InvalidMessage","NotifyTo address is not supported.");
        sub.notify=notify_epr.address;sub.parameters=notify_epr.parameters;
        if(const auto* end=child(b,ns_wse,"EndTo")){const auto e=parse_epr(*end,*msg.version);sub.end_to=e.address;sub.end_parameters=e.parameters;}
        if(const auto* filter=child(b,ns_wse,"Filter")){
            // 沒有 Dialect 時依 WS-Eventing 為 XPath 1.0，只支援 DPWS 的 Action 過濾。
            std::string dialect;
            for(const auto& a:filter->attrs)if(a.ns.empty() && a.local=="Dialect")dialect=trim(a.value);
            if(dialect!=filter_action)co_return fault("FilteringRequestedUnavailable","Only the action filter is supported.");
            sub.actions=tokens(content(*filter));
        }
        const auto expiry=requested_expiry(child(b,ns_wse,"Expires"));
        if(!expiry)co_return fault("InvalidExpirationTime","The expiration time is not supported.");
        sub.expires=now_ms()+*expiry;
        const auto sid=new_id(o);h->subscriptions[sid]=std::move(sub);
        const auto body=open+"SubscribeResponse"+decl+"><wse:SubscriptionManager><wa:Address xmlns:wa=\""+std::string(ns_wsa04)+"\">"+escape(url)+
            "</wa:Address><wa:ReferenceParameters xmlns:wa=\""+std::string(ns_wsa04)+"\"><wse:Identifier>"+sid+
            "</wse:Identifier></wa:ReferenceParameters></wse:SubscriptionManager><wse:Expires>"+duration_of(*expiry)+"</wse:Expires></wse:SubscribeResponse>";
        co_return soap_reply(o,msg,std::string(ns_wse)+"/SubscribeResponse",body,{});
    }
    std::string sid;
    for(const auto& x:msg.headers)if(x.ns==ns_wse && x.local=="Identifier")sid=trim(content(x));
    const auto found=h->subscriptions.find(sid);
    if(found==h->subscriptions.end() || found->second.service!=id || found->second.expires<=now_ms()){
        if(found!=h->subscriptions.end() && found->second.expires<=now_ms())h->subscriptions.erase(found);
        co_return fault(name=="Renew"?"UnableToRenew":"InvalidMessage","The subscription does not exist.");
    }
    if(name=="Renew"){
        const auto expiry=requested_expiry(child(msg.body,ns_wse,"Expires"));
        if(!expiry)co_return fault("InvalidExpirationTime","The expiration time is not supported.");
        found->second.expires=now_ms()+*expiry;
        co_return soap_reply(o,msg,std::string(ns_wse)+"/RenewResponse",open+"RenewResponse"+decl+"><wse:Expires>"+duration_of(*expiry)+"</wse:Expires></wse:RenewResponse>",{});
    }
    if(name=="GetStatus")
        co_return soap_reply(o,msg,std::string(ns_wse)+"/GetStatusResponse",open+"GetStatusResponse"+decl+"><wse:Expires>"+
                             duration_of(found->second.expires-now_ms())+"</wse:Expires></wse:GetStatusResponse>",{});
    if(name=="Unsubscribe"){
        h->subscriptions.erase(found);
        co_return soap_reply(o,msg,std::string(ns_wse)+"/UnsubscribeResponse",{},{});
    }
    co_return soap_fault(o,msg,true,qn(msg.version->wsa,"ActionNotSupported"),"The eventing action is not supported.");
}
Task<HttpReply> host_request(Ops& o,std::uint64_t object,std::uint64_t generation,HttpRequest req){
    const auto found=dev(o).hosts.find(object);
    if(found==dev(o).hosts.end() || found->second->generation!=generation)co_return HttpReply{503,{}};
    const auto h=found->second;
    if(req.method!="POST")co_return HttpReply{405,{}};
    auto msg=parse_soap(req.body);
    if(!msg)co_return HttpReply{400,{}};
    auto path=req.path.substr(0,req.path.find('?'));
    if(path.starts_with("http://")){const auto slash=path.find('/',7);path=slash==std::string::npos?std::string("/"):path.substr(slash);}
    if(path.empty() || path.back()!='/')path+='/';
    const auto base=base_path(*h);
    bool device=path==base;
    for(const auto& url:h->urls){auto p=to8(url.path);if(p.empty() || p.back()!='/')p+='/';if(p==path)device=true;}
    if(device){
        if(msg->action!=action_get)co_return soap_fault(o,*msg,true,qn(msg->version->wsa,"ActionNotSupported"),"The action is not supported by the device.");
        Writer w(o,*h->schema,msg->version->wsa);
        const auto body=metadata_xml(o,*h,w,std::nullopt);
        co_return soap_reply(o,*msg,action_get_response,body,w.declarations());
    }
    std::optional<std::u16string> id;
    for(const auto& [sid,p]:h->paths)if(p==path)id=sid;
    for(const auto& [sid,svc]:h->services)if(svc.dynamic && !svc.path.empty() && svc.path==path)id=sid;
    if(!id)co_return HttpReply{404,{}};
    if(msg->action==action_mex){
        Writer w(o,*h->schema,msg->version->wsa);
        const auto body=metadata_xml(o,*h,w,id);
        co_return soap_reply(o,*msg,action_mex_response,body,w.declarations());
    }
    if(msg->action.starts_with(std::string(ns_wse)+"/"))co_return co_await host_eventing(o,h,*id,std::move(*msg));
    co_return co_await host_operation(o,h,*id,std::move(*msg),req.peer);
}

// ======== IWSDServiceMessaging ========
Task<std::uint32_t> messaging_call(Ops& o,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();const auto object=a[0]&mask;
    auto& d=dev(o);
    const auto found=d.replies.find(object);
    if(found==d.replies.end())co_return name=="AddRef" || name=="Release"?0U:e_abort;
    auto& r=found->second;
    if(name=="QueryInterface")co_return query_of(o,object,a[1]&mask,a[2]&mask,{iid_messaging},r.references);
    if(name=="AddRef")co_return ++r.references;
    if(name=="Release"){
        const auto left=--r.references;
        if(!left){d.replies.erase(found);o.release_heap(object);}
        co_return left;
    }
    if(!r.open || r.payload)co_return e_abort;
    const auto host=d.hosts.find(r.host);
    if(host==d.hosts.end())co_return e_abort;
    const auto h=host->second;const auto& v=*r.version;
    refresh(o,*h->schema,h->context);
    Writer w(o,*h->schema,v.wsa);
    if(name=="SendResponse"){
        const auto op=a[2]&mask;if(!op)co_return e_invalidarg;
        const auto type=o.ptr(op+o.u());const auto action=type_uri(o,type);
        if(!type || !action)co_return e_invalidarg;
        const auto xml=w.body(*xml_type(o,*h->schema,type),a[1]&mask);
        auto& again=d.replies.at(object);
        again.payload=dpws_envelope(v,v.anonymous,*action,new_id(o),again.relates,false,{},xml,w.declarations());again.status=200;
        co_return 0;
    }
    if(name=="FaultRequest"){
        const auto fault=a[3]&mask;
        if(!fault){
            auto& again=d.replies.at(object);
            again.payload=dpws_envelope(v,v.anonymous,fault_action(v),new_id(o),again.relates,false,{},
                                        fault_xml(false,{},"The service could not process the request."),{});
            again.status=500;
            co_return 0;
        }
        const auto xml=w.body(*builtin_type(o,*h->schema,8),fault);
        bool sender=false;
        if(const auto code=o.ptr(fault))if(const auto value=o.ptr(code)){const auto q=read_name(o,value);sender=q.ns==soap_ns && q.local=="Sender";}
        auto& again=d.replies.at(object);
        again.payload=dpws_envelope(v,v.anonymous,fault_action(v),new_id(o),again.relates,false,{},xml,w.declarations());again.status=sender?400U:500U;
        co_return 0;
    }
    co_return e_notimpl;
}

// ======== IWSDDeviceHost ========
Task<std::uint32_t> host_init(Ops& o,std::shared_ptr<Host> h,std::uint64_t local,std::uint64_t context,std::uint64_t addresses,std::uint32_t count){
    if(h->initialized)co_return invalid_state;
    const auto id=o.text(local);if(!id || id->empty())co_return e_invalidarg;
    if(count && !addresses)co_return e_invalidarg;
    if(count>256)co_return e_invalidarg;
    std::vector<HttpUrl> urls;
    for(std::uint32_t i=0;i<count;++i){
        const auto address=o.ptr(addresses+std::uint64_t{i}*o.u());if(!address)co_return e_invalidarg;
        const auto text=co_await address_url(o,address);if(!text)continue;
        const auto url=http_url(*text);if(!url)continue;
        if(url->secure)co_return e_notimpl;
        urls.push_back(*url);
    }
    h->device_id=to8(*id);
    if(const auto url=http_url(h->device_id)){
        if(url->secure)co_return e_notimpl;
        if(urls.empty())urls.push_back(*url);
    }
    h->uuid=strip_uuid(h->device_id);
    if(h->uuid.empty())h->uuid=new_id(o).substr(9);
    if(urls.empty()){
        h->default_url=true;HttpUrl url;url.port=wsd_http_port;url.path=to16("/"+h->uuid+"/");urls.push_back(url);
    }
    h->urls=std::move(urls);
    if(context)(void)co_await com(o,context,1,{});
    else{
        Scratch s(o,16);
        const auto hr=co_await service_callback::call(o.entry("wsdapi.dll","WSDXMLCreateContext"),{s.at});
        if(failed(hr))co_return hr;
        context=o.ptr(s.at);if(!context)co_return e_outofmemory;
    }
    h->context=context;h->initialized=true;
    co_return 0;
}
Task<std::uint32_t> host_set_metadata(Ops& o,std::shared_ptr<Host> h,std::uint64_t model,std::uint64_t device,std::uint64_t host,std::uint64_t custom){
    if(!model || !device)co_return e_invalidarg;
    const auto u=o.u();
    refresh(o,*h->schema,h->context);
    std::string model_xml,device_xml;std::vector<std::string> custom_xml;std::optional<Hosted> host_service;std::vector<Hosted> hosted;
    // 片段自行宣告用到的命名空間（先序列化，再取宣告）
    const auto fragment=[&](std::uint32_t index,std::uint64_t value){
        Writer w(o,*h->schema,ns_wsa04);auto xml=w.body(*builtin_type(o,*h->schema,index),value);
        return with_declarations(std::move(xml),all_declarations(w));};
    model_xml=fragment(4,model);device_xml=fragment(3,device);
    if(host){
        if(const auto sm=o.ptr(host))host_service=read_hosted(o,sm);
        std::size_t guard=0;
        for(auto list=o.ptr(host+u);list;list=o.ptr(list)){
            if(++guard>list_limit)co_return e_invalidarg;
            if(const auto sm=o.ptr(list+u))hosted.push_back(read_hosted(o,sm));
        }
    }
    std::size_t guard=0;
    for(auto list=custom;list;list=o.ptr(list)){
        if(++guard>list_limit)co_return e_invalidarg;
        const auto section=o.ptr(list+u);if(!section)continue;
        custom_xml.push_back(fragment(25,section));
    }
    h->model_xml=std::move(model_xml);h->device_xml=std::move(device_xml);h->custom_xml=std::move(custom_xml);
    h->host=std::move(host_service);h->hosted=std::move(hosted);
    for(const auto& x:h->hosted)if(!x.id.empty())(void)service_path(o,*h,to16(x.id));
    if(h->started){
        ++h->metadata_version;build_published(o,*h);
        const auto published=h->published;
        for(const auto& p:published)(void)co_await publish(o,h,p,true);
    }
    co_return 0;
}
Task<std::uint32_t> host_signal(Ops& o,std::shared_ptr<Host> h,std::u16string id,std::uint64_t body,std::uint64_t op){
    if(!op)co_return e_invalidarg;
    const auto u=o.u();
    const auto type=o.ptr(op+u)?o.ptr(op+u):o.ptr(op);const auto action=type_uri(o,type);
    if(!type || !action)co_return e_invalidarg;
    if(!h->started)co_return 0;
    refresh(o,*h->schema,h->context);
    std::vector<std::pair<std::string,HostSubscription>> targets;
    const auto now=now_ms();
    for(auto it=h->subscriptions.begin();it!=h->subscriptions.end();){
        if(it->second.expires<=now){it=h->subscriptions.erase(it);continue;}
        const auto& s=it->second;
        const auto matches=[&](const std::string& f){return f==*action || rfc_match(f,*action);};
        if(s.service==id && (s.actions.empty() || std::any_of(s.actions.begin(),s.actions.end(),matches)))targets.emplace_back(it->first,s);
        ++it;
    }
    for(const auto& [sid,s]:targets){
        // 本體依訂閱者的 WS-Addressing 版本序列化（封包的 wsa 前綴與本體一致）。
        std::string xml,declarations;
        {
            std::optional<std::uint32_t> error;
            try{Writer w(o,*h->schema,s.version->wsa);xml=w.body(*xml_type(o,*h->schema,type),body);declarations=w.declarations();}
            catch(const Failure& f){error=f.code;}
            if(error)co_return *error;
        }
        const auto url=http_url(s.notify);
        std::uint32_t hr=e_invalidarg;
        if(url && !url->secure){
            std::string headers;for(const auto& p:s.parameters)headers+=node_xml(p);
            std::string response;std::uint32_t status=0;
            hr=co_await http_post(o,*url,dpws_envelope(*s.version,s.notify,*action,new_id(o),{},false,headers,xml,declarations),32768,response,status);
            if(!hr && status!=200 && status!=202)hr=e_fail;
        }
        if(hr)h->subscriptions.erase(sid);
    }
    co_return 0;
}
Task<std::uint32_t> device_host_call(Ops& o,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();const auto object=a[0]&mask;
    auto& d=dev(o);
    const auto found=d.hosts.find(object);
    if(found==d.hosts.end())co_return name=="AddRef" || name=="Release"?0U:e_invalidarg;
    const auto h=found->second;
    if(name=="QueryInterface")co_return query_of(o,object,a[1]&mask,a[2]&mask,{iid_device_host},h->references);
    if(name=="AddRef")co_return ++h->references;
    if(name=="Release"){
        if(--h->references)co_return h->references;
        if(!h->terminated)(void)co_await host_terminate(o,object,h);
        for(const auto x:std::exchange(h->retired,{}))o.unlink(x);
        dev(o).hosts.erase(object);o.release_heap(object);
        co_return 0;
    }
    if(name=="Init")co_return co_await host_init(o,h,a[1]&mask,a[2]&mask,a[3]&mask,static_cast<std::uint32_t>(a[4]));
    if(h->terminated || !h->initialized)co_return e_abort;
    const auto text=[&](std::uint64_t at)->std::optional<std::u16string>{const auto t=o.text(at&mask);if(!t || t->empty())return std::nullopt;return t;};
    if(name=="Start"){
        if(h->started || h->busy)co_return invalid_state;
        h->busy=true;
        struct Busy {Host& h;~Busy(){h.busy=false;}} busy{*h};
        h->instance=a[1];h->message_number=0;h->scopes.clear();
        if(const auto scopes=a[2]&mask){for(const auto& x:read_uris(o,scopes))h->scopes.push_back(x.text);}
        if(const auto notify=a[3]&mask){(void)co_await com(o,notify,1,{});if(h->notify)(void)co_await com(o,h->notify,2,{});h->notify=notify;}
        co_return co_await host_start(o,object,h);
    }
    if(name=="Stop"){
        if(!h->started)co_return invalid_state;
        (void)co_await host_stop(o,h);
        co_return 0;
    }
    if(name=="Terminate"){(void)co_await host_terminate(o,object,h);co_return 0;}
    if(name=="RegisterPortType"){
        const auto pt=a[1]&mask;if(!pt)co_return e_invalidarg;
        if(std::find(h->port_types.begin(),h->port_types.end(),pt)==h->port_types.end())h->port_types.push_back(pt);
        co_return 0;
    }
    if(name=="SetMetadata")co_return co_await host_set_metadata(o,h,a[1]&mask,a[2]&mask,a[3]&mask,a[4]&mask);
    if(name=="RegisterService"){
        const auto id=text(a[1]);const auto unknown=a[2]&mask;
        if(!id || !unknown)co_return e_invalidarg;
        if(const auto old=h->services.find(*id);old!=h->services.end() && (old->second.object || old->second.dynamic))co_return e_invalidarg;
        (void)co_await com(o,unknown,1,{});
        auto& svc=h->services[*id];
        if(svc.object || svc.dynamic || h->terminated){(void)co_await com(o,unknown,2,{});co_return e_invalidarg;}  // co_await 期間已被登錄
        svc.object=unknown;(void)service_path(o,*h,*id);
        co_return 0;
    }
    if(name=="RetireService" || name=="RemoveDynamicService"){
        const auto id=text(a[1]);if(!id)co_return e_invalidarg;
        const auto svc=h->services.find(*id);
        if(svc==h->services.end() || svc->second.dynamic!=(name=="RemoveDynamicService"))co_return e_invalidarg;
        const auto held=svc->second.object;const bool discoverable=svc->second.discoverable;
        if(discoverable && h->started){const auto published=h->published;for(const auto& p:published)if(p.service==*id)(void)co_await publish(o,h,p,false);}
        h->services.erase(*id);
        if(h->started)build_published(o,*h);
        if(held)(void)co_await com(o,held,2,{});
        co_return 0;
    }
    if(name=="AddDynamicService"){
        // (pszServiceId, pszEndpointAddress, pPortType, pPortName, pAny, pService)
        const auto id=text(a[1]);if(!id || !(a[3]&mask))co_return e_invalidarg;
        if(h->services.contains(*id))co_return e_invalidarg;
        HostService svc;svc.dynamic=true;svc.port_type=a[3]&mask;
        if(const auto address=text(a[2])){
            const auto url=http_url(to8(*address));if(!url || url->secure)co_return e_invalidarg;
            auto p=to8(url->path);p=p.substr(0,p.find('?'));if(p.empty() || p.back()!='/')p+='/';svc.path=p;
        }else svc.path=base_path(*h)+new_id(o).substr(9)+"/";
        if(const auto unknown=a[6]&mask){(void)co_await com(o,unknown,1,{});svc.object=unknown;}
        if(h->services.contains(*id) || h->terminated){if(svc.object)(void)co_await com(o,svc.object,2,{});co_return e_invalidarg;}
        h->services.emplace(*id,std::move(svc));
        co_return 0;
    }
    if(name=="SetServiceDiscoverable"){
        const auto id=text(a[1]);if(!id)co_return e_invalidarg;
        const bool on=static_cast<std::uint32_t>(a[2])!=0;
        auto svc=h->services.find(*id);
        if(svc==h->services.end()){
            if(std::none_of(h->hosted.begin(),h->hosted.end(),[&](const Hosted& x){return to16(x.id)==*id;}))co_return e_invalidarg;
            svc=h->services.emplace(*id,HostService{}).first;
        }
        if(svc->second.discoverable==on)co_return 0;
        svc->second.discoverable=on;
        if(!on && h->started){const auto published=h->published;for(const auto& p:published)if(p.service==*id)(void)co_await publish(o,h,p,false);}
        if(h->started){
            build_published(o,*h);
            if(on){const auto published=h->published;for(const auto& p:published)if(p.service==*id)(void)co_await publish(o,h,p,true);}
        }
        co_return 0;
    }
    if(name=="SignalEvent"){
        const auto id=text(a[1]);if(!id)co_return e_invalidarg;
        co_return co_await host_signal(o,h,*id,a[2]&mask,a[3]&mask);
    }
    co_return e_notimpl;
}
// WSDCreateDeviceHost(pszLocalId, pContext, ppDeviceHost)／WSDCreateDeviceHost2(…, pConfigParams, dwConfigParamCount, ppDeviceHost)／
// WSDCreateDeviceHostAdvanced(…, ppHostAddresses, dwHostAddressCount, ppDeviceHost)。
Task<std::uint32_t> create_host(Ops& o,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();const bool plain=name=="WSDCreateDeviceHost";
    const auto out=(plain?a[2]:a[4])&mask;
    if(!out)co_return e_pointer;
    o.put(out,0);
    std::uint64_t addresses=0;std::uint32_t count=0;
    if(name=="WSDCreateDeviceHost2"){
        if(static_cast<std::uint32_t>(a[3]) && !(a[2]&mask))co_return e_invalidarg;
        if(static_cast<std::uint32_t>(a[3]))co_return e_notimpl;
    }else if(name=="WSDCreateDeviceHostAdvanced"){addresses=a[2]&mask;count=static_cast<std::uint32_t>(a[3]);}
    const auto object=new_object(o,"internal-wsd-device-host");
    auto h=std::make_shared<Host>();
    dev(o).hosts.emplace(object,h);
    std::uint32_t hr=0;std::exception_ptr error;
    try{hr=co_await host_init(o,h,a[0]&mask,a[1]&mask,addresses,count);}catch(...){error=std::current_exception();}
    if(error || failed(hr)){
        if(h->context)(void)co_await com(o,std::exchange(h->context,0),2,{});
        dev(o).hosts.erase(object);o.release_heap(object);
        if(error)std::rethrow_exception(error);
        co_return hr;
    }
    o.put(out,object);
    co_return 0;
}
