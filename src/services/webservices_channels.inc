// webservices.dll 通道（WS_CHANNEL）：WsCreateChannel、WsOpenChannel、WsCloseChannel、WsAbortChannel、WsResetChannel、WsFreeChannel、
// WsGetChannelProperty、WsSetChannelProperty、WsShutdownSessionChannel，以及經通道的訊息：WsCreateMessageForChannel、
// WsWriteMessageStart／End、WsReadMessageStart／End、WsSendMessage、WsReceiveMessage、WsRequestReply、WsSendReplyMessage。
// 由 windows_webservices.cpp 在 webservices_messages.inc 之後 #include（同一匿名命名空間）。
//
// 設計：
// - 傳輸經客體既有的系統 DLL 服務，以協程呼叫其匯出：HTTP 用 winhttp（代理、TLS 與沙箱信任根、Cookie、逾時與執行緒等待沿用
//   WinHTTP 服務），TCP／UDP 用 ws2_32（Winsock 政策與阻塞等待沿用）。不另建宿主連線。
// - 非同步內容（WS_ASYNC_CONTEXT）一律同步完成（文件允許；同步完成時不呼叫回呼）。
// - 訊息以通道擁有的內部讀寫器（WS_XML_READER／WRITER 控制代碼，客體可經 BODY_READER／BODY_WRITER 取得）轉成位元組。
//   緩衝與串流傳輸模式都在 WsWriteMessageEnd 一次送出（串流模式不分段，自訂）。
// - HTTP（REQUEST）：WsWriteMessageEnd 送出 POST，WsReadMessageStart 接收回應。Content-Type：SOAP 1.2 文字
//   application/soap+xml; charset=…; action="…"，SOAP 1.1 文字 text/xml; charset=… 加 SOAPAction，無信封 application/xml，
//   二進位 application/soap+msbin1，RAW application/octet-stream。對應標頭中列在 requestHeaderMappings 的成為 HTTP 標頭；
//   回應中列在 responseHeaderMappings 的標頭成為回覆的對應標頭。
//   HTTP 狀態（自訂對應）：2xx 與帶本體的 500 照常解析，沒有本體的 2xx 讀取時視為沒有訊息（WS_S_END）；401／407 依挑戰方案回
//   WS_E_SERVER／PROXY_REQUIRES_*；403→ENDPOINT_ACCESS_DENIED；404→ENDPOINT_NOT_FOUND；413→QUOTA_EXCEEDED；503→ENDPOINT_TOO_BUSY；
//   其他→ENDPOINT_FAILURE。重新導向回呼（HTTP_REDIRECT_CALLBACK_CONTEXT）同意時以相同本體重送，最多 10 次。
// - WinHTTP／Winsock 錯誤（自訂對應）：逾時→OPERATION_TIMED_OUT；名稱無法解析、連線被拒→ENDPOINT_NOT_FOUND；網路無法到達、
//   WinHTTP 無法連線→ENDPOINT_UNREACHABLE；連線中斷→ENDPOINT_DISCONNECTED；憑證→SECURITY_VERIFICATION_FAILURE；代理→PROXY_FAILURE；
//   其他為 HRESULT_FROM_WIN32。傳輸失敗讓開啟中的通道進入 FAULTED。
// - TCP（net.tcp，DUPLEX_SESSION）：MC-NMF 雙工工作階段（版本 1.0、模式 Duplex、Via、已知或可擴充編碼、前言結束與確認），
//   訊息為 Sized Envelope，結束為 End record，錯誤記錄依 framing fault URI 對應錯誤碼。二進位工作階段編碼（MC-NBFS）送出時
//   不加入動態字串（字串表大小 0，合法）；收到的動態字串累積在通道的工作階段字典（位元組上限 MAX_SESSION_DICTIONARY_SIZE）。
// - UDP（soap.udp，DUPLEX）：每個訊息一個 UTF-8 資料包，送往開啟時的位址；接收任何來源的資料包。
// - CUSTOM：通道操作轉給 WS_CUSTOM_CHANNEL_CALLBACKS（傳入的非同步內容為 NULL，要求同步完成）。
// - 收到 fault（FAULTS_AS_ERRORS 為 TRUE）：本體讀成 WS_FAULT 後經 WsSetFaultErrorProperty 存入錯誤物件、原因文字經
//   WsAddErrorString 加入，回 WS_E_ENDPOINT_FAULT_RECEIVED。
// - 自訂規則：WsReceiveMessage 以 REQUIRED 選項遇到沒有訊息回 WS_E_ENDPOINT_DISCONNECTED、動作都不符回
//   WS_E_ENDPOINT_ACTION_NOT_SUPPORTED；WsRequestReply 的回覆動作不符回 WS_E_INVALID_FORMAT、沒有回覆回 WS_E_ENDPOINT_FAILURE；
//   空訊息的初始化：WsRequestReply 用 WS_REQUEST_MESSAGE，WsSendReplyMessage 用 WS_REPLY_MESSAGE（來源為 requestMessage），
//   WsSendMessage 用 WS_BLANK_MESSAGE。本體讀寫、fault 或動作檢查失敗時，進行中的訊息直接結束（不送出、不再讀取），
//   訊息成為 DONE，通道可繼續使用。
// - NAMEDPIPE（net.pipe，DUPLEX_SESSION，自訂命名、只與本實作互通）：URL 對應 \\.\pipe\net.pipe/路徑（小寫），位元組模式管道上
//   使用與 TCP 相同的 MC-NMF；忙碌時以 WaitNamedPipeW 等候 CONNECT_TIMEOUT。管道讀寫不套用逾時。
// - 接聽器接受的伺服器端通道（webservices_listeners.inc）：HTTP REPLY 通道讀取已接收的請求，回覆以 HTTP/1.1 回應送出
//   （fault 為 500、其他 200，Connection: close；沒有回覆就關閉時送 202）；TCP／管道同用戶端；UDP 回覆送往最近收到的來源。
// - 尚未支援（WS_E_NOT_SUPPORTED）：SSL 以外的安全性繫結與用戶端憑證、ENCODER／DECODER 屬性、HTTP 動詞／狀態對應選項、MTOM 編碼。

namespace wsch {
constexpr std::uint32_t http=0,tcp=1,udp=2,custom=3,pipe=4;
constexpr std::uint32_t t_input=1,t_output=2,t_session=4,t_duplex=3,t_duplex_session=7,t_request=8,t_reply=16;
constexpr std::uint32_t created=0,opening=1,accepting=2,open=3,faulted=4,closing=5,closed=6;
constexpr std::uint32_t infinite=0xFFFFFFFFU;
constexpr std::uint32_t s_end=0x003d0001U;
constexpr std::uint32_t operation_aborted=0x803d0004U,access_denied=0x803d0005U,timed_out=0x803d0006U,security_failure=0x803d000aU,
    address_in_use=0x803d000bU,address_unavailable=0x803d000cU,not_found=0x803d000dU,not_available=0x803d000eU,endpoint_failure=0x803d000fU,
    unreachable=0x803d0010U,action_not_supported=0x803d0011U,too_busy=0x803d0012U,fault_received=0x803d0013U,disconnected=0x803d0014U,
    proxy_failure=0x803d0015U,proxy_denied=0x803d0016U,invalid_url=0x803d0020U;
// timeouts 的索引：RESOLVE、CONNECT、SEND、RECEIVE_RESPONSE、RECEIVE、CLOSE（屬性 11～16）
constexpr std::size_t resolve_timeout=0,connect_timeout=1,send_timeout=2,response_timeout=3,receive_timeout=4,close_timeout=5;
} // namespace wsch

State::Channel& channel_of(State& st,std::uint64_t handle){
    const auto found=st.channels.find(handle);if(found==st.channels.end())wsx::fail(e_invalid_argument);return found->second;
}
// co_await 之後重新取得：通道在等待期間被釋放時回 WS_E_OPERATION_ABORTED。
State::Channel& alive(State& st,std::uint64_t handle){
    const auto found=st.channels.find(handle);if(found==st.channels.end())wsx::fail(wsch::operation_aborted);return found->second;
}
std::uint32_t effective_timeout(const State::Channel& ch,std::size_t i){
    return !ch.enable_timeouts && !((ch.explicit_timeouts>>i)&1U)?wsch::infinite:ch.timeouts[i];
}
bool session_type(std::uint32_t type){return (type&wsch::t_session)!=0;}
bool output_type(std::uint32_t type){return (type&wsch::t_output)!=0 || type==wsch::t_request || type==wsch::t_reply;}
bool input_type(std::uint32_t type){return (type&wsch::t_input)!=0 || type==wsch::t_request || type==wsch::t_reply;}
std::uint32_t win32_hresult(std::uint32_t code){return code?0x80070000U|(code&0xFFFFU):e_out_of_memory;}
std::int32_t as_int(std::uint64_t value){return static_cast<std::int32_t>(static_cast<std::uint32_t>(value));}
std::uint32_t swap32(std::uint32_t v){return (v>>24)|((v>>8)&0xFF00U)|((v<<8)&0xFF0000U)|(v<<24);}

// 以協程呼叫客體匯出（winhttp、ws2_32、kernel32 或本 DLL 自己的入口）。
Task<std::uint64_t> api(TypeCodec& c,std::string_view dll,std::string_view symbol,std::vector<std::uint64_t> args){
    co_return co_await service_callback::call_value(c.ops.resolve(dll,symbol),std::move(args));
}
// 同一呼叫內的另一個訊息操作：使用獨立的 TypeCodec，暫存區塊併入外層一起釋放。
struct Nested {
    TypeCodec& outer;TypeCodec inner;
    explicit Nested(TypeCodec& c):outer(c),inner{c.ops}{inner.error=c.error;}
    Nested(const Nested&)=delete;Nested& operator=(const Nested&)=delete;
    ~Nested(){outer.scratch.insert(outer.scratch.end(),inner.scratch.begin(),inner.scratch.end());}
};
Task<std::uint32_t> nested_message(TypeCodec& c,std::string_view symbol,std::vector<std::uint64_t> args){
    Nested n(c);
    co_return co_await message_call(n.inner,symbol,std::move(args));
}
void check(std::uint32_t hr){if(static_cast<std::int32_t>(hr)<0)wsx::fail(hr);}
// 暫存的 NUL 結尾 UTF-16 字串。
std::uint64_t guest_wide(TypeCodec& c,std::u16string_view text){
    auto bytes=utf16_bytes(text);bytes.push_back(0);bytes.push_back(0);
    const auto at=c.scratch_block(bytes.size());
    c.ops.memory.write(GuestAddress{at},bytes);return at;
}
std::uint64_t guest_bytes(TypeCodec& c,std::string_view bytes){
    const auto at=c.scratch_block(std::max<std::size_t>(bytes.size(),1));c.g().write(at,bytes);return at;
}
// 暫存的 WS_XML_STRING｛length, bytes, dictionary, id｝。
std::uint64_t guest_xml_string(TypeCodec& c,std::string_view text){
    const auto u=c.unit();const auto at=c.scratch_block(4*u);c.zero(at,4*u);
    c.ops.memory.store(GuestAddress{at},32,text.size());c.store_ptr(at+u,guest_bytes(c,text));
    return at;
}
std::u16string ascii_wide(std::string_view s){std::u16string w;for(const char ch:s)w.push_back(static_cast<unsigned char>(ch));return w;}
std::string lower_ascii(std::string_view s){std::string r(s);for(auto& ch:r)if(ch>='A' && ch<='Z')ch=static_cast<char>(ch+32);return r;}

// ======== 端點 URL ========
struct EndpointUrl {std::string scheme;std::u16string host,host_bare,path;std::uint16_t port{};};
std::optional<EndpointUrl> parse_endpoint(std::u16string_view url){
    const auto colon=url.find(u"://");if(colon==url.npos || !colon)return std::nullopt;
    EndpointUrl e;
    for(std::size_t i=0;i<colon;++i){const auto ch=url[i];if(ch>127)return std::nullopt;e.scheme.push_back(static_cast<char>(ch));}
    e.scheme=lower_ascii(e.scheme);
    const auto rest=url.substr(colon+3);
    const auto end=rest.find_first_of(u"/?#");
    const auto authority=rest.substr(0,end);
    if(authority.empty() || authority.find(u'@')!=authority.npos)return std::nullopt;
    std::u16string_view port;
    if(authority.front()==u'['){
        const auto close=authority.find(u']');if(close==authority.npos || close<2)return std::nullopt;
        e.host=std::u16string(authority.substr(0,close+1));e.host_bare=std::u16string(authority.substr(1,close-1));
        if(close+1<authority.size()){if(authority[close+1]!=u':')return std::nullopt;port=authority.substr(close+2);}
    }else{
        const auto p=authority.find(u':');
        e.host=std::u16string(authority.substr(0,p));e.host_bare=e.host;
        if(p!=authority.npos)port=authority.substr(p+1);
    }
    if(e.host_bare.empty())return std::nullopt;
    if(!port.empty()){
        std::uint32_t value=0;
        for(const auto ch:port){if(ch<u'0' || ch>u'9' || value>6553U)return std::nullopt;value=value*10U+static_cast<std::uint32_t>(ch-u'0');}
        if(!value || value>65535U)return std::nullopt;
        e.port=static_cast<std::uint16_t>(value);
    }else if(e.scheme=="http")e.port=80;
    else if(e.scheme=="https")e.port=443;
    else if(e.scheme=="net.tcp")e.port=808;
    e.path=end==rest.npos?std::u16string(u"/"):std::u16string(rest.substr(end));
    if(e.path.front()!=u'/')e.path.insert(e.path.begin(),u'/');
    if(const auto hash=e.path.find(u'#');hash!=e.path.npos)e.path.resize(hash);
    return e;
}

// net.pipe URL 的管道名稱（自訂命名）。
std::u16string pipe_name(const EndpointUrl& url){
    std::u16string path=url.path;
    if(const auto q=path.find_first_of(u"?#");q!=path.npos)path.resize(q);
    while(path.size()>1 && path.back()==u'/')path.pop_back();
    for(auto& ch:path)if(ch>=u'A' && ch<=u'Z')ch=static_cast<char16_t>(ch+32);
    return u"\\\\.\\pipe\\net.pipe"+path;
}

