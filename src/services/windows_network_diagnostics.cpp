#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#if !defined(_WIN32)
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include "dns_query.hpp"
#endif

namespace x64arm {
// ndfapi 網路診斷：各類 incident 記錄診斷目標；執行診斷時實際做名稱解析、DNS 記錄查詢與 TCP 連線測試，
// 以 MessageBoxW 顯示結果（對應 Windows 網路診斷精靈的互動），完成後回傳 S_OK。
// incident 內容（network_incidents_ 的字串）第一個字元是種類，不從內容推斷：'W'＋網址（Web／連線能力／WinSock）、
// 'D'＋"<記錄類型>:<主機>"（DNS）、'S'＋UNC 路徑（共用資料夾）、'N'＋"<診斷類別>\0<目標網址或空字串>\0<屬性摘要>"（NdfCreateIncident；
// 客體字串以 NUL 結尾，欄位內不會有 NUL）。
namespace {
constexpr std::uint32_t invalid=0x80070057U,no_memory=0x8007000eU;
constexpr std::uint32_t bad_param=0x8008F905U,no_helper_class=0x8008F901U; // NDF_E_BAD_PARAM、NDF_E_NOHELPERCLASS
struct Target {std::string host;std::string port;bool valid{};};
Target parse_target(std::u16string_view url){
    Target result;const auto scheme_end=url.find(u"://");if(scheme_end==url.npos || !scheme_end)return result;
    auto scheme=utf16_to_utf8_lossy(url.substr(0,scheme_end));for(auto& c:scheme)c=static_cast<char>(c>='A' && c<='Z'?c+32:c);
    auto rest=url.substr(scheme_end+3);const auto end=rest.find_first_of(u"/?#");auto authority=rest.substr(0,end);
    if(const auto at=authority.rfind(u'@');at!=authority.npos)authority.remove_prefix(at+1);
    std::u16string host,port;
    if(authority.starts_with(u"[")){const auto close=authority.find(u']');if(close==authority.npos)return result;host=std::u16string(authority.substr(1,close-1));
        if(close+1<authority.size() && authority[close+1]==u':')port=std::u16string(authority.substr(close+2));}
    else {const auto colon=authority.rfind(u':');host=std::u16string(authority.substr(0,colon));if(colon!=authority.npos)port=std::u16string(authority.substr(colon+1));}
    if(host.empty())return result;
    result.host=utf16_to_utf8_lossy(host);result.port=port.empty()?(scheme=="https"?"443":scheme=="ftp"?"21":"80"):utf16_to_utf8_lossy(port); // 孤立代理字元換成 U+FFFD，交給名稱解析判定失敗
    result.valid=std::all_of(result.port.begin(),result.port.end(),[](char c){return c>='0' && c<='9';}) && !result.port.empty();
    return result;
}
// UNC 路徑（\\server\share[\...] 或 \\?\UNC\server\share[\...]）的伺服器名稱；不是共用資料夾路徑時回空字串。
std::u16string unc_server(std::u16string_view path){
    if(!path.starts_with(u"\\\\"))return {};
    path.remove_prefix(2);
    if(path.size()>=6 && path[0]==u'?' && path[1]==u'\\' && (path[2]==u'U' || path[2]==u'u') && (path[3]==u'N' || path[3]==u'n') && (path[4]==u'C' || path[4]==u'c') && path[5]==u'\\')path.remove_prefix(6);
    const auto slash=path.find(u'\\');if(!slash || slash==path.npos || slash+1>=path.size() || path[slash+1]==u'\\')return {};
    const auto server=path.substr(0,slash);if(server==u"." || server==u"?" || server.find_first_of(u"/:*?\"<>|")!=server.npos)return {};
    return std::u16string(server);
}
std::u16string dns_type_name(std::uint16_t type){
    switch(type){
    case 0:return u"一般名稱解析";case 1:return u"A";case 2:return u"NS";case 5:return u"CNAME";case 6:return u"SOA";case 12:return u"PTR";
    case 15:return u"MX";case 16:return u"TXT";case 28:return u"AAAA";case 33:return u"SRV";default:return u"類型 "+utf8_to_utf16_lossy(std::to_string(type));
    }
}
#if !defined(_WIN32)
// 回傳診斷文字；逾時上限 3 秒，不保留任何連線。
std::u16string diagnose(const Target& target){
    std::u16string report=u"目標主機："+utf8_to_utf16_lossy(target.host)+u"，連接埠 "+utf8_to_utf16_lossy(target.port)+u"\n\n";
    addrinfo hints{};hints.ai_family=AF_UNSPEC;hints.ai_socktype=SOCK_STREAM;addrinfo* list=nullptr;
    const auto status=::getaddrinfo(target.host.c_str(),target.port.c_str(),&hints,&list);
    if(status || !list){report+=u"名稱解析：失敗（"+utf8_to_utf16_lossy(::gai_strerror(status))+u"）\n\n結論：無法解析主機名稱，請確認網址與 DNS 設定。";return report;}
    unsigned addresses=0;for(auto* item=list;item;item=item->ai_next)++addresses;
    report+=u"名稱解析：成功（"+utf8_to_utf16_lossy(std::to_string(addresses))+u" 個位址）\n";
    bool connected=false;int last_error=0;const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    for(auto* item=list;item && !connected && std::chrono::steady_clock::now()<deadline;item=item->ai_next){
        const int fd=::socket(item->ai_family,item->ai_socktype,item->ai_protocol);if(fd<0){last_error=errno;continue;}
        (void)::fcntl(fd,F_SETFL,::fcntl(fd,F_GETFL)|O_NONBLOCK);(void)::fcntl(fd,F_SETFD,FD_CLOEXEC);
        if(::connect(fd,item->ai_addr,item->ai_addrlen)==0)connected=true;
        else if(errno==EINPROGRESS){
            const auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
            pollfd waiting{fd,POLLOUT,0};
            if(remaining>0 && ::poll(&waiting,1,static_cast<int>(remaining))>0){int error=0;socklen_t size=sizeof error;(void)::getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&size);if(!error)connected=true;else last_error=error;}
            else last_error=ETIMEDOUT;
        }else last_error=errno;
        ::close(fd);
    }
    ::freeaddrinfo(list);
    if(connected)report+=u"TCP 連線：成功\n\n結論：目前可以連到這個網站；若頁面仍無法載入，問題可能在網站本身或代理設定。";
    else report+=u"TCP 連線：失敗（"+utf8_to_utf16_lossy(last_error==ETIMEDOUT?std::string{"逾時"}:std::string(std::strerror(last_error)))+u"）\n\n結論：主機名稱可解析但無法建立連線，請檢查防火牆、代理或網路連線。";
    return report;
}
// DNS 診斷：記錄類型 0（DNS_TYPE_ZERO）以系統解析器（含 hosts）解析位址，其他類型以 DNS 查詢該類型的記錄；列出前 8 筆結果。
std::u16string diagnose_dns(const std::string& host,std::uint16_t type){
    std::u16string report=u"主機名稱："+utf8_to_utf16_lossy(host)+u"，查詢："+dns_type_name(type)+u"\n\n";
    const auto numeric=[](int family,const void* address){char text[INET6_ADDRSTRLEN]{};return ::inet_ntop(family,address,text,sizeof text)?utf8_to_utf16_lossy(text):std::u16string(u"？");};
    std::vector<std::u16string> answers;
    if(!type){
        addrinfo hints{};hints.ai_family=AF_UNSPEC;hints.ai_socktype=SOCK_STREAM;addrinfo* list=nullptr;
        const auto status=::getaddrinfo(host.c_str(),nullptr,&hints,&list);
        if(status || !list){if(list)::freeaddrinfo(list);
            return report+u"名稱解析：失敗（"+utf8_to_utf16_lossy(::gai_strerror(status))+u"）\n\n結論：無法解析這個主機名稱，請確認名稱拼寫與 DNS 伺服器設定。";}
        for(auto* item=list;item && answers.size()<8;item=item->ai_next){
            if(item->ai_family==AF_INET)answers.push_back(numeric(AF_INET,&reinterpret_cast<const sockaddr_in*>(item->ai_addr)->sin_addr));
            else if(item->ai_family==AF_INET6)answers.push_back(numeric(AF_INET6,&reinterpret_cast<const sockaddr_in6*>(item->ai_addr)->sin6_addr));
        }
        ::freeaddrinfo(list);
    }else{
        try{
            for(const auto& record:dns_detail::query(host,type,0)){
                if(record.section!=1 || answers.size()>=8)continue;
                if(record.type==1 && record.bytes.size()==4)answers.push_back(numeric(AF_INET,record.bytes.data()));
                else if(record.type==28 && record.bytes.size()==16)answers.push_back(numeric(AF_INET6,record.bytes.data()));
                else if(!record.names.empty())answers.push_back(dns_type_name(record.type)+u" "+utf8_to_utf16_lossy(record.names.front()));
                else answers.push_back(dns_type_name(record.type)+u"（"+utf8_to_utf16_lossy(std::to_string(record.bytes.size()))+u" 位元組資料）");
            }
        }catch(const dns_detail::Error& error){
            const auto reason=error.code==9003?u"名稱不存在":error.code==9501?u"這個名稱沒有此類型的記錄":error.code==1460?u"DNS 伺服器沒有回應（逾時）":error.code==87?u"名稱無效":u"DNS 伺服器查詢失敗";
            return report+u"DNS 查詢：失敗（"+std::u16string(reason)+u"）\n\n結論："+(error.code==9501?u"名稱存在但沒有所要的記錄，請確認記錄類型與 DNS 區域設定。":u"無法取得這個名稱的記錄，請確認名稱拼寫與 DNS 伺服器設定。");
        }
    }
    report+=u"名稱解析：成功\n";for(const auto& answer:answers)report+=u"  "+answer+u"\n";
    return report+u"\n結論：名稱解析正常；若連線仍有問題，請檢查目標服務本身或防火牆。";
}
#endif
std::u16string run_diagnosis(const Target& target,bool external){
    if(!target.valid)return u"無法取得要診斷的主機名稱。";
    if(!external)return u"這個沙箱未允許外部網路存取，無法執行連線診斷。";
#if !defined(_WIN32)
    return diagnose(target);
#else
    return u"此平台未提供網路診斷後端。";
#endif
}
// 依 incident 的種類產生診斷報告（見上方說明的格式）。
std::u16string incident_report(const std::u16string& incident,bool external){
    if(incident.empty())return u"診斷資料不完整。";
    const auto body=std::u16string_view(incident).substr(1);
    switch(incident.front()){
    case u'D':{
        const auto colon=body.find(u':');std::uint32_t type=0;
        for(std::size_t at=0;at<colon && at<body.size();++at)type=type*10U+static_cast<std::uint32_t>(body[at]-u'0');
        const auto host=utf16_to_utf8_lossy(body.substr(colon==body.npos?body.size():colon+1));
        if(!external)return u"主機名稱："+utf8_to_utf16_lossy(host)+u"\n\n這個沙箱未允許外部網路存取，無法執行名稱解析診斷。";
#if !defined(_WIN32)
        return diagnose_dns(host,static_cast<std::uint16_t>(type));
#else
        return u"此平台未提供網路診斷後端。";
#endif
    }
    case u'N':{
        const auto first=body.find(u'\0'),second=first==body.npos?body.npos:body.find(u'\0',first+1);
        if(second==body.npos)return u"診斷資料不完整。";
        const auto target=body.substr(first+1,second-first-1);
        auto report=u"診斷類別："+std::u16string(body.substr(0,first))+u"\n"+std::u16string(body.substr(second+1))+u"\n";
        if(target.empty())return report+u"屬性中沒有可測試的網路目標（網址或含連接埠的通訊端位址），未執行連線測試。";
        return report+run_diagnosis(parse_target(target),external);
    }
    case u'S':{
        Target target;target.host=utf16_to_utf8_lossy(unc_server(body));target.port="445";target.valid=!target.host.empty(); // SMB
        return u"共用資料夾："+std::u16string(body)+u"\n\n"+run_diagnosis(target,external);
    }
    case u'W':{
        const auto target=parse_target(body);
        if(!target.valid)return u"無法從網址取得主機名稱：\n"+std::u16string(body);
        return run_diagnosis(target,external);
    }
    default:return u"診斷資料不完整。";
    }
}
}
std::span<const WindowsServiceDescriptor> network_diagnostic_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"ndfapi.dll","NdfCreateWebIncident",2},{"ndfapi.dll","NdfExecuteDiagnosis",2},{"ndfapi.dll","NdfCloseIncident",1},
        {"ndfapi.dll","NdfCreateConnectivityIncident",1},{"ndfapi.dll","NdfCreateWinSockIncident",6,0,0,4},
        {"ndfapi.dll","NdfCreateDNSIncident",3,0,0,2},{"ndfapi.dll","NdfCreateSharingIncident",2},{"ndfapi.dll","NdfCreateWebIncidentEx",4,0,0,2},
        {"ndfapi.dll","NdfCreateIncident",4,0,0,2}
    };return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_network_diagnostics(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    // 建立 incident：先清除輸出控制代碼，再記錄診斷目標。
    const auto create=[&](std::uint64_t out,std::u16string incident){
        if(network_incidents_.size()>=1024)return finish(no_memory);
        const auto handle=runtime_.allocate_wait_handle();network_incidents_.emplace(handle,std::move(incident));memory.store(GuestAddress{out},bits,handle);return finish(0);
    };
    const auto clear_output=[&](std::uint64_t out){memory.check(GuestAddress{out},unit,Access::Write);memory.store(GuestAddress{out},bits,0);};
    try{
        if(name=="NdfCreateWebIncident" || name=="NdfCreateWebIncidentEx"){
            // NdfCreateWebIncidentEx(url, useWinHTTP, moduleName, handle)：useWinHTTP 選擇 Windows 端的診斷 API（這裡一律以宿主原生名稱解析與 TCP 測試），
            // moduleName 是套用應用程式專屬篩選規則的模組路徑，NULL 時自動偵測；兩者不改變診斷目標。
            const bool extended=name=="NdfCreateWebIncidentEx";const auto out=arg(extended?3:1);
            if(!arg(0) || !out)return finish(bad_param);clear_output(out);
            const auto url=read_utf16(memory,GuestAddress{arg(0)},2084);if(url.empty())return finish(bad_param); // 無法解析的網址在執行時回報
            if(extended && arg(2))(void)read_utf16(memory,GuestAddress{arg(2)},32767);
            return create(out,u"W"+url);
        }
        if(name=="NdfCreateDNSIncident"){
            // (hostname, WORD queryType, handle)：queryType 為 windns.h 的記錄類型，DNS_TYPE_ZERO（0）表示一般名稱解析。
            const auto out=arg(2);if(!arg(0) || !out)return finish(bad_param);clear_output(out);
            const auto host=read_utf16(memory,GuestAddress{arg(0)},256);if(host.empty() || host.size()>255)return finish(bad_param);
            return create(out,u"D"+utf8_to_utf16_lossy(std::to_string(static_cast<std::uint32_t>(arg(1))&0xffffU))+u":"+host);
        }
        if(name=="NdfCreateSharingIncident"){
            // (UNCPath, handle)：完整的 UNC 路徑（\\server\folder\file.ext）；診斷伺服器名稱解析與 SMB（TCP 445）連線。
            const auto out=arg(1);if(!arg(0) || !out)return finish(bad_param);clear_output(out);
            const auto path=read_utf16(memory,GuestAddress{arg(0)},32767);if(unc_server(path).empty())return finish(bad_param);
            return create(out,u"S"+path);
        }
        if(name=="NdfCreateIncident"){
            // (helperClassName, celt, HELPER_ATTRIBUTE* attributes, handle)：開發者測試用的通用建立。HELPER_ATTRIBUTE 為 {LPWSTR pwszName; ATTRIBUTE_TYPE type; union}，
            // x64 144 位元組（union 在 16）、x86 136 位元組（union 在 8）。內建診斷類別的名稱與屬性未公開，因此以屬性推導目標：
            // 第一個連接埠非 0 的 AT_SOCKADDR（AF_INET／AF_INET6）測試該位址的 TCP 連線，否則第一個像網址的 AT_STRING；執行時一併列出類別與屬性。
            const auto out=arg(3);if(!out)return finish(bad_param);clear_output(out);
            if(!arg(0))return finish(no_helper_class);
            const auto helper=read_utf16(memory,GuestAddress{arg(0)},256);if(helper.empty())return finish(no_helper_class);
            const auto count=static_cast<std::uint32_t>(arg(1));if((count && !arg(2)) || count>1024)return finish(bad_param);
            const unsigned stride=x86_?136U:144U,value_at=x86_?8U:16U;
            std::u16string target,summary;
            for(std::uint32_t i=0;i<count;++i){
                const auto at=arg(2)+static_cast<std::uint64_t>(i)*stride;memory.check(GuestAddress{at},stride,Access::Read);
                const auto name_pointer=memory.load(GuestAddress{at},bits);const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{at+unit},32));
                const auto value=at+value_at;
                const auto field=name_pointer?read_utf16_truncated(memory,GuestAddress{name_pointer},256):std::u16string{};
                std::u16string text;
                const auto number=[&](unsigned width,bool is_signed){
                    const auto raw=memory.load(GuestAddress{value},static_cast<std::uint8_t>(width));
                    if(!is_signed || width==64)return utf8_to_utf16_lossy(is_signed?std::to_string(static_cast<std::int64_t>(raw)):std::to_string(raw));
                    const auto shift=64U-width;return utf8_to_utf16_lossy(std::to_string(static_cast<std::int64_t>(raw<<shift)>>shift));
                };
                switch(type){
                case 1:text=memory.load(GuestAddress{value},32)?u"TRUE":u"FALSE";break; // AT_BOOLEAN
                case 2:text=number(8,true);break;case 3:text=number(8,false);break;case 4:text=number(16,true);break;case 5:text=number(16,false);break;
                case 6:text=number(32,true);break;case 7:text=number(32,false);break;case 8:text=number(64,true);break;case 9:text=number(64,false);break;
                case 10:{ // AT_STRING
                    const auto pointer=memory.load(GuestAddress{value},bits);text=pointer?read_utf16_truncated(memory,GuestAddress{pointer},2084):std::u16string{};
                    if(target.empty() && text.find(u"://")!=text.npos && parse_target(text).valid)target=text;
                    break;}
                case 11:case 12:{ // AT_GUID、AT_LIFE_TIME（兩個 FILETIME）
                    std::array<std::uint8_t,16> bytes{};memory.read(GuestAddress{value},bytes);
                    static constexpr char hex[]="0123456789abcdef";for(const auto byte:bytes){text+=static_cast<char16_t>(hex[byte>>4]);text+=static_cast<char16_t>(hex[byte&15]);}
                    break;}
                case 13:{ // AT_SOCKADDR：DIAG_SOCKADDR {USHORT family; CHAR data[126]}，data 為 sockaddr 去掉 family 的部分
                    std::array<std::uint8_t,128> address{};memory.read(GuestAddress{value},address);
                    const unsigned family=address[0]|(static_cast<unsigned>(address[1])<<8),port=(static_cast<unsigned>(address[2])<<8)|address[3];
                    std::u16string host;
                    if(family==2){for(unsigned b=0;b<4;++b){if(b)host+=u'.';host+=utf8_to_utf16_lossy(std::to_string(address[4+b]));}}
                    else if(family==23){
                        static constexpr char hex[]="0123456789abcdef";
                        for(unsigned group=0;group<8;++group){if(group)host+=u':';const unsigned word=(static_cast<unsigned>(address[8+group*2])<<8)|address[9+group*2];bool started=false;
                            for(int nibble=3;nibble>=0;--nibble){const auto digit=(word>>(nibble*4))&15U;if(digit || started || !nibble){host+=static_cast<char16_t>(hex[digit]);started=true;}}}
                    }
                    text=host.empty()?u"位址家族 "+utf8_to_utf16_lossy(std::to_string(family)):(family==23?u"["+host+u"]":host)+u":"+utf8_to_utf16_lossy(std::to_string(port));
                    if(target.empty() && !host.empty() && port)target=u"tcp://"+text+u"/";
                    break;}
                case 14:{ // AT_OCTET_STRING {DWORD dwLength; BYTE* lpValue}
                    const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{value},32));const auto pointer=memory.load(GuestAddress{value+unit},bits);
                    if(length && !pointer)return finish(bad_param);if(length)memory.check(GuestAddress{pointer},length,Access::Read);
                    text=utf8_to_utf16_lossy(std::to_string(length))+u" 位元組";break;}
                default:return finish(bad_param); // AT_INVALID 或未知類型
                }
                if(i<32)summary+=u"  "+(field.empty()?std::u16string(u"（未命名）"):field)+u"＝"+text+u"\n";
            }
            if(count>32)summary+=u"  （另有 "+utf8_to_utf16_lossy(std::to_string(count-32))+u" 個屬性）\n";
            std::u16string incident=u"N"+helper;incident.push_back(0);incident+=target;incident.push_back(0);
            incident+=summary.empty()?std::u16string(u"  （沒有屬性）\n"):summary;
            return create(out,std::move(incident));
        }
        if(name=="NdfCreateConnectivityIncident" || name=="NdfCreateWinSockIncident"){
            // 連線能力事件：以 Windows 連線探測用的網址為診斷目標。WinSock 事件：(SOCKET, LPCWSTR host, USHORT port, LPCWSTR appId, SID*, NDFHANDLE*)，
            // 以主機與連接埠為目標；主機省略時原本取 socket 的對端，這裡不查 socket，回 E_INVALIDARG。
            const bool socket=name=="NdfCreateWinSockIncident";const auto out=arg(socket?5:0);
            if(!out)return finish(bad_param);clear_output(out);
            std::u16string url=u"http://www.msftconnecttest.com/";
            if(socket){
                const auto host=arg(1)?read_utf16(memory,GuestAddress{arg(1)},256):std::u16string{};if(host.empty())return finish(bad_param);
                const auto port=static_cast<std::uint32_t>(arg(2))&0xffffU;
                url=u"http://"+(host.find(u':')!=host.npos && !host.starts_with(u"[")?u"["+host+u"]":host)+(port?u":"+utf8_to_utf16_lossy(std::to_string(port)):u"")+u"/";
            }
            return create(out,u"W"+url);
        }
        // 不存在的控制代碼：NdfExecuteDiagnosis 依文件回 E_HANDLE；NdfCloseIncident 的文件只列 S_OK，沿用 E_INVALIDARG。
        const auto found=network_incidents_.find(arg(0));if(found==network_incidents_.end())return finish(name=="NdfExecuteDiagnosis"?0x80070006U:invalid);
        if(name=="NdfCloseIncident"){network_incidents_.erase(found);return finish(0);}
        // NdfExecuteDiagnosis：在呼叫端視窗上顯示診斷結果，使用者關閉後回傳。
        const auto report=incident_report(found->second,runtime_.network.external_io);
        const auto owner=dialog_owner(arg(1)).value_or(0);
        const auto text=utf16_bytes(report),caption=utf16_bytes(u"Windows 網路診斷");
        const auto scratch=allocate_heap(memory,text.size()+caption.size());if(!scratch)return finish(no_memory);
        memory.write(GuestAddress{scratch},text);memory.write(GuestAddress{scratch+text.size()},caption);
        start_callbacks(state,memory,{{resolve("user32.dll","MessageBoxW").value,{owner,scratch,scratch+text.size(),0x40U}}},Continuation::ReturnZeroFreeHeap,scratch);
        return std::nullopt;
    }catch(const MemoryFault&){return finish(invalid);}catch(const std::bad_alloc&){return finish(no_memory);}
    catch(const std::invalid_argument&){return finish(bad_param);} // 字串超過上限且沒有結尾 NUL
}
}
