#include <mutex>
#include <cstdio>
#include <cstdlib>
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/registry_store.hpp"
#include "x64arm/security_descriptor.hpp"
#include "ansi_codepage.hpp"
#include "http_proxy_configuration.hpp"
#include "internet_connection.hpp"
#include "windows_file_url.hpp"
#include "http_time.hpp"
#include "sandbox_certificate_roots.hpp"
#include "socket_address.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <chrono>
#include <stdexcept>
#include <system_error>
#include <tuple>

namespace x64arm {
namespace {
// 診斷（X64ARM_DEBUG_HTTP=1，預設關閉）：WinINet／WinHTTP 請求完成時列出方法、網址、請求長度、錯誤碼、狀態列與回應長度及開頭，
// 用來分辨「連不上」與「伺服器回了內容但客體不接受」。只寫 stderr。
void debug_http_response(const HttpInput& input,const HttpResult& response) noexcept {
    static const bool enabled=std::getenv("X64ARM_DEBUG_HTTP")!=nullptr;
    if(!enabled)return;
    std::string head;
    for(std::size_t i=0;i<response.body.size() && i<160;++i){const auto c=response.body[i];head+=(c>=32 && c<127)?static_cast<char>(c):'.';}
    std::fprintf(stderr,"[debug_http] %s %s 請求=%zu 錯誤=%u 狀態=%u「%s」回應=%zu 開頭=%s\n",input.method.c_str(),input.url.c_str(),input.body.size(),
        response.error,response.status,response.status_line.c_str(),response.body.size(),head.c_str());
}
}
HttpState::HttpState(const HttpState& other):session_cookies(other.session_cookies),next(other.next),last_responses(other.last_responses),nearest_server(other.nearest_server){if(!other.handles.empty() || !other.connection_probes.empty() || other.cache_active)throw std::logic_error("無法複製使用中的 WinHTTP session");}
HttpState& HttpState::operator=(const HttpState& other){if(this!=&other)*this=HttpState(other);return *this;}
namespace {
struct HttpError {std::uint32_t code;};
std::uint32_t sens_link_flags(const NetworkInterface& interface){
    if(interface.status!=1 || interface.type==24 || interface.addresses.empty())return 0;
    if(interface.type==23)return 2;
    if(interface.type!=131)return 1;
    // 宿主可能預先建立僅有 IPv6 連結本機位址的 tunnel。
    const auto assigned=std::ranges::any_of(interface.addresses,[](const InterfaceAddress& address){
        const auto& bytes=address.bytes;
        return bytes.size()==16 || (bytes.size()==28 && (bytes[8]!=0xfe || (bytes[9]&0xc0)!=0x80));
    });
    return assigned?2U:0U;
}
std::array<std::uint32_t,4> sens_connection_quality(const sockaddr_storage& local){
    std::array<std::uint32_t,4> quality{16,0,0,0};
    auto address=socket_detail::address_bytes(reinterpret_cast<const sockaddr*>(&local));
    if(address.empty())return quality;
    const bool ipv6=address[0]==23;
    std::uint32_t scope=0;
    if(ipv6){
        std::memcpy(&scope,address.data()+24,sizeof(scope));
        // Darwin 的連結本機位址也可能把 scope 放在 IPv6 位址內。
        if(address[8]==0xfe && (address[9]&0xc0)==0x80){
            if(!scope)scope=(std::uint32_t{address[10]}<<8)|address[11];
            address[10]=address[11]=0;
        }
    }
    const auto ip=std::span(address).subspan(ipv6?8U:4U,ipv6?16U:4U);
    NetworkConfiguration config;
    if(!snapshot_network_configuration(config))return quality;
    for(const auto& interface:config.interfaces){
        if(scope && interface.index!=scope)continue;
        const auto matches=[&](const InterfaceAddress& candidate){
            const auto bytes=std::span(candidate.bytes);
            return bytes.size()==address.size() && bytes[0]==address[0] &&
                std::ranges::equal(bytes.subspan(ipv6?8U:4U,ip.size()),ip);
        };
        if(!std::ranges::any_of(interface.addresses,matches))continue;
        const auto flags=sens_link_flags(interface);
        if(!flags)continue;
        const auto speed=static_cast<std::uint32_t>(std::min<std::uint64_t>(interface.speed/8,UINT32_MAX));
        return {16,flags,speed,speed};
    }
    return quality;
}
std::string lower(std::string value){for(auto& c:value)if(c>='A' && c<='Z')c=static_cast<char>(c+32);return value;}
// WinINet 的 INTERNET_SCHEME 值與拆解時的預設埠（只有 ftp、gopher、http、https 有預設埠）；不認得的 scheme 為 INTERNET_SCHEME_UNKNOWN。
std::pair<std::int32_t,std::uint32_t> inet_scheme(std::string_view scheme){
    constexpr std::array<std::tuple<std::string_view,std::int32_t,std::uint32_t>,11> table{{{"ftp",1,21},{"gopher",2,70},{"http",3,80},{"https",4,443},
        {"file",5,0},{"news",6,0},{"mailto",7,0},{"socks",8,0},{"javascript",9,0},{"vbscript",10,0},{"res",11,0}}};
    for(const auto& [name,value,port]:table)if(name==scheme)return {value,port};
    return {-1,0};
}
std::string latin(std::u16string_view text){std::string result;for(auto c:text){if(c>255 || !c)throw HttpError{12153};result.push_back(static_cast<char>(c));}return result;}
std::u16string wide_latin(std::string_view text){std::u16string result;for(char c:text)result.push_back(static_cast<unsigned char>(c));return result;}
std::string url_path(std::string_view path){constexpr char digits[]="0123456789ABCDEF";std::string result;for(char c:path){auto byte=static_cast<unsigned char>(c);if(byte<=32 || byte>=127 || c=='"' || c=='<' || c=='>'){result.push_back('%');result.push_back(digits[byte>>4]);result.push_back(digits[byte&15]);}else result.push_back(c);}return result;}
bool token(std::string_view text){return !text.empty() && std::all_of(text.begin(),text.end(),[](unsigned char c){return (c>='0' && c<='9') || (c>='a' && c<='z') || (c>='A' && c<='Z') || std::string_view("!#$%&'*+-.^_`|~").find(static_cast<char>(c))!=std::string_view::npos;});}
void add_headers(HttpHeaders& headers,std::u16string_view text,std::uint32_t flags){
    if(flags&0x00ffffffU)throw HttpError{50};if(flags&~0xf1000000U)throw HttpError{87};
    const auto raw=latin(text);auto updated=headers;
    for(std::size_t begin=0;begin<raw.size();){const auto end=raw.find("\r\n",begin);auto line=raw.substr(begin,end==std::string::npos?raw.size()-begin:end-begin);begin=end==std::string::npos?raw.size():end+2;if(line.empty())continue;
        const auto colon=line.find(':');if(colon==std::string::npos || !token(line.substr(0,colon)))throw HttpError{12153};
        auto name=line.substr(0,colon),value=line.substr(colon+1);const auto first=value.find_first_not_of(" \t");value=first==std::string::npos?"":value.substr(first);
        if(value.find_first_of("\r\n")!=std::string::npos)throw HttpError{12153};
        const auto normalized=lower(name);auto existing=std::find_if(updated.begin(),updated.end(),[&](const auto& field){return lower(field.first)==normalized;});
        if((flags&0x10000000U) && existing!=updated.end())throw HttpError{12155};
        if(flags&0x80000000U){if(existing==updated.end() && !(flags&0x20000000U))throw HttpError{12150};std::erase_if(updated,[&](const auto& field){return lower(field.first)==normalized;});if(!value.empty())updated.emplace_back(std::move(name),std::move(value));}
        else if((flags&0x41000000U) && existing!=updated.end())existing->second+=((flags&0x01000000U)?"; ":", ")+value;
        else updated.emplace_back(std::move(name),std::move(value));
    }
    if(updated.size()>1024)throw HttpError{8};headers=std::move(updated);
}
}
std::span<const WindowsServiceDescriptor> http_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"wininet.dll","InternetAttemptConnect",1},
        {"wininet.dll","InternetCheckConnectionA",3},{"wininet.dll","InternetCheckConnectionW",3},
        {"sensapi.dll","IsDestinationReachableA",2},{"sensapi.dll","IsDestinationReachableW",2},{"sensapi.dll","IsNetworkAlive",1},
        {"wininet.dll","InternetGetConnectedState",2},{"wininet.dll","InternetGetConnectedStateEx",4},{"wininet.dll","InternetGetConnectedStateExA",4},{"wininet.dll","InternetGetConnectedStateExW",4},
        {"wininet.dll","CreateUrlCacheGroup",2},{"wininet.dll","DeleteUrlCacheGroup",3,1},{"wininet.dll","SetUrlCacheEntryGroup",6,4},{"wininet.dll","SetUrlCacheEntryGroupA",6,4},{"wininet.dll","SetUrlCacheEntryGroupW",6,4},
        {"wininet.dll","GetUrlCacheGroupAttributeA",6,1},{"wininet.dll","GetUrlCacheGroupAttributeW",6,1},{"wininet.dll","SetUrlCacheGroupAttributeA",5,1},{"wininet.dll","SetUrlCacheGroupAttributeW",5,1},
        {"wininet.dll","FindFirstUrlCacheGroup",6},{"wininet.dll","FindNextUrlCacheGroup",3},{"wininet.dll","FindFirstUrlCacheEntryExA",9,8},{"wininet.dll","FindFirstUrlCacheEntryExW",9,8},
        {"wininet.dll","FindNextUrlCacheEntryExA",6},{"wininet.dll","FindNextUrlCacheEntryExW",6},{"wininet.dll","IsUrlCacheEntryExpiredA",3},{"wininet.dll","IsUrlCacheEntryExpiredW",3},
        {"wininet.dll","GetUrlCacheConfigInfoA",3},{"wininet.dll","GetUrlCacheConfigInfoW",3},{"wininet.dll","SetUrlCacheConfigInfoA",2},{"wininet.dll","SetUrlCacheConfigInfoW",2},
        {"wininet.dll","FreeUrlCacheSpaceA",3},{"wininet.dll","FreeUrlCacheSpaceW",3},{"wininet.dll","CreateUrlCacheContainerA",8},{"wininet.dll","CreateUrlCacheContainerW",8},
        {"wininet.dll","DeleteUrlCacheContainerA",2},{"wininet.dll","DeleteUrlCacheContainerW",2},{"wininet.dll","FindFirstUrlCacheContainerA",4},{"wininet.dll","FindFirstUrlCacheContainerW",4},
        {"wininet.dll","FindNextUrlCacheContainerA",3},{"wininet.dll","FindNextUrlCacheContainerW",3},{"wininet.dll","IncrementUrlCacheHeaderData",2},
        {"wininet.dll","CreateUrlCacheEntryA",5},{"wininet.dll","CreateUrlCacheEntryW",5},{"wininet.dll","CommitUrlCacheEntryA",9,12},{"wininet.dll","CommitUrlCacheEntryW",9,12},{"wininet.dll","GetUrlCacheEntryInfoA",3},{"wininet.dll","GetUrlCacheEntryInfoW",3},{"wininet.dll","GetUrlCacheEntryInfoExA",7},{"wininet.dll","GetUrlCacheEntryInfoExW",7},{"wininet.dll","RetrieveUrlCacheEntryFileA",4},{"wininet.dll","RetrieveUrlCacheEntryFileW",4},{"wininet.dll","UnlockUrlCacheEntryFileA",2},{"wininet.dll","UnlockUrlCacheEntryFileW",2},{"wininet.dll","DeleteUrlCacheEntryA",1},{"wininet.dll","DeleteUrlCacheEntryW",1},{"wininet.dll","SetUrlCacheEntryInfoA",3},{"wininet.dll","SetUrlCacheEntryInfoW",3},{"wininet.dll","RetrieveUrlCacheEntryStreamA",5},{"wininet.dll","RetrieveUrlCacheEntryStreamW",5},{"wininet.dll","FindFirstUrlCacheEntryA",3},{"wininet.dll","FindFirstUrlCacheEntryW",3},{"wininet.dll","FindNextUrlCacheEntryA",3},{"wininet.dll","FindNextUrlCacheEntryW",3},{"wininet.dll","UnlockUrlCacheEntryFile",2},{"wininet.dll","ReadUrlCacheEntryStream",5},{"wininet.dll","ReadUrlCacheEntryStreamEx",4,2},{"wininet.dll","UnlockUrlCacheEntryStream",2},{"wininet.dll","FindCloseUrlCache",1},
        {"wininet.dll","InternetOpenA",5},{"wininet.dll","InternetOpenW",5},{"wininet.dll","InternetOpenUrlA",6},{"wininet.dll","InternetOpenUrlW",6},
        {"wininet.dll","InternetConnectA",8},{"wininet.dll","InternetConnectW",8},{"wininet.dll","HttpOpenRequestA",8},{"wininet.dll","HttpOpenRequestW",8},
        {"wininet.dll","HttpSendRequestA",5},{"wininet.dll","HttpSendRequestW",5},{"wininet.dll","HttpSendRequestExA",5},{"wininet.dll","HttpSendRequestExW",5},
        {"wininet.dll","HttpEndRequestA",4},{"wininet.dll","HttpEndRequestW",4},{"wininet.dll","InternetWriteFile",4},{"wininet.dll","InternetCrackUrlA",4},{"wininet.dll","InternetCrackUrlW",4},
        {"wininet.dll","HttpAddRequestHeadersA",4},{"wininet.dll","HttpAddRequestHeadersW",4},
        {"wininet.dll","InternetSetOptionA",4},{"wininet.dll","InternetSetOptionW",4},{"wininet.dll","InternetQueryOptionA",4},{"wininet.dll","InternetQueryOptionW",4},
        {"wininet.dll","InternetSetOptionExA",5},{"wininet.dll","InternetSetOptionExW",5},
        {"wininet.dll","InternetSetStatusCallback",2},{"wininet.dll","InternetSetStatusCallbackA",2},{"wininet.dll","InternetSetStatusCallbackW",2},
        {"wininet.dll","InternetSetFilePointer",5},{"wininet.dll","InternetGetLastResponseInfoA",3},{"wininet.dll","InternetGetLastResponseInfoW",3},
        {"wininet.dll","InternetReadFile",4},{"wininet.dll","InternetReadFileExA",4,0,0,4},{"wininet.dll","InternetReadFileExW",4,0,0,4},
        {"wininet.dll","InternetQueryDataAvailable",4},{"wininet.dll","HttpQueryInfoA",5},{"wininet.dll","HttpQueryInfoW",5},{"wininet.dll","InternetCloseHandle",1},
        {"winhttp.dll","WinHttpOpen",5},{"winhttp.dll","WinHttpConnect",4},{"winhttp.dll","WinHttpOpenRequest",7},
        {"winhttp.dll","WinHttpSetTimeouts",5},{"winhttp.dll","WinHttpAddRequestHeaders",4},{"winhttp.dll","WinHttpSendRequest",7},
        {"winhttp.dll","WinHttpSetOption",4},{"winhttp.dll","WinHttpQueryOption",4},
        {"winhttp.dll","WinHttpSetCredentials",6},{"winhttp.dll","WinHttpQueryAuthSchemes",4},
        {"winhttp.dll","WinHttpWriteData",4},{"winhttp.dll","WinHttpReceiveResponse",2},{"winhttp.dll","WinHttpReadData",4},
        {"winhttp.dll","WinHttpQueryDataAvailable",2},{"winhttp.dll","WinHttpQueryHeaders",6},{"winhttp.dll","WinHttpCloseHandle",1},
        {"winhttp.dll","WinHttpCrackUrl",4},{"winhttp.dll","WinHttpGetProxyForUrl",4},{"winhttp.dll","WinHttpDetectAutoProxyConfigUrl",2},
        {"winhttp.dll","WinHttpCreateProxyResolver",2},{"winhttp.dll","WinHttpGetProxyForUrlEx",4},
        {"winhttp.dll","WinHttpGetProxyResult",2},{"winhttp.dll","WinHttpFreeProxyResult",1},
        {"winhttp.dll","WinHttpGetProxyForUrlEx2",6,0,0,0x8},
        {"winhttp.dll","WinHttpGetProxyResultEx",2},{"winhttp.dll","WinHttpFreeProxyResultEx",1},
        {"winhttp.dll","WinHttpResetAutoProxy",2,0,0,2},
        {"winhttp.dll","WinHttpSetStatusCallback",4},{"winhttp.dll","WinHttpCheckPlatform",0},
        {"winhttp.dll","WinHttpWebSocketCompleteUpgrade",2},{"winhttp.dll","WinHttpWebSocketSend",4},{"winhttp.dll","WinHttpWebSocketReceive",5},
        {"winhttp.dll","WinHttpWebSocketShutdown",4},{"winhttp.dll","WinHttpWebSocketClose",4},{"winhttp.dll","WinHttpWebSocketQueryCloseStatus",5}
    };return table;
}
namespace {
std::uint64_t websocket_clock(){return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
template<typename Task>
void harvest_http_io(const std::shared_ptr<Task>& task,process_io::Counters& accounted){
    if(!task)return;const auto snapshot=task->io_counters();process_io::Counters delta;
    for(unsigned i=0;i<6;++i)delta.values[i]=snapshot.values[i]-accounted.values[i];
    process_io::record(delta);accounted=snapshot;
}
}
void WindowsServices::account_http_io(HttpHandle& request){harvest_http_io(request.pending,request.io_accounted);harvest_http_io(request.websocket,request.websocket_io_accounted);}
void WindowsServices::cancel_http_connection_probe(std::uint64_t thread){
    const auto found=runtime_.http.connection_probes.find(thread);if(found==runtime_.http.connection_probes.end())return;
    const auto handle=found->second;runtime_.http.connection_probes.erase(found);const auto entry=runtime_.http.handles.find(handle);if(entry==runtime_.http.handles.end())return;
    if(entry->second.pending){auto task=entry->second.pending;task->cancel();account_http_io(entry->second);
        if(!task->done())canceled_http_io_.push_back({task,entry->second.io_accounted});else account_http_io(entry->second);
    }runtime_.http.handles.erase(entry);
}
void WindowsServices::poll_http_io(){
    for(auto& [id,request]:runtime_.http.handles){(void)id;account_http_io(request);}
    for(auto it=canceled_http_io_.begin();it!=canceled_http_io_.end();){
        // done acquire 之後再取最後快照，涵蓋取消與完成之間已實際傳輸的資料。
        const bool done=it->task->done();harvest_http_io(it->task,it->accounted);
        if(done)it=canceled_http_io_.erase(it);else ++it;
    }
}
bool WindowsServices::http_ready(std::uint64_t handle) const {
    if(const auto found=autoproxy_.find(handle);found!=autoproxy_.end())return (found->second.session && !runtime_.http.handles.contains(found->second.session)) || found->second.task->done();
    const auto found=runtime_.http.handles.find(handle);return found==runtime_.http.handles.end() || !found->second.pending || found->second.pending->done();
}
// WebSocket 等待：{handle, 種類, 送出序號, 期限}。1 收到資料／close／錯誤；2 送出、4 shutdown 寫入序號；3 關閉需收到 close 且自己的 close 已寫出。
bool WindowsServices::http_ready(const std::vector<std::uint64_t>& wait) const {
    if(wait.size()<4)return http_ready(wait.at(0));
    const auto found=runtime_.http.handles.find(wait[0]);if(found==runtime_.http.handles.end() || !found->second.websocket)return true;
    const auto& socket=*found->second.websocket;if(wait[3]!=UINT64_MAX && websocket_clock()>=wait[3])return true;
    if(wait[1]==1)return socket.readable();
    if(socket.error())return true;
    if(wait[1]==3){std::uint16_t status=0;std::vector<std::uint8_t> reason;return socket.close_status(status,reason) && socket.written()>=wait[2];}
    return socket.written()>=wait[2];
}
bool WindowsServices::http_waiting() const {
    return std::any_of(threads_.items.begin(),threads_.items.end(),[](const auto& item){return item.second.status==ThreadStatus::Waiting && item.second.wait.kind==ThreadWaitKind::Http;});
}
std::optional<std::uint32_t> WindowsServices::invoke_http(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.symbol.starts_with("WinHttpGetProxyForUrl") || service.symbol.starts_with("WinHttpGetProxyResult") ||
       service.symbol.starts_with("WinHttpFreeProxyResult") || service.symbol=="WinHttpDetectAutoProxyConfigUrl" ||
       service.symbol=="WinHttpCreateProxyResolver" || service.symbol=="WinHttpSetStatusCallback" ||
       service.symbol=="WinHttpResetAutoProxy")
        return invoke_autoproxy(state,memory,service);
    // WinHttpCheckPlatform：回報目前平台是否支援 WinHTTP。本引擎提供完整的 WinHTTP 家族，固定為支援（TRUE），不改 last error。
    if(service.symbol=="WinHttpCheckPlatform"){const WindowsCall call(state,memory,service);call.return_to(state,1);return std::nullopt;}
    if(service.symbol.find("UrlCache")!=std::string_view::npos)return invoke_url_cache(state,memory,service);
    const WindowsCall arg(state,memory,service);const bool inet=service.family=="wininet.dll",ansi=inet && (service.symbol.ends_with('A') || service.symbol=="InternetGetConnectedStateEx");
    const bool extended_read=inet && service.symbol.starts_with("InternetReadFileEx");
    std::string_view symbol=service.symbol;
    if(inet){
        if(symbol.starts_with("InternetOpenUrl"))symbol="InternetOpenUrl";
        else if(symbol.starts_with("InternetOpen"))symbol="WinHttpOpen";
        else if(symbol.starts_with("InternetConnect"))symbol="WinHttpConnect";
        else if(symbol.starts_with("HttpOpenRequest"))symbol="WinHttpOpenRequest";
        else if(symbol.starts_with("HttpSendRequestEx"))symbol="HttpSendRequestEx";
        else if(symbol.starts_with("HttpSendRequest"))symbol="HttpSendRequest";
        else if(symbol.starts_with("HttpEndRequest"))symbol="HttpEndRequest";
        else if(symbol.starts_with("HttpAddRequestHeaders"))symbol="WinHttpAddRequestHeaders";
        else if(symbol.starts_with("InternetSetOption"))symbol="InternetSetOption";
        else if(symbol.starts_with("InternetQueryOption"))symbol="InternetQueryOption";
        else if(symbol.starts_with("InternetCrackUrl"))symbol="WinHttpCrackUrl";
        else if(symbol.starts_with("HttpQueryInfo"))symbol="WinHttpQueryHeaders";
        else if(symbol=="InternetCloseHandle")symbol="WinHttpCloseHandle";
        else if(symbol=="InternetReadFile" || extended_read)symbol="WinHttpReadData";
        else if(symbol=="InternetQueryDataAvailable")symbol="WinHttpQueryDataAvailable";
    }
    const auto d=[&](unsigned n){return static_cast<std::uint32_t>(arg(n));};const unsigned unit=x86_?4:8;const std::uint8_t pointer_bits=x86_?32:64;std::uint64_t result=0;bool completed=false;
    auto& handles=runtime_.http.handles;
    const auto text=[&](std::uint64_t address,std::uint32_t length=UINT32_MAX){
        if(!address){if(length && length!=UINT32_MAX)throw HttpError{87};return std::u16string{};}
        if(ansi){std::string value;if(length==UINT32_MAX)value=read_ansi(memory,address,65536);else {if(length>65536)throw HttpError{87};value.resize(length);memory.read(GuestAddress{address},{reinterpret_cast<std::uint8_t*>(value.data()),value.size()});}return wide_latin(value);}
        if(length==UINT32_MAX)return read_utf16(memory,GuestAddress{address},65536);if(length>65536)throw HttpError{87};
        std::u16string value;value.reserve(length);for(unsigned i=0;i<length;++i)value.push_back(static_cast<char16_t>(memory.load(GuestAddress{address+i*2},16)));return value;
    };
    const auto insert=[&](HttpHandle object){
        if(handles.size()>=4096)throw HttpError{8};
        if(object.parent){const auto& parent=handles.at(object.parent);object.callback=parent.callback;object.callback_flags=parent.callback_flags;}
        const auto handle=runtime_.http.next++;auto& inserted=handles.emplace(handle,std::move(object)).first->second;
        if(inserted.inet && inserted.parent){std::vector<std::uint8_t> bytes(unit);for(unsigned i=0;i<unit;++i)bytes[i]=static_cast<std::uint8_t>(handle>>(i*8));queue_http_callback(state,memory,handle,60,bytes,inserted.context);}
        return handle;
    };
    const auto notify=[&](HttpHandle& request,std::uint32_t status,std::uint32_t count){
        if(!request.inet || !request.callback || !request.context)return;
        const auto found=std::find_if(handles.begin(),handles.end(),[&](auto& item){return &item.second==&request;});if(found==handles.end())return;
        std::array<std::uint8_t,4> bytes{};for(unsigned i=0;i<4;++i)bytes[i]=static_cast<std::uint8_t>(count>>(i*8));
        queue_http_callback(state,memory,found->first,status,(status==31 || status==41)?std::span<const std::uint8_t>(bytes):std::span<const std::uint8_t>{},request.context);
    };
    const auto start=[&](HttpHandle& request){
        request.io_accounted={};
        if(!runtime_.network.external_io)throw HostCallFault("比較模式不允許 WinHTTP 外部 I/O");
        if(request.inet){request.pending=read_http_cache(request);if(request.pending){request.cache_hit=true;return;}if(request.cache_flags&0x01000000U)throw HttpError{2};}
        request.cache_hit=false;notify(request,30,0);auto input=request.input;if(request.inet && !(request.cache_flags&0x00080000U))add_http_cookies(input);
        if(assign_sandbox_certificate_roots(filesystem_,input.certificate_roots,input.url.starts_with("https:")))throw HttpError{12175};
        request.pending=start_native_http(std::move(input));if(!request.pending)throw HttpError{50};
    };
    const auto remember_server=[&](HttpHandle& request){
        if(request.inet){
            runtime_.http.last_responses[threads_.current]={request.response.error,request.response.error?request.response.status_line:std::string{}};
            notify(request,31,static_cast<std::uint32_t>(request.input.body.size()));notify(request,40,0);notify(request,41,static_cast<std::uint32_t>(request.response.body.size()));
        }
        if(request.inet && request.received && !request.response.error){const auto host=internet_connection::url_host(request.response.effective_url.empty()?request.input.url:request.response.effective_url);if(host)runtime_.http.nearest_server=*host;}
    };
    if(symbol.starts_with("WinHttpWebSocket")){
        // WinHTTP WebSocket（同步模式）：CompleteUpgrade 回傳 handle、失敗時設定 LastError；其餘函式直接回傳 DWORD 錯誤碼、不改 LastError。
        // 阻塞的收送與關閉以 {handle, 種類, 序號, 期限} 停駐，重新進入時沿用同一筆操作，不重送訊框。
        const bool completing=symbol=="WinHttpWebSocketCompleteUpgrade";std::uint32_t code=0;
        const auto deadline=[](std::int64_t milliseconds){return milliseconds>0?websocket_clock()+static_cast<std::uint64_t>(milliseconds)*1000000ULL:UINT64_MAX;};
        const auto park=[&](std::uint64_t handle,const std::array<std::uint64_t,3>& operation){
            auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::Http;
            thread.wait.handles={handle,operation[0],operation[1],operation[2]};threads_.yield=true;notify_concurrency_changed();};
        // 送出端可用的關閉狀態：1005 表示不帶狀態碼（原因須為空），1004／1006／1015 只能由本機產生。
        const auto close_payload=[&](std::uint16_t status,std::uint64_t reason,std::uint32_t length){
            if(length>123 || (length && !reason))throw HttpError{87};
            const bool valid=status==1005?length==0:((status>=1000 && status<=1003) || (status>=1007 && status<=1011) || (status>=3000 && status<=4999));
            if(!valid)throw HttpError{87};std::vector<std::uint8_t> bytes(length);if(length)memory.read(GuestAddress{reason},bytes);return bytes;};
        try{
            const auto found=handles.find(arg(0));
            if(found==handles.end() || found->second.kind==HttpHandle::Kind::Probe){
                const auto canceled=runtime_.http.canceled_websocket_operations.find(threads_.current);
                if(!completing && canceled!=runtime_.http.canceled_websocket_operations.end() && canceled->second==arg(0)){runtime_.http.canceled_websocket_operations.erase(canceled);throw HttpError{12017};}
                throw HttpError{6};
            }
            auto& object=found->second;
            if(completing){
                if(object.kind!=HttpHandle::Kind::Request)throw HttpError{12018};
                if(!object.input.websocket || !object.received || object.upgraded)throw HttpError{12019};
                // 伺服器沒有以 101 接受升級（或 Sec-WebSocket-Accept 不符已在接收回應時拒絕）。
                if(!object.websocket)throw HttpError{12152};if(handles.size()>=4096)throw HttpError{8};
                HttpHandle socket;socket.kind=HttpHandle::Kind::WebSocket;socket.callback=object.callback;socket.callback_flags=object.callback_flags;socket.context=arg(1);
                socket.host=object.host;socket.path=object.path;socket.port=object.port;socket.secure=object.secure;socket.input=object.input;socket.input.body.clear();
                socket.websocket=std::move(object.websocket);socket.websocket_io_accounted=object.websocket_io_accounted;object.upgraded=true;
                const auto handle=runtime_.http.next++;handles.emplace(handle,std::move(socket));arg.return_to(state,handle);return std::nullopt;
            }
            if(object.kind!=HttpHandle::Kind::WebSocket)throw HttpError{12018};
            auto& socket=*object.websocket;const auto thread=threads_.current;auto operation=object.websocket_operations.find(thread);
            const auto busy=[&](std::initializer_list<std::uint64_t> kinds){return std::any_of(object.websocket_operations.begin(),object.websocket_operations.end(),[&](const auto& item){
                return item.first!=thread && std::find(kinds.begin(),kinds.end(),item.second[0])!=kinds.end();});};
            const auto finish=[&]{object.websocket_operations.erase(thread);};
            if(symbol=="WinHttpWebSocketQueryCloseStatus"){
                if(!arg(1) || !arg(4) || (d(3) && !arg(2)))throw HttpError{87};
                std::uint16_t status=0;std::vector<std::uint8_t> reason;if(!socket.close_status(status,reason))throw HttpError{4317};
                memory.store(GuestAddress{arg(1)},16,status);memory.store(GuestAddress{arg(4)},32,reason.size());
                if(d(3)<reason.size())throw HttpError{122};if(!reason.empty())memory.write(GuestAddress{arg(2)},reason);
            }else if(symbol=="WinHttpWebSocketReceive"){
                if(operation==object.websocket_operations.end()){
                    if(!arg(1) || !d(2) || !arg(3) || !arg(4))throw HttpError{87};
                    if(object.closed || object.close_delivered || busy({1}))throw HttpError{4317};
                    operation=object.websocket_operations.emplace(thread,std::array<std::uint64_t,3>{1,0,deadline(object.input.timeouts[3])}).first;
                }
                if(socket.readable()){
                    finish();memory.check(GuestAddress{arg(1)},d(2),Access::Write);memory.check(GuestAddress{arg(3)},4,Access::Write);memory.check(GuestAddress{arg(4)},4,Access::Write);
                    std::vector<std::uint8_t> data;std::uint32_t type=0;if(const auto error=socket.receive(d(2),data,type))throw HttpError{error};
                    if(!data.empty())memory.write(GuestAddress{arg(1)},data);memory.store(GuestAddress{arg(3)},32,data.size());memory.store(GuestAddress{arg(4)},32,type);
                    if(type==4)object.close_delivered=true;
                }else if(websocket_clock()>=operation->second[2]){finish();throw HttpError{12002};}
                else {park(arg(0),operation->second);return std::nullopt;}
            }else{
                const bool send=symbol=="WinHttpWebSocketSend",shutdown=symbol=="WinHttpWebSocketShutdown",close=symbol=="WinHttpWebSocketClose";
                if(!send && !shutdown && !close)throw HttpError{50};
                if(operation==object.websocket_operations.end()){
                    if(object.closed)throw HttpError{4317};
                    std::array<std::uint64_t,3> pending{};
                    if(send){
                        if(d(1)>3 || (d(3) && !arg(2)))throw HttpError{87};if(d(3)>64*1024*1024)throw HttpError{8};if(busy({2,4}))throw HttpError{4317};
                        std::vector<std::uint8_t> payload(d(3));if(d(3))memory.read(GuestAddress{arg(2)},payload);
                        const auto [error,ticket]=socket.send(d(1),payload);if(error)throw HttpError{error};pending={2,ticket,deadline(object.input.timeouts[2])};
                    }else{
                        const auto payload=close_payload(static_cast<std::uint16_t>(d(1)),arg(2),d(3));
                        if(shutdown){
                            if(busy({2,4}) || socket.close_sent())throw HttpError{4317};
                            const auto [error,ticket]=socket.send_close(static_cast<std::uint16_t>(d(1)),payload);if(error)throw HttpError{error};pending={4,ticket,deadline(object.input.timeouts[2])};
                        }else{
                            if(busy({3}))throw HttpError{4317};std::uint64_t ticket=0;
                            if(!socket.close_sent()){const auto [error,sent]=socket.send_close(static_cast<std::uint16_t>(d(1)),payload);if(error)throw HttpError{error};ticket=sent;}
                            // 關閉時丟棄未讀資料，只等伺服器的 close；等待上限為 WINHTTP_OPTION_WEB_SOCKET_CLOSE_TIMEOUT（秒）。
                            socket.discard_data();pending={3,ticket,deadline(static_cast<std::int64_t>(object.input.websocket_close_timeout)*1000)};
                        }
                    }
                    operation=object.websocket_operations.emplace(thread,pending).first;
                }
                const auto& [kind,ticket,limit]=operation->second;std::uint16_t status=0;std::vector<std::uint8_t> reason;
                const bool done=kind==3?(socket.close_status(status,reason) && socket.written()>=ticket):socket.written()>=ticket;
                if(done){finish();if(close){object.closed=true;socket.cancel();}}
                else if(const auto error=socket.error()){finish();if(close){object.closed=true;socket.cancel();}throw HttpError{error};}
                else if(websocket_clock()>=limit){finish();if(close){object.closed=true;socket.cancel();}throw HttpError{12002};}
                else {park(arg(0),operation->second);return std::nullopt;}
            }
        }catch(const HttpError& error){code=error.code;}catch(const MemoryFault&){code=998;}catch(const std::bad_alloc&){code=8;}
        if(completing){last_error_=code;arg.return_to(state,0);}else arg.return_to(state,code);
        return std::nullopt;
    }
    try {
        if(extended_read && (!arg(1) || memory.load(GuestAddress{arg(1)},32)!=(x86_?40U:56U)))throw HttpError{87};
        if(service.symbol=="InternetQueryDataAvailable" && (d(2) || arg(3)))throw HttpError{87};
        if(service.symbol=="InternetReadFile" || service.symbol=="InternetWriteFile"){if(!arg(3))throw HttpError{87};memory.store(GuestAddress{arg(3)},32,0);}
        if(symbol.starts_with("InternetGetLastResponseInfo")){
            if(!arg(0) || !arg(2))throw HttpError{87};
            memory.check(GuestAddress{arg(0)},4,Access::Write);memory.check(GuestAddress{arg(2)},4,Access::Write);
            const auto capacity=memory.load(GuestAddress{arg(2)},32);const auto found=runtime_.http.last_responses.find(threads_.current);
            const auto code=found==runtime_.http.last_responses.end()?0U:found->second.first;
            const auto message=found==runtime_.http.last_responses.end()?std::string{}:found->second.second;
            const auto chars=ansi?message.size():wide_latin(message).size();memory.store(GuestAddress{arg(0)},32,code);
            if(!arg(1) || capacity<=chars){memory.store(GuestAddress{arg(2)},32,chars+1);throw HttpError{122};}
            if(ansi){std::vector<std::uint8_t> bytes(message.begin(),message.end());bytes.push_back(0);memory.write(GuestAddress{arg(1)},bytes);}
            else memory.write(GuestAddress{arg(1)},utf16_bytes(wide_latin(message)));
            memory.store(GuestAddress{arg(2)},32,chars);result=1;
        }else if(symbol=="InternetAttemptConnect" || symbol.starts_with("InternetGetConnectedState")){
            // 依宿主網路設定：有已啟用、非回送且有預設閘道的介面即為 LAN 連線（一般 PC 回報 LAN｜RAS_INSTALLED）；否則 OFFLINE。
            const bool attempt=symbol=="InternetAttemptConnect",extended=symbol.starts_with("InternetGetConnectedStateEx");
            // InternetAttemptConnect 直接回傳 DWORD 錯誤碼；不套用 BOOL／LastError 契約。
            if(attempt && d(0)){arg.return_to(state,87);return std::nullopt;}
            if(!attempt && (!arg(0) || d(extended?3:1)))throw HttpError{87};
            // 宿主網路設定的列舉每次約 2 ms；連線狀態很少變動，結果保留 2 秒。Persona 5 Royal 每幀查詢一次（原本每幀多 2.4 ms 全停）。
            // X64ARM_WININET_CONNECTED_CACHE_MS=<毫秒> 調整，0 每次重新列舉。
            static const std::uint64_t cache_ns=[] {const auto* text=std::getenv("X64ARM_WININET_CONNECTED_CACHE_MS");return (text && *text?std::strtoull(text,nullptr,10):UINT64_C(2000))*UINT64_C(1000000);}();
            static std::mutex cache_mutex;static std::uint64_t cached_at=0;static bool cached_online=false,cached_valid=false;
            bool online=false;
            if(runtime_.network.external_io){
                const auto now=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
                const std::lock_guard lock(cache_mutex);
                if(!cached_valid || !cache_ns || now-cached_at>=cache_ns){
                    NetworkConfiguration config;cached_online=snapshot_network_configuration(config) &&
                        std::any_of(config.interfaces.begin(),config.interfaces.end(),[](const auto& item){return item.status==1 && item.type!=24 && !item.gateways.empty();});
                    cached_at=now;cached_valid=true;
                }
                online=cached_online;
            }
            if(attempt){arg.return_to(state,online?0U:2250U);return std::nullopt;}
            memory.check(GuestAddress{arg(0)},4,Access::Write);memory.store(GuestAddress{arg(0)},32,online?0x12U:0x20U);
            if(extended && arg(1) && d(2)){
                const std::u16string name=online?u"LAN Connection":u"";const auto count=std::min<std::size_t>(name.size(),d(2)-1);
                if(ansi){std::vector<std::uint8_t> bytes(name.begin(),name.begin()+static_cast<std::ptrdiff_t>(count));bytes.push_back(0);memory.write(GuestAddress{arg(1)},bytes);}
                else memory.write(GuestAddress{arg(1)},utf16_bytes(name.substr(0,count)));
            }
            result=online?1:0;
        }else if(symbol=="IsNetworkAlive"){
            if(!arg(0))throw HttpError{87};
            memory.check(GuestAddress{arg(0)},4,Access::Write);
            std::uint32_t flags=0;
            if(runtime_.network.external_io){
                NetworkConfiguration config;
                if(!snapshot_network_configuration(config))throw HttpError{31};
                for(const auto& interface:config.interfaces)flags|=sens_link_flags(interface);
            }
            memory.store(GuestAddress{arg(0)},32,flags);
            last_error_=0;
            result=flags!=0;
        }else if(symbol.starts_with("InternetCheckConnection") || symbol.starts_with("IsDestinationReachable")){
            const bool sens=service.family=="sensapi.dll";
            const auto quality=sens?arg(1):0;
            const auto check_quality=[&]{
                if(!quality)return;
                if(memory.load(GuestAddress{quality},32)<16)throw HttpError{87};
                memory.check(GuestAddress{quality},16,Access::Write);
            };
            if(!sens && (d(2) || (d(1)&~1U)))throw HttpError{87};
            if(!runtime_.network.external_io)throw HttpError{2250};
            auto pending=runtime_.http.connection_probes.find(threads_.current);std::uint64_t id=0;
            if(pending==runtime_.http.connection_probes.end()){
                std::string host=runtime_.http.nearest_server;
                if(sens){
                    if(!arg(0))throw HttpError{87};
                    check_quality();
                    std::string destination;
                    try{
                        destination=symbol.ends_with('A')?ansi_to_utf8(read_ansi(memory,arg(0),32768)):
                            utf16_to_utf8(read_utf16(memory,GuestAddress{arg(0)},32768));
                    }catch(const std::invalid_argument&){throw HttpError{87};}
                    const auto extracted=internet_connection::destination_host(destination);
                    if(!extracted)throw HttpError{87};
                    host=*extracted;
                }else if(arg(0)){const auto url=ansi?read_ansi(memory,arg(0),65536):utf16_to_utf8(text(arg(0)));const auto extracted=internet_connection::url_host(url);if(!extracted)throw HttpError{12005};host=*extracted;}
                if(host.empty())throw HttpError{2250};
                if(handles.size()>=4096)throw HttpError{8};
                HttpHandle request;request.kind=HttpHandle::Kind::Probe;request.inet=!sens;request.host=host;
                try{request.pending=std::make_shared<internet_connection::Probe>(std::move(host),quality!=0);}catch(const std::system_error&){throw HttpError{8};}
                id=insert(std::move(request));try{runtime_.http.connection_probes.emplace(threads_.current,id);}catch(...){handles.erase(id);throw;}
            }else id=pending->second;
            const auto entry=handles.find(id);if(entry==handles.end()){runtime_.http.connection_probes.erase(threads_.current);throw HttpError{6};}auto& request=entry->second;
            if(!request.pending->done()){auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::Http;thread.wait.handles={id};threads_.yield=true;notify_concurrency_changed();return std::nullopt;}
            const auto response=request.pending->take();
            const auto local=quality && !response.error?static_cast<const internet_connection::Probe&>(*request.pending).local_address():sockaddr_storage{};
            account_http_io(request);
            if(!sens && !response.error)runtime_.http.nearest_server=std::move(request.host);
            runtime_.http.connection_probes.erase(threads_.current);handles.erase(id);
            if(response.error)throw HttpError{sens && response.error==2250?1232U:response.error};
            if(sens){
                check_quality();
                if(quality){
                    const auto info=sens_connection_quality(local);
                    memory.write(GuestAddress{quality},{reinterpret_cast<const std::uint8_t*>(info.data()),sizeof(info)});
                }
                last_error_=0;
            }
            result=1;
        }else if(symbol=="WinHttpCrackUrl"){
            // WinHTTP 只接受 http／https 的階層式網址。WinINet 依 INTERNET_SCHEME 拆解所有 scheme（不認得的為 -1），沒有 "//"
            // 時 scheme 之後即為路徑；file 網址的空主機或單一字母主機是磁碟代號，提供路徑緩衝時改寫成 DOS 路徑。
            // ICU_DECODE／ICU_ESCAPE（WinINet）在拆解後還原各元件的 %xx，只能搭配呼叫端緩衝。
            const auto allowed=inet?0x90004000U:0x4000U;const bool decode=inet && (d(2)&0x90000000U);
            if(!arg(0) || !arg(3) || (d(2)&~allowed))throw HttpError{(d(2)&~allowed)?50U:87U};
            const auto size=x86_?60U:104U;memory.check(GuestAddress{arg(3)},size,Access::Read);memory.check(GuestAddress{arg(3)},size,Access::Write);
            if(memory.load(GuestAddress{arg(3)},32)!=size)throw HttpError{87};const auto url=text(arg(0),d(1)?d(1):UINT32_MAX);
            std::size_t colon=0;
            while(colon<url.size() && ((url[colon]>=u'a' && url[colon]<=u'z') || (url[colon]>=u'A' && url[colon]<=u'Z') || (url[colon]>=u'0' && url[colon]<=u'9') || url[colon]==u'+' || url[colon]==u'.' || url[colon]==u'-'))++colon;
            if(!colon || colon==url.size() || url[colon]!=u':')throw HttpError{inet?12006U:12005U};
            const auto scheme=lower(utf16_to_utf8(url.substr(0,colon)));const bool hierarchical=url.compare(colon+1,2,u"//")==0;
            if(!inet && !hierarchical)throw HttpError{12005};if(!inet && scheme!="http" && scheme!="https")throw HttpError{12006};
            const auto [scheme_value,default_port]=inet?inet_scheme(scheme):std::pair<std::int32_t,std::uint32_t>{scheme=="https"?2:1,scheme=="https"?443U:80U};
            const bool file=inet && scheme_value==5;
            const auto extra=url.find_first_of(u"?#",colon+1);const auto limit=extra==std::u16string::npos?url.size():extra;
            std::array<std::pair<std::size_t,std::size_t>,6> parts{};parts[0]={0,colon};std::uint32_t port=default_port;auto path_start=colon+1;
            if(hierarchical){
                auto host=colon+3;auto end=url.find(u'/',host);if(end==std::u16string::npos || end>limit)end=limit;
                const auto at=url.rfind(u'@',end?end-1:0);
                if(at!=std::u16string::npos && at>=host){if(d(2)&0x4000)throw HttpError{12005};const auto pass=url.find(u':',host);parts[2]={host,(pass<at?pass:at)-host};if(pass<at)parts[3]={pass+1,at-pass-1};host=at+1;}
                const auto separator=url.find(u':',host);
                if(file && (separator<end?separator:end)-host<=1)path_start=host;
                else{
                    if(host>=end && !inet)throw HttpError{12005};auto host_end=end;std::size_t port_at=std::u16string::npos;
                    if(host<end && url[host]==u'['){const auto close=url.find(u']',host);if(close==std::u16string::npos || close>=end)throw HttpError{12005};host_end=close+1;if(host_end<end){if(url[host_end]!=u':')throw HttpError{12005};port_at=host_end+1;}}
                    else if(separator<end){host_end=separator;port_at=separator+1;}
                    if(port_at!=std::u16string::npos){port=0;if(port_at>=end)throw HttpError{12005};for(auto i=port_at;i<end;++i){if(url[i]<u'0' || url[i]>u'9' || port>6553)throw HttpError{12005};port=port*10+static_cast<unsigned>(url[i]-u'0');}if(port>65535)throw HttpError{12005};}
                    parts[1]={host,host_end-host};path_start=end;
                }
            }
            const std::array<unsigned,6> offsets=x86_?std::array<unsigned,6>{4,16,28,36,44,52}:std::array<unsigned,6>{8,24,40,56,72,88};
            const auto extra_length=memory.load(GuestAddress{arg(3)+offsets[5]+unit},32);parts[4]={path_start,(extra_length?limit:url.size())-path_start};if(extra!=std::u16string::npos)parts[5]={extra,url.size()-extra};
            // 複製到緩衝的元件才會轉換；指標模式只回報原網址中的位置。
            const auto unescape=[](std::u16string_view value){
                const auto digit=[](char16_t c)->int{if(c>=u'0' && c<=u'9')return c-u'0';if(c>=u'a' && c<=u'f')return c-u'a'+10;if(c>=u'A' && c<=u'F')return c-u'A'+10;return -1;};
                std::u16string out;for(std::size_t i=0;i<value.size();++i){if(value[i]==u'%' && i+2<value.size() && digit(value[i+1])>=0 && digit(value[i+2])>=0){out+=static_cast<char16_t>(digit(value[i+1])*16+digit(value[i+2]));i+=2;}else out+=value[i];}
                return out;
            };
            std::array<std::u16string,6> values;
            for(unsigned i=0;i<parts.size();++i){const auto cell=arg(3)+offsets[i],capacity=memory.load(GuestAddress{cell+unit},32),pointer=memory.load(GuestAddress{cell},pointer_bits);if(!capacity)continue;
                if(!pointer){if(decode)throw HttpError{87};continue;}
                values[i]=url.substr(parts[i].first,parts[i].second);
                if(i==4 && file && !values[i].empty()){
                    if(values[i].front()==u'/'){if(auto converted=file_path_from_url(url.substr(0,parts[i].first+parts[i].second)))values[i]=std::move(*converted);}
                    else std::replace(values[i].begin(),values[i].end(),u'/',u'\\');
                }
                if(decode)values[i]=unescape(values[i]);}
            bool short_buffer=false;
            for(unsigned i=0;i<parts.size();++i){const auto cell=arg(3)+offsets[i],capacity=memory.load(GuestAddress{cell+unit},32),pointer=memory.load(GuestAddress{cell},pointer_bits);if(!capacity || !pointer)continue;
                const auto length=values[i].size();if(capacity<=length){memory.store(GuestAddress{cell+unit},32,length+1);short_buffer=true;}else memory.check(GuestAddress{pointer},(length+1)*(ansi?1:2),Access::Write);}
            if(short_buffer)throw HttpError{122};
            for(unsigned i=0;i<parts.size();++i){const auto cell=arg(3)+offsets[i],capacity=memory.load(GuestAddress{cell+unit},32),pointer=memory.load(GuestAddress{cell},pointer_bits);if(!capacity)continue;const auto [begin,length]=parts[i];
                if(pointer){if(ansi){const auto part=latin(values[i]);std::vector<std::uint8_t> bytes(part.begin(),part.end());bytes.push_back(0);memory.write(GuestAddress{pointer},bytes);}else memory.write(GuestAddress{pointer},utf16_bytes(values[i]));memory.store(GuestAddress{cell+unit},32,values[i].size());}
                else{memory.store(GuestAddress{cell},pointer_bits,length?arg(0)+begin*(ansi?1:2):0);memory.store(GuestAddress{cell+unit},32,length);}}
            // nScheme 依呼叫的 API：WinINet 為 INTERNET_SCHEME（HTTP／HTTPS 為 3／4，不認得為 -1），WinHTTP 為 1／2。
            memory.store(GuestAddress{arg(3)+(x86_?12:20)},32,static_cast<std::uint32_t>(scheme_value));memory.store(GuestAddress{arg(3)+(x86_?24:36)},16,port);result=1;
        }else if(symbol=="WinHttpOpen"){
            if(d(4)&~(inet?0U:0x10000000U))throw HttpError{50};if(d(1)==4)throw HttpError{50};if(d(1)!=0 && d(1)!=1 && d(1)!=3)throw HttpError{87};
            HttpHandle session;session.inet=inet;session.asynchronous=(d(4)&0x10000000U)!=0;session.agent=latin(text(arg(0)));if(session.agent.find_first_of("\r\n")!=std::string::npos)throw HttpError{87};
            if(d(1)==3){session.input.proxy=utf16_to_utf8(text(arg(2)));if(session.input.proxy.empty() || session.input.proxy.find_first_of("\r\n")!=std::string::npos)throw HttpError{87};session.input.bypass=utf16_to_utf8(text(arg(3)));if(session.input.bypass.find_first_of("\r\n")!=std::string::npos)throw HttpError{87};}
            if(d(1)==0){
                if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
                RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)throw HttpError{transaction.error};
                if(!inet){
                    const auto path=http_proxy::key(x86_);if(runtime_.registry.keys.contains(path))(void)registry_security_access(path,1);
                    const auto config=http_proxy::read(runtime_.registry,x86_);session.input.proxy=config.proxy;session.input.bypass=config.bypass;
                }else{
                    const auto key=runtime_.registry.keys.find(std::u16string(1,u'\1')+u"\\software\\microsoft\\windows\\currentversion\\internet settings");
                    if(key!=runtime_.registry.keys.end())for(const auto& [name,value]:key->second)if((name==u"proxyenable" || name==u"autodetect" || name==u"autoconfigurl") && std::any_of(value.bytes.begin(),value.bytes.end(),[](auto byte){return byte!=0;}))throw HttpError{50};
                }
            }
            result=insert(std::move(session));
        }else{
            const auto found=handles.find(arg(0));if(found==handles.end() || found->second.kind==HttpHandle::Kind::Probe)throw HttpError{6};auto& object=found->second;
            const auto require=[&](HttpHandle::Kind kind){if(object.kind!=kind)throw HttpError{12018};};
            if(symbol.starts_with("InternetSetStatusCallback")){
                if(!object.inet)throw HttpError{12018};if(object.pending)throw HttpError{12019};
                if(arg(1))memory.check(GuestAddress{arg(1)},1,Access::Execute);
                result=object.callback;object.callback=arg(1);completed=true;
            }else if(symbol=="InternetSetFilePointer"){
                require(HttpHandle::Kind::Request);
                if(!object.inet || !object.received)throw HttpError{12019};
                if(object.cache_flags&0x04000000U)throw HttpError{12016};
                if(object.input.method!="GET" && object.input.method!="HEAD")throw HttpError{12016};
                if(d(3)>2)throw HttpError{87};
                const auto raw=arg(2)?(memory.load(GuestAddress{arg(2)},32)<<32)|d(1):static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(d(1))));
                const auto distance=std::bit_cast<std::int64_t>(raw);const auto base=d(3)==0?UINT64_C(0):d(3)==1?static_cast<std::uint64_t>(object.cursor):static_cast<std::uint64_t>(object.response.body.size());
                if(distance<0 && (UINT64_C(0)-raw)>base)throw HttpError{131};
                if(distance>=0 && static_cast<std::uint64_t>(distance)>static_cast<std::uint64_t>(INT64_MAX)-base)throw HttpError{87};
                const auto position=base+raw;if(!arg(2) && position>UINT32_MAX)throw HttpError{87};
                if(arg(2))memory.store(GuestAddress{arg(2)},32,position>>32);
                object.cursor=static_cast<std::size_t>(position);result=static_cast<std::uint32_t>(position);last_error_=0;completed=true;
            }else if(symbol=="WinHttpCloseHandle"){
                std::vector<std::uint64_t> closing{arg(0)};for(std::size_t i=0;i<closing.size();++i)for(const auto& [id,item]:handles)if(item.parent==closing[i])closing.push_back(id);for(auto id:closing){
                    close_http_callbacks(state,memory,id);
                    auto& request=handles.at(id);
                    if(request.websocket){for(const auto& [thread,operation]:request.websocket_operations){(void)operation;if(thread!=threads_.current)runtime_.http.canceled_websocket_operations[thread]=id;}
                        request.websocket->cancel();account_http_io(request);}
                    if(request.pending){request.pending->cancel();account_http_io(request);
                        if(!request.pending->done())canceled_http_io_.push_back({request.pending,request.io_accounted});
                        else account_http_io(request);
                    }handles.erase(id);
                }result=1;
            }else if(symbol=="InternetOpenUrl"){
                require(HttpHandle::Kind::Session);if(!arg(1))throw HttpError{87};
                // INTERNET_FLAG_EXISTING_CONNECT 只是重用連線的提示；TRANSFER_ASCII／BINARY 只影響 FTP 傳輸，HTTP 照常處理。
                if(d(4)&~0xa5e83303U)throw HttpError{50};
                auto pending=object.opening.find(threads_.current);std::uint64_t id=0;
                if(pending==object.opening.end()){
                    HttpHandle request;request.kind=HttpHandle::Kind::Request;request.inet=inet;request.cache_flags=d(symbol=="InternetOpenUrl"?4:6);request.parent=arg(0);request.input=object.input;request.input.url=ansi?read_ansi(memory,arg(1)):utf16_to_utf8(text(arg(1)));request.input.method="GET";request.context=arg(5);request.input.follow_redirects=!(d(4)&0x200000U);
                    request.input.certificate_exceptions|=d(4)&0x3000U;
                    const auto authority=request.input.url.find("://");const auto path_at=authority==std::string::npos?authority:request.input.url.find('/',authority+3);request.path=path_at==std::string::npos?"/":request.input.url.substr(path_at);
                    const auto scheme=request.input.url.substr(0,request.input.url.find(':'));if(lower(scheme)!="http" && lower(scheme)!="https")throw HttpError{12006};request.secure=lower(scheme)=="https";
                    if((d(4)&0x800000U) && lower(scheme)!="https")throw HttpError{12005};
                    if(!object.agent.empty())request.input.headers.emplace_back("User-Agent",object.agent);if(arg(2))add_headers(request.input.headers,text(arg(2),d(3)),0x20000000);
                    if(d(4)&0x80000100U)request.input.headers.emplace_back("Cache-Control","no-cache");
                    start(request);id=insert(std::move(request));object.opening.emplace(threads_.current,id);
                }else id=pending->second;
                auto item=handles.find(id);if(item==handles.end()){object.opening.erase(threads_.current);throw HttpError{6};}auto& request=item->second;
                if(!request.pending->done()){auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::Http;thread.wait.handles={id};threads_.yield=true;notify_concurrency_changed();return std::nullopt;}
                request.response=request.pending->take();account_http_io(request);request.pending.reset();object.opening.erase(threads_.current);if(request.inet && request.response.error)runtime_.http.last_responses[threads_.current]={request.response.error,request.response.status_line};if(request.response.error){const auto error=request.response.error;handles.erase(id);throw HttpError{error};}
                request.received=request.sent=true;remember_http_cookies(request);cache_http_response(request);remember_server(request);result=id;
            }else if(symbol=="WinHttpSetOption" || symbol=="WinHttpQueryOption"){
                #include "winhttp_options.inc"
            }else if(symbol=="InternetSetOption" || symbol=="InternetQueryOption"){
                const bool setting=symbol=="InternetSetOption";const auto option=d(1);const bool timeout=option==2 || option==5 || option==6;
                const unsigned timeout_index=option==2?1:option==5?2:3;
                const bool string=option==41 || option==28 || option==29;
                if(!timeout && option!=45 && option!=9 && option!=31 && !string)throw HttpError{12009};
                if(option==31)require(HttpHandle::Kind::Request);
                if(option==41)require(HttpHandle::Kind::Session);
                if(option==28 || option==29)require(HttpHandle::Kind::Connection);
                if(setting){
                    if(option==9)throw HttpError{87};if(object.pending)throw HttpError{12019};if(!arg(2))throw HttpError{87};
                    if(string){
                        auto value=text(arg(2),d(3));if(!value.empty() && !value.back())value.pop_back();
                        if(value.find(u'\0')!=value.npos || value.find_first_of(u"\r\n")!=value.npos)throw HttpError{87};
                        if(option==41)object.agent=latin(value);
                        else (option==28?object.input.username:object.input.password)=utf16_to_utf8(value);
                    }else{
                        const auto width=option==45?unit:4U;if(d(3)!=width)throw HttpError{12010};
                        const auto value=memory.load(GuestAddress{arg(2)},static_cast<std::uint8_t>(width*8));
                        if(timeout){if(value>INT32_MAX && value!=UINT32_MAX)throw HttpError{87};object.input.timeouts[timeout_index]=static_cast<std::int32_t>(value);}
                        else if(option==31){if(value&~0x70003381U)throw HttpError{87};object.input.certificate_exceptions=static_cast<std::uint32_t>(value)&0x3380U;}
                        else object.context=value;
                    }
                }else{
                    if(!arg(3))throw HttpError{87};const auto capacity=memory.load(GuestAddress{arg(3)},32);memory.check(GuestAddress{arg(3)},4,Access::Write);
                    std::vector<std::uint8_t> bytes;
                    if(string){
                        const auto& value=option==41?object.agent:option==28?object.input.username:object.input.password;
                        if(ansi){const auto narrow=option==41?value:latin(utf8_to_utf16(value));bytes.assign(narrow.begin(),narrow.end());bytes.push_back(0);}else bytes=utf16_bytes(option==41?wide_latin(value):utf8_to_utf16(value));
                    }else{
                        const auto value=timeout?static_cast<std::uint32_t>(object.input.timeouts[timeout_index]):option==45?object.context:option==31?object.input.certificate_exceptions|(object.secure?1U:0U):object.kind==HttpHandle::Kind::Session?1U:object.kind==HttpHandle::Kind::Connection?4U:13U;
                        bytes.resize(option==45?unit:4U);for(unsigned i=0;i<bytes.size();++i)bytes[i]=static_cast<std::uint8_t>(value>>(i*8));
                    }
                    if(!arg(2) || capacity<bytes.size()){memory.store(GuestAddress{arg(3)},32,bytes.size());throw HttpError{122};}
                    memory.write(GuestAddress{arg(2)},bytes);memory.store(GuestAddress{arg(3)},32,bytes.size()-(string?(ansi?1U:2U):0U));
                }
                result=1;
            }else if(symbol=="WinHttpSetTimeouts"){
                if(object.kind==HttpHandle::Kind::Connection)throw HttpError{12018};auto timeouts=object.input.timeouts;
                for(unsigned i=0;i<4;++i){const auto value=static_cast<std::int32_t>(d(i+1));if(value< -1)throw HttpError{87};timeouts[i]=value;}if(object.pending)throw HttpError{12019};object.input.timeouts=timeouts;result=1;
            }else if(symbol=="WinHttpConnect"){
                require(HttpHandle::Kind::Session);
                if(object.asynchronous)throw HttpError{50}; // 非同步 session 現階段提供代理解析；一般 HTTP 串流仍需獨立的非同步後端。
                if((inet?(d(5)!=3 || d(6)!=0):d(3)!=0) || !arg(1) || d(2)>65535)throw HttpError{87};HttpHandle connection;connection.kind=HttpHandle::Kind::Connection;connection.parent=arg(0);connection.inet=inet;connection.context=object.context;connection.input=object.input;connection.agent=object.agent;connection.host=utf16_to_utf8(text(arg(1)));connection.port=static_cast<std::uint16_t>(d(2));if(inet){connection.context=arg(7);connection.input.username=utf16_to_utf8(text(arg(3)));connection.input.password=utf16_to_utf8(text(arg(4)));}
                if(connection.host.empty() || connection.host.find_first_of("/@?# \r\n")!=std::string::npos)throw HttpError{12005};result=insert(std::move(connection));
            }else if(symbol=="WinHttpOpenRequest"){
                require(HttpHandle::Kind::Connection);if(d(6)&~(inet?0xa5e83303U:0x00800100U))throw HttpError{50};HttpHandle request;request.kind=HttpHandle::Kind::Request;request.inet=inet;request.cache_flags=d(symbol=="InternetOpenUrl"?4:6);request.parent=arg(0);request.context=object.context;request.agent=object.agent;request.input=object.input;request.secure=(d(6)&0x00800000U)!=0;if(inet){request.context=arg(7);request.input.follow_redirects=!(d(6)&0x200000U);request.input.certificate_exceptions|=d(6)&0x3000U;}
                request.input.method=arg(1)?latin(text(arg(1))):"GET";if(!token(request.input.method))throw HttpError{87};
                // HTTP/1.0（MFC 的預設版本）與 HTTP/1.1 都接受；實際傳輸由原生 HTTP 層協商，可處理兩種回應。
                if(arg(3)){const auto version=lower(utf16_to_utf8(text(arg(3))));if(version!="http/1.1" && version!="http/1.0")throw HttpError{50};}request.path=arg(2)?utf16_to_utf8(text(arg(2))):"/";if(request.path.empty())request.path="/";if(request.path[0]!='/')request.path="/"+request.path;
                const auto port=object.port?object.port:request.secure?443:80;auto host=object.host;if(host.find(':')!=std::string::npos && host.front()!='[')host="["+host+"]";
                request.input.url=std::string(request.secure?"https://":"http://")+host+":"+std::to_string(port)+url_path(request.path);
                if(d(6)&(inet?0x80000100U:0x100U)){request.input.headers.emplace_back("Cache-Control","no-cache");request.input.headers.emplace_back("Pragma","no-cache");}
                if(!object.agent.empty())request.input.headers.emplace_back("User-Agent",object.agent);if(arg(4))add_headers(request.input.headers,u"Referer: "+text(arg(4)),0x20000000);
                if(arg(5)){std::string accepts;for(unsigned n=0;;++n){if(n>=128)throw HttpError{87};const auto at=memory.load(GuestAddress{arg(5)+n*unit},pointer_bits);if(!at)break;if(!accepts.empty())accepts+=", ";accepts+=latin(text(at));}if(accepts.find_first_of("\r\n")!=std::string::npos)throw HttpError{87};if(!accepts.empty())request.input.headers.emplace_back("Accept",accepts);}result=insert(std::move(request));
            }else{
                require(HttpHandle::Kind::Request);
                if(symbol=="WinHttpSetCredentials"){
                    if(object.inet)throw HttpError{12018};if(object.pending)throw HttpError{12019};
                    const auto target=d(1),scheme=d(2);if(target>1 || arg(5) || !scheme || (scheme&(scheme-1)) || (scheme&~31U))throw HttpError{87};
                    // Passport 仰賴已退役的宿主認證提供者；不能把它當成 Basic 或假裝完成認證。
                    if(scheme==4)throw HttpError{50};
                    if((scheme==1 || scheme==8) && (!arg(3) || !arg(4)))throw HttpError{87};
                    auto username=utf16_to_utf8(text(arg(3))),password=utf16_to_utf8(text(arg(4)));
                    if(target){object.input.proxy_username=std::move(username);object.input.proxy_password=std::move(password);object.input.proxy_auth_scheme=scheme;object.input.proxy_credentials_set=true;}
                    else{object.input.username=std::move(username);object.input.password=std::move(password);object.input.auth_scheme=scheme;object.input.credentials_set=true;}result=1;
                }else if(symbol=="WinHttpQueryAuthSchemes"){
                    if(object.inet)throw HttpError{12018};if(!object.received || object.pending)throw HttpError{12019};
                    for(unsigned i=1;i<4;++i){if(!arg(i))throw HttpError{87};memory.check(GuestAddress{arg(i)},4,Access::Write);}
                    const bool proxy=object.response.status==407;if(!proxy && object.response.status!=401)throw HttpError{12150};
                    const std::string_view header=proxy?"proxy-authenticate":"www-authenticate";std::uint32_t supported=0,first=0;
                    for(const auto& [key,value]:object.response.headers)if(lower(key)==header){
                        // 同一 header 可有多個 challenge；引號內的逗號屬於參數，不能切斷 realm／qop。
                        bool quoted=false,escape=false,begin=true;
                        for(std::size_t at=0;at<value.size();++at){const auto c=value[at];
                            if(escape){escape=false;continue;}if(quoted && c=='\\'){escape=true;continue;}if(c=='\"'){quoted=!quoted;continue;}
                            if(quoted)continue;if(c==','){begin=true;continue;}if(!begin || c==' ' || c=='\t')continue;begin=false;
                            auto end=at;while(end<value.size() && value[end]!=' ' && value[end]!='\t' && value[end]!=',')++end;
                            const auto name=lower(value.substr(at,end-at));const auto scheme=name=="basic"?1U:name=="ntlm"?2U:name=="passport"?4U:name=="digest"?8U:name=="negotiate"?16U:0U;
                            if(scheme){if(!first)first=scheme;supported|=scheme;}
                        }
                    }
                    if(!supported)throw HttpError{12150};memory.store(GuestAddress{arg(1)},32,supported);memory.store(GuestAddress{arg(2)},32,first);memory.store(GuestAddress{arg(3)},32,proxy?1:0);result=1;
                }else if(symbol=="WinHttpAddRequestHeaders"){if(inet && !arg(1))throw HttpError{87};if(object.pending)throw HttpError{12019};add_headers(object.input.headers,text(arg(1),d(2)),d(3));result=1;}
                else if(symbol=="HttpSendRequest"){
                    if(!object.pending){
                        if(d(4)>16*1024*1024 || (d(4) && !arg(3)) || (!ansi && arg(1) && d(2)==UINT32_MAX))throw HttpError{87};
                        auto headers=object.input.headers;if(arg(1))add_headers(headers,text(arg(1),d(2)),0xa0000000U);
                        std::vector<std::uint8_t> body(d(4));if(d(4))memory.read(GuestAddress{arg(3)},body);
                        object.input.headers=std::move(headers);object.input.body=std::move(body);object.total=d(4);object.cursor=0;object.response={};object.sent=true;object.received=false;start(object);
                    }
                    if(!object.pending->done()){auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::Http;thread.wait.handles={arg(0)};threads_.yield=true;notify_concurrency_changed();return std::nullopt;}
                    object.response=object.pending->take();account_http_io(object);debug_http_response(object.input,object.response);object.pending.reset();if(object.inet && object.response.error)runtime_.http.last_responses[threads_.current]={object.response.error,object.response.status_line};if(object.response.error)throw HttpError{object.response.error};object.received=true;remember_http_cookies(object);cache_http_response(object);remember_server(object);result=1;
                }
                else if(symbol=="HttpSendRequestEx"){
                    // INTERNET_BUFFERS 提供首段標頭、資料與 dwBufferTotal；其餘資料由 InternetWriteFile 補齊，HttpEndRequest 才送出。dwBufferTotal 為 0 時以實際寫入量為準。
                    if(object.pending || (object.sent && !object.received))throw HttpError{12019};if(arg(2))throw HttpError{87};
                    auto headers=object.input.headers;std::vector<std::uint8_t> body;std::uint32_t total=0;
                    if(const auto in=arg(1)){
                        if(memory.load(GuestAddress{in},32)!=(x86_?40U:56U))throw HttpError{87};if(memory.load(GuestAddress{in+unit},pointer_bits))throw HttpError{50};
                        const auto header=memory.load(GuestAddress{in+2*unit},pointer_bits),data=memory.load(GuestAddress{in+3*unit+8},pointer_bits);
                        const auto header_length=static_cast<std::uint32_t>(memory.load(GuestAddress{in+3*unit},32)),length=static_cast<std::uint32_t>(memory.load(GuestAddress{in+4*unit+8},32));
                        total=static_cast<std::uint32_t>(memory.load(GuestAddress{in+4*unit+12},32));
                        if(total>16*1024*1024 || length>16*1024*1024 || (total && length>total) || (length && !data))throw HttpError{87};
                        if(header)add_headers(headers,text(header,header_length?header_length:UINT32_MAX),0xa0000000U);
                        body.resize(length);if(length)memory.read(GuestAddress{data},body);
                    }
                    object.input.headers=std::move(headers);object.input.body=std::move(body);object.total=total;object.cursor=0;object.response={};object.sent=true;object.received=false;object.context=arg(4)?arg(4):object.context;result=1;
                }else if(symbol=="InternetWriteFile"){
                    if(!object.sent || object.received || object.pending)throw HttpError{12019};const std::uint32_t limit=object.total?object.total:16*1024*1024;
                    if(d(2)>limit-std::min<std::size_t>(limit,object.input.body.size()) || (d(2) && !arg(1)))throw HttpError{87};
                    std::vector<std::uint8_t> data(d(2));if(d(2))memory.read(GuestAddress{arg(1)},data);object.input.body.insert(object.input.body.end(),data.begin(),data.end());memory.store(GuestAddress{arg(3)},32,d(2));result=1;
                }else if(symbol=="HttpEndRequest"){
                    if(arg(1))throw HttpError{87};
                    if(!object.pending){if(!object.sent || object.received || (object.total && object.input.body.size()!=object.total))throw HttpError{12019};object.total=static_cast<std::uint32_t>(object.input.body.size());start(object);}
                    if(!object.pending->done()){auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::Http;thread.wait.handles={arg(0)};threads_.yield=true;notify_concurrency_changed();return std::nullopt;}
                    object.response=object.pending->take();account_http_io(object);debug_http_response(object.input,object.response);object.pending.reset();if(object.inet && object.response.error)runtime_.http.last_responses[threads_.current]={object.response.error,object.response.status_line};if(object.response.error)throw HttpError{object.response.error};object.received=true;remember_http_cookies(object);cache_http_response(object);remember_server(object);result=1;
                }
                else if(symbol=="WinHttpSendRequest"){
                    if(object.upgraded || object.websocket)throw HttpError{12019};if(object.input.websocket && object.input.method!="GET")throw HttpError{87};
                    if(object.pending || (object.sent && !object.received && object.total!=d(5)))throw HttpError{12019};if(d(5)>16*1024*1024 || d(4)>d(5) || (d(4) && !arg(3)))throw HttpError{87};
                    auto headers=object.input.headers;if(arg(1))add_headers(headers,text(arg(1),d(2)),0xa0000000);
                    for(const auto& [name,value]:headers){const auto key=lower(name);if(key=="transfer-encoding")throw HttpError{50};if(key=="content-length"){std::uint64_t amount=0;const auto parsed=std::from_chars(value.data(),value.data()+value.size(),amount);if(parsed.ec!=std::errc{} || parsed.ptr!=value.data()+value.size() || amount!=d(5))throw HttpError{87};}}
                    std::vector<std::uint8_t> body(d(4));if(d(4))memory.read(GuestAddress{arg(3)},body);object.input.headers=std::move(headers);object.input.body=std::move(body);object.total=d(5);object.context=arg(6);object.response={};object.cursor=0;object.sent=true;object.received=false;if(object.input.body.size()==object.total)start(object);result=1;
                }else if(symbol=="WinHttpWriteData"){
                    if(!object.sent || object.received || object.pending)throw HttpError{12019};if(!arg(3) || d(2)>object.total-object.input.body.size())throw HttpError{87};memory.check(GuestAddress{arg(3)},4,Access::Write);
                    std::vector<std::uint8_t> data(d(2));if(d(2))memory.read(GuestAddress{arg(1)},data);object.input.body.insert(object.input.body.end(),data.begin(),data.end());if(object.input.body.size()==object.total)start(object);memory.store(GuestAddress{arg(3)},32,d(2));result=1;
                }else if(symbol=="WinHttpReceiveResponse"){
                    if(arg(1))throw HttpError{87};if(!object.sent || object.received || object.input.body.size()!=object.total)throw HttpError{12019};
                    if(!object.pending)throw HttpError{12019};if(!object.pending->done()){auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::Http;thread.wait.handles={arg(0)};threads_.yield=true;notify_concurrency_changed();return std::nullopt;}
                    object.response=object.pending->take();account_http_io(object);debug_http_response(object.input,object.response);
                    // 101 升級：連線改由 WebSocket 物件持有，I/O 計數沿用請求的基線。
                    if(object.input.websocket && !object.response.error && object.response.status==101){object.websocket=object.pending->upgrade();object.websocket_io_accounted=object.io_accounted;}
                    object.pending.reset();if(object.inet && object.response.error)runtime_.http.last_responses[threads_.current]={object.response.error,object.response.status_line};if(object.response.error)throw HttpError{object.response.error};object.received=true;remember_http_cookies(object);cache_http_response(object);remember_server(object);result=1;
                }else if(symbol=="WinHttpReadData" || symbol=="WinHttpQueryDataAvailable"){
                    if(extended_read && !object.inet)throw HttpError{12018};
                    if(!object.received)throw HttpError{12019};
                    const bool read=symbol=="WinHttpReadData";
                    const auto output=extended_read?arg(1)+4*unit+8:arg(read?3:1);
                    if(!output && (read || !inet))throw HttpError{87};
                    if(output)memory.check(GuestAddress{output},4,Access::Write);
                    auto count=object.response.body.size()-std::min(object.cursor,object.response.body.size());
                    if(read){
                        // 回應已完整接收；立即供應緩衝資料或 EOF，NO_WAIT 亦共用同一個游標。
                        const auto capacity=extended_read?memory.load(GuestAddress{output},32):d(2);
                        const auto buffer=extended_read?memory.load(GuestAddress{arg(1)+3*unit+8},pointer_bits):arg(1);
                        count=std::min<std::size_t>(count,capacity);
                        if(count){
                            memory.check(GuestAddress{buffer},count,Access::Write);
                            memory.write(GuestAddress{buffer},std::span(object.response.body).subspan(object.cursor,count));
                            object.cursor+=count;
                        }
                    }
                    if(output)memory.store(GuestAddress{output},32,count);
                    result=1;
                }else if(symbol=="WinHttpQueryHeaders"){
                    const auto buffer=arg(inet?2:3),length_pointer=arg(inet?3:4),index_pointer=arg(inet?4:5);
                    const auto flags=d(1),query=flags&0xffffU;const bool request=(flags&0x80000000U)!=0,number=(flags&0x20000000U)!=0,system_time=(flags&0x40000000U)!=0,number64=(flags&0x08000000U)!=0;
                    // 修飾旗標：NUMBER（DWORD）、NUMBER64（ULONGLONG）、SYSTEMTIME（HTTP 日期轉 SYSTEMTIME），一次只能指定一種。
                    if(flags&~0xe800ffffU)throw HttpError{50};if(number+system_time+number64>1)throw HttpError{87};if(!request && !object.received)throw HttpError{12019};if(!length_pointer)throw HttpError{87};
                    const auto capacity=memory.load(GuestAddress{length_pointer},32);memory.check(GuestAddress{length_pointer},4,Access::Write);auto index=index_pointer?memory.load(GuestAddress{index_pointer},32):0;if(index_pointer)memory.check(GuestAddress{index_pointer},4,Access::Write);
                    const auto& headers=request?object.input.headers:object.response.headers;std::string value;
                    if(query==19 && !request)value=std::to_string(object.response.status);
                    else if(query==45)value=object.input.method;
                    else if(query==18)value=request?"HTTP/1.1":object.response.status_line.substr(0,object.response.status_line.find(' '));
                    else if(query==20 && !request){const auto space=object.response.status_line.find(' '),reason=space==std::string::npos?space:object.response.status_line.find(' ',space+1);value=reason==std::string::npos?"":object.response.status_line.substr(reason+1);}
                    else if(query==21 || query==22){value=request?object.input.method+" "+object.path+" HTTP/1.1":object.response.status_line;const std::string separator=query==22?"\r\n":std::string(1,'\0');value+=separator;for(const auto& [name,item]:headers)value+=name+": "+item+separator;value+=separator;}
                    else {static const std::map<std::uint32_t,std::string> names{{0,"mime-version"},{1,"content-type"},{2,"content-transfer-encoding"},{3,"content-id"},{4,"content-description"},{5,"content-length"},{6,"content-language"},{7,"allow"},{8,"public"},{9,"date"},{10,"expires"},{11,"last-modified"},{12,"message-id"},{13,"uri"},{14,"derived-from"},{15,"cost"},{16,"link"},{17,"pragma"},{23,"connection"},{24,"accept"},{25,"accept-charset"},{26,"accept-encoding"},{27,"accept-language"},{28,"authorization"},{29,"content-encoding"},{30,"forwarded"},{31,"from"},{32,"if-modified-since"},{33,"location"},{34,"orig-uri"},{35,"referer"},{36,"retry-after"},{37,"server"},{38,"title"},{39,"user-agent"},{40,"www-authenticate"},{41,"proxy-authenticate"},{42,"accept-ranges"},{43,"set-cookie"},{44,"cookie"},{46,"refresh"},{47,"content-disposition"},{48,"age"},{49,"cache-control"},{50,"content-base"},{51,"content-location"},{53,"content-range"},{54,"etag"},{55,"host"},{56,"if-match"},{57,"if-none-match"},{58,"if-range"},{59,"if-unmodified-since"},{60,"max-forwards"},{61,"proxy-authorization"},{62,"range"},{63,"transfer-encoding"},{64,"upgrade"},{65,"vary"},{66,"via"},{67,"warning"},{68,"expect"},{69,"proxy-connection"},{70,"unless-modified-since"},{75,"proxy-support"},{76,"authentication-info"},{77,"passport-urls"},{78,"passport-config"},{78,"max"}};
                        const auto field=query==65535?lower(latin(text(inet?buffer:arg(2)))):names.contains(query)?names.at(query):"";if(field.empty())throw HttpError{50};std::uint64_t n=0;bool matched=false;for(const auto& [name,item]:headers)if(lower(name)==field && n++==index){value=item;matched=true;break;}if(!matched)throw HttpError{12150};}
                    if(system_time){const auto fields=http_time_system_fields(value);if(!fields)throw HttpError{12153};if(!buffer || capacity<16){memory.store(GuestAddress{length_pointer},32,16);throw HttpError{122};}
                        for(unsigned i=0;i<8;++i)memory.store(GuestAddress{buffer+i*2},16,(*fields)[i]);memory.store(GuestAddress{length_pointer},32,16);}
                    else if(number64){std::uint64_t numeric=0;const auto parsed=std::from_chars(value.data(),value.data()+value.size(),numeric);if(parsed.ec!=std::errc{} || parsed.ptr!=value.data()+value.size())throw HttpError{12153};if(!buffer || capacity<8){memory.store(GuestAddress{length_pointer},32,8);throw HttpError{122};}memory.store(GuestAddress{buffer},64,numeric);memory.store(GuestAddress{length_pointer},32,8);}
                    else if(number){std::uint32_t numeric=0;const auto parsed=std::from_chars(value.data(),value.data()+value.size(),numeric);if(parsed.ec!=std::errc{} || parsed.ptr!=value.data()+value.size())throw HttpError{12153};if(!buffer || capacity<4){memory.store(GuestAddress{length_pointer},32,4);throw HttpError{122};}memory.store(GuestAddress{buffer},32,numeric);memory.store(GuestAddress{length_pointer},32,4);}
                    else {std::vector<std::uint8_t> bytes;if(ansi){bytes.assign(value.begin(),value.end());bytes.push_back(0);}else bytes=utf16_bytes(wide_latin(value));const unsigned unit_size=ansi?1:2;if(query==21 && bytes.size()>=unit_size)bytes.resize(bytes.size()-unit_size);if(!buffer || capacity<bytes.size()){memory.store(GuestAddress{length_pointer},32,bytes.size());throw HttpError{122};}memory.write(GuestAddress{buffer},bytes);memory.store(GuestAddress{length_pointer},32,bytes.size()-(query==21?0:unit_size));}
                    if(index_pointer)memory.store(GuestAddress{index_pointer},32,index+1);result=1;
                }else throw HttpError{50};
            }
        }
    }catch(const HttpError& error){last_error_=error.code;}catch(const http_proxy::Error& error){last_error_=error.code;}catch(const SecurityDescriptorError& error){last_error_=error.code;}catch(const MemoryFault&){last_error_=998;}catch(const std::bad_alloc&){last_error_=8;}
    if(!completed && (symbol=="InternetSetFilePointer" || symbol.starts_with("InternetSetStatusCallback")))result=(symbol=="InternetSetFilePointer" || x86_)?UINT32_MAX:UINT64_MAX;
    arg.return_to(state,result);return std::nullopt;
}
}