// ======== 錯誤對應 ========
std::uint32_t pipe_hresult(std::uint32_t code){
    switch(code){
    case 2:case 3:return wsch::not_found;
    case 231:return wsch::too_busy;
    case 109:case 232:case 233:return wsch::disconnected;
    case 121:case 1460:return wsch::timed_out;
    case 5:return wsch::access_denied;
    case 995:return wsch::operation_aborted;
    default:return code?0x80070000U|(code&0xFFFFU):e_out_of_memory;
    }
}
std::uint32_t winhttp_hresult(std::uint32_t code){
    switch(code){
    case 12002:return wsch::timed_out;
    case 12007:return wsch::not_found;
    case 12029:return wsch::unreachable;
    case 12030:case 12152:return wsch::disconnected;
    case 12017:return wsch::operation_aborted;
    case 12005:case 12006:return wsch::invalid_url;
    case 12037:case 12038:case 12044:case 12045:case 12057:case 12169:case 12175:case 12179:return wsch::security_failure;
    case 12166:case 12167:case 12178:case 12180:return wsch::proxy_failure;
    case 8:case 14:return e_out_of_memory;
    default:return win32_hresult(code);
    }
}
std::uint32_t winsock_hresult(std::uint32_t code){
    switch(code){
    case 10060:return wsch::timed_out;
    case 10061:case 11001:case 11002:case 11004:return wsch::not_found;
    case 10050:case 10051:case 10065:return wsch::unreachable;
    case 10053:case 10054:case 10058:case 10101:return wsch::disconnected;
    case 10004:return wsch::operation_aborted;
    case 10048:return wsch::address_in_use;
    case 10049:return wsch::address_unavailable;
    case 10055:return e_out_of_memory;
    default:return win32_hresult(code);
    }
}
// MC-NMF 錯誤記錄的 fault URI（http://schemas.microsoft.com/ws/2006/05/framing/faults/…）。
std::uint32_t framing_fault(std::string_view uri){
    const auto name=uri.substr(uri.rfind('/')==uri.npos?0:uri.rfind('/')+1);
    if(name=="EndpointNotFound")return wsch::not_found;
    if(name=="MaxMessageSizeExceededFault")return e_quota_exceeded;
    if(name=="ServerTooBusy")return wsch::too_busy;
    if(name=="EndpointUnavailable" || name=="EndpointPaused")return wsch::not_available;
    return wsch::endpoint_failure;
}
// 傳輸途中被中止：通道已釋放，或 WsAbortChannel 已讓它離開 OPENING／ACCEPTING／OPEN／CLOSING（傳輸資源已釋放）。
bool transport_aborted(State& st,std::uint64_t handle){
    const auto found=st.channels.find(handle);if(found==st.channels.end())return true;
    const auto state=found->second.state;
    return state==wsch::faulted || state==wsch::closed || state==wsch::created;
}
// 通道世代（通道不存在時為全 1）。中止或重設後世代改變：即使通道已重新開啟回到相同狀態，舊的傳輸協程也視為被中止。
std::uint64_t channel_generation(State& st,std::uint64_t handle){
    const auto found=st.channels.find(handle);return found==st.channels.end()?~std::uint64_t{}:found->second.generation;
}
bool transport_aborted(State& st,std::uint64_t handle,std::uint64_t generation){
    return transport_aborted(st,handle) || channel_generation(st,handle)!=generation;
}
// 傳輸失敗：開啟中的通道進入 FAULTED。
void fault_channel(State& st,std::uint64_t handle){
    if(const auto found=st.channels.find(handle);found!=st.channels.end()){
        auto& ch=found->second;if(ch.state==wsch::open || ch.state==wsch::opening)ch.state=wsch::faulted;
    }
}

// ======== 內部讀寫器 ========
std::uint32_t text_charset(std::uint32_t encoding){return encoding==6?3U:encoding==7?2U:1U;} // WS_CHARSET：UTF8 1、UTF16LE 2、UTF16BE 3
std::uint64_t channel_writer(TypeCodec& c,const State::Channel& ch){
    auto& st=c.ops.st;
    Writer w;
    w.created.max_buffer=(ch.transfer&2U)?static_cast<std::uint32_t>(std::min<std::uint64_t>(ch.max_streamed,0xFFFFFFFFULL)):ch.max_buffered;
    w.active=w.created;w.core.settings=w.active.settings;
    switch(ch.encoding){
    case 0:case 1:w.encoding=2;w.encoder=std::make_unique<wsx::BinaryEncoder>(st.dictionary);break;
    case 5:case 6:case 7:w.encoding=1;w.encoder=std::make_unique<wsx::TextEncoder>(text_charset(ch.encoding),0,c.bias(),false);break;
    case 8:w.encoding=4;w.encoder=std::make_unique<wsx::RawEncoder>();w.core.raw=true;break;
    default:wsx::fail(e_not_supported);
    }
    w.output=Writer::Output::encoded;w.core.sink=w.encoder.get();
    const auto handle=c.ops.allocate(16);if(!handle)wsx::fail(e_out_of_memory);
    st.writers.emplace(handle,std::move(w));
    return handle;
}
std::uint64_t channel_reader(TypeCodec& c,const State::Channel& ch,std::string bytes){
    auto& st=c.ops.st;
    Reader r;r.active=r.created;
    switch(ch.encoding){
    case 0:case 1:{
        auto strings=std::make_shared<const std::vector<std::string>>(ch.dictionary);
        const auto builtin=st.dictionary;
        r.source=std::make_unique<wsx::BinaryParser>(r.active.limits,[strings,builtin](bool dynamic,std::uint32_t id)->std::optional<wsx::Name>{
            if(!dynamic){
                if(id>=std::size(binary_static_strings))return std::nullopt;
                return wsx::Name(std::string(binary_static_strings[id]),builtin,builtin?id:0U);
            }
            if(id>=strings->size())return std::nullopt;
            return wsx::Name((*strings)[id]);
        });
        break;
    }
    case 5:case 6:case 7:r.source=std::make_unique<wsx::TextParser>(r.active.limits,0,true,false);break;
    case 8:r.source=std::make_unique<wsx::RawParser>();break;
    default:wsx::fail(e_not_supported);
    }
    r.input=Reader::Input::encoded;r.source->feed(bytes);r.source->finish();
    const auto handle=c.ops.allocate(16);if(!handle)wsx::fail(e_out_of_memory);
    st.readers.emplace(handle,std::move(r));
    return handle;
}
void drop_writer(State& st,std::uint64_t handle){
    if(const auto found=st.writers.find(handle);found!=st.writers.end()){
        retire(st,found->second.bytes_block);for(const auto t:found->second.temporary)st.garbage.push_back(t);
        st.writers.erase(found);st.garbage.push_back(handle);
    }
}
void drop_reader(State& st,std::uint64_t handle){
    if(const auto found=st.readers.find(handle);found!=st.readers.end()){moved(st,found->second);st.readers.erase(found);st.garbage.push_back(handle);}
}
// 進行中的訊息與通道的內部讀寫器脫鉤：訊息成為 DONE（之後的本體讀寫回 WS_E_INVALID_OPERATION，WsResetMessage 後可重用）。
void detach_message(State& st,std::uint64_t message,std::uint64_t io,bool writer){
    if(const auto found=st.messages.find(message);found!=st.messages.end()){
        auto& m=found->second;
        if(writer?m.writer==io:m.reader==io){(writer?m.writer:m.reader)=0;m.state=wsm::done;}
    }
}
// 通道的進行中訊息讀寫結束（關閉、中止、釋放）：內部讀寫器移除，訊息脫鉤。
void drop_message_io(State& st,State::Channel& ch){
    if(ch.writer){detach_message(st,ch.writing,ch.writer,true);drop_writer(st,ch.writer);}
    if(ch.reader){detach_message(st,ch.reading,ch.reader,false);drop_reader(st,ch.reader);}
    ch.writer=ch.reader=ch.writing=ch.reading=0;
}

// 訊息的 Action（標準標頭或 TRANSPORT 定址的文字）。
std::string message_action(State& st,const State::Message& m){
    if(m.addressing==3){const auto found=m.transport.find(1);return found==m.transport.end()?std::string():found->second;}
    if(!m.header_buffer)return {};
    const auto id=standard_header(st,m,1);if(!id)return {};
    auto& b=header_buffer(st,m);
    return element_text(subtree_of(b,buffer_node(b,*id)));
}
// 回覆的 Action 是否與描述相同。WS_ADDRESSING_VERSION_TRANSPORT 的 Action 只在傳輸層（HTTP 的 SOAPAction／Content-Type action），
// SOAP 1.1 回應與用戶端讀到的 HTTP 回應都沒有，取不到時不檢查。
bool reply_action_matches(State& st,std::uint64_t reply,std::string_view expected){
    const auto& m=message_of(st,reply);const auto actual=message_action(st,m);
    if(actual.empty() && m.addressing==3)return true;
    return actual==expected;
}
std::string content_type(const State::Channel& ch,std::string_view action){
    switch(ch.encoding){
    case 0:return "application/soap+msbin1";
    case 1:return "application/soap+msbinsession1";
    case 8:return "application/octet-stream";
    default:break;
    }
    const std::string charset=ch.encoding==6?"utf-16BE":ch.encoding==7?"utf-16LE":"utf-8";
    if(ch.envelope==1)return "text/xml; charset="+charset;
    if(ch.envelope==3)return "application/xml; charset="+charset;
    auto type="application/soap+xml; charset="+charset;
    if(!action.empty())type+="; action=\""+std::string(action)+"\"";
    return type;
}
// 回應的媒體類型是否符合通道編碼（RAW 不檢查）。
bool content_type_matches(const State::Channel& ch,std::string_view type){
    if(ch.encoding==8)return true;
    const auto media=lower_ascii(wsx::trim(type.substr(0,type.find(';'))));
    if(ch.encoding==0 || ch.encoding==1)return media=="application/soap+msbin1" || media=="application/soap+msbinsession1";
    if(ch.envelope==1)return media=="text/xml";
    if(ch.envelope==2)return media=="application/soap+xml";
    return media.ends_with("xml");
}

