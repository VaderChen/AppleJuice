// webservices.dll 接聽器（WS_LISTENER）：WsCreateListener、WsOpenListener、WsCloseListener、WsAbortListener、WsResetListener、
// WsFreeListener、WsGetListenerProperty、WsSetListenerProperty、WsCreateChannelForListener、WsAcceptChannel。
// 由 windows_webservices.cpp 在 webservices_channels.inc 之後 #include（同一匿名命名空間）。
//
// 設計：
// - 傳輸同樣經客體的 ws2_32／kernel32 匯出。HTTP 接聽器不經 http.sys（沙箱沒有 URL 保留）：以 TCP 接聽並自行解析
//   HTTP/1.1 請求（Content-Length 或 chunked 本體、Expect: 100-continue），每個接受的 REPLY 通道處理一個請求與回應，
//   回應帶 Connection: close。HTTPS 接聽器需要 http.sys 的伺服器憑證繫結，回 WS_E_NOT_SUPPORTED。
// - URL 的主機為 + 或 * 時接聽所有位址；其他主機以 GetAddrInfoW 解析後繫結第一個位址。
// - HTTP 請求路徑依 TRANSPORT_URL_MATCHING_OPTIONS 比對（EXACT_PATH／PREFIX_PATH，不分大小寫；NO_QUERY 拒絕查詢字串）；
//   absolute-form 的請求目標只取路徑，兩邊先做百分比解碼。不符回 404、方法不是 POST 回 405、User-Agent 含
//   DISALLOWED_USER_AGENT 子字串回 403、請求目標或 Host 不是合法 UTF-8 回 400，都繼續等下一個請求。主機比對選項
//   （DNS／NETBIOS／LOCAL_HOST 等）不檢查，接受任何 Host（自訂）。
// - WsAcceptChannel：接聽 socket 為非阻塞，以 select 每 250 毫秒等候一次；每次等待之後確認通道仍為 ACCEPTING、接聽器仍為
//   OPEN，否則釋放已取得的連線並回 WS_E_OPERATION_ABORTED（WsAbortChannel 留下的 FAULTED 保留）。單一連線的傳輸錯誤
//   （前言前斷線、逾時、本體截斷）只結束該連線並繼續等下一個；接受失敗時已交給通道的傳輸一併釋放。
// - net.tcp 接受連線後讀 MC-NMF 前言（版本、模式 Duplex、Via、編碼、Preamble End）並回 Preamble Ack；編碼與通道不符時送
//   ContentTypeInvalid 錯誤記錄並繼續等下一個連線。
// - soap.udp 接聽器繫結連接埠（多播位址時加入群組，MULTICAST_INTERFACES 為空時用預設介面）；接受的通道共用接聽器的
//   socket，回覆送往最近一個資料包的來源。
// - net.pipe（自訂命名，只與本實作互通）：URL net.pipe://主機/路徑 對應 \\.\pipe\net.pipe/路徑（小寫、去掉結尾 /），
//   位元組模式；之上同 net.tcp 的 MC-NMF。管道讀寫不套用逾時。開啟時第一個實例帶 FILE_FLAG_FIRST_PIPE_INSTANCE（同名管道
//   已被其他接聽器使用時回 WS_E_ADDRESS_IN_USE）；同時進行的接受各自獨占一個實例。
// - CUSTOM 綁定轉給 WS_CUSTOM_LISTENER_CALLBACKS；為它建立的通道以 createChannelForListenerCallback 建立實例，通道操作
//   使用 WsCreateChannelForListener 的 CUSTOM_CHANNEL_CALLBACKS。
// - 預設值（自訂）：LISTEN_BACKLOG SOMAXCONN、CONNECT_TIMEOUT 與 CLOSE_TIMEOUT 60000、兩種 URL 比對選項
//   WS_MATCH_URL_THIS_HOST｜PORT｜PREFIX_PATH。

namespace wsl {
constexpr std::uint32_t created=0,opening=1,open=2,faulted=3,closing=4,closed=5;
constexpr std::uint32_t exact_path=0x40,prefix_path=0x80,no_query=0x100;
} // namespace wsl