// ======== HTTP（winhttp） ========
// 開啟請求並送出（不讀回應）：URL 由通道的端點決定，可被重新導向回呼替換。
Task<int> http_start(TypeCodec& c,std::uint64_t h,const EndpointUrl& url){
    auto& st=c.ops.st;const auto generation=channel_generation(st,h);
    const auto last_error=[&c]()->Task<std::uint32_t>{co_return static_cast<std::uint32_t>(co_await api(c,"kernel32.dll","GetLastError",{}));};
    const auto fail_last=[&]()->Task<int>{
        const auto code=co_await last_error();
        if(transport_aborted(st,h,generation))wsx::fail(wsch::operation_aborted);
        fault_channel(st,h);wsx::fail(winhttp_hresult(code));};
    // 新建立的控制代碼：通道在等待期間被中止時關閉它並回 WS_E_OPERATION_ABORTED
    const auto keep=[&](std::uint64_t handle)->Task<int>{
        if(handle && transport_aborted(st,h,generation)){(void)co_await api(c,"winhttp.dll","WinHttpCloseHandle",{handle});wsx::fail(wsch::operation_aborted);}
        co_return 0;};
    if(!alive(st,h).session){
        const auto& ch=alive(st,h);
        const std::uint64_t access=ch.proxy_mode==2?1U:ch.proxy_mode==3?3U:0U; // NO_PROXY、NAMED_PROXY、DEFAULT_PROXY
        const auto proxy=ch.proxy_mode==3?guest_wide(c,ch.proxy_servers):0;
        const auto bypass=ch.proxy_mode==3 && !ch.proxy_bypass.empty()?guest_wide(c,ch.proxy_bypass):0;
        const auto session=co_await api(c,"winhttp.dll","WinHttpOpen",{0,access,proxy,bypass,0});
        if(!(session&c.ops.mask()))co_await fail_last();
        co_await keep(session&c.ops.mask());
        alive(st,h).session=session&c.ops.mask();
    }
    // 連線依主機與連接埠重用
    {
        auto& ch=alive(st,h);
        if(ch.connection && (ch.connection_host!=url.host || ch.connection_port!=url.port)){
            const auto old=ch.connection;ch.connection=0;
            (void)co_await api(c,"winhttp.dll","WinHttpCloseHandle",{old});
        }
    }
    if(!alive(st,h).connection){
        const auto conn=co_await api(c,"winhttp.dll","WinHttpConnect",{alive(st,h).session,guest_wide(c,url.host),url.port,0});
        if(!(conn&c.ops.mask()))co_await fail_last();
        co_await keep(conn&c.ops.mask());
        auto& ch=alive(st,h);ch.connection=conn&c.ops.mask();ch.connection_host=url.host;ch.connection_port=url.port;
    }
    const bool secure=url.scheme=="https";
    const auto request=(co_await api(c,"winhttp.dll","WinHttpOpenRequest",
        {alive(st,h).connection,guest_wide(c,u"POST"),guest_wide(c,url.path),0,0,0,secure?0x00800000ULL:0ULL}))&c.ops.mask();
    if(!request)co_await fail_last();
    co_await keep(request);
    alive(st,h).request=request;
    {
        // 逾時設在請求控制代碼上（連線會被重用；WsSetChannelProperty 之後的變更也要生效）
        const auto& ch=alive(st,h);
        const auto ms=[&ch](std::size_t i){const auto t=effective_timeout(ch,i);return t==wsch::infinite?0xFFFFFFFFULL:std::uint64_t{t};};
        const auto resolve_ms=effective_timeout(ch,wsch::resolve_timeout)==wsch::infinite?0ULL:std::uint64_t{ch.timeouts[wsch::resolve_timeout]};
        (void)co_await api(c,"winhttp.dll","WinHttpSetTimeouts",
                           {request,resolve_ms,ms(wsch::connect_timeout),ms(wsch::send_timeout),ms(wsch::response_timeout)});
    }
    const auto dword=c.scratch_block(4);
    const auto set_option=[&](std::uint32_t option,std::uint32_t value)->Task<int>{
        c.ops.memory.store(GuestAddress{dword},32,value);
        (void)co_await api(c,"winhttp.dll","WinHttpSetOption",{request,option,dword,4});co_return 0;};
    {
        const auto& ch=alive(st,h);
        const bool redirect=ch.redirect && !ch.redirect_callback;const bool manual=ch.cookie_mode==1;
        std::uint32_t ignore=0;
        if(ch.certificate_ignore&1U)ignore|=0x1000U;if(ch.certificate_ignore&2U)ignore|=0x2000U;
        if(ch.certificate_ignore&4U)ignore|=0x0100U;if(ch.certificate_ignore&8U)ignore|=0x0200U;
        co_await set_option(88,redirect?1U:0U); // WINHTTP_OPTION_REDIRECT_POLICY：NEVER／DISALLOW_HTTPS_TO_HTTP
        if(manual)co_await set_option(63,1); // WINHTTP_OPTION_DISABLE_FEATURE：WINHTTP_DISABLE_COOKIES
        if(secure && ignore)co_await set_option(31,ignore); // WINHTTP_OPTION_SECURITY_FLAGS
    }
    const auto& pending=alive(st,h);
    const auto headers=guest_wide(c,ascii_wide(pending.pending_headers));
    const auto body_size=pending.pending_body.size();
    if(body_size>0xFFFFFFFFULL)wsx::fail(e_quota_exceeded);
    const auto body=guest_bytes(c,pending.pending_body);
    const auto sent=as_int(co_await api(c,"winhttp.dll","WinHttpSendRequest",{request,headers,0xFFFFFFFFULL,body,body_size,body_size,0}));
    if(!sent)co_await fail_last();
    if(transport_aborted(st,h,generation))wsx::fail(wsch::operation_aborted); // 請求控制代碼已由中止關閉
    alive(st,h).request_pending=true;
    co_return 0;
}
Task<int> http_close_request(TypeCodec& c,std::uint64_t h){
    auto& ch=alive(c.ops.st,h);const auto request=ch.request;ch.request=0;ch.request_pending=false;
    if(request)(void)co_await api(c,"winhttp.dll","WinHttpCloseHandle",{request});
    co_return 0;
}
Task<int> http_send(TypeCodec& c,std::uint64_t h,std::uint64_t message,std::string body){
    auto& st=c.ops.st;
    auto& ch=alive(st,h);
    if(ch.request_pending)wsx::fail(e_invalid_operation); // 前一個請求的回應尚未讀取
    const auto& m=message_of(st,message);
    const auto action=message_action(st,m);
    std::string headers="Content-Type: "+content_type(ch,action)+"\r\n";
    if(ch.envelope==1)headers+="SOAPAction: \""+action+"\"\r\n";
    for(const auto& [name,value]:m.mapped){
        const bool listed=std::any_of(ch.request_headers.begin(),ch.request_headers.end(),[&](const std::string& x){return same_ascii_case(x,name);});
        if(!listed)continue;
        if(value.find_first_of("\r\n")!=value.npos || name.find_first_of(":\r\n")!=name.npos)wsx::fail(e_invalid_format);
        headers+=name+": "+value+"\r\n";
    }
    if(headers.find_first_of("\x00",0,1)!=headers.npos)wsx::fail(e_invalid_format);
    for(const auto byte:headers)if(static_cast<unsigned char>(byte)>127)wsx::fail(e_invalid_format); // HTTP 標頭限 ASCII
    ch.pending_headers=std::move(headers);ch.pending_body=std::move(body);ch.redirects=0;ch.request_url.clear();
    const auto url=parse_endpoint(ch.url);if(!url)wsx::fail(wsch::invalid_url);
    co_await http_start(c,h,*url);
    co_return 0;
}
// 讀取回應：本體（沒有本體為 nullopt）與對應的回應標頭。
struct HttpResponse {std::optional<std::string> body;std::vector<std::pair<std::string,std::string>> mapped;};
Task<HttpResponse> http_receive(TypeCodec& c,std::uint64_t h){
    auto& st=c.ops.st;const auto& G=c.g();
    const auto last_error=[&c]()->Task<std::uint32_t>{co_return static_cast<std::uint32_t>(co_await api(c,"kernel32.dll","GetLastError",{}));};
    if(!alive(st,h).request_pending)wsx::fail(e_invalid_operation);
    const auto text=c.scratch_block(2048);const auto length=c.scratch_block(4);const auto index=c.scratch_block(4);
    // WinHttpQueryHeaders 取回字串標頭（沒有該標頭回 nullopt）。
    const auto query=[&](std::uint64_t request,std::uint32_t level,std::uint64_t name,std::uint32_t at)->Task<std::optional<std::string>>{
        // 緩衝區不足（ERROR_INSUFFICIENT_BUFFER）時依回傳的長度重試一次；其他失敗視為沒有這個標頭
        std::uint64_t buffer=text;std::uint32_t capacity=2046;
        for(int attempt=0;attempt<2;++attempt){
            c.ops.memory.store(GuestAddress{length},32,capacity);c.ops.memory.store(GuestAddress{index},32,at);
            if(as_int(co_await api(c,"winhttp.dll","WinHttpQueryHeaders",{request,level,name,buffer,length,index}))){
                const auto bytes=std::min<std::uint32_t>(G.u32(length),capacity);
                co_return wsx::utf16le_to_utf8(G.bytes(buffer,bytes&~1U));
            }
            if(attempt || co_await last_error()!=122)co_return std::nullopt;
            const auto need=G.u32(length);
            if(need<=capacity || need>(1U<<20))co_return std::nullopt;
            capacity=need+2;buffer=c.scratch_block(capacity);
        }
        co_return std::nullopt;
    };
    for(;;){
        const auto request=alive(st,h).request;
        if(!as_int(co_await api(c,"winhttp.dll","WinHttpReceiveResponse",{request,0}))){
            const auto code=co_await last_error();co_await http_close_request(c,h);fault_channel(st,h);wsx::fail(winhttp_hresult(code));
        }
        c.ops.memory.store(GuestAddress{length},32,4);
        std::uint32_t status=0;
        if(as_int(co_await api(c,"winhttp.dll","WinHttpQueryHeaders",{request,19U|0x20000000U,0,text,length,0})))status=G.u32(text);
        // 重新導向回呼：同意時以相同本體重送到新位址
        if(status>=300 && status<400 && alive(st,h).redirect_callback && alive(st,h).redirects<10){
            const auto location=co_await query(request,33,0,0);
            if(location && !location->empty()){
                const auto& ch=alive(st,h);
                const auto from=c.scratch_block(2*c.unit()),to=c.scratch_block(2*c.unit());
                const auto old_url=ch.request_url.empty()?ch.url:ch.request_url;const auto new_url=TypeCodec::to_wide(*location);
                c.ops.memory.store(GuestAddress{from},32,old_url.size());c.store_ptr(from+c.unit(),guest_wide(c,old_url));
                c.ops.memory.store(GuestAddress{to},32,new_url.size());c.store_ptr(to+c.unit(),guest_wide(c,new_url));
                const auto callback=ch.redirect_callback,state=ch.redirect_state;
                const auto allowed=static_cast<std::uint32_t>(co_await service_callback::call(callback,{state,from,to}));
                co_await http_close_request(c,h);
                if(static_cast<std::int32_t>(allowed)<0)wsx::fail(allowed);
                const auto next=parse_endpoint(new_url);if(!next || (next->scheme!="http" && next->scheme!="https"))wsx::fail(wsch::invalid_url);
                {auto& again=alive(st,h);++again.redirects;again.request_url=new_url;}
                co_await http_start(c,h,*next);
                continue;
            }
        }
        HttpResponse response;
        const auto type=(co_await query(request,1,0,0)).value_or(std::string());
        const auto response_names=alive(st,h).response_headers; // 複本：迴圈中 co_await，通道可能被釋放
        for(const auto& name:response_names){
            const auto wide_name=guest_wide(c,ascii_wide(name));
            for(std::uint32_t i=0;i<64;++i){
                const auto value=co_await query(request,65535,wide_name,i);if(!value)break;
                response.mapped.emplace_back(name,*value);
            }
        }
        std::optional<std::uint32_t> challenge;
        if(status==401 || status==407){
            const auto header=lower_ascii((co_await query(request,status==401?40U:41U,0,0)).value_or(std::string()));
            const std::uint32_t base=status==401?0x803d001cU:0x803d0018U;
            if(header.starts_with("basic"))challenge=base;else if(header.starts_with("digest"))challenge=base+1;
            else if(header.starts_with("ntlm"))challenge=base+2;else if(header.starts_with("negotiate"))challenge=base+3;
            else challenge=status==401?wsch::access_denied:wsch::proxy_denied;
        }
        // 本體
        std::string body;
        const auto chunk=c.scratch_block(65536);const auto got=c.scratch_block(4);
        const auto& limits=alive(st,h);
        const std::uint64_t maximum=(limits.transfer&1U)?limits.max_streamed:limits.max_buffered;
        for(;;){
            c.ops.memory.store(GuestAddress{got},32,0);
            if(!as_int(co_await api(c,"winhttp.dll","WinHttpReadData",{alive(st,h).request,chunk,65536,got}))){
                const auto code=co_await last_error();co_await http_close_request(c,h);fault_channel(st,h);wsx::fail(winhttp_hresult(code));
            }
            const auto n=std::min<std::uint32_t>(G.u32(got),65536U);if(!n)break;
            if(body.size()+n>maximum){co_await http_close_request(c,h);fault_channel(st,h);wsx::fail(e_quota_exceeded);}
            body+=G.bytes(chunk,n);
        }
        co_await http_close_request(c,h);
        if(challenge)wsx::fail(*challenge);
        const auto& ch=alive(st,h);
        if(status>=200 && status<300){
            if(body.empty())co_return response;
            if(!content_type_matches(ch,type))wsx::fail(e_invalid_format);
            response.body=std::move(body);co_return response;
        }
        if(status==500 && !body.empty() && content_type_matches(ch,type)){response.body=std::move(body);co_return response;}
        switch(status){
        case 403:wsx::fail(wsch::access_denied);
        case 404:wsx::fail(wsch::not_found);
        case 413:wsx::fail(e_quota_exceeded);
        case 503:wsx::fail(wsch::too_busy);
        default:wsx::fail(wsch::endpoint_failure);
        }
    }
}

// ======== Winsock（TCP／UDP） ========
struct SocketIo {
    TypeCodec& c;std::uint64_t h;std::uint64_t buffer{};
    State& st() const{return c.ops.st;}
    std::uint64_t chunk(){if(!buffer)buffer=c.scratch_block(65536);return buffer;}
    std::uint64_t counter(){if(!transferred)transferred=c.scratch_block(4);return transferred;}
    std::uint64_t transferred{},option_block{};
    std::uint64_t generation{channel_generation(c.ops.st,h)}; // 建立時的通道世代
    bool aborted() const{return transport_aborted(c.ops.st,h,generation);}
    Task<std::uint32_t> last_error(){co_return static_cast<std::uint32_t>(co_await api(c,"ws2_32.dll","WSAGetLastError",{}));}
    Task<int> fail_socket(){
        const auto code=co_await last_error();
        if(aborted())wsx::fail(wsch::operation_aborted);
        fault_channel(st(),h);wsx::fail(winsock_hresult(code));
    }
    Task<int> fail_pipe(std::uint32_t code){
        if(aborted())wsx::fail(wsch::operation_aborted);
        fault_channel(st(),h);wsx::fail(pipe_hresult(code));co_return 0;
    }
    Task<int> set_option(std::uint64_t socket,std::uint32_t level,std::uint32_t option,std::uint32_t value){
        if(!option_block)option_block=c.scratch_block(4);
        const auto at=option_block;c.ops.memory.store(GuestAddress{at},32,value);
        (void)co_await api(c,"ws2_32.dll","setsockopt",{socket,level,option,at,4});co_return 0;
    }
    // 逾時與 TCP_NODELAY 有變更時才重新設定。接聽器共用的 UDP socket 由多個通道輪流使用，socket 層級的逾時每次都重設。
    Task<int> apply(std::size_t receive_slot){
        const auto& ch=alive(st(),h);
        if(ch.pipe)co_return 0; // 管道讀寫不套用逾時
        const auto send_ms=effective_timeout(ch,wsch::send_timeout),recv_ms=effective_timeout(ch,receive_slot);
        const auto socket=ch.socket;const bool nodelay=ch.no_delay;const auto binding=ch.binding;const bool shared=ch.shared_socket;
        const auto applied_send=ch.applied_send,applied_receive=ch.applied_receive;const bool applied_nodelay=ch.applied_nodelay;
        if(shared || send_ms!=applied_send)co_await set_option(socket,0xFFFF,0x1005,send_ms==wsch::infinite?0U:send_ms); // SO_SNDTIMEO
        if(shared || recv_ms!=applied_receive)co_await set_option(socket,0xFFFF,0x1006,recv_ms==wsch::infinite?0U:recv_ms); // SO_RCVTIMEO
        if(binding==wsch::tcp && nodelay!=applied_nodelay)co_await set_option(socket,6,1,nodelay?1U:0U); // TCP_NODELAY
        auto& again=alive(st(),h);again.applied_send=send_ms;again.applied_receive=recv_ms;again.applied_nodelay=nodelay;
        co_return 0;
    }
    Task<int> send_all(std::string_view bytes){
        co_await apply(wsch::receive_timeout);
        std::size_t offset=0;
        while(offset<bytes.size()){
            const auto n=std::min<std::size_t>(bytes.size()-offset,65536);
            c.g().write(chunk(),bytes.substr(offset,n));
            if(const auto pipe=alive(st(),h).pipe){
                c.ops.memory.store(GuestAddress{counter()},32,0);
                if(!as_int(co_await api(c,"kernel32.dll","WriteFile",{pipe,chunk(),n,counter(),0})))
                    co_await fail_pipe(static_cast<std::uint32_t>(co_await api(c,"kernel32.dll","GetLastError",{})));
                const auto written=c.g().u32(counter());if(!written || written>n)co_await fail_pipe(232);
                offset+=written;continue;
            }
            const auto sent=as_int(co_await api(c,"ws2_32.dll","send",{alive(st(),h).socket,chunk(),n,0}));
            if(sent<=0)co_await fail_socket();
            offset+=static_cast<std::size_t>(sent);
        }
        co_return 0;
    }
    // inbound 至少 need 位元組；對方關閉連線回 false。
    Task<bool> fill(std::size_t need){
        for(;;){
            if(alive(st(),h).inbound.size()>=need)co_return true;
            if(const auto pipe=alive(st(),h).pipe){
                c.ops.memory.store(GuestAddress{counter()},32,0);
                if(!as_int(co_await api(c,"kernel32.dll","ReadFile",{pipe,chunk(),65536,counter(),0}))){
                    const auto code=static_cast<std::uint32_t>(co_await api(c,"kernel32.dll","GetLastError",{}));
                    if(code==109)co_return false; // ERROR_BROKEN_PIPE：對方關閉
                    co_await fail_pipe(code);
                }
                const auto got=std::min<std::uint32_t>(c.g().u32(counter()),65536U);if(!got)co_return false;
                alive(st(),h).inbound+=c.g().bytes(chunk(),got);
                continue;
            }
            const auto n=as_int(co_await api(c,"ws2_32.dll","recv",{alive(st(),h).socket,chunk(),65536,0}));
            if(n<0)co_await fail_socket();
            if(n==0)co_return false;
            alive(st(),h).inbound+=c.g().bytes(chunk(),static_cast<std::uint64_t>(n));
        }
    }
    Task<std::uint8_t> byte(){
        if(!co_await fill(1)){fault_channel(st(),h);wsx::fail(wsch::disconnected);}
        auto& in=alive(st(),h).inbound;const auto b=static_cast<std::uint8_t>(in.front());in.erase(0,1);co_return b;
    }
    Task<std::uint32_t> mb32(){
        std::uint32_t value=0;
        for(unsigned i=0;i<5;++i){
            const auto b=co_await byte();value|=static_cast<std::uint32_t>(b&0x7FU)<<(7*i);
            if(!(b&0x80U))co_return value;
        }
        fault_channel(st(),h);wsx::fail(e_invalid_format);
    }
    Task<std::string> take(std::size_t n){
        if(!co_await fill(n)){fault_channel(st(),h);wsx::fail(wsch::disconnected);}
        auto& in=alive(st(),h).inbound;auto s=in.substr(0,n);in.erase(0,n);co_return s;
    }
};
void put_mb32(std::string& out,std::uint32_t v){do{const unsigned b=v&0x7FU;v>>=7;out.push_back(static_cast<char>(v?b|0x80U:b));}while(v);}
// MC-NMF 錯誤記錄（0x08）之後的 fault URI。
Task<int> framing_fault_record(SocketIo& io){
    const auto size=co_await io.mb32();if(size>4096){fault_channel(io.st(),io.h);wsx::fail(e_invalid_format);}
    const auto uri=co_await io.take(size);fault_channel(io.st(),io.h);wsx::fail(framing_fault(uri));
}
// 下一個 Sized Envelope 的內容；End record 回 nullopt。二進位工作階段的字串表併入通道字典。
Task<std::optional<std::string>> receive_envelope(SocketIo& io){
    for(;;){
        const auto type=co_await io.byte();
        if(type==0x06){
            const auto size=co_await io.mb32();
            if(size>alive(io.st(),io.h).max_buffered){fault_channel(io.st(),io.h);wsx::fail(e_quota_exceeded);}
            auto payload=co_await io.take(size);
            auto& ch=alive(io.st(),io.h);
            if(ch.encoding==1){
                // MC-NBFS：mb32 字串表大小，接著每個字串 mb32 長度＋UTF-8
                std::size_t at=0;
                const auto read_mb=[&](std::uint32_t& v)->bool{
                    v=0;for(unsigned i=0;i<5;++i){if(at>=payload.size())return false;const auto b=static_cast<unsigned char>(payload[at++]);
                        v|=static_cast<std::uint32_t>(b&0x7FU)<<(7*i);if(!(b&0x80U))return true;}
                    return false;};
                std::uint32_t table=0;
                if(!read_mb(table) || table>payload.size()-at){fault_channel(io.st(),io.h);wsx::fail(e_invalid_format);}
                const auto end=at+table;
                while(at<end){
                    std::uint32_t n=0;
                    if(!read_mb(n) || n>end-at){fault_channel(io.st(),io.h);wsx::fail(e_invalid_format);}
                    ch.dictionary_bytes+=n;
                    if(ch.dictionary_bytes>ch.max_dictionary){fault_channel(io.st(),io.h);wsx::fail(e_quota_exceeded);}
                    ch.dictionary.push_back(payload.substr(at,n));at+=n;
                }
                payload.erase(0,end);
            }
            co_return payload;
        }
        if(type==0x07){alive(io.st(),io.h).remote_ended=true;co_return std::nullopt;}
        if(type==0x08)co_await framing_fault_record(io);
        fault_channel(io.st(),io.h);wsx::fail(e_invalid_format);
    }
}
std::optional<std::uint8_t> known_encoding(const State::Channel& ch){
    if(ch.envelope==1){
        switch(ch.encoding){case 5:return 0x00;case 7:return 0x01;case 6:return 0x02;default:return std::nullopt;}
    }
    switch(ch.encoding){case 5:return 0x03;case 7:return 0x04;case 6:return 0x05;case 0:return 0x07;case 1:return 0x08;default:return std::nullopt;}
}
// GetAddrInfoW 後依序嘗試連線（非阻塞 connect＋select 實作連線逾時）。
Task<int> socket_connect(SocketIo& io,const EndpointUrl& url,bool stream){
    auto& c=io.c;const auto& G=c.g();const auto u=c.unit();const auto mask=c.ops.mask();
    {
        const auto data=c.scratch_block(512);
        const auto code=as_int(co_await api(c,"ws2_32.dll","WSAStartup",{0x0202,data}));
        if(code)wsx::fail(winsock_hresult(static_cast<std::uint32_t>(code)));
        alive(io.st(),io.h).winsock=true;
    }
    const auto hints=c.scratch_block(8*u);c.zero(hints,8*u);
    const auto ip=alive(io.st(),io.h).ip_version;
    c.ops.memory.store(GuestAddress{hints+4},32,ip==1?2U:ip==2?23U:0U);       // ai_family
    c.ops.memory.store(GuestAddress{hints+8},32,stream?1U:2U);                // ai_socktype
    c.ops.memory.store(GuestAddress{hints+12},32,stream?6U:17U);              // ai_protocol
    const auto result=c.scratch_block(u);c.store_ptr(result,0);
    const auto port_text=std::to_string(url.port);
    const auto code=as_int(co_await api(c,"ws2_32.dll","GetAddrInfoW",{guest_wide(c,url.host_bare),guest_wide(c,ascii_wide(port_text)),hints,result}));
    if(code){
        if(io.aborted())wsx::fail(wsch::operation_aborted);
        fault_channel(io.st(),io.h);wsx::fail(winsock_hresult(static_cast<std::uint32_t>(code)));
    }
    const auto list=G.ptr(result);
    std::uint32_t last=10061;bool connected=false,stopped=false;
    // ADDRINFOW｛flags, family, socktype, protocol, addrlen(size_t), canonname, addr, next｝
    const auto addrlen_at=std::uint64_t{16},addr_at=std::uint64_t{16}+2*u,next_at=std::uint64_t{16}+3*u;
    const auto ioctl_arg=c.scratch_block(4);
    const auto fdset_size=u+64*u;const auto writes=c.scratch_block(fdset_size),errors=c.scratch_block(fdset_size),timeval=c.scratch_block(8);
    const auto error_value=c.scratch_block(4),error_length=c.scratch_block(4);
    for(auto entry=list;entry && !connected;entry=G.ptr(entry+next_at)){
        if(io.aborted()){stopped=true;break;}
        const auto family=G.u32(entry+4);
        const auto socket=(co_await api(c,"ws2_32.dll","socket",{family,stream?1U:2U,stream?6U:17U}))&mask;
        if(socket==mask){last=co_await io.last_error();continue;}
        if(io.aborted()){(void)co_await api(c,"ws2_32.dll","closesocket",{socket});stopped=true;break;}
        // 立即交給通道：WsAbortChannel 的 release_transport 會關閉它，讓進行中的 connect／select 結束
        {auto& ch=alive(io.st(),io.h);ch.socket=socket;ch.has_socket=true;}
        const auto still_ours=[&]{
            const auto found=io.st().channels.find(io.h);
            return found!=io.st().channels.end() && found->second.has_socket && found->second.socket==socket;};
        const auto addr=G.ptr(entry+addr_at);const auto addrlen=u==8?G.u64(entry+addrlen_at):G.u32(entry+addrlen_at);
        if(!stream){
            // UDP：保存遠端位址供 sendto
            auto& ch=alive(io.st(),io.h);ch.socket=socket;ch.has_socket=true;
            ch.remote_sockaddr=G.bytes(addr,std::min<std::uint64_t>(addrlen,128));
            const auto& opened=alive(io.st(),io.h);
            const bool multicast=family==2?(G.u8(addr+4)&0xF0U)==0xE0U:family==23 && G.u8(addr+8)==0xFFU;
            if(multicast){
                const auto level=family==2?0U:41U; // IPPROTO_IP／IPPROTO_IPV6
                const auto hops=opened.multicast_hops,index=opened.multicast_interface;
                co_await io.set_option(socket,level,10,hops); // IP_MULTICAST_TTL／IPV6_MULTICAST_HOPS
                // IP_MULTICAST_IF 以 0.x.x.x 形式（網路位元組順序）帶介面索引；IPV6_MULTICAST_IF 直接是索引
                if(index)co_await io.set_option(socket,level,9,family==2?swap32(index):index);
            }
            connected=true;break;
        }
        // TCP：非阻塞連線＋select 等待（CONNECT_TIMEOUT）
        c.ops.memory.store(GuestAddress{ioctl_arg},32,1);
        (void)co_await api(c,"ws2_32.dll","ioctlsocket",{socket,0x8004667EU,ioctl_arg});
        auto rc=as_int(co_await api(c,"ws2_32.dll","connect",{socket,addr,addrlen}));
        bool ok=rc==0;
        if(!ok){
            const auto error=co_await io.last_error();
            if(error==10035){
                c.zero(writes,fdset_size);c.zero(errors,fdset_size);
                c.ops.memory.store(GuestAddress{writes},32,1);c.store_ptr(writes+u,socket);
                c.ops.memory.store(GuestAddress{errors},32,1);c.store_ptr(errors+u,socket);
                const auto limit=effective_timeout(alive(io.st(),io.h),wsch::connect_timeout);
                c.ops.memory.store(GuestAddress{timeval},32,limit/1000);c.ops.memory.store(GuestAddress{timeval+4},32,(limit%1000)*1000);
                rc=as_int(co_await api(c,"ws2_32.dll","select",{0,0,writes,errors,limit==wsch::infinite?0:timeval}));
                if(rc>0 && G.u32(writes)){
                    c.ops.memory.store(GuestAddress{error_value},32,0);c.ops.memory.store(GuestAddress{error_length},32,4);
                    (void)co_await api(c,"ws2_32.dll","getsockopt",{socket,0xFFFF,0x1007,error_value,error_length}); // SO_ERROR
                    ok=G.u32(error_value)==0;if(!ok)last=G.u32(error_value);
                }else if(rc==0)last=10060;
                else{
                    c.ops.memory.store(GuestAddress{error_value},32,0);c.ops.memory.store(GuestAddress{error_length},32,4);
                    (void)co_await api(c,"ws2_32.dll","getsockopt",{socket,0xFFFF,0x1007,error_value,error_length});
                    last=G.u32(error_value)?G.u32(error_value):co_await io.last_error();
                }
            }else last=error;
        }
        if(!still_ours()){stopped=true;break;} // 已由中止關閉
        if(!ok){
            {auto& ch=alive(io.st(),io.h);ch.has_socket=false;ch.socket=0;}
            (void)co_await api(c,"ws2_32.dll","closesocket",{socket});continue;
        }
        c.ops.memory.store(GuestAddress{ioctl_arg},32,0);
        (void)co_await api(c,"ws2_32.dll","ioctlsocket",{socket,0x8004667EU,ioctl_arg});
        if(!still_ours()){stopped=true;break;}
        alive(io.st(),io.h).remote_sockaddr=G.bytes(addr,std::min<std::uint64_t>(addrlen,128));
        connected=true;
    }
    if(list)(void)co_await api(c,"ws2_32.dll","FreeAddrInfoW",{list});
    if(stopped || io.aborted())wsx::fail(wsch::operation_aborted);
    if(!connected){fault_channel(io.st(),io.h);wsx::fail(winsock_hresult(last));}
    const auto& ch=alive(io.st(),io.h);
    if(stream && ch.keep_alives){
        const auto socket=ch.socket;const auto time=ch.keep_alive_time,interval=ch.keep_alive_interval;
        co_await io.set_option(socket,0xFFFF,0x0008,1); // SO_KEEPALIVE
        const auto values=c.scratch_block(12),returned=c.scratch_block(4); // tcp_keepalive｛onoff, keepalivetime, keepaliveinterval｝
        c.ops.memory.store(GuestAddress{values},32,1);c.ops.memory.store(GuestAddress{values+4},32,time);c.ops.memory.store(GuestAddress{values+8},32,interval);
        (void)co_await api(c,"ws2_32.dll","WSAIoctl",{socket,0x98000004U,values,12,0,0,returned,0,0}); // SIO_KEEPALIVE_VALS
    }
    co_return 0;
}
// 釋放傳輸資源（中止或關閉的最後一步）。
Task<int> release_transport(TypeCodec& c,std::uint64_t h){
    auto& st=c.ops.st;
    auto& ch=alive(st,h);
    drop_message_io(st,ch);
    // 接受中等候連線的管道實例：仍由接聽器記錄時取回並關閉（喚醒 ConnectNamedPipe）；已被接聽器關閉者不再處理。
    std::uint64_t accept_pipe=0;
    if(ch.accept_pipe){
        if(const auto l=st.listeners.find(ch.listener);l!=st.listeners.end() && l->second.accepting_pipes.erase(ch.accept_pipe))accept_pipe=ch.accept_pipe;
        ch.accept_pipe=0;
    }
    const auto request=ch.request,connection=ch.connection,session=ch.session;
    const bool has_socket=ch.has_socket && !ch.shared_socket;const auto socket=ch.socket;const bool winsock=ch.winsock;const auto pipe=ch.pipe;
    ch.request=ch.connection=ch.session=0;ch.request_pending=false;ch.has_socket=false;ch.socket=0;ch.winsock=false;ch.pipe=0;ch.shared_socket=false;
    ch.inbound.clear();ch.pending_body.clear();ch.pending_headers.clear();ch.http_pending=false;ch.http_body.clear();ch.http_headers.clear();
    ch.applied_send=ch.applied_receive=0;ch.applied_nodelay=false;
    if(request)(void)co_await api(c,"winhttp.dll","WinHttpCloseHandle",{request});
    if(connection)(void)co_await api(c,"winhttp.dll","WinHttpCloseHandle",{connection});
    if(session)(void)co_await api(c,"winhttp.dll","WinHttpCloseHandle",{session});
    if(has_socket)(void)co_await api(c,"ws2_32.dll","closesocket",{socket});
    if(pipe)(void)co_await api(c,"kernel32.dll","CloseHandle",{pipe});
    if(accept_pipe)(void)co_await api(c,"kernel32.dll","CloseHandle",{accept_pipe});
    if(winsock)(void)co_await api(c,"ws2_32.dll","WSACleanup",{});
    co_return 0;
}
// 用戶端 MC-NMF 前言（TCP 與管道）：送出版本、模式、Via、編碼與前言結束，等候前言確認。
Task<int> nmf_preamble(TypeCodec& c,std::uint64_t h){
    SocketIo io{c,h};
    const auto& ch=alive(c.ops.st,h);
    std::string preamble{'\x00','\x01','\x00','\x01','\x02','\x02'}; // Version 1.0、Mode Duplex、Via
    const auto via=TypeCodec::to_utf8(ch.url);
    put_mb32(preamble,static_cast<std::uint32_t>(via.size()));preamble+=via;
    if(const auto known=known_encoding(ch)){preamble.push_back('\x03');preamble.push_back(static_cast<char>(*known));}
    else{
        const auto type=content_type(ch,{});preamble.push_back('\x04');put_mb32(preamble,static_cast<std::uint32_t>(type.size()));preamble+=type;
    }
    preamble.push_back('\x0C'); // Preamble End
    co_await io.send_all(preamble);
    co_await io.apply(wsch::receive_timeout);
    const auto reply=co_await io.byte();
    if(reply==0x08)co_await framing_fault_record(io);
    if(reply!=0x0B){if(io.aborted())wsx::fail(wsch::operation_aborted);fault_channel(c.ops.st,h);wsx::fail(e_invalid_format);}
    co_return 0;
}
// TCP 開啟：連線並交換 MC-NMF 前言。
Task<int> tcp_open(TypeCodec& c,std::uint64_t h,const EndpointUrl& url){
    SocketIo io{c,h};
    co_await socket_connect(io,url,true);
    co_await nmf_preamble(c,h);
    co_return 0;
}
// 管道開啟：CreateFileW（忙碌時 WaitNamedPipeW 等候 CONNECT_TIMEOUT 後再試一次），再交換 MC-NMF 前言。
Task<int> pipe_open(TypeCodec& c,std::uint64_t h,const EndpointUrl& url){
    auto& st=c.ops.st;const auto invalid=c.ops.mask();const auto generation=channel_generation(st,h);
    const auto name=guest_wide(c,pipe_name(url));
    for(int attempt=0;;++attempt){
        const auto pipe=(co_await api(c,"kernel32.dll","CreateFileW",{name,0xC0000000U,0,0,3,0,0}))&invalid; // GENERIC_READ|WRITE、OPEN_EXISTING
        if(pipe!=invalid){
            // 等候期間被中止（或中止後已重新開啟）：剛開啟的管道不屬於目前的開啟，關閉它
            if(transport_aborted(st,h,generation)){(void)co_await api(c,"kernel32.dll","CloseHandle",{pipe});wsx::fail(wsch::operation_aborted);}
            alive(st,h).pipe=pipe;break;
        }
        const auto code=static_cast<std::uint32_t>(co_await api(c,"kernel32.dll","GetLastError",{}));
        if(transport_aborted(st,h,generation))wsx::fail(wsch::operation_aborted);
        if(code!=231 || attempt){fault_channel(st,h);wsx::fail(pipe_hresult(code));}
        const auto wait=effective_timeout(alive(st,h),wsch::connect_timeout);
        if(!as_int(co_await api(c,"kernel32.dll","WaitNamedPipeW",{name,wait==wsch::infinite?wsch::infinite:std::max(wait,1U)}))){
            const auto failed=static_cast<std::uint32_t>(co_await api(c,"kernel32.dll","GetLastError",{}));
            if(transport_aborted(st,h,generation))wsx::fail(wsch::operation_aborted);
            fault_channel(st,h);wsx::fail(failed==121 || failed==1460?wsch::timed_out:pipe_hresult(failed));
        }
        if(transport_aborted(st,h,generation))wsx::fail(wsch::operation_aborted);
    }
    co_await nmf_preamble(c,h);
    co_return 0;
}
// 伺服器端 HTTP 回應（REPLY 通道）：fault 為 500、其他 200；回應標頭依 responseHeaderMappings。
Task<int> http_respond(TypeCodec& c,std::uint64_t h,std::uint64_t message,std::string body){
    auto& st=c.ops.st;
    const auto& ch=alive(st,h);const auto& m=message_of(st,message);
    std::string head=std::string("HTTP/1.1 ")+(m.fault?"500 Internal Server Error":"200 OK")+"\r\nContent-Type: "+content_type(ch,message_action(st,m))+"\r\n";
    for(const auto& [name,value]:m.mapped){
        const bool listed=std::any_of(ch.response_headers.begin(),ch.response_headers.end(),[&](const std::string& x){return same_ascii_case(x,name);});
        if(!listed)continue;
        if(value.find_first_of("\r\n")!=value.npos || name.find_first_of(":\r\n")!=name.npos)wsx::fail(e_invalid_format);
        head+=name+": "+value+"\r\n";
    }
    head+="Content-Length: "+std::to_string(body.size())+"\r\nConnection: close\r\n\r\n";
    for(const auto byte:head)if(!byte || static_cast<unsigned char>(byte)>127)wsx::fail(e_invalid_format); // HTTP 標頭限 ASCII
    alive(st,h).responded=true;
    SocketIo io{c,h};
    co_await io.send_all(head+body);
    co_return 0;
}
// TCP 關閉：送出 End（未關閉工作階段時），等候對方的 End（CLOSE_TIMEOUT），其間收到的訊息捨棄。
Task<int> tcp_close(TypeCodec& c,std::uint64_t h){
    SocketIo io{c,h};
    if(!alive(c.ops.st,h).shut_down){co_await io.send_all(std::string(1,'\x07'));alive(c.ops.st,h).shut_down=true;}
    // CLOSE_TIMEOUT 限制整個關閉交握：對方送 End 之前仍可送訊息（捨棄），每次讀取前以剩餘時間設定接收逾時。
    const auto limit=effective_timeout(alive(c.ops.st,h),wsch::close_timeout);
    const auto start=std::chrono::steady_clock::now();
    while(!alive(c.ops.st,h).remote_ended){
        if(limit==wsch::infinite || alive(c.ops.st,h).pipe)co_await io.apply(wsch::close_timeout);
        else{
            const auto elapsed=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count());
            if(elapsed>=limit){fault_channel(c.ops.st,h);wsx::fail(wsch::timed_out);}
            const auto remaining=static_cast<std::uint32_t>(limit-elapsed);
            co_await io.set_option(alive(c.ops.st,h).socket,0xFFFF,0x1006,remaining); // SO_RCVTIMEO
            alive(c.ops.st,h).applied_receive=remaining;
        }
        (void)co_await receive_envelope(io);
    }
    co_return 0;
}