State::Listener& listener_of(State& st,std::uint64_t handle){
    const auto found=st.listeners.find(handle);if(found==st.listeners.end())wsx::fail(e_invalid_argument);return found->second;
}
State::Listener& alive_listener(State& st,std::uint64_t handle){
    const auto found=st.listeners.find(handle);if(found==st.listeners.end())wsx::fail(wsch::operation_aborted);return found->second;
}
void fault_listener(State& st,std::uint64_t handle){
    if(const auto found=st.listeners.find(handle);found!=st.listeners.end() && found->second.state==wsl::open)found->second.state=wsl::faulted;
}
// ======== 接聽器的傳輸 ========
// 以 GetAddrInfoW 取得繫結位址；主機為 + 或 * 時用 AI_PASSIVE。
Task<int> listener_bind(TypeCodec& c,std::uint64_t h,const EndpointUrl& url,bool stream){
    auto& st=c.ops.st;const auto& G=c.g();const auto u=c.unit();const auto mask=c.ops.mask();
    const auto last_error=[&c]()->Task<std::uint32_t>{co_return static_cast<std::uint32_t>(co_await api(c,"ws2_32.dll","WSAGetLastError",{}));};
    {
        const auto data=c.scratch_block(512);
        const auto code=as_int(co_await api(c,"ws2_32.dll","WSAStartup",{0x0202,data}));
        if(code)wsx::fail(winsock_hresult(static_cast<std::uint32_t>(code)));
        if(!st.listeners.count(h)){(void)co_await api(c,"ws2_32.dll","WSACleanup",{});wsx::fail(wsch::operation_aborted);}
        alive_listener(st,h).winsock=true;
    }
    const bool wildcard=url.host_bare==u"+" || url.host_bare==u"*";
    const auto hints=c.scratch_block(8*u);c.zero(hints,8*u);
    const auto ip=alive_listener(st,h).ip_version;
    c.ops.memory.store(GuestAddress{hints},32,wildcard?1U:0U);                 // AI_PASSIVE
    c.ops.memory.store(GuestAddress{hints+4},32,ip==1?2U:ip==2?23U:wildcard?23U:0U); // 萬用位址在 AUTO 時用雙堆疊 IPv6
    c.ops.memory.store(GuestAddress{hints+8},32,stream?1U:2U);
    c.ops.memory.store(GuestAddress{hints+12},32,stream?6U:17U);
    const auto result=c.scratch_block(u);c.store_ptr(result,0);
    const auto code=as_int(co_await api(c,"ws2_32.dll","GetAddrInfoW",
        {wildcard?0:guest_wide(c,url.host_bare),guest_wide(c,ascii_wide(std::to_string(url.port))),hints,result}));
    if(code)wsx::fail(winsock_hresult(static_cast<std::uint32_t>(code)));
    const auto list=G.ptr(result);
    if(!list)wsx::fail(wsch::address_unavailable);
    const auto family=G.u32(list+4);const auto addr=G.ptr(list+16+2*u);const auto addrlen=u==8?G.u64(list+16):G.u32(list+16);
    auto local=G.bytes(addr,std::min<std::uint64_t>(addrlen,128));
    (void)co_await api(c,"ws2_32.dll","FreeAddrInfoW",{list});
    // 多播群組位址：繫結同一連接埠的萬用位址，之後加入群組
    const bool multicast=!stream && (family==2?local.size()>=8 && (static_cast<unsigned char>(local[4])&0xF0U)==0xE0U:
        family==23 && local.size()>=24 && static_cast<unsigned char>(local[8])==0xFFU);
    const auto group=local;
    if(multicast){
        if(family==2)std::fill(local.begin()+4,local.begin()+8,'\0');
        else std::fill(local.begin()+8,local.begin()+24,'\0');
    }
    const auto socket=(co_await api(c,"ws2_32.dll","socket",{family,stream?1U:2U,stream?6U:17U}))&mask;
    if(socket==mask)wsx::fail(winsock_hresult(co_await last_error()));
    if(!st.listeners.count(h)){(void)co_await api(c,"ws2_32.dll","closesocket",{socket});wsx::fail(wsch::operation_aborted);}
    {auto& l=alive_listener(st,h);l.socket=socket;l.has_socket=true;l.family=family;}
    SocketIo io{c,0};
    if(family==23 && wildcard && ip==3)co_await io.set_option(socket,41,27,0); // IPV6_V6ONLY 關閉（雙堆疊）
    const auto bound=guest_bytes(c,local);
    if(as_int(co_await api(c,"ws2_32.dll","bind",{socket,bound,local.size()})))wsx::fail(winsock_hresult(co_await last_error()));
    if(stream){
        const auto backlog=alive_listener(st,h).backlog;
        if(as_int(co_await api(c,"ws2_32.dll","listen",{socket,std::min<std::uint32_t>(backlog,0x7FFFFFFFU)})))
            wsx::fail(winsock_hresult(co_await last_error()));
        // 非阻塞：多個 WsAcceptChannel 同時等候時，搶輸的 accept 回 WSAEWOULDBLOCK 而不是一直阻塞（見 accept_socket）。
        const auto argument=c.scratch_block(4);c.ops.memory.store(GuestAddress{argument},32,1);
        (void)co_await api(c,"ws2_32.dll","ioctlsocket",{socket,0x8004667EU,argument}); // FIONBIO
    }else{
        // 多播：加入群組（IPv4 ip_mreq｛group, interface｝、IPv6 ipv6_mreq｛group[16], ifindex｝）
        const auto& l=alive_listener(st,h);
        const auto interfaces=l.multicast_interfaces;const bool loopback=l.multicast_loopback;
        alive_listener(st,h).is_multicast=multicast;
        if(multicast){
            const auto request=c.scratch_block(20);
            const std::vector<std::uint32_t> list_of=interfaces.empty()?std::vector<std::uint32_t>{0}:interfaces;
            for(const auto index:list_of){
                if(family==2){
                    c.g().write(request,group.substr(4,4));c.ops.memory.store(GuestAddress{request+4},32,swap32(index));
                    if(as_int(co_await api(c,"ws2_32.dll","setsockopt",{socket,0,12,request,8})))wsx::fail(winsock_hresult(co_await last_error()));
                }else{
                    c.g().write(request,group.substr(8,16));c.ops.memory.store(GuestAddress{request+16},32,index);
                    if(as_int(co_await api(c,"ws2_32.dll","setsockopt",{socket,41,12,request,20})))wsx::fail(winsock_hresult(co_await last_error()));
                }
            }
            co_await io.set_option(socket,family==2?0U:41U,11,loopback?1U:0U); // IP_MULTICAST_LOOP／IPV6_MULTICAST_LOOP
        }
    }
    co_return 0;
}
// 建立一個等待連線的管道實例（name 為客體的管道名稱字串），回傳控制代碼。first：WsOpenListener 建立的第一個實例帶
// FILE_FLAG_FIRST_PIPE_INSTANCE，同名管道已有其他接聽器時（錯誤 5）回 WS_E_ADDRESS_IN_USE。
Task<std::uint64_t> listener_pipe_instance(TypeCodec& c,std::uint64_t name,bool first){
    const auto pipe=(co_await api(c,"kernel32.dll","CreateNamedPipeW",{name,first?0x00080003U:3U,0,255,65536,65536,0,0}))&c.ops.mask();
    if(pipe==c.ops.mask()){
        const auto code=static_cast<std::uint32_t>(co_await api(c,"kernel32.dll","GetLastError",{}));
        wsx::fail(code==5 || code==231?wsch::address_in_use:pipe_hresult(code));
    }
    co_return pipe;
}
// 釋放接聽器的傳輸：接聽 socket、預備的管道實例，以及各接受中等候連線的實例（關閉後 ConnectNamedPipe 返回）。
Task<int> release_listener(TypeCodec& c,std::uint64_t h){
    auto& l=alive_listener(c.ops.st,h);
    const bool has_socket=l.has_socket;const auto socket=l.socket;const bool winsock=l.winsock;const auto pipe=l.pending_pipe;
    const std::vector<std::uint64_t> waiting(l.accepting_pipes.begin(),l.accepting_pipes.end());
    l.has_socket=l.winsock=false;l.socket=l.pending_pipe=0;l.is_multicast=false;l.accepting_pipes.clear();
    if(has_socket)(void)co_await api(c,"ws2_32.dll","closesocket",{socket});
    if(pipe)(void)co_await api(c,"kernel32.dll","CloseHandle",{pipe});
    for(const auto instance:waiting)(void)co_await api(c,"kernel32.dll","CloseHandle",{instance});
    if(winsock)(void)co_await api(c,"ws2_32.dll","WSACleanup",{});
    co_return 0;
}