// ======== 通道上的訊息 ========
// 傳輸送出／接收進行中的占用標記（其他執行緒同時在同一通道上寫或讀時回 WS_E_INVALID_OPERATION）。
struct Busy {
    State& st;std::uint64_t h;bool State::Channel::*flag;
    Busy(State& s,std::uint64_t handle,bool State::Channel::*f):st(s),h(handle),flag(f){alive(st,h).*flag=true;}
    Busy(const Busy&)=delete;Busy& operator=(const Busy&)=delete;
    ~Busy(){if(const auto found=st.channels.find(h);found!=st.channels.end())found->second.*flag=false;}
};
// 本體讀寫失敗：結束進行中的訊息（不送出、不再讀取），讓通道可以繼續使用。
void abandon_write(State& st,std::uint64_t h){
    if(const auto found=st.channels.find(h);found!=st.channels.end() && found->second.writing){
        auto& ch=found->second;detach_message(st,ch.writing,ch.writer,true);drop_writer(st,ch.writer);ch.writer=ch.writing=0;
    }
}
void abandon_read(State& st,std::uint64_t h){
    if(const auto found=st.channels.find(h);found!=st.channels.end() && found->second.reading){
        auto& ch=found->second;detach_message(st,ch.reading,ch.reader,false);drop_reader(st,ch.reader);ch.reader=ch.reading=0;
    }
}
// 可以開始寫出訊息（write_start 與各送出函式在初始化訊息之前檢查）。
void check_writable(const State::Channel& ch){
    if(ch.state!=wsch::open || !output_type(ch.type) || ch.shut_down || ch.writing || ch.sending)wsx::fail(e_invalid_operation);
    if(ch.type==wsch::t_request && ch.request_pending)wsx::fail(e_invalid_operation); // 前一個請求的回應尚未讀取
    // 伺服器端 HTTP：讀完請求之後回覆一次；UDP：收到資料包之後才有回覆位址
    if(ch.server && ch.binding==wsch::http && (ch.http_pending || ch.responded || !ch.has_socket))wsx::fail(e_invalid_operation);
    if(ch.server && ch.binding==wsch::udp && ch.remote_sockaddr.empty())wsx::fail(e_invalid_operation);
}
// FAULTS_AS_ERRORS：自訂通道經屬性回呼查詢（回呼失敗時用預設 TRUE）。
Task<bool> faults_as_errors(TypeCodec& c,std::uint64_t h){
    const auto& ch=alive(c.ops.st,h);
    if(ch.binding!=wsch::custom)co_return ch.faults_as_errors;
    const auto out=c.scratch_block(4);c.ops.memory.store(GuestAddress{out},32,1);
    const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[6],{ch.custom_instance,45,out,4,0}));
    co_return static_cast<std::int32_t>(hr)<0 || c.g().u32(out)!=0;
}
// 未定址的訊息以通道的端點定址（用戶端通道）。
Task<int> address_for_channel(TypeCodec& c,std::uint64_t h,std::uint64_t message){
    auto& st=c.ops.st;const auto u=c.unit();
    if(message_of(st,message).addressed)co_return 0;
    const auto& ch=alive(st,h);
    if(ch.type==wsch::t_reply || ch.server)co_return 0; // 伺服器端訊息的位址由回覆初始化或應用程式決定
    const auto address=c.scratch_block(5*u);c.zero(address,5*u);
    c.ops.memory.store(GuestAddress{address},32,ch.url.size());c.store_ptr(address+u,guest_wide(c,ch.url));
    std::optional<TempBuffer> headers;
    if(ch.address_headers){
        headers.emplace(c);
        for(auto n:*ch.address_headers)headers->buffer->add(headers->buffer->eof(),std::move(n));
        c.store_ptr(address+2*u,headers->handle);
    }
    check(co_await nested_message(c,"WsAddressMessage",{message,address,c.error}));
    co_return 0;
}
Task<int> write_start(TypeCodec& c,std::uint64_t h,std::uint64_t message){
    auto& st=c.ops.st;
    {
        const auto& ch=alive(st,h);
        check_writable(ch);
        if(!st.messages.count(message))wsx::fail(e_invalid_argument);
    }
    if(alive(st,h).binding==wsch::custom){
        const auto& ch=alive(st,h);
        check(static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[8],{ch.custom_instance,message,0,c.error})));
        co_return 0;
    }
    if(message_of(st,message).state!=wsm::initialized)wsx::fail(e_invalid_operation);
    co_await address_for_channel(c,h,message);
    const auto writer=channel_writer(c,alive(st,h));
    const auto hr=co_await nested_message(c,"WsWriteEnvelopeStart",{message,writer,0,0,c.error});
    if(static_cast<std::int32_t>(hr)<0){drop_writer(st,writer);wsx::fail(hr);}
    auto& ch=alive(st,h);ch.writing=message;ch.writer=writer;
    co_return 0;
}
Task<int> write_end(TypeCodec& c,std::uint64_t h,std::uint64_t message){
    auto& st=c.ops.st;
    if(alive(st,h).binding==wsch::custom){
        const auto& ch=alive(st,h);
        if(ch.state!=wsch::open)wsx::fail(e_invalid_operation);
        check(static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[9],{ch.custom_instance,message,0,c.error})));
        co_return 0;
    }
    {
        const auto& ch=alive(st,h);
        if(ch.state!=wsch::open || !ch.writing || ch.writing!=message)wsx::fail(e_invalid_operation);
    }
    const auto hr=co_await nested_message(c,"WsWriteEnvelopeEnd",{message,c.error});
    std::string bytes;
    {
        auto& ch=alive(st,h);const auto writer=ch.writer;
        if(const auto w=st.writers.find(writer);w!=st.writers.end() && w->second.encoder)bytes=w->second.encoder->snapshot();
        drop_writer(st,writer);ch.writer=ch.writing=0;
    }
    check(hr);
    const auto& ch=alive(st,h);
    if(!(ch.transfer&2U) && bytes.size()>ch.max_buffered)wsx::fail(e_quota_exceeded);
    Busy busy(st,h,&State::Channel::sending);
    switch(ch.binding){
    case wsch::http:
        if(ch.server)co_await http_respond(c,h,message,std::move(bytes));
        else co_await http_send(c,h,message,std::move(bytes));
        break;
    case wsch::tcp:case wsch::pipe:{
        SocketIo io{c,h};
        std::string frame(1,'\x06');
        std::string payload;if(ch.encoding==1)payload.push_back('\x00'); // MC-NBFS：沒有新的動態字串
        payload+=bytes;
        if(payload.size()>0xFFFFFFFFULL)wsx::fail(e_quota_exceeded);
        put_mb32(frame,static_cast<std::uint32_t>(payload.size()));frame+=payload;
        co_await io.send_all(frame);
        break;
    }
    case wsch::udp:{
        if(bytes.size()>65507)wsx::fail(e_quota_exceeded);
        SocketIo io{c,h};
        co_await io.apply(wsch::receive_timeout);
        const auto data=guest_bytes(c,bytes);
        const auto& opened=alive(st,h);
        const auto remote=guest_bytes(c,opened.remote_sockaddr);
        const auto sent=as_int(co_await api(c,"ws2_32.dll","sendto",{opened.socket,data,bytes.size(),0,remote,opened.remote_sockaddr.size()}));
        if(sent<0)co_await io.fail_socket();
        break;
    }
    default:wsx::fail(e_not_supported);
    }
    co_return 0;
}
// 讀取下一個訊息的開頭；沒有訊息回 false（WS_S_END）。
Task<bool> read_start(TypeCodec& c,std::uint64_t h,std::uint64_t message){
    auto& st=c.ops.st;
    {
        const auto& ch=alive(st,h);
        if(ch.state!=wsch::open || !input_type(ch.type) || ch.reading || ch.receiving)wsx::fail(e_invalid_operation);
        if(!st.messages.count(message))wsx::fail(e_invalid_argument);
    }
    if(alive(st,h).binding==wsch::custom){
        const auto& ch=alive(st,h);
        const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[10],{ch.custom_instance,message,0,c.error}));
        check(hr);co_return hr!=wsch::s_end;
    }
    if(message_of(st,message).state!=wsm::empty)wsx::fail(e_invalid_operation);
    std::optional<std::string> payload;std::vector<std::pair<std::string,std::string>> mapped;
    std::optional<Busy> busy;busy.emplace(st,h,&State::Channel::receiving);
    switch(alive(st,h).binding){
    case wsch::http:{
        if(alive(st,h).server){
            // 已接收的請求（WsAcceptChannel）：一個通道一個請求
            auto& ch=alive(st,h);
            if(!ch.http_pending)co_return false;
            std::string type;
            for(const auto& [name,value]:ch.http_headers)if(same_ascii_case(name,"Content-Type"))type=value;
            if(!content_type_matches(ch,type))wsx::fail(e_invalid_format);
            for(const auto& name:ch.request_headers)
                for(const auto& [header,value]:ch.http_headers)if(same_ascii_case(header,name))mapped.emplace_back(name,value);
            payload=std::move(ch.http_body);ch.http_body.clear();ch.http_pending=false;
            break;
        }
        auto response=co_await http_receive(c,h);
        payload=std::move(response.body);mapped=std::move(response.mapped);
        break;
    }
    case wsch::tcp:case wsch::pipe:{
        if(alive(st,h).remote_ended)co_return false;
        SocketIo io{c,h};co_await io.apply(wsch::receive_timeout);
        payload=co_await receive_envelope(io);
        break;
    }
    case wsch::udp:{
        SocketIo io{c,h};co_await io.apply(wsch::receive_timeout);
        const auto from=c.scratch_block(128),from_length=c.scratch_block(4);c.ops.memory.store(GuestAddress{from_length},32,128);
        if(alive(st,h).shared_socket){
            // 接聽器共用的 socket：中止與關閉不會關閉它，以 select 每 250 毫秒等待一次並檢查通道狀態，接收逾時由此計算。
            const auto u=c.unit();const auto limit=effective_timeout(alive(st,h),wsch::receive_timeout);
            const auto set=c.scratch_block(u==8?520:260),wait=c.scratch_block(8);
            const auto start=std::chrono::steady_clock::now();
            for(;;){
                if(io.aborted())wsx::fail(wsch::operation_aborted);
                c.ops.memory.store(GuestAddress{set},32,1);c.store_ptr(set+u,alive(st,h).socket);
                c.ops.memory.store(GuestAddress{wait},32,0);c.ops.memory.store(GuestAddress{wait+4},32,250000);
                const auto ready=as_int(co_await api(c,"ws2_32.dll","select",{0,set,0,0,wait}));
                if(io.aborted())wsx::fail(wsch::operation_aborted);
                if(ready<0)co_await io.fail_socket();
                if(ready>0)break;
                const auto elapsed=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count());
                if(limit!=wsch::infinite && elapsed>=limit){fault_channel(st,h);wsx::fail(wsch::timed_out);}
            }
        }
        const auto n=as_int(co_await api(c,"ws2_32.dll","recvfrom",{alive(st,h).socket,io.chunk(),65536,0,from,from_length}));
        if(n<0)co_await io.fail_socket();
        if(io.aborted())wsx::fail(wsch::operation_aborted);
        {
            auto& ch=alive(st,h);
            ch.peer=c.g().bytes(from,std::min<std::uint32_t>(c.g().u32(from_length),128U));
            if(ch.server)ch.remote_sockaddr=ch.peer; // 伺服器端回覆送往最近的來源
        }
        payload=c.g().bytes(io.chunk(),static_cast<std::uint64_t>(n));
        break;
    }
    default:wsx::fail(e_not_supported);
    }
    busy.reset();
    if(!payload)co_return false;
    const auto reader=channel_reader(c,alive(st,h),std::move(*payload));
    const auto hr=co_await nested_message(c,"WsReadEnvelopeStart",{message,reader,0,0,c.error});
    if(static_cast<std::int32_t>(hr)<0){drop_reader(st,reader);wsx::fail(hr);}
    auto& m=message_of(st,message);
    for(auto& entry:mapped)m.mapped.push_back(std::move(entry));
    if(m.addressing==3 && alive(st,h).server && alive(st,h).binding==wsch::http){
        // 傳輸定址：Action 來自 SOAPAction（SOAP 1.1）或 Content-Type 的 action 參數，To 為請求的 URL
        std::string action;
        for(const auto& [name,value]:alive(st,h).http_headers){
            if(same_ascii_case(name,"SOAPAction"))action=value;
            else if(same_ascii_case(name,"Content-Type") && action.empty()){
                const auto lower=lower_ascii(value);
                if(const auto at=lower.find("action=");at!=lower.npos)action=value.substr(at+7,value.find(';',at)-at-7);
            }
        }
        action=std::string(wsx::trim(action));
        if(action.size()>=2 && action.front()=='"' && action.back()=='"')action=action.substr(1,action.size()-2);
        if(!action.empty())m.transport[1]=action;
        m.transport[2]=TypeCodec::to_utf8(alive(st,h).transport_url);
    }
    auto& ch=alive(st,h);ch.reading=message;ch.reader=reader;ch.received=true;
    if(ch.binding==wsch::tcp && !ch.remote_sockaddr.empty())ch.peer=ch.remote_sockaddr;
    co_return true;
}
Task<int> read_end(TypeCodec& c,std::uint64_t h,std::uint64_t message){
    auto& st=c.ops.st;
    if(alive(st,h).binding==wsch::custom){
        const auto& ch=alive(st,h);
        if(ch.state!=wsch::open)wsx::fail(e_invalid_operation);
        check(static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[11],{ch.custom_instance,message,0,c.error})));
        co_return 0;
    }
    {
        const auto& ch=alive(st,h);
        if(ch.state!=wsch::open || !ch.reading || ch.reading!=message)wsx::fail(e_invalid_operation);
    }
    const auto hr=co_await nested_message(c,"WsReadEnvelopeEnd",{message,c.error});
    {auto& ch=alive(st,h);drop_reader(st,ch.reader);ch.reader=ch.reading=0;}
    check(hr);
    co_return 0;
}
// 錯誤物件直接設定 fault（同 WsSetFaultErrorProperty FAULT），原因文字加入錯誤字串（同 WsAddErrorString）。
void set_error_fault(TypeCodec& c,FaultData fault){
    auto& st=c.ops.st;
    const auto found=st.errors.find(c.error);if(found==st.errors.end())return;
    auto& e=found->second;
    retire(st,e.fault_block);
    if(e.fault_detail){st.buffers.erase(e.fault_detail);retire(st,e.fault_detail);}
    for(const auto& reason:fault.reasons){
        const auto& text=reason.first;
        const auto copy=c.ops.allocate(std::max<std::size_t>(text.size()*2,2));if(!copy)break;
        for(std::size_t i=0;i<text.size();++i)c.ops.memory.store(GuestAddress{copy+2*i},16,text[i]);
        e.strings.emplace_back(copy,static_cast<std::uint32_t>(text.size()));
    }
    e.fault=std::move(fault);
}
// 收到的 fault：本體讀成 WS_FAULT，存入錯誤物件（WS_FAULT_ERROR_PROPERTY_FAULT），原因文字加入錯誤字串。
Task<int> store_received_fault(TypeCodec& c,std::uint64_t message){
    auto& st=c.ops.st;const auto u=c.unit();
    if(!c.error)co_return 0;
    const auto envelope=message_of(st,message).envelope;
    const auto description=c.scratch_block(4);c.ops.memory.store(GuestAddress{description},32,envelope);
    const auto element=c.scratch_block(4*u);c.zero(element,4*u);
    c.store_ptr(element,guest_xml_string(c,"Fault"));c.store_ptr(element+u,guest_xml_string(c,envelope_namespace(envelope)));
    c.ops.memory.store(GuestAddress{element+2*u},32,wst::t_fault);c.store_ptr(element+3*u,description);
    const auto heap=c.scratch_block(16);
    st.heaps.emplace(heap,State::Heap{1U<<20,0,0,{},{}});
    struct HeapGuard {State& st;std::uint64_t heap;~HeapGuard(){if(const auto found=st.heaps.find(heap);found!=st.heaps.end()){clear_heap(st,found->second);st.heaps.erase(found);}}} guard{st,heap};
    const auto fault=c.scratch_block(8*u);c.zero(fault,8*u);
    const auto hr=co_await nested_message(c,"WsReadBody",{message,element,wst::r_value,heap,fault,8*u,0});
    if(static_cast<std::int32_t>(hr)<0)co_return 0; // 無法解析的 fault：只回報 WS_E_ENDPOINT_FAULT_RECEIVED
    set_error_fault(c,load_fault(c.ops,fault));
    co_return 0;
}
// 設定訊息的 Action 標頭（WS_MESSAGE_DESCRIPTION.action 為 NULL 時不設定）。
Task<int> set_action(TypeCodec& c,std::uint64_t message,std::uint64_t description){
    if(!description)co_return 0;
    const auto action=c.g().ptr(description);if(!action)co_return 0;
    check(co_await nested_message(c,"WsSetHeader",{message,1,wst::t_xml_string,wst::w_value,action,4*c.unit(),c.error}));
    co_return 0;
}
// 寫出整個訊息：開頭、本體（bodyElementDescription 為 NULL 時沒有本體）、結尾。
Task<int> send_whole(TypeCodec& c,std::uint64_t h,std::uint64_t message,std::uint64_t description,std::uint32_t option,std::uint64_t body,std::uint32_t size){
    co_await set_action(c,message,description);
    co_await write_start(c,h,message);
    if(const auto element=description?c.g().ptr(description+c.unit()):0){
        const auto hr=co_await nested_message(c,"WsWriteBody",{message,element,option,body,size,c.error});
        if(static_cast<std::int32_t>(hr)<0){abandon_write(c.ops.st,h);wsx::fail(hr);}
    }
    co_await write_end(c,h,message);
    co_return 0;
}
// 空訊息以指定方式初始化；已初始化的直接使用；其他狀態 WS_E_INVALID_OPERATION。
Task<int> prepare_outgoing(TypeCodec& c,std::uint64_t message,std::uint32_t kind,std::uint64_t source){
    const auto state=message_of(c.ops.st,message).state;
    if(state==wsm::empty){check(co_await nested_message(c,"WsInitializeMessage",{message,kind,source,c.error}));co_return 0;}
    if(state!=wsm::initialized)wsx::fail(e_invalid_operation);
    co_return 0;
}
// HTTP 單向送出後的回應：有 fault 時回 WS_E_ENDPOINT_FAULT_RECEIVED，其他內容捨棄。
Task<int> finish_one_way(TypeCodec& c,std::uint64_t h){
    auto& st=c.ops.st;
    const auto& ch=alive(st,h);
    if(ch.binding!=wsch::http || !ch.request_pending)co_return 0;
    const auto out=c.scratch_block(c.unit());c.store_ptr(out,0);
    check(co_await nested_message(c,"WsCreateMessage",{ch.envelope,ch.addressing,0,0,out,0}));
    const auto temp=c.g().ptr(out);
    std::uint32_t result=0;
    try{
        if(co_await read_start(c,h,temp)){
            const bool fault=message_of(st,temp).fault && alive(st,h).faults_as_errors;
            if(fault)co_await store_received_fault(c,temp);
            abandon_read(st,h); // 本體不讀（捨棄）：直接結束，不經 WsReadEnvelopeEnd
            if(fault)result=wsch::fault_received;
        }
    }catch(const wsxml::Failure& f){abandon_read(st,h);result=f.code;}
    (void)co_await nested_message(c,"WsFreeMessage",{temp});
    check(result);
    co_return 0;
}