// ======== 接受連線 ========
// HTTP 請求（標頭與本體）；失敗回 nullopt（連線已關閉或格式錯誤時已送出錯誤回應）。
struct HttpRequest {std::string method,target,body;std::vector<std::pair<std::string,std::string>> headers;};
const std::string* request_header(const HttpRequest& r,std::string_view name){
    for(const auto& [n,v]:r.headers)if(same_ascii_case(n,name))return &v;
    return nullptr;
}
Task<int> send_status(SocketIo& io,std::uint32_t status,std::string_view reason){
    co_await io.send_all("HTTP/1.1 "+std::to_string(status)+" "+std::string(reason)+"\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    co_return 0;
}
// 讀一行（CRLF 結尾，不含 CRLF）；超過 limit 回 nullopt。
Task<std::optional<std::string>> read_line(SocketIo& io,std::size_t limit){
    for(;;){
        const auto& in=alive(io.st(),io.h).inbound;
        if(const auto end=in.find("\r\n");end!=in.npos){
            if(end>limit)co_return std::nullopt;
            auto& again=alive(io.st(),io.h).inbound;auto line=again.substr(0,end);again.erase(0,end+2);co_return line;
        }
        if(in.size()>limit)co_return std::nullopt;
        if(!co_await io.fill(in.size()+1))co_return std::nullopt;
    }
}
Task<std::optional<HttpRequest>> read_http_request(SocketIo& io,std::uint32_t header_limit,std::uint64_t body_limit){
    HttpRequest r;
    std::size_t used=0;
    auto line=co_await read_line(io,header_limit);
    if(!line){co_await send_status(io,400,"Bad Request");co_return std::nullopt;}
    used+=line->size();
    {
        const auto a=line->find(' ');const auto b=a==line->npos?line->npos:line->find(' ',a+1);
        if(a==line->npos || b==line->npos || !line->substr(b+1).starts_with("HTTP/1.")){co_await send_status(io,400,"Bad Request");co_return std::nullopt;}
        r.method=line->substr(0,a);r.target=line->substr(a+1,b-a-1);
    }
    for(;;){
        line=co_await read_line(io,header_limit);
        if(!line || (used+=line->size()+2)>header_limit || r.headers.size()>256){co_await send_status(io,431,"Request Header Fields Too Large");co_return std::nullopt;}
        if(line->empty())break;
        const auto colon=line->find(':');if(colon==line->npos || !colon){co_await send_status(io,400,"Bad Request");co_return std::nullopt;}
        r.headers.emplace_back(line->substr(0,colon),std::string(wsx::trim(std::string_view(*line).substr(colon+1))));
    }
    if(const auto* expect=request_header(r,"Expect");expect && same_ascii_case(*expect,"100-continue"))
        co_await io.send_all("HTTP/1.1 100 Continue\r\n\r\n");
    const auto* encoding=request_header(r,"Transfer-Encoding");
    if(encoding && lower_ascii(*encoding).find("chunked")!=std::string::npos){
        for(;;){
            const auto size_line=co_await read_line(io,256);
            if(!size_line){co_await send_status(io,400,"Bad Request");co_return std::nullopt;}
            std::uint64_t size=0;std::size_t i=0;
            for(;i<size_line->size();++i){
                const auto ch=(*size_line)[i];
                const int v=ch>='0' && ch<='9'?ch-'0':ch>='a' && ch<='f'?ch-'a'+10:ch>='A' && ch<='F'?ch-'A'+10:-1;
                if(v<0)break;
                if(size>(body_limit>>4)){co_await send_status(io,413,"Payload Too Large");co_return std::nullopt;}
                size=size*16+static_cast<std::uint64_t>(v);
            }
            if(!i){co_await send_status(io,400,"Bad Request");co_return std::nullopt;}
            if(!size){
                while(true){const auto trailer=co_await read_line(io,header_limit);if(!trailer || trailer->empty())break;}
                break;
            }
            if(r.body.size()+size>body_limit){co_await send_status(io,413,"Payload Too Large");co_return std::nullopt;}
            r.body+=co_await io.take(static_cast<std::size_t>(size));
            const auto crlf=co_await read_line(io,2);
            if(!crlf || !crlf->empty()){co_await send_status(io,400,"Bad Request");co_return std::nullopt;}
        }
    }else if(const auto* length=request_header(r,"Content-Length")){
        std::uint64_t size=0;
        if(length->empty()){co_await send_status(io,400,"Bad Request");co_return std::nullopt;}
        for(const auto ch:*length){
            if(ch<'0' || ch>'9'){co_await send_status(io,400,"Bad Request");co_return std::nullopt;}
            size=size*10+static_cast<std::uint64_t>(ch-'0');
            if(size>body_limit){co_await send_status(io,413,"Payload Too Large");co_return std::nullopt;}
        }
        r.body=co_await io.take(static_cast<std::size_t>(size));
    }
    co_return r;
}
// %XX 解碼（不合法的序列保留原樣）。
std::string percent_decode(std::string_view text){
    std::string out;out.reserve(text.size());
    const auto hex=[](char ch)->int{return ch>='0' && ch<='9'?ch-'0':ch>='a' && ch<='f'?ch-'a'+10:ch>='A' && ch<='F'?ch-'A'+10:-1;};
    for(std::size_t i=0;i<text.size();++i){
        if(text[i]=='%' && i+2<text.size() && hex(text[i+1])>=0 && hex(text[i+2])>=0){out.push_back(static_cast<char>(hex(text[i+1])*16+hex(text[i+2])));i+=2;}
        else out.push_back(text[i]);
    }
    return out;
}
// 請求目標的路徑（去掉查詢與片段；absolute-form「scheme://authority/path」只取路徑，沒有路徑時為 /）。
std::string_view target_path(std::string_view target){
    auto path=target.substr(0,target.find_first_of("?#"));
    if(const auto scheme=path.find("://");scheme!=path.npos && scheme<path.find('/')){
        const auto slash=path.find('/',scheme+3);
        path=slash==path.npos?std::string_view("/"):path.substr(slash);
    }
    return path;
}
bool path_matches(const State::Listener& l,std::string_view target){
    if((l.url_matching&wsl::no_query) && target.find('?')!=target.npos)return false;
    // 兩邊都先做百分比解碼再比對（用戶端可能送出編碼過的非 ASCII 路徑）。
    std::string expected=percent_decode(TypeCodec::to_utf8(l.path));
    while(expected.size()>1 && expected.back()=='/')expected.pop_back();
    std::string actual=percent_decode(target_path(target));while(actual.size()>1 && actual.back()=='/')actual.pop_back();
    const auto a=lower_ascii(actual),e=lower_ascii(expected);
    if(l.url_matching&wsl::exact_path)return a==e;
    if(l.url_matching&wsl::prefix_path)return e=="/" || a==e || (a.starts_with(e) && a[e.size()]=='/');
    return true;
}
// 接受仍有效：通道存在且仍為 ACCEPTING（WsAbortChannel 會改為 FAULTED）、接聽器存在且仍為 OPEN。
bool accepting(State& st,std::uint64_t listener,std::uint64_t channel){
    const auto ch=st.channels.find(channel);const auto l=st.listeners.find(listener);
    return ch!=st.channels.end() && ch->second.state==wsch::accepting && l!=st.listeners.end() && l->second.state==wsl::open;
}
// 一次 WsAcceptChannel 共用的客體區塊（重試時不重新配置）。
struct AcceptScratch {
    std::uint64_t from{},from_length{},data{},set{},wait{},argument{};
    explicit AcceptScratch(TypeCodec& c):from(c.scratch_block(128)),from_length(c.scratch_block(4)),data(c.scratch_block(512)),
        set(c.scratch_block(c.unit()==8?520:260)),wait(c.scratch_block(8)),argument(c.scratch_block(4)){}
};
// 接受一個連線：socket 交給通道。接聽 socket 為非阻塞，以 select 每 250 毫秒等候一次並檢查中止與關閉；取得連線後再確認
// 一次，接受已無效時關閉這個 socket（不呼叫 WSAStartup）。
Task<int> accept_socket(TypeCodec& c,std::uint64_t listener,std::uint64_t channel,const AcceptScratch& scratch){
    auto& st=c.ops.st;const auto mask=c.ops.mask();const auto u=c.unit();
    std::uint64_t socket=mask;
    for(;;){
        if(!accepting(st,listener,channel))wsx::fail(wsch::operation_aborted);
        const auto listening=alive_listener(st,listener).socket;
        c.ops.memory.store(GuestAddress{scratch.set},32,1);c.store_ptr(scratch.set+u,listening);
        c.ops.memory.store(GuestAddress{scratch.wait},32,0);c.ops.memory.store(GuestAddress{scratch.wait+4},32,250000);
        const auto ready=as_int(co_await api(c,"ws2_32.dll","select",{0,scratch.set,0,0,scratch.wait}));
        if(!accepting(st,listener,channel))wsx::fail(wsch::operation_aborted);
        if(ready<0){
            const auto code=static_cast<std::uint32_t>(co_await api(c,"ws2_32.dll","WSAGetLastError",{}));
            if(!accepting(st,listener,channel))wsx::fail(wsch::operation_aborted);
            fault_listener(st,listener);wsx::fail(winsock_hresult(code));
        }
        if(!ready)continue;
        c.ops.memory.store(GuestAddress{scratch.from_length},32,128);
        socket=(co_await api(c,"ws2_32.dll","accept",{listening,scratch.from,scratch.from_length}))&mask;
        if(socket!=mask)break;
        const auto code=static_cast<std::uint32_t>(co_await api(c,"ws2_32.dll","WSAGetLastError",{}));
        if(!accepting(st,listener,channel))wsx::fail(wsch::operation_aborted);
        if(code==10035 || code==10053 || code==10054)continue; // 被其他接受取走、或連線在接受前就被對方中止：等下一個
        fault_listener(st,listener);wsx::fail(winsock_hresult(code));
    }
    if(!accepting(st,listener,channel)){(void)co_await api(c,"ws2_32.dll","closesocket",{socket});wsx::fail(wsch::operation_aborted);}
    // 接受的 socket 改回阻塞模式（Windows 會繼承接聽 socket 的非阻塞設定）。
    c.ops.memory.store(GuestAddress{scratch.argument},32,0);
    (void)co_await api(c,"ws2_32.dll","ioctlsocket",{socket,0x8004667EU,scratch.argument});
    if(!accepting(st,listener,channel)){(void)co_await api(c,"ws2_32.dll","closesocket",{socket});wsx::fail(wsch::operation_aborted);}
    (void)co_await api(c,"ws2_32.dll","WSAStartup",{0x0202,scratch.data}); // 通道自己的 WSAStartup（釋放時 WSACleanup）
    if(!accepting(st,listener,channel)){
        (void)co_await api(c,"ws2_32.dll","closesocket",{socket});(void)co_await api(c,"ws2_32.dll","WSACleanup",{});
        wsx::fail(wsch::operation_aborted);
    }
    auto& ch=alive(st,channel);
    ch.socket=socket;ch.has_socket=true;ch.winsock=true;ch.inbound.clear();
    ch.peer=c.g().bytes(scratch.from,std::min<std::uint32_t>(c.g().u32(scratch.from_length),128U));ch.remote_sockaddr=ch.peer;
    co_return 0;
}
// 伺服器端 MC-NMF 前言：版本 1.x、模式 Duplex、Via、編碼、Preamble End；完成後回 Preamble Ack。不符時回錯誤記錄，回傳 false。
Task<bool> accept_preamble(SocketIo& io){
    const auto channel=io.h;
    co_await io.apply(wsch::receive_timeout);
    const auto fault_record=[&io](std::string_view uri)->Task<bool>{
        std::string out(1,'\x08');put_mb32(out,static_cast<std::uint32_t>(uri.size()));out+=uri;
        co_await io.send_all(out);co_return false;};
    constexpr std::string_view faults="http://schemas.microsoft.com/ws/2006/05/framing/faults/";
    if(co_await io.byte()!=0x00 || co_await io.byte()!=0x01)co_return co_await fault_record(std::string(faults)+"UnsupportedVersion");
    (void)co_await io.byte(); // 次版本
    if(co_await io.byte()!=0x01 || co_await io.byte()!=0x02)co_return co_await fault_record(std::string(faults)+"UnsupportedMode");
    if(co_await io.byte()!=0x02)co_return co_await fault_record(std::string(faults)+"UnsupportedMode");
    const auto via_size=co_await io.mb32();if(via_size>4096)co_return co_await fault_record(std::string(faults)+"MaxMessageSizeExceededFault");
    const auto via=co_await io.take(via_size);
    const auto kind=co_await io.byte();
    bool encoding_ok=false;
    if(kind==0x03){
        const auto code=co_await io.byte();
        encoding_ok=known_encoding(alive(io.st(),channel))==code;
    }else if(kind==0x04){
        const auto size=co_await io.mb32();if(size>1024)co_return co_await fault_record(std::string(faults)+"ContentTypeInvalid");
        const auto type=co_await io.take(size);
        const auto& ch=alive(io.st(),channel);
        encoding_ok=!known_encoding(ch) && content_type_matches(ch,type);
    }else co_return co_await fault_record(std::string(faults)+"UnsupportedMode");
    if(co_await io.byte()!=0x0C)co_return co_await fault_record(std::string(faults)+"UpgradeInvalid"); // 不支援傳輸升級（安全性）
    if(!encoding_ok)co_return co_await fault_record(std::string(faults)+"ContentTypeInvalid");
    if(!wsx::valid_utf8(via))co_return co_await fault_record(std::string(faults)+"EndpointNotFound"); // 在送出確認之前驗證
    auto transport_url=TypeCodec::to_wide(via);
    co_await io.send_all(std::string(1,'\x0B'));
    alive(io.st(),channel).transport_url=std::move(transport_url);
    co_return true;
}
// HTTP 接聽器接受一個請求：成功時請求交給通道並回 true；方法、路徑、User-Agent 或內容不符時送出錯誤回應並回 false。
Task<bool> accept_http(SocketIo& io,std::uint64_t listener){
    auto& st=io.st();const auto channel=io.h;
    co_await io.apply(wsch::receive_timeout);
    const auto& ch=alive(st,channel);
    const std::uint64_t limit=(ch.transfer&1U)?ch.max_streamed:ch.max_buffered;
    auto request=co_await read_http_request(io,ch.max_header_buffer,limit);
    if(!request)co_return false;
    if(request->method!="POST"){co_await send_status(io,405,"Method Not Allowed");co_return false;}
    const auto* host=request_header(*request,"Host");
    if(!wsx::valid_utf8(request->target) || (host && !wsx::valid_utf8(*host))){co_await send_status(io,400,"Bad Request");co_return false;}
    if(!path_matches(alive_listener(st,listener),request->target)){co_await send_status(io,404,"Not Found");co_return false;}
    if(const auto* agent=request_header(*request,"User-Agent")){
        const auto lower=lower_ascii(*agent);bool denied=false;
        for(const auto& s:alive_listener(st,listener).disallowed_agents)if(!s.empty() && lower.find(s)!=lower.npos)denied=true;
        if(denied){co_await send_status(io,403,"Forbidden");co_return false;}
    }
    const auto target=request->target.find("://")!=std::string::npos && request->target.find("://")<request->target.find('/')?request->target:
        "http://"+(host?*host:std::string("localhost"))+request->target;
    auto& opened=alive(st,channel);
    opened.transport_url=TypeCodec::to_wide(target);
    opened.url=opened.transport_url;
    opened.http_body=std::move(request->body);opened.http_headers=std::move(request->headers);
    opened.http_pending=true;opened.responded=false;
    opened.connection_id=++alive_listener(st,listener).connections;
    co_return true;
}

// ======== 屬性 ========
void apply_listener_property(const Guest& G,State::Listener& l,std::uint32_t id,std::uint64_t value,std::uint32_t size){
    const auto u=G.unit();
    const auto ulong=[&]{if(size!=4 || !value)wsx::fail(e_invalid_argument);return G.u32(value);};
    switch(id){
    case 0:{const auto v=ulong();if(!v)wsx::fail(e_invalid_argument);l.backlog=v;break;}
    case 1:{const auto v=ulong();if(v<1 || v>3)wsx::fail(e_invalid_argument);l.ip_version=v;break;}
    case 3:{const auto v=ulong();if(v>1)wsx::fail(e_invalid_argument);l.callback_model=v;break;}
    case 6:l.connect_timeout=ulong();break;
    case 8:{
        // ULONG 陣列（介面索引）
        if(l.binding!=wsch::udp || size%4 || size>256 || (size && !value))wsx::fail(e_invalid_argument);
        l.multicast_interfaces.clear();for(std::uint32_t i=0;i<size/4;++i)l.multicast_interfaces.push_back(G.u32(value+4ULL*i));
        break;
    }
    case 9:if(l.binding!=wsch::udp)wsx::fail(e_invalid_argument);l.multicast_loopback=ulong()!=0;break;
    case 10:l.close_timeout=ulong();break;
    case 11:l.to_matching=ulong();break;
    case 12:l.url_matching=ulong();break;
    case 16:{
        // WS_DISALLOWED_USER_AGENT_SUBSTRINGS｛ULONG count, WS_STRING** subStrings｝
        if(l.binding!=wsch::http || size!=2*u || !value)wsx::fail(e_invalid_argument);
        const auto count=G.u32(value);const auto list=G.ptr(value+u);
        if(count>256 || (count && !list))wsx::fail(e_invalid_argument);
        l.disallowed_agents.clear();
        for(std::uint32_t i=0;i<count;++i){
            const auto s=G.ptr(list+std::uint64_t{i}*u);if(!s)wsx::fail(e_invalid_argument);
            l.disallowed_agents.push_back(lower_ascii(TypeCodec::to_utf8(G.wide(s))));
        }
        break;
    }
    default:wsx::fail(e_invalid_argument); // 唯讀或只適用於 CUSTOM
    }
}

// ======== 入口 ========
bool listener_symbol(std::string_view s){
    static constexpr std::string_view names[]{"WsCreateListener","WsOpenListener","WsCloseListener","WsAbortListener","WsResetListener",
        "WsFreeListener","WsGetListenerProperty","WsSetListenerProperty","WsCreateChannelForListener","WsAcceptChannel"};
    return std::find(std::begin(names),std::end(names),s)!=std::end(names);
}
unsigned listener_argument_count(std::string_view s){
    if(s=="WsCreateListener")return 7;
    if(s=="WsOpenListener" || s=="WsAcceptChannel")return 4;
    if(s=="WsCloseListener")return 3;
    if(s=="WsAbortListener" || s=="WsResetListener")return 2;
    if(s=="WsFreeListener")return 1;
    if(s=="WsGetListenerProperty" || s=="WsSetListenerProperty" || s=="WsCreateChannelForListener")return 5;
    return 0;
}
bool listener_call_async(State& st,const Guest& g,std::string_view s,const WindowsCall& arg){
    const auto mask=g.x86?0xFFFFFFFFULL:~0ULL;
    if(s=="WsCreateListener")return static_cast<std::uint32_t>(arg(1))==wsch::custom;
    if(s=="WsGetListenerProperty" || s=="WsSetListenerProperty" || s=="WsCreateChannelForListener" || s=="WsResetListener"){
        const auto found=st.listeners.find(arg(0)&mask);
        return found!=st.listeners.end() && found->second.binding==wsch::custom;
    }
    return true;
}
Task<std::uint32_t> listener_call(TypeCodec& c,std::string_view symbol,std::vector<std::uint64_t> a){
    auto& st=c.ops.st;const auto& G=c.g();const auto mask=c.ops.mask();const auto u=c.unit();
    const auto d=[&](std::size_t i){return static_cast<std::uint32_t>(a[i]);};
    const auto p=[&](std::size_t i){return a[i]&mask;};
    const auto h=p(0);
    std::uint32_t result=0;
    try{
        if(symbol=="WsCreateListener"){
            // (channelType, channelBinding, const WS_LISTENER_PROPERTY*, count, const WS_SECURITY_DESCRIPTION*, WS_LISTENER**, error)
            State::Listener l;l.type=d(0);l.binding=d(1);
            const auto list=p(2);const auto count=d(3);const auto security=p(4);const auto out=p(5);
            if(!out || count>64 || (count && !list))wsx::fail(e_invalid_argument);
            c.ops.memory.check(GuestAddress{out},u,Access::Write);
            const bool valid=l.binding==wsch::http?l.type==wsch::t_reply:l.binding==wsch::tcp || l.binding==wsch::pipe?l.type==wsch::t_duplex_session:
                l.binding==wsch::udp?l.type==wsch::t_duplex || l.type==wsch::t_input:l.binding==wsch::custom?
                (l.type==wsch::t_input || l.type==wsch::t_output || l.type==wsch::t_duplex || l.type==wsch::t_request || l.type==wsch::t_reply ||
                 l.type==wsch::t_duplex_session || l.type==wsch::t_session+wsch::t_input || l.type==wsch::t_session+wsch::t_output):false;
            if(!valid)wsx::fail(e_invalid_argument);
            if(security)wsx::fail(l.binding==wsch::custom?e_invalid_argument:e_not_supported);
            if(l.binding==wsch::custom){
                std::uint64_t callbacks=0,parameters=0;std::uint32_t parameters_size=0;
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=list+std::uint64_t{i}*3*u;const auto id=G.u32(at);const auto value=G.ptr(at+u);const auto size=G.u32(at+2*u);
                    if(id==13){if(size!=10*u || !value)wsx::fail(e_invalid_argument);callbacks=value;}
                    else if(id==14){parameters=value;parameters_size=size;}
                    else wsx::fail(e_invalid_argument);
                }
                if(!callbacks)wsx::fail(e_invalid_argument);
                for(unsigned i=0;i<10;++i){l.custom[i]=G.ptr(callbacks+std::uint64_t{i}*u);if(!l.custom[i])wsx::fail(e_invalid_argument);}
                const auto instance=c.scratch_block(u);c.store_ptr(instance,0);
                check(static_cast<std::uint32_t>(co_await service_callback::call(l.custom[0],{l.type,parameters,parameters_size,instance,c.error})));
                l.custom_instance=G.ptr(instance);
            }else{
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=list+std::uint64_t{i}*3*u;
                    apply_listener_property(G,l,G.u32(at),G.ptr(at+u),G.u32(at+2*u));
                }
            }
            const auto handle=c.ops.allocate(16);
            if(!handle){
                if(l.binding==wsch::custom)(void)co_await service_callback::call(l.custom[1],{l.custom_instance});
                wsx::fail(e_out_of_memory);
            }
            st.listeners.emplace(handle,std::move(l));
            c.store_ptr(out,handle);
            co_return 0;
        }
        if(symbol=="WsFreeListener"){
            if(!st.listeners.count(h))co_return 0;
            if(listener_of(st,h).binding==wsch::custom){
                const auto instance=listener_of(st,h).custom_instance,free_callback=listener_of(st,h).custom[1];
                st.listeners.erase(h);st.garbage.push_back(h);
                (void)co_await service_callback::call(free_callback,{instance});
                co_return 0;
            }
            co_await release_listener(c,h);
            if(const auto found=st.listeners.find(h);found!=st.listeners.end()){st.listeners.erase(found);st.garbage.push_back(h);}
            co_return 0;
        }
        auto& l0=listener_of(st,h);
        const bool custom_binding=l0.binding==wsch::custom;
        if(symbol=="WsGetListenerProperty" || symbol=="WsSetListenerProperty"){
            // (listener, id, value, valueSize, error)
            const auto id=d(1);const auto value=p(2);const auto size=d(3);
            const bool set=symbol=="WsSetListenerProperty";
            if(!value)wsx::fail(e_invalid_argument);
            if(custom_binding && id!=2 && id!=4 && id!=5 && id!=15){
                const auto& l=listener_of(st,h);
                check(static_cast<std::uint32_t>(co_await service_callback::call(l.custom[set?7:6],{l.custom_instance,id,value,size,c.error})));
                co_return 0;
            }
            auto& l=listener_of(st,h);
            if(set){
                // 建立後只有逾時可以變更
                if(id!=6 && id!=10)wsx::fail(e_invalid_argument);
                if(size!=4)wsx::fail(e_invalid_argument);
                (id==6?l.connect_timeout:l.close_timeout)=G.u32(value);
                co_return 0;
            }
            c.ops.memory.check(GuestAddress{value},size,Access::Write);
            const auto put32=[&](std::uint32_t v){if(size!=4)wsx::fail(e_invalid_argument);c.ops.memory.store(GuestAddress{value},32,v);};
            switch(id){
            case 0:put32(l.backlog);break;case 1:put32(l.ip_version);break;case 2:put32(l.state);break;case 3:put32(l.callback_model);break;
            case 4:put32(l.type);break;case 5:put32(l.binding);break;case 6:put32(l.connect_timeout);break;
            case 7:put32(l.is_multicast?1U:0U);break;case 9:put32(l.multicast_loopback?1U:0U);break;case 10:put32(l.close_timeout);break;
            case 11:put32(l.to_matching);break;case 12:put32(l.url_matching);break;
            case 15:if(!custom_binding)wsx::fail(e_invalid_operation);if(size!=u)wsx::fail(e_invalid_argument);c.store_ptr(value,l.custom_instance);break;
            default:wsx::fail(e_invalid_argument);
            }
            co_return 0;
        }
        if(symbol=="WsCreateChannelForListener"){
            // (listener, const WS_CHANNEL_PROPERTY*, count, WS_CHANNEL**, error)
            const auto list=p(1);const auto count=d(2);const auto out=p(3);
            if(!out || count>64 || (count && !list))wsx::fail(e_invalid_argument);
            c.ops.memory.check(GuestAddress{out},u,Access::Write);
            State::Channel ch;ch.type=l0.type;ch.binding=l0.binding;ch.server=true;ch.listener=h;
            if(custom_binding){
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
                const auto& l=listener_of(st,h);
                check(static_cast<std::uint32_t>(co_await service_callback::call(l.custom[8],{l.custom_instance,parameters,parameters_size,instance,c.error})));
                ch.custom_instance=G.ptr(instance);
            }else{
                const bool http_binding=ch.binding==wsch::http;
                ch.encoding=http_binding || ch.binding==wsch::udp?5U:1U;
                std::array<bool,3> explicit_versions{};
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=list+std::uint64_t{i}*3*u;
                    apply_channel_property(G,ch,G.u32(at),G.ptr(at+u),G.u32(at+2*u),explicit_versions);
                }
                if(!explicit_versions[1])ch.envelope=http_binding && ch.encoding==8?3U:2U;
                if(!explicit_versions[2])ch.addressing=http_binding && ch.encoding==8?3U:2U;
                if(ch.encoding>=2 && ch.encoding<=4)wsx::fail(e_not_supported); // MTOM
                if(ch.encoding==8 && (!http_binding || ch.envelope!=3))wsx::fail(e_invalid_argument);
                if(ch.encoding==1 && http_binding)wsx::fail(e_invalid_argument);
                if(ch.binding==wsch::udp && ch.encoding!=5)wsx::fail(e_invalid_argument);
                if((ch.envelope==3 || ch.addressing==3) && !http_binding)wsx::fail(e_invalid_argument);
                if(ch.envelope==3 && ch.addressing!=3)wsx::fail(e_invalid_argument);
            }
            const auto handle=c.ops.allocate(16);
            if(!handle){
                if(custom_binding)(void)co_await service_callback::call(ch.custom[1],{ch.custom_instance});
                wsx::fail(e_out_of_memory);
            }
            st.channels.emplace(handle,std::move(ch));
            c.store_ptr(out,handle);
            co_return 0;
        }
        if(symbol=="WsOpenListener"){
            // (listener, const WS_STRING* url, asyncContext, error)
            if(l0.state!=wsl::created)wsx::fail(e_invalid_operation);
            if(!p(1))wsx::fail(e_invalid_argument);
            auto url=G.wide(p(1));
            l0.state=wsl::opening;
            if(custom_binding){
                const auto& l=listener_of(st,h);
                const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(l.custom[3],{l.custom_instance,p(1),0,c.error}));
                auto& again=alive_listener(st,h);
                if(again.state!=wsl::opening)wsx::fail(wsch::operation_aborted); // 開啟期間被中止
                if(static_cast<std::int32_t>(hr)<0){again.state=wsl::faulted;wsx::fail(hr);}
                again.url=std::move(url);again.state=wsl::open;
                co_return 0;
            }
            const auto parsed=parse_endpoint(url);
            const auto binding=l0.binding;
            const bool scheme_ok=parsed && (binding==wsch::http?(parsed->scheme=="http" || parsed->scheme=="https"):
                binding==wsch::tcp?parsed->scheme=="net.tcp":binding==wsch::udp?parsed->scheme=="soap.udp" && parsed->port!=0:parsed->scheme=="net.pipe");
            if(!scheme_ok){listener_of(st,h).state=wsl::created;wsx::fail(wsch::invalid_url);}
            if(parsed->scheme=="https"){listener_of(st,h).state=wsl::created;wsx::fail(e_not_supported);}
            {auto& opening=listener_of(st,h);opening.url=std::move(url);opening.path=parsed->path;}
            std::exception_ptr failure;
            try{
                if(binding==wsch::pipe){
                    listener_of(st,h).pipe=pipe_name(*parsed);
                    const auto instance=co_await listener_pipe_instance(c,guest_wide(c,listener_of(st,h).pipe),true);
                    if(!st.listeners.count(h)){(void)co_await api(c,"kernel32.dll","CloseHandle",{instance});wsx::fail(wsch::operation_aborted);}
                    alive_listener(st,h).pending_pipe=instance;
                }
                else co_await listener_bind(c,h,*parsed,binding!=wsch::udp);
            }catch(...){failure=std::current_exception();}
            if(failure){
                // 失敗：釋放已建立的 socket／管道（協程的 catch 區塊內不能 co_await）
                bool aborted=true;
                if(st.listeners.count(h)){
                    aborted=listener_of(st,h).state!=wsl::opening; // 中止造成的傳輸錯誤回 WS_E_OPERATION_ABORTED
                    try{co_await release_listener(c,h);}catch(...){}
                    if(const auto found=st.listeners.find(h);found!=st.listeners.end() && found->second.state==wsl::opening)found->second.state=wsl::faulted;
                }
                if(aborted)wsx::fail(wsch::operation_aborted);
                std::rethrow_exception(failure);
            }
            if(alive_listener(st,h).state!=wsl::opening){
                // 開啟期間被中止（已為 FAULTED）：釋放中止之後才建立的 socket／管道
                co_await release_listener(c,h);wsx::fail(wsch::operation_aborted);
            }
            alive_listener(st,h).state=wsl::open;
            co_return 0;
        }
        if(symbol=="WsCloseListener" || symbol=="WsAbortListener"){
            // WsCloseListener(listener, asyncContext, error)：OPEN 或 FAULTED；WsAbortListener(listener, error)
            const bool abort=symbol=="WsAbortListener";
            if(!abort && l0.state!=wsl::open && l0.state!=wsl::faulted)wsx::fail(e_invalid_operation);
            const auto previous=l0.state;
            // 先改狀態再釋放：進行中的開啟與接受在被喚醒時即看到已中止／關閉，回 WS_E_OPERATION_ABORTED
            if(!abort)l0.state=wsl::closing;
            else if(previous==wsl::open || previous==wsl::opening)l0.state=wsl::faulted;
            std::uint32_t hr=0;
            if(custom_binding){
                const auto& l=listener_of(st,h);
                hr=static_cast<std::uint32_t>(co_await service_callback::call(abort?l.custom[5]:l.custom[4],
                    abort?std::vector<std::uint64_t>{l.custom_instance,c.error}:std::vector<std::uint64_t>{l.custom_instance,0,c.error}));
            }else co_await release_listener(c,h);
            auto& l=alive_listener(st,h);
            if(!abort)l.state=wsl::closed;
            else if(previous==wsl::closing)l.state=wsl::closed;
            check(hr);
            co_return 0;
        }
        if(symbol=="WsResetListener"){
            if(l0.state!=wsl::created && l0.state!=wsl::closed)wsx::fail(e_invalid_operation);
            if(custom_binding){
                const auto& l=listener_of(st,h);
                check(static_cast<std::uint32_t>(co_await service_callback::call(l.custom[2],{l.custom_instance,c.error})));
            }
            auto& l=alive_listener(st,h);l.state=wsl::created;l.url.clear();l.path.clear();l.pipe.clear();
            co_return 0;
        }
        if(symbol=="WsAcceptChannel"){
            // (listener, channel, asyncContext, error)
            const auto channel=p(1);
            if(l0.state!=wsl::open)wsx::fail(e_invalid_operation);
            {
                auto& ch=channel_of(st,channel);
                if(!ch.server || ch.listener!=h)wsx::fail(e_invalid_argument);
                if(ch.state!=wsch::created)wsx::fail(e_invalid_operation);
                ch.state=wsch::accepting;
            }
            // 每次 co_await 之後以 accepting() 確認通道未被中止、接聽器未被關閉；不符時 WS_E_OPERATION_ABORTED。單一連線的傳輸
            // 錯誤（前言前斷線、逾時、截斷）與格式不符只結束該連線，繼續等下一個。
            std::exception_ptr failure;
            try{
                const auto binding=l0.binding;
                if(binding==wsch::custom){
                    const auto& l=listener_of(st,h);const auto instance=channel_of(st,channel).custom_instance;
                    check(static_cast<std::uint32_t>(co_await service_callback::call(l.custom[9],{l.custom_instance,instance,0,c.error})));
                    if(!accepting(st,h,channel))wsx::fail(wsch::operation_aborted);
                    alive(st,channel).url=alive_listener(st,h).url;
                }else if(binding==wsch::udp){
                    // 共用接聽器的 socket
                    const auto& l=listener_of(st,h);
                    auto& ch=channel_of(st,channel);ch.socket=l.socket;ch.shared_socket=true;ch.url=l.url;
                }else{
                    SocketIo io{c,channel}; // 各連線共用同一組客體緩衝區
                    if(binding==wsch::pipe){
                        // 管道：每個接受獨占一個實例（先用預備的，沒有就新建），等候期間記在接聽器的 accepting_pipes 與通道的
                        // accept_pipe，關閉接聽器或中止通道時關閉它以喚醒 ConnectNamedPipe；連線後再預備下一個實例。
                        const auto name=guest_wide(c,alive_listener(st,h).pipe);
                        for(;;){
                            if(!accepting(st,h,channel))wsx::fail(wsch::operation_aborted);
                            std::uint64_t instance=0;
                            {auto& l=alive_listener(st,h);instance=l.pending_pipe;l.pending_pipe=0;}
                            if(!instance){
                                instance=co_await listener_pipe_instance(c,name,false);
                                if(!accepting(st,h,channel)){(void)co_await api(c,"kernel32.dll","CloseHandle",{instance});wsx::fail(wsch::operation_aborted);}
                            }
                            alive_listener(st,h).accepting_pipes.insert(instance);alive(st,channel).accept_pipe=instance;
                            const bool connected=as_int(co_await api(c,"kernel32.dll","ConnectNamedPipe",{instance,0}))!=0;
                            const auto code=connected?0U:static_cast<std::uint32_t>(co_await api(c,"kernel32.dll","GetLastError",{}));
                            // 取回所有權：已被接聽器或通道中止關閉時不再使用這個控制代碼
                            bool owned=false;
                            if(const auto l=st.listeners.find(h);l!=st.listeners.end())owned=l->second.accepting_pipes.erase(instance)>0;
                            if(const auto ch=st.channels.find(channel);ch!=st.channels.end() && ch->second.accept_pipe==instance)ch->second.accept_pipe=0;
                            if(!owned)wsx::fail(wsch::operation_aborted);
                            if(!accepting(st,h,channel)){(void)co_await api(c,"kernel32.dll","CloseHandle",{instance});wsx::fail(wsch::operation_aborted);}
                            if(!connected && code!=535){ // ERROR_PIPE_CONNECTED 視為成功
                                (void)co_await api(c,"kernel32.dll","CloseHandle",{instance});
                                if(code==232 || code==109)continue; // 用戶端在連線完成前就關閉：換新實例再等
                                if(!accepting(st,h,channel))wsx::fail(wsch::operation_aborted);
                                fault_listener(st,h);wsx::fail(pipe_hresult(code));
                            }
                            {auto& ch=alive(st,channel);ch.pipe=instance;ch.url=alive_listener(st,h).url;ch.inbound.clear();}
                            // 預備下一個實例只在沒有其他接受等候時進行：用戶端連到第一個可用的實例，若預備實例與等候中的實例並存，
                            // 連線可能落在沒有人等候的預備實例上。
                            if(accepting(st,h,channel) && !alive_listener(st,h).pending_pipe && alive_listener(st,h).accepting_pipes.empty()){
                                std::uint64_t next=0;
                                try{next=co_await listener_pipe_instance(c,name,false);}catch(const wsxml::Failure&){next=0;} // 下一個接受時再建立
                                if(next){
                                    if(const auto l=st.listeners.find(h);l!=st.listeners.end() && l->second.state==wsl::open && !l->second.pending_pipe &&
                                       l->second.accepting_pipes.empty())l->second.pending_pipe=next;
                                    else (void)co_await api(c,"kernel32.dll","CloseHandle",{next});
                                }
                            }
                            bool ok=false,connection_failed=false;
                            try{ok=co_await accept_preamble(io);}catch(const wsxml::Failure&){connection_failed=true;}
                            if(!accepting(st,h,channel))wsx::fail(wsch::operation_aborted);
                            if(ok && !connection_failed)break;
                            co_await release_transport(c,channel);
                        }
                    }else{
                        // TCP／HTTP：接受連線
                        const AcceptScratch scratch(c);
                        for(;;){
                            co_await accept_socket(c,h,channel,scratch);
                            bool ok=false,connection_failed=false;
                            try{ok=binding==wsch::tcp?co_await accept_preamble(io):co_await accept_http(io,h);}
                            catch(const wsxml::Failure&){connection_failed=true;}
                            if(!accepting(st,h,channel))wsx::fail(wsch::operation_aborted);
                            if(ok && !connection_failed)break;
                            co_await release_transport(c,channel);
                        }
                    }
                }
                if(!accepting(st,h,channel))wsx::fail(wsch::operation_aborted);
            }catch(...){failure=std::current_exception();}
            if(failure){
                // 失敗：釋放已交給通道的傳輸（catch 區塊內不能 co_await）；仍為 ACCEPTING 才改回 CREATED，中止留下的 FAULTED 保留。
                if(st.channels.count(channel)){
                    try{co_await release_transport(c,channel);}catch(...){}
                    if(const auto found=st.channels.find(channel);found!=st.channels.end() && found->second.state==wsch::accepting)
                        found->second.state=wsch::created;
                }
                std::rethrow_exception(failure);
            }
            alive(st,channel).state=wsch::open;
            co_return 0;
        }
        wsx::fail(e_invalid_operation);
    }catch(const MemoryFault&){result=e_invalid_argument;}
    catch(const wsxml::Failure& f){result=f.code;}
    co_return result;
}