// ======== 屬性 ========
// 建立時的屬性（WsCreateChannel；SSL 安全性另外處理）。
void apply_channel_property(const Guest& G,State::Channel& ch,std::uint32_t id,std::uint64_t value,std::uint32_t size,
                            std::array<bool,3>& explicit_versions){
    const auto u=G.unit();
    const auto ulong=[&]{if(size!=4 || !value)wsx::fail(e_invalid_argument);return G.u32(value);};
    const auto boolean=[&]{return ulong()!=0;};
    const bool is_http=ch.binding==wsch::http,is_tcp=ch.binding==wsch::tcp,is_udp=ch.binding==wsch::udp,is_pipe=ch.binding==wsch::pipe;
    const auto require=[](bool ok){if(!ok)wsx::fail(e_invalid_argument);};
    switch(id){
    case 0:{const auto v=ulong();require(v>=1 && !is_udp);ch.max_buffered=v;break;}
    case 1:{if(size!=8 || !value)wsx::fail(e_invalid_argument);const auto v=G.u64(value);require(v>=1 && is_http);ch.max_streamed=v;break;}
    case 2:{const auto v=ulong();require(v>=1 && is_http);ch.max_start=v;break;}
    case 3:{const auto v=ulong();require(v>=1 && is_http);ch.max_flush=v;break;}
    case 4:{const auto v=ulong();require(v<=8 && !is_udp);ch.encoding=v;explicit_versions[0]=true;break;}
    case 5:{const auto v=ulong();require(v>=1 && v<=3);ch.envelope=v;explicit_versions[1]=true;break;}
    case 6:{const auto v=ulong();require(v>=1 && v<=3);ch.addressing=v;explicit_versions[2]=true;break;}
    case 7:{const auto v=ulong();require(is_tcp || is_pipe);ch.max_dictionary=v;break;}
    case 9:{const auto v=ulong();require(v<=1);ch.callback_model=v;break;}
    case 10:{const auto v=ulong();require(v>=1 && v<=3 && (is_tcp || is_udp));ch.ip_version=v;break;}
    case 11:case 12:case 13:case 14:case 15:case 16:{
        const auto slot=static_cast<std::size_t>(id-11);ch.timeouts[slot]=ulong();ch.explicit_timeouts|=1U<<slot;break;
    }
    case 17:ch.enable_timeouts=boolean();break;
    case 18:{const auto v=ulong();require(v<=3 && (is_http || v==0));ch.transfer=v;break;}
    case 19:require(is_udp);ch.multicast_interface=ulong();break;
    case 20:require(is_udp);ch.multicast_hops=ulong();break;
    case 28:require(is_tcp);ch.no_delay=boolean();break;
    case 29:require(is_tcp);ch.keep_alives=boolean();break;
    case 30:require(is_tcp);ch.keep_alive_time=ulong();break;
    case 31:require(is_tcp);ch.keep_alive_interval=ulong();break;
    case 32:require(is_http);ch.max_connections=ulong();break;
    case 35:ch.trim=ulong();break;
    case 36:case 37:wsx::fail(e_not_supported); // 自訂編碼器／解碼器
    case 39:{const auto v=ulong();require(is_http && (v==1 || v==2));ch.cookie_mode=v;break;}
    case 40:{const auto v=ulong();require(is_http && v>=1 && v<=3);ch.proxy_mode=v;break;}
    case 41:{
        // WS_CUSTOM_HTTP_PROXY｛WS_STRING servers, WS_STRING bypass｝
        require(is_http && size==4*u && value);ch.proxy_servers=G.wide(value);ch.proxy_bypass=G.wide(value+2*u);break;
    }
    case 42:{
        // WS_HTTP_MESSAGE_MAPPING｛requestMappingOptions, responseMappingOptions, requestHeaderMappings, count, responseHeaderMappings, count｝
        const auto at=[&](unsigned i)->std::uint64_t{return u==8?std::array<std::uint64_t,6>{0,4,8,16,24,32}[i]:std::uint64_t{4}*i;};
        require(is_http && size==(u==8?40U:24U) && value);
        if(G.u32(value) || G.u32(value+4))wsx::fail(e_not_supported); // 動詞／狀態對應選項
        const auto names=[&](std::uint64_t list,std::uint32_t count,std::vector<std::string>& out){
            require(count<=256 && (!count || list));
            for(std::uint32_t i=0;i<count;++i){
                const auto mapping=G.ptr(list+std::uint64_t{i}*u);require(mapping!=0);
                const auto name=G.name(mapping);require(name && !name->bytes.empty());out.push_back(name->bytes);
            }};
        ch.request_headers.clear();ch.response_headers.clear();
        names(G.ptr(value+at(2)),G.u32(value+at(3)),ch.request_headers);
        names(G.ptr(value+at(4)),G.u32(value+at(5)),ch.response_headers);
        break;
    }
    case 43:require(is_http);ch.redirect=boolean();break;
    case 44:require(is_http && size==2*u && value);ch.redirect_callback=G.ptr(value);ch.redirect_state=G.ptr(value+u);break;
    case 45:ch.faults_as_errors=boolean();break;
    case 46:ch.unsecured_faults=boolean();break;
    case 49:require(is_http);ch.max_header_buffer=ulong();break;
    default:wsx::fail(e_invalid_argument); // 唯讀或只適用於 CUSTOM
    }
}
// WS_SECURITY_DESCRIPTION｛WS_SECURITY_BINDING** bindings, count, WS_SECURITY_PROPERTY* properties, count｝：只支援 HTTP 的 SSL 傳輸安全性。
void apply_security(const Guest& G,State::Channel& ch,std::uint64_t security){
    if(!security)return;
    const auto u=G.unit();
    const auto bindings=G.ptr(security);const auto count=G.u32(security+u);
    if(count>8 || (count && !bindings))wsx::fail(e_invalid_argument);
    for(std::uint32_t i=0;i<count;++i){
        const auto binding=G.ptr(bindings+std::uint64_t{i}*u);if(!binding)wsx::fail(e_invalid_argument);
        // WS_SSL_TRANSPORT_SECURITY_BINDING｛WS_SECURITY_BINDING｛type, properties, count｝, localCertCredential｝
        if(G.u32(binding)!=1 || ch.binding!=wsch::http)wsx::fail(e_not_supported);
        if(G.ptr(binding+3*u))wsx::fail(e_not_supported); // 用戶端憑證
        const auto list=G.ptr(binding+u);const auto n=G.u32(binding+2*u);
        if(n>16 || (n && !list))wsx::fail(e_invalid_argument);
        for(std::uint32_t k=0;k<n;++k){
            const auto at=list+std::uint64_t{k}*3*u;const auto id=G.u32(at);const auto value=G.ptr(at+u);const auto size=G.u32(at+2*u);
            if(size!=4 || !value)wsx::fail(e_invalid_argument);
            if(id==20)ch.certificate_ignore=G.u32(value);
            else if(id==21)ch.disable_revocation=G.u32(value)!=0;
            else wsx::fail(e_invalid_argument);
        }
        ch.ssl=true;ch.protection=3;
    }
}

// ======== 入口 ========
bool channel_symbol(std::string_view s){
    static constexpr std::string_view names[]{"WsCreateChannel","WsOpenChannel","WsCloseChannel","WsAbortChannel","WsResetChannel","WsFreeChannel",
        "WsGetChannelProperty","WsSetChannelProperty","WsShutdownSessionChannel","WsCreateMessageForChannel","WsWriteMessageStart",
        "WsWriteMessageEnd","WsReadMessageStart","WsReadMessageEnd","WsSendMessage","WsReceiveMessage","WsRequestReply","WsSendReplyMessage"};
    return std::find(std::begin(names),std::end(names),s)!=std::end(names);
}
unsigned channel_argument_count(std::string_view s){
    if(s=="WsCreateChannel")return 7;
    if(s=="WsOpenChannel" || s=="WsWriteMessageStart" || s=="WsWriteMessageEnd" || s=="WsReadMessageStart" || s=="WsReadMessageEnd")return 4;
    if(s=="WsCloseChannel" || s=="WsShutdownSessionChannel")return 3;
    if(s=="WsAbortChannel" || s=="WsResetChannel")return 2;
    if(s=="WsFreeChannel")return 1;
    if(s=="WsGetChannelProperty" || s=="WsSetChannelProperty" || s=="WsCreateMessageForChannel")return 5;
    if(s=="WsSendMessage")return 8;
    if(s=="WsReceiveMessage")return 12;
    if(s=="WsRequestReply")return 14;
    if(s=="WsSendReplyMessage")return 9;
    return 0;
}
// 需要呼叫客體（傳輸、回呼）的走協程；只讀寫宿主狀態的走同步路徑。
bool channel_call_async(State& st,const Guest& g,std::string_view s,const WindowsCall& arg){
    const auto mask=g.x86?0xFFFFFFFFULL:~0ULL;
    if(s=="WsCreateChannel")return static_cast<std::uint32_t>(arg(1))==wsch::custom;
    if(s=="WsGetChannelProperty" || s=="WsSetChannelProperty" || s=="WsCreateMessageForChannel" || s=="WsResetChannel"){
        const auto found=st.channels.find(arg(0)&mask);
        return found!=st.channels.end() && found->second.binding==wsch::custom;
    }
    return true;
}
// a：呼叫引數（依 channel_argument_count 取齊）；回傳 HRESULT。
Task<std::uint32_t> channel_call(TypeCodec& c,std::string_view symbol,std::vector<std::uint64_t> a){
    auto& st=c.ops.st;const auto& G=c.g();const auto mask=c.ops.mask();const auto u=c.unit();
    const auto d=[&](std::size_t i){return static_cast<std::uint32_t>(a[i]);};
    const auto p=[&](std::size_t i){return a[i]&mask;};
    const auto h=p(0);
    std::uint32_t result=0;
    try{
        if(symbol=="WsCreateChannel"){
            // (channelType, channelBinding, const WS_CHANNEL_PROPERTY*, count, const WS_SECURITY_DESCRIPTION*, WS_CHANNEL**, error)
            State::Channel ch;ch.type=d(0);ch.binding=d(1);
            const auto list=p(2);const auto count=d(3);const auto security=p(4);const auto out=p(5);
            if(!out || count>64 || (count && !list))wsx::fail(e_invalid_argument);
            c.ops.memory.check(GuestAddress{out},u,Access::Write);
            const bool valid=ch.binding==wsch::http?ch.type==wsch::t_request:ch.binding==wsch::tcp?ch.type==wsch::t_duplex_session:
                ch.binding==wsch::udp?ch.type==wsch::t_duplex:ch.binding==wsch::custom?
                (ch.type==wsch::t_input || ch.type==wsch::t_output || ch.type==wsch::t_duplex || ch.type==wsch::t_request || ch.type==wsch::t_reply ||
                 ch.type==wsch::t_duplex_session || ch.type==wsch::t_session+wsch::t_input || ch.type==wsch::t_session+wsch::t_output):
                ch.binding==wsch::pipe?ch.type==wsch::t_duplex_session:false;
            if(!valid)wsx::fail(e_invalid_argument);
            if(ch.binding==wsch::custom){
                if(security)wsx::fail(e_invalid_argument);
                std::uint64_t callbacks=0,parameters=0;std::uint32_t parameters_size=0;
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=list+std::uint64_t{i}*3*u;const auto id=G.u32(at);const auto value=G.ptr(at+u);const auto size=G.u32(at+2*u);
                    if(id==24){if(size!=14*u || !value)wsx::fail(e_invalid_argument);callbacks=value;}
                    else if(id==25){parameters=value;parameters_size=size;}
                    else wsx::fail(e_invalid_argument);
                }
                if(!callbacks)wsx::fail(e_invalid_argument);
                for(unsigned i=0;i<14;++i){ch.custom[i]=G.ptr(callbacks+std::uint64_t{i}*u);if(!ch.custom[i])wsx::fail(e_invalid_argument);}
                ch.custom_parameters=parameters;ch.custom_parameters_size=parameters_size;
                const auto instance=c.scratch_block(u);c.store_ptr(instance,0);
                check(static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[0],{ch.type,parameters,parameters_size,instance,c.error})));
                ch.custom_instance=G.ptr(instance);
            }else{
                // 預設值
                const bool http_binding=ch.binding==wsch::http;
                ch.encoding=http_binding || ch.binding==wsch::udp?5U:1U;
                ch.timeouts={wsch::infinite,30000,30000,30000,30000,30000};
                std::array<bool,3> explicit_versions{};
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=list+std::uint64_t{i}*3*u;
                    apply_channel_property(G,ch,G.u32(at),G.ptr(at+u),G.u32(at+2*u),explicit_versions);
                }
                if(!explicit_versions[1])ch.envelope=http_binding && ch.encoding==8?3U:2U;
                if(!explicit_versions[2])ch.addressing=http_binding && ch.encoding==8?3U:2U;
                // 組合檢查
                if(ch.encoding>=2 && ch.encoding<=4)wsx::fail(e_not_supported); // MTOM
                if(ch.encoding==8 && (!http_binding || ch.envelope!=3))wsx::fail(e_invalid_argument);
                if(ch.encoding==1 && http_binding)wsx::fail(e_invalid_argument);
                if(ch.binding==wsch::udp && ch.encoding!=5)wsx::fail(e_invalid_argument);
                if((ch.envelope==3 || ch.addressing==3) && !http_binding)wsx::fail(e_invalid_argument);
                if(ch.envelope==3 && ch.addressing!=3)wsx::fail(e_invalid_argument);
                apply_security(G,ch,security);
            }
            const auto handle=c.ops.allocate(16);
            if(!handle){
                if(ch.binding==wsch::custom)(void)co_await service_callback::call(ch.custom[1],{ch.custom_instance});
                wsx::fail(e_out_of_memory);
            }
            st.channels.emplace(handle,std::move(ch));
            c.store_ptr(out,handle);
            co_return 0;
        }
        if(symbol=="WsFreeChannel"){
            if(!st.channels.count(h))co_return 0;
            if(channel_of(st,h).binding==wsch::custom){
                const auto instance=channel_of(st,h).custom_instance,free_callback=channel_of(st,h).custom[1];
                drop_message_io(st,channel_of(st,h));
                for(const auto block:{channel_of(st,h).remote_address_block,channel_of(st,h).transport_url_block})if(block)st.garbage.push_back(block);
                st.channels.erase(h);st.garbage.push_back(h);
                (void)co_await service_callback::call(free_callback,{instance});
                co_return 0;
            }
            co_await release_transport(c,h);
            if(const auto found=st.channels.find(h);found!=st.channels.end()){
                for(const auto block:{found->second.remote_address_block,found->second.transport_url_block})if(block)st.garbage.push_back(block);
                st.channels.erase(found);st.garbage.push_back(h);
            }
            co_return 0;
        }
        auto& ch0=channel_of(st,h);
        const bool custom_binding=ch0.binding==wsch::custom;
        if(symbol=="WsGetChannelProperty" || symbol=="WsSetChannelProperty"){
            // (channel, id, value, valueSize, error)
            const auto id=d(1);const auto value=p(2);const auto size=d(3);
            const bool set=symbol=="WsSetChannelProperty";
            if(!value)wsx::fail(e_invalid_argument);
            if(custom_binding && id!=8 && id!=26 && id!=34){ // 狀態、實例與通道類型由宿主回答，其他轉給自訂通道
                const auto& ch=channel_of(st,h);
                check(static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[set?7:6],{ch.custom_instance,id,value,size,c.error})));
                co_return 0;
            }
            auto& ch=channel_of(st,h);
            const auto ulong_in=[&]{if(size!=4)wsx::fail(e_invalid_argument);return G.u32(value);};
            if(set){
                switch(id){
                case 11:case 12:case 13:case 14:case 15:case 16:{
                    const auto slot=static_cast<std::size_t>(id-11);ch.timeouts[slot]=ulong_in();ch.explicit_timeouts|=1U<<slot;break;
                }
                case 19:if(ch.binding!=wsch::udp)wsx::fail(e_invalid_argument);ch.multicast_interface=ulong_in();break;
                case 28:if(ch.binding!=wsch::tcp)wsx::fail(e_invalid_argument);ch.no_delay=ulong_in()!=0;break;
                case 45:ch.faults_as_errors=ulong_in()!=0;break;
                case 46:ch.unsecured_faults=ulong_in()!=0;break;
                default:wsx::fail(e_invalid_argument);
                }
                co_return 0;
            }
            c.ops.memory.check(GuestAddress{value},size,Access::Write);
            const auto put32=[&](std::uint32_t v){if(size!=4)wsx::fail(e_invalid_argument);c.ops.memory.store(GuestAddress{value},32,v);};
            switch(id){
            case 0:put32(ch.max_buffered);break;
            case 1:if(size!=8)wsx::fail(e_invalid_argument);c.ops.memory.store(GuestAddress{value},64,ch.max_streamed);break;
            case 2:put32(ch.max_start);break;case 3:put32(ch.max_flush);break;
            case 4:put32(ch.encoding);break;case 5:put32(ch.envelope);break;case 6:put32(ch.addressing);break;
            case 7:put32(ch.max_dictionary);break;case 8:put32(ch.state);break;case 9:put32(ch.callback_model);break;
            case 10:put32(ch.ip_version);break;
            case 11:case 12:case 13:case 14:case 15:case 16:put32(effective_timeout(ch,id-11U));break;
            case 17:put32(ch.enable_timeouts);break;case 18:put32(ch.transfer);break;
            case 19:put32(ch.multicast_interface);break;case 20:put32(ch.multicast_hops);break;
            case 21:{
                // WS_ENDPOINT_ADDRESS（UDP；開啟之後）：URL 字元由通道擁有
                if(ch.binding!=wsch::udp || ch.server || ch.state!=wsch::open)wsx::fail(e_invalid_operation);
                if(size!=5*u)wsx::fail(e_invalid_argument);
                if(!ch.remote_address_block){
                    const auto bytes=utf16_bytes(ch.url);const auto block=c.ops.allocate(std::max<std::size_t>(bytes.size(),2));
                    if(!block)wsx::fail(e_out_of_memory);
                    if(!bytes.empty())c.ops.memory.write(GuestAddress{block},bytes);
                    channel_of(st,h).remote_address_block=block;
                }
                const auto& opened=channel_of(st,h);
                c.zero(value,5*u);c.ops.memory.store(GuestAddress{value},32,opened.url.size());c.store_ptr(value+u,opened.remote_address_block);
                break;
            }
            case 22:{
                // SOCKADDR_STORAGE：開始讀取訊息之後
                if(!ch.received || ch.peer.empty())wsx::fail(e_invalid_operation);
                if(size!=128)wsx::fail(e_invalid_argument);
                c.zero(value,128);c.g().write(value,ch.peer);break;
            }
            case 23:{
                // ULONGLONG：接聽器接受的 HTTP 通道
                if(!ch.server || ch.binding!=wsch::http || !ch.connection_id)wsx::fail(e_invalid_operation);
                if(size!=8)wsx::fail(e_invalid_argument);
                c.ops.memory.store(GuestAddress{value},64,ch.connection_id);break;
            }
            case 27:{
                // WS_STRING：接聽器接受的通道（字元由通道擁有）
                if(!ch.server || ch.transport_url.empty())wsx::fail(e_invalid_operation);
                if(size!=2*u)wsx::fail(e_invalid_argument);
                if(!ch.transport_url_block){
                    const auto bytes=utf16_bytes(ch.transport_url);const auto block=c.ops.allocate(std::max<std::size_t>(bytes.size(),2));
                    if(!block)wsx::fail(e_out_of_memory);
                    c.ops.memory.write(GuestAddress{block},bytes);
                    channel_of(st,h).transport_url_block=block;
                }
                const auto& accepted=channel_of(st,h);
                c.zero(value,2*u);c.ops.memory.store(GuestAddress{value},32,accepted.transport_url.size());c.store_ptr(value+u,accepted.transport_url_block);
                break;
            }
            case 47:case 48:wsx::fail(e_invalid_operation); // 無法取得
            case 26:if(!custom_binding)wsx::fail(e_invalid_operation);if(size!=u)wsx::fail(e_invalid_argument);c.store_ptr(value,ch.custom_instance);break;
            case 28:put32(ch.no_delay);break;case 29:put32(ch.keep_alives);break;
            case 30:put32(ch.keep_alive_time);break;case 31:put32(ch.keep_alive_interval);break;
            case 32:put32(ch.max_connections);break;case 33:put32(ch.shut_down);break;case 34:put32(ch.type);break;
            case 35:put32(ch.trim);break;case 38:put32(ch.protection);break;case 39:put32(ch.cookie_mode);break;
            case 40:put32(ch.proxy_mode);break;case 43:put32(ch.redirect);break;
            case 45:put32(ch.faults_as_errors);break;case 46:put32(ch.unsecured_faults);break;case 49:put32(ch.max_header_buffer);break;
            default:wsx::fail(e_invalid_argument);
            }
            co_return 0;
        }
        if(symbol=="WsCreateMessageForChannel"){
            // (channel, const WS_MESSAGE_PROPERTY*, count, WS_MESSAGE**, error)
            std::uint32_t envelope=channel_of(st,h).envelope,addressing=channel_of(st,h).addressing;
            if(custom_binding){
                const auto out=c.scratch_block(8);
                for(std::uint32_t id=5;id<=6;++id){
                    const auto& ch=channel_of(st,h);
                    c.ops.memory.store(GuestAddress{out},32,0);
                    check(static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[6],{ch.custom_instance,id,out,4,c.error})));
                    (id==5?envelope:addressing)=G.u32(out);
                }
            }
            co_return co_await nested_message(c,"WsCreateMessage",{envelope,addressing,p(1),d(2),p(3),p(4)});
        }
        if(symbol=="WsOpenChannel"){
            // (channel, const WS_ENDPOINT_ADDRESS*, asyncContext, error)
            const auto address=p(1);
            if(ch0.state!=wsch::created || ch0.server)wsx::fail(e_invalid_operation); // 伺服器端通道以 WsAcceptChannel 開啟
            if(!address)wsx::fail(e_invalid_argument);
            if(G.ptr(address+4*u))wsx::fail(e_not_supported); // 端點識別
            auto url=G.wide(address);
            std::optional<std::vector<wsx::Node>> headers;
            if(const auto buffer=G.ptr(address+2*u))headers=c.ops.buffer_nodes(buffer);
            ch0.state=wsch::opening;const auto generation=ch0.generation;
            if(custom_binding){
                const auto& ch=channel_of(st,h);
                const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[3],{ch.custom_instance,address,0,c.error}));
                auto& again=alive(st,h);
                if(again.state!=wsch::opening || again.generation!=generation)wsx::fail(wsch::operation_aborted); // 回呼期間被中止
                if(static_cast<std::int32_t>(hr)<0){again.state=wsch::faulted;wsx::fail(hr);}
                again.url=std::move(url);again.address_headers=std::move(headers);again.state=wsch::open;
                co_return 0;
            }
            const auto parsed=parse_endpoint(url);
            const auto& ch=channel_of(st,h);
            const bool scheme_ok=parsed && (ch.binding==wsch::http?(parsed->scheme=="https" || (!ch.ssl && parsed->scheme=="http")):
                ch.binding==wsch::tcp?parsed->scheme=="net.tcp":ch.binding==wsch::pipe?parsed->scheme=="net.pipe":
                parsed->scheme=="soap.udp" && parsed->port!=0);
            if(!scheme_ok){channel_of(st,h).state=wsch::created;wsx::fail(wsch::invalid_url);}
            {auto& opening=channel_of(st,h);opening.url=std::move(url);opening.address_headers=std::move(headers);opening.remote_ended=opening.shut_down=false;}
            try{
                if(ch.binding==wsch::tcp)co_await tcp_open(c,h,*parsed);
                else if(ch.binding==wsch::pipe)co_await pipe_open(c,h,*parsed);
                else if(ch.binding==wsch::udp){SocketIo io{c,h};co_await socket_connect(io,*parsed,false);}
            }catch(...){
                if(const auto found=st.channels.find(h);found!=st.channels.end() && found->second.state==wsch::opening && found->second.generation==generation)
                    found->second.state=wsch::faulted;
                throw;
            }
            {
                auto& opened=alive(st,h);
                if(opened.state!=wsch::opening || opened.generation!=generation)wsx::fail(wsch::operation_aborted); // 開啟期間被中止
                opened.state=wsch::open;
            }
            co_return 0;
        }
        if(symbol=="WsCloseChannel"){
            // (channel, asyncContext, error)：OPEN 或 FAULTED；失敗時仍為 CLOSED。
            if(ch0.state!=wsch::open && ch0.state!=wsch::faulted)wsx::fail(e_invalid_operation);
            const bool graceful=ch0.state==wsch::open;
            ch0.state=wsch::closing;
            if(custom_binding){
                const auto& ch=channel_of(st,h);
                const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[4],{ch.custom_instance,0,c.error}));
                alive(st,h).state=wsch::closed;drop_message_io(st,alive(st,h));check(hr);co_return 0;
            }
            std::uint32_t close_result=0;
            try{
                const auto& closing=channel_of(st,h);
                if(graceful && (closing.binding==wsch::tcp || closing.binding==wsch::pipe))co_await tcp_close(c,h);
                else if(graceful && closing.server && closing.binding==wsch::http && closing.has_socket && !closing.responded){
                    SocketIo io{c,h};co_await io.send_all("HTTP/1.1 202 Accepted\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                }
            }
            catch(const wsxml::Failure& f){close_result=f.code;}
            co_await release_transport(c,h);
            alive(st,h).state=wsch::closed;
            check(close_result);
            co_return 0;
        }
        if(symbol=="WsAbortChannel"){
            // (channel, error)：進行中的傳輸中止；開啟中的通道進入 FAULTED，關閉中的進入 CLOSED。
            if(custom_binding){
                const auto& ch=channel_of(st,h);
                check(static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[5],{ch.custom_instance,c.error})));
            }else co_await release_transport(c,h);
            auto& ch=alive(st,h);++ch.generation;
            if(ch.state==wsch::open || ch.state==wsch::opening || ch.state==wsch::accepting)ch.state=wsch::faulted;
            else if(ch.state==wsch::closing)ch.state=wsch::closed;
            co_return 0;
        }
        if(symbol=="WsResetChannel"){
            if(ch0.state!=wsch::created && ch0.state!=wsch::closed)wsx::fail(e_invalid_operation);
            if(custom_binding){
                const auto& ch=channel_of(st,h);
                check(static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[2],{ch.custom_instance,c.error})));
            }
            auto& ch=alive(st,h);++ch.generation;
            ch.state=wsch::created;ch.url.clear();ch.address_headers.reset();ch.dictionary.clear();ch.dictionary_bytes=0;
            ch.shut_down=ch.remote_ended=ch.received=false;ch.peer.clear();ch.remote_sockaddr.clear();ch.request_url.clear();ch.redirects=0;
            ch.http_pending=ch.responded=false;ch.http_body.clear();ch.http_headers.clear();ch.transport_url.clear();ch.connection_id=0;
            if(ch.remote_address_block){st.garbage.push_back(ch.remote_address_block);ch.remote_address_block=0;}
            if(ch.transport_url_block){st.garbage.push_back(ch.transport_url_block);ch.transport_url_block=0;}
            co_return 0;
        }
        if(symbol=="WsShutdownSessionChannel"){
            if(ch0.state!=wsch::open || !session_type(ch0.type) || !output_type(ch0.type) || ch0.shut_down)wsx::fail(e_invalid_operation);
            if(custom_binding){
                const auto& ch=channel_of(st,h);
                check(static_cast<std::uint32_t>(co_await service_callback::call(ch.custom[13],{ch.custom_instance,0,c.error})));
            }else if(ch0.writing || ch0.sending)wsx::fail(e_invalid_operation);
            else{SocketIo io{c,h};co_await io.send_all(std::string(1,'\x07'));}
            alive(st,h).shut_down=true;
            co_return 0;
        }
        if(symbol=="WsWriteMessageStart"){co_await write_start(c,h,p(1));co_return 0;}
        if(symbol=="WsWriteMessageEnd"){co_await write_end(c,h,p(1));co_return 0;}
        if(symbol=="WsReadMessageStart"){co_return co_await read_start(c,h,p(1))?0U:wsch::s_end;}
        if(symbol=="WsReadMessageEnd"){co_await read_end(c,h,p(1));co_return 0;}
        if(symbol=="WsSendMessage"){
            // (channel, message, const WS_MESSAGE_DESCRIPTION*, writeOption, body, bodySize, asyncContext, error)
            if(!p(2) || !st.messages.count(p(1)))wsx::fail(e_invalid_argument);
            check_writable(ch0); // 先檢查，失敗時訊息不被初始化
            co_await prepare_outgoing(c,p(1),0,0);
            co_await send_whole(c,h,p(1),p(2),d(3),p(4),d(5));
            co_await finish_one_way(c,h);
            co_return 0;
        }
        if(symbol=="WsSendReplyMessage"){
            // (channel, replyMessage, replyDescription, writeOption, body, bodySize, requestMessage, asyncContext, error)
            const auto reply=p(1),request=p(6);
            if(!p(2) || !st.messages.count(reply) || !st.messages.count(request) || reply==request)wsx::fail(e_invalid_argument);
            if(message_of(st,request).state==wsm::empty)wsx::fail(e_invalid_argument);
            check_writable(ch0);
            co_await prepare_outgoing(c,reply,3,request);
            co_await send_whole(c,h,reply,p(2),d(3),p(4),d(5));
            co_return 0;
        }
        if(symbol=="WsReceiveMessage"){
            // (channel, message, const WS_MESSAGE_DESCRIPTION**, count, receiveOption, readOption, heap, value, valueSize, ULONG* index, async, error)
            const auto message=p(1),descriptions=p(2);const auto count=d(3),receive_option=d(4);
            if(!st.messages.count(message) || !descriptions || !count || count>256 || (receive_option!=1 && receive_option!=2))wsx::fail(e_invalid_argument);
            std::vector<std::uint64_t> list;
            for(std::uint32_t i=0;i<count;++i){const auto item=G.ptr(descriptions+std::uint64_t{i}*u);if(!item)wsx::fail(e_invalid_argument);list.push_back(item);}
            if(message_of(st,message).state!=wsm::empty || ch0.state!=wsch::open)wsx::fail(e_invalid_operation);
            if(!co_await read_start(c,h,message)){
                if(receive_option==1)wsx::fail(wsch::disconnected);
                co_return wsch::s_end;
            }
            if(message_of(st,message).fault && co_await faults_as_errors(c,h)){
                co_await store_received_fault(c,message);abandon_read(st,h);wsx::fail(wsch::fault_received);
            }
            const auto action=message_action(st,message_of(st,message));
            std::optional<std::uint32_t> matched;
            for(std::uint32_t i=0;i<count && !matched;++i){
                const auto expected=G.ptr(list[i]);
                if(!expected){matched=i;break;}
                if(const auto name=G.name(expected);name && name->bytes==action)matched=i;
            }
            if(!matched){abandon_read(st,h);wsx::fail(wsch::action_not_supported);}
            if(const auto element=G.ptr(list[*matched]+u)){
                const auto hr=co_await nested_message(c,"WsReadBody",{message,element,d(5),p(6),p(7),d(8),c.error});
                if(static_cast<std::int32_t>(hr)<0){abandon_read(st,h);wsx::fail(hr);}
            }
            co_await read_end(c,h,message);
            if(const auto index=p(9)){c.ops.memory.check(GuestAddress{index},4,Access::Write);c.ops.memory.store(GuestAddress{index},32,*matched);}
            co_return 0;
        }
        if(symbol=="WsRequestReply"){
            // (channel, request, requestDescription, writeOption, requestBody, requestBodySize,
            //  reply, replyDescription, readOption, heap, value, valueSize, asyncContext, error)
            const auto request=p(1),reply=p(6);
            if(!p(2) || !st.messages.count(request) || !st.messages.count(reply) || request==reply)wsx::fail(e_invalid_argument);
            if(message_of(st,reply).state!=wsm::empty || ch0.state!=wsch::open || (ch0.type!=wsch::t_request && ch0.type!=wsch::t_duplex &&
               ch0.type!=wsch::t_duplex_session))wsx::fail(e_invalid_operation);
            check_writable(ch0);
            co_await prepare_outgoing(c,request,2,0);
            co_await send_whole(c,h,request,p(2),d(3),p(4),d(5));
            if(!co_await read_start(c,h,reply))wsx::fail(wsch::endpoint_failure);
            if(message_of(st,reply).fault && co_await faults_as_errors(c,h)){
                co_await store_received_fault(c,reply);abandon_read(st,h);wsx::fail(wsch::fault_received);
            }
            if(const auto description=p(7)){
                if(const auto expected=G.name(G.ptr(description));expected && !reply_action_matches(st,reply,expected->bytes)){
                    abandon_read(st,h);wsx::fail(e_invalid_format);
                }
                if(const auto element=G.ptr(description+u)){
                    const auto hr=co_await nested_message(c,"WsReadBody",{reply,element,d(8),p(9),p(10),d(11),c.error});
                    if(static_cast<std::int32_t>(hr)<0){abandon_read(st,h);wsx::fail(hr);}
                }
            }
            co_await read_end(c,h,reply);
            co_return 0;
        }
        wsx::fail(e_invalid_operation);
    }catch(const MemoryFault&){result=e_invalid_argument;}
    catch(const wsxml::Failure& f){result=f.code;}
    co_return result;
}
