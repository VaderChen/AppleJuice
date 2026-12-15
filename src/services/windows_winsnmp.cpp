// wsnmp32.dll：WinSNMP 2.0（winsnmp.h）。工作階段、實體、內容、PDU 與變數繫結清單都是本程序內的資源，依建立它們的工作階段管理，
// SnmpClose／SnmpCleanup 一併釋放。傳輸層只有 UDP／IPv4（SNMPv1／SNMPv2c 社群字串），訊息依 snmp_ber.hpp 編解碼：
// - 請求（Get／GetNext／Set／GetBulk／Inform）送出後在工作階段的 socket（或來源實體的接聽 socket）等待回應，依目的實體的逾時
//   （百分之一秒）與重試次數重送；全部逾時以 wParam=SNMPAPI_TL_TIMEOUT、lParam=request id 通知。回應以 wParam=0、lParam=request id 通知，
//   再由 SnmpRecvMsg 取出。重送模式為 SNMPAPI_OFF 時不重送也不逾時。
// - SnmpListen(Ex) 讓實體在自己的埠接收訊息（代理程式角色）；SnmpRegister 在 UDP 162 接收 Trap／Inform，依登錄的來源位址、
//   社群字串與 snmpTrapOID 前綴分送給符合的工作階段。
// - 通知送往 SnmpOpen／SnmpCreateSession 指定的視窗（PostMessage）或回呼，交給既有的依序通知派送器在工作執行緒執行。
// - SNMPAPI_TRANSLATED 模式需要友善名稱資料庫，沙箱沒有這份資料庫，名稱一律回 SNMPAPI_ENTITY_UNKNOWN／SNMPAPI_CONTEXT_UNKNOWN；
//   UNTRANSLATED_V1／V2 依字面位址（或主機名稱）建立 SNMPv1／SNMPv2c 實體。送往 SNMPv1 實體的 SNMPv2 通知依 RFC 3584 轉成 Trap-PDU，
//   GetBulk 轉成 GetNext；收到的 SNMPv1 Trap 轉成 SNMPv2 通知格式。
// - 交給應用程式的描述元（smiOCTETS／smiOID 的 ptr）以程序堆積配置，SnmpFreeDescriptor 釋放。
// 實作政策：實體預設逾時 500（5 秒）、重試 3 次；每個工作階段最多保留 1024 則待取訊息與 1024 個未完成請求。
#include "x64arm/windows_services.hpp"
#include "snmp_ber.hpp"
#include "processor_registry.hpp"
#include "x64arm/processor_information.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_default_environment.hpp"
#include "x64arm/windows_version.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace x64arm {
namespace winsnmp {
using Clock=std::chrono::steady_clock; // mgmtapi 的同步請求
using OidValue=std::vector<std::uint32_t>;
using OctetValue=std::vector<std::uint8_t>;
constexpr std::uint32_t success=1,failure=0;
enum : std::uint32_t {alloc_error=2,context_invalid=3,context_unknown=4,entity_invalid=5,entity_unknown=6,index_invalid=7,noop=8,oid_invalid=9,
    operation_invalid=10,output_truncated=11,pdu_invalid=12,session_invalid=13,syntax_invalid=14,vbl_invalid=15,mode_invalid=16,size_invalid=17,
    not_initialized=18,message_invalid=19,hwnd_invalid=20,other_error=99,tl_not_available=102,tl_resource_error=103,tl_undeliverable=104,
    tl_invalid_param=106,tl_in_use=107,tl_timeout=108,tl_pdu_too_big=109};
struct Error {std::uint32_t code;};
struct Endpoint {std::array<std::uint8_t,4> address{};std::uint16_t port{};bool operator==(const Endpoint&) const=default;};
// local 是建立時綁定的本機位址與埠（0 表示由系統指定）。
struct Socket {
    int fd{-1};Endpoint local;
    explicit Socket(int value):fd(value){}
    ~Socket(){if(fd>=0)::close(fd);}
    Socket(const Socket&)=delete;Socket& operator=(const Socket&)=delete;
};
// destination：要求核心附上資料包實際送達的本機位址（IP_RECVDSTADDR），用於 Trap 的目的實體比對。
std::shared_ptr<Socket> open_udp(const Endpoint& local,bool destination=false){
    const int fd=::socket(AF_INET,SOCK_DGRAM,0);if(fd<0)throw Error{tl_resource_error};
    auto socket=std::make_shared<Socket>(fd);socket->local=local;
    const int flags=::fcntl(fd,F_GETFL,0);
    if(flags<0 || ::fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0 || ::fcntl(fd,F_SETFD,FD_CLOEXEC)<0)throw Error{tl_resource_error};
    if(destination){const int on=1;(void)::setsockopt(fd,IPPROTO_IP,IP_RECVDSTADDR,&on,sizeof(on));} // 不支援時目的位址視為未知
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(local.port);std::memcpy(&address.sin_addr,local.address.data(),4);
    if(::bind(fd,reinterpret_cast<const sockaddr*>(&address),sizeof(address))<0)throw Error{errno==EADDRINUSE?tl_in_use:tl_resource_error};
    return socket;
}
bool send_to(const Socket& socket,const Endpoint& target,std::span<const std::uint8_t> data){
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(target.port);std::memcpy(&address.sin_addr,target.address.data(),4);
    return ::sendto(socket.fd,data.data(),data.size(),0,reinterpret_cast<const sockaddr*>(&address),sizeof(address))==static_cast<ssize_t>(data.size());
}
// 非阻塞讀完目前已到達的資料包（每次輪詢最多 256 個）；錯誤（含 EAGAIN）留待下次輪詢。第三個引數是送達的本機位址（未知時為 0.0.0.0）。
template<class Deliver> void drain(const Socket& socket,std::vector<std::uint8_t>& buffer,Deliver&& deliver){
    for(unsigned count=0;count<256;++count){
        sockaddr_in from{};iovec io{buffer.data(),buffer.size()};
        alignas(cmsghdr) std::uint8_t control[CMSG_SPACE(sizeof(in_addr))]{};
        msghdr message{};message.msg_name=&from;message.msg_namelen=sizeof(from);message.msg_iov=&io;message.msg_iovlen=1;
        message.msg_control=control;message.msg_controllen=sizeof(control);
        const auto n=::recvmsg(socket.fd,&message,MSG_DONTWAIT);
        if(n<0)return;
        if(from.sin_family!=AF_INET || (message.msg_flags&MSG_TRUNC))continue;
        Endpoint source;std::memcpy(source.address.data(),&from.sin_addr,4);source.port=ntohs(from.sin_port);
        std::array<std::uint8_t,4> to{};
        if(!(message.msg_flags&MSG_CTRUNC))for(auto* c=CMSG_FIRSTHDR(&message);c;c=CMSG_NXTHDR(&message,c))
            if(c->cmsg_level==IPPROTO_IP && c->cmsg_type==IP_RECVDSTADDR && c->cmsg_len>=CMSG_LEN(sizeof(in_addr)))std::memcpy(to.data(),CMSG_DATA(c),4);
        deliver(source,std::span<const std::uint8_t>(buffer.data(),static_cast<std::size_t>(n)),to);
    }
}
std::uint64_t ticks_after(std::uint64_t now,std::uint64_t delay){return delay>UINT64_MAX-now?UINT64_MAX:now+delay;}
// 送往 target 時系統會使用的本機 IPv4 位址（UDP connect 只查路由，不送出資料）；取不到時為 0.0.0.0。
std::array<std::uint8_t,4> route_source(const Endpoint& target){
    std::array<std::uint8_t,4> out{};
    const int fd=::socket(AF_INET,SOCK_DGRAM,0);if(fd<0)return out;
    sockaddr_in to{};to.sin_family=AF_INET;to.sin_port=htons(target.port?target.port:162);std::memcpy(&to.sin_addr,target.address.data(),4);
    if(::connect(fd,reinterpret_cast<const sockaddr*>(&to),sizeof(to))==0){
        sockaddr_in local{};socklen_t length=sizeof(local);
        if(::getsockname(fd,reinterpret_cast<sockaddr*>(&local),&length)==0)std::memcpy(out.data(),&local.sin_addr,4);
    }
    ::close(fd);return out;
}
struct Received {Endpoint source,destination;std::uint32_t version{};OctetValue community;snmp::Pdu pdu;};
// deadline 與 timeout_ticks 以排程時鐘（runtime_.clock_ticks，100 奈秒）計算，虛擬時鐘下也會依排程推進逾時。
struct Request {std::int32_t id{};Endpoint target,source;std::vector<std::uint8_t> packet;std::shared_ptr<Socket> socket;std::uint64_t deadline{UINT64_MAX},timeout_ticks{};std::uint32_t retries{};};
struct Filter {std::optional<Endpoint> source,destination;std::optional<OctetValue> community;std::optional<OidValue> notification;bool operator==(const Filter&) const=default;};
struct Session {std::uint64_t window{},callback{},client{};std::uint32_t message{},last_error{};std::shared_ptr<Socket> socket;std::deque<Received> inbox;std::vector<Request> requests;std::vector<Filter> filters;};
struct Entity {std::uint64_t session{};Endpoint endpoint;std::uint32_t version{1},timeout{500},retry{3};std::shared_ptr<Socket> listener;};
struct Context {std::uint64_t session{};OctetValue community;};
struct PduItem {std::uint64_t session{};snmp::Pdu pdu;};
struct Vbl {std::uint64_t session{};std::vector<snmp::VarBind> bindings;};
// IPv4 字面位址，或允許外部 I/O 時以名稱解析（只取 IPv4）。
std::optional<Endpoint> resolve_ipv4(const std::string& text,bool external,std::uint16_t port){
    Endpoint endpoint;endpoint.port=port;in_addr literal{};
    if(::inet_pton(AF_INET,text.c_str(),&literal)==1){std::memcpy(endpoint.address.data(),&literal,4);return endpoint;}
    if(text.empty() || !external)return std::nullopt;
    addrinfo hints{};hints.ai_family=AF_INET;hints.ai_socktype=SOCK_DGRAM;addrinfo* list=nullptr;
    if(::getaddrinfo(text.c_str(),nullptr,&hints,&list)!=0 || !list){if(list)::freeaddrinfo(list);return std::nullopt;}
    std::memcpy(endpoint.address.data(),&reinterpret_cast<const sockaddr_in*>(list->ai_addr)->sin_addr,4);::freeaddrinfo(list);
    return endpoint;
}
// 點分十進位的子識別碼（不含開頭 '.'）；空白、非數字、溢位或超過 128 個子識別碼都無效。
std::optional<OidValue> parse_dotted(std::string_view text){
    OidValue oid;std::uint64_t value=0;bool digits=false;
    for(const char c:text){
        if(c>='0' && c<='9'){value=value*10+static_cast<unsigned>(c-'0');if(value>UINT32_MAX)return std::nullopt;digits=true;}
        else if(c=='.'){if(!digits)return std::nullopt;oid.push_back(static_cast<std::uint32_t>(value));value=0;digits=false;if(oid.size()>snmp::max_oid_length)return std::nullopt;}
        else return std::nullopt;
    }
    if(!digits)return std::nullopt;
    oid.push_back(static_cast<std::uint32_t>(value));
    if(oid.size()>snmp::max_oid_length)return std::nullopt;
    return oid;
}
std::string dotted(const OidValue& oid){
    std::string text;for(std::size_t i=0;i<oid.size();++i){if(i)text+='.';text+=std::to_string(oid[i]);}return text;
}
// mgmtapi：SnmpMgrOpen 的工作階段（SNMPv1）與 SnmpMgrTrapListen 收到的 Trap（一律以 SNMPv1 Trap-PDU 欄位保存）。
struct MgrSession {Endpoint agent;OctetValue community;std::uint32_t timeout_ms{},retries{};std::shared_ptr<Socket> socket;};
struct MgrTrap {Endpoint source;OctetValue community;snmp::Pdu pdu;};
// mgmtapi 的同步請求：送出後以 poll 等待同一代理程式回應相同 request id 的 SNMPv1 GetResponse，逾時依重試次數重送，
// 每次重送的等待時間加倍（SnmpMgrOpen 的 nTimeOut／nRetries 語義）；任何一次送出的回應都接受。與同步的 IcmpSendEcho 相同，在呼叫執行緒上等待。
std::optional<snmp::Message> exchange(const Socket& socket,const Endpoint& agent,std::span<const std::uint8_t> packet,std::int32_t id,
        std::uint32_t timeout_ms,std::uint32_t retries,std::vector<std::uint8_t>& buffer){
    if(buffer.size()!=65536)buffer.resize(65536);
    std::uint64_t wait=timeout_ms;
    for(std::uint32_t attempt=0;attempt<=retries;++attempt,wait=std::min<std::uint64_t>(wait*2,INT32_MAX)){
        if(!send_to(socket,agent,packet))throw Error{tl_undeliverable};
        const auto end=Clock::now()+std::chrono::milliseconds(static_cast<std::int64_t>(wait));
        for(;;){
            const auto now=Clock::now();if(now>=end)break;
            pollfd entry{socket.fd,POLLIN,0};
            const auto left=std::chrono::duration_cast<std::chrono::milliseconds>(end-now).count()+1;
            const int ready=::poll(&entry,1,static_cast<int>(std::min<std::int64_t>(left,INT32_MAX)));
            if(ready<0){if(errno==EINTR)continue;throw Error{tl_resource_error};}
            if(!ready)continue;
            std::optional<snmp::Message> found;
            drain(socket,buffer,[&](const Endpoint& from,std::span<const std::uint8_t> data,const std::array<std::uint8_t,4>&){
                if(found || !(from==agent))return;
                try{auto m=snmp::decode(data);if(m.version==0 && m.pdu.type==snmp::Response && m.pdu.request_id==id)found=std::move(m);}catch(const snmp::BerError&){}
            });
            if(found)return found;
        }
    }
    return std::nullopt;
}
// snmp.h 結構（pshpack4）：AsnObjectIdentifier｛UINT idLength; UINT* ids（+4）｝x86 8／x64 12；AsnOctetString｛BYTE* stream; UINT length; BOOL dynamic｝
// x86 12／x64 16；AsnAny｛BYTE asnType; union（+4）｝x86 16／x64 20；SnmpVarBind｛name; value｝x86 24／x64 32；SnmpVarBindList｛SnmpVarBind* list; UINT len｝。
// 交給應用程式的記憶體以程序堆積配置，與 snmpapi.dll 的 SnmpUtilMemFree／SnmpUtilVarBindListFree 相同來源（snmp_utilities.inc）。
struct AsnGuest {
    GuestMemory& memory;bool x86;
    std::function<std::uint64_t(std::size_t)> allocate;std::function<void(std::uint64_t)> release;
    unsigned unit() const {return x86?4U:8U;}
    unsigned list_size() const {return unit()+4;} // SnmpVarBindList｛SnmpVarBind* list; UINT len｝：x86 8、x64 12
    std::uint8_t bits() const {return static_cast<std::uint8_t>(unit()*8);}
    std::uint64_t oid_size() const {return x86?8U:12U;}
    std::uint64_t octets_size() const {return x86?12U:16U;}
    std::uint64_t any_size() const {return x86?16U:20U;}
    std::uint64_t bind_size() const {return oid_size()+any_size();}
    std::uint32_t u32(std::uint64_t p) const {return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));}
    std::uint64_t ptr(std::uint64_t p) const {return memory.load(GuestAddress{p},bits());}
    void zero(std::uint64_t p,std::uint64_t size) const {memory.write(GuestAddress{p},std::vector<std::uint8_t>(static_cast<std::size_t>(size)));}
    std::uint64_t block(std::span<const std::uint8_t> bytes) const {
        if(bytes.empty())return 0;
        const auto at=allocate(bytes.size());if(!at)throw std::bad_alloc();
        memory.write(GuestAddress{at},bytes);return at;
    }
    // 與 snmpapi 的 SnmpUtilAsnAnyFree 相同：這些型別的值是 AsnOctetString。
    static bool string_type(std::uint8_t type){return type==snmp::Octets || type==snmp::Bits || type==snmp::IpAddress || type==snmp::Opaque || type==0x30;}
    OidValue read_oid(std::uint64_t p) const {
        const auto count=u32(p);const auto ids=ptr(p+4);
        if(!count)return {};
        if(count>snmp::max_oid_length || !ids)throw std::invalid_argument("AsnObjectIdentifier");
        std::vector<std::uint8_t> raw(count*4U);memory.read(GuestAddress{ids},raw);
        OidValue out(count);
        for(std::size_t i=0;i<count;++i)out[i]=std::uint32_t{raw[i*4]}|(std::uint32_t{raw[i*4+1]}<<8)|(std::uint32_t{raw[i*4+2]}<<16)|(std::uint32_t{raw[i*4+3]}<<24);
        return out;
    }
    void write_oid(std::uint64_t p,const OidValue& oid) const {
        std::vector<std::uint8_t> raw;raw.reserve(oid.size()*4);
        for(const auto id:oid)for(unsigned b=0;b<4;++b)raw.push_back(static_cast<std::uint8_t>(id>>(b*8)));
        const auto at=block(raw);memory.store(GuestAddress{p},32,oid.size());memory.store(GuestAddress{p+4},bits(),at);
    }
    void free_oid(std::uint64_t p) const {if(const auto ids=ptr(p+4))release(ids);zero(p,oid_size());}
    OctetValue read_octets(std::uint64_t p) const {
        const auto stream=ptr(p);const auto length=u32(p+unit());
        if(!length)return {};
        if(length>65535 || !stream)throw std::invalid_argument("AsnOctetString");
        OctetValue out(length);memory.read(GuestAddress{stream},out);return out;
    }
    void write_octets(std::uint64_t p,const OctetValue& bytes) const {
        const auto at=block(bytes);
        memory.store(GuestAddress{p},bits(),at);memory.store(GuestAddress{p+unit()},32,bytes.size());memory.store(GuestAddress{p+unit()+4},32,at?1U:0U);
    }
    void free_octets(std::uint64_t p) const {if(u32(p+unit()+4))if(const auto stream=ptr(p))release(stream);zero(p,octets_size());}
    snmp::Value read_any(std::uint64_t p) const {
        snmp::Value v;v.syntax=static_cast<std::uint8_t>(memory.load(GuestAddress{p},8));const auto at=p+4;
        switch(v.syntax){
            case snmp::Integer:case snmp::Counter32:case snmp::Gauge32:case snmp::TimeTicks:case snmp::Unsigned32:v.number=u32(at);break;
            case snmp::Counter64:v.number=u32(at)|(std::uint64_t{u32(at+4)}<<32);break; // ULARGE_INTEGER｛LowPart, HighPart｝
            case snmp::Octets:case snmp::Bits:case snmp::IpAddress:case snmp::Opaque:v.octets=read_octets(at);break;
            case snmp::Oid:v.oid=read_oid(at);if(v.oid.empty())throw std::invalid_argument("OID");break;
            case snmp::Null:case snmp::NoSuchObject:case snmp::NoSuchInstance:case snmp::EndOfMibView:break;
            default:throw std::invalid_argument("asnType"); // ASN_SEQUENCE 等型別不能放進 SNMP 訊息
        }
        return v;
    }
    // NsapAddress（SNMPv2 舊定義）在 snmp.h 沒有對應型別，以 ASN_OCTETSTRING 保留內容。
    void write_any(std::uint64_t p,const snmp::Value& v) const {
        zero(p,any_size());const auto at=p+4;
        memory.store(GuestAddress{p},8,v.syntax==snmp::NsapAddress?snmp::Octets:v.syntax);
        switch(v.syntax){
            case snmp::Integer:case snmp::Counter32:case snmp::Gauge32:case snmp::TimeTicks:case snmp::Unsigned32:memory.store(GuestAddress{at},32,v.number&0xffffffffU);break;
            case snmp::Counter64:memory.store(GuestAddress{at},32,v.number&0xffffffffU);memory.store(GuestAddress{at+4},32,v.number>>32);break;
            case snmp::Octets:case snmp::Bits:case snmp::IpAddress:case snmp::Opaque:case snmp::NsapAddress:write_octets(at,v.octets);break;
            case snmp::Oid:write_oid(at,v.oid);break;
            default:break;
        }
    }
    void free_any(std::uint64_t p) const {
        const auto type=static_cast<std::uint8_t>(memory.load(GuestAddress{p},8));
        if(type==snmp::Oid)free_oid(p+4);else if(string_type(type))free_octets(p+4);
        zero(p,any_size());memory.store(GuestAddress{p},8,snmp::Null);
    }
    std::vector<snmp::VarBind> read_list(std::uint64_t p) const {
        const auto list=ptr(p);const auto count=u32(p+unit());
        if(count>4096 || (count && !list))throw std::invalid_argument("SnmpVarBindList");
        std::vector<snmp::VarBind> out;out.reserve(count);
        for(std::uint32_t i=0;i<count;++i){
            const auto at=list+i*bind_size();auto name=read_oid(at);if(name.empty())throw std::invalid_argument("name");
            out.push_back({std::move(name),read_any(at+oid_size())});
        }
        return out;
    }
    void free_items(std::uint64_t list,std::size_t count) const {for(std::size_t i=0;i<count;++i){const auto at=list+i*bind_size();free_oid(at);free_any(at+oid_size());}}
    // 新清單整份建好才交出；配置失敗時已配置的部分全部釋放。
    std::uint64_t build_list(const std::vector<snmp::VarBind>& bindings) const {
        if(bindings.empty())return 0;
        const auto size=bindings.size()*bind_size();const auto list=allocate(size);if(!list)throw std::bad_alloc();
        zero(list,size);
        try{for(std::size_t i=0;i<bindings.size();++i){const auto at=list+i*bind_size();write_oid(at,bindings[i].name);write_any(at+oid_size(),bindings[i].value);}}
        catch(...){free_items(list,bindings.size());release(list);throw;}
        return list;
    }
    void store_list(std::uint64_t p,std::uint64_t list,std::size_t count) const {memory.store(GuestAddress{p},bits(),list);memory.store(GuestAddress{p+unit()},32,count);}
    void free_list(std::uint64_t p) const {
        const auto list=ptr(p);const auto count=u32(p+unit());
        if(count>4096)throw std::invalid_argument("SnmpVarBindList");
        if(list){free_items(list,count);release(list);}
        store_list(p,0,0);
    }
};
std::string address_text(const Endpoint& e){
    return std::to_string(e.address[0])+"."+std::to_string(e.address[1])+"."+std::to_string(e.address[2])+"."+std::to_string(e.address[3]);
}
bool request_type(std::uint32_t type){
    return type==snmp::GetRequest || type==snmp::GetNextRequest || type==snmp::SetRequest || type==snmp::GetBulkRequest || type==snmp::InformRequest;
}
}
struct WinSnmpState {
    unsigned startups{};std::uint32_t translate{1},retransmit{1},last_error{};
    std::map<std::uint64_t,winsnmp::Session> sessions;std::map<std::uint64_t,winsnmp::Entity> entities;std::map<std::uint64_t,winsnmp::Context> contexts;
    std::map<std::uint64_t,winsnmp::PduItem> pdus;std::map<std::uint64_t,winsnmp::Vbl> vbls;
    std::set<std::uint64_t> descriptors;std::shared_ptr<winsnmp::Socket> traps;std::vector<std::uint8_t> buffer;
    // mgmtapi：工作階段、Trap 佇列與接收 socket（與 traps 是同一個 socket 物件時共用）、交給 SnmpMgrTrapListen 呼叫端的事件（程式庫保留的原 handle）。
    // SnmpCleanup 不影響這些狀態。
    std::map<std::uint64_t,winsnmp::MgrSession> mgr_sessions;std::deque<winsnmp::MgrTrap> mgr_traps;std::shared_ptr<winsnmp::Socket> mgr_socket;std::uint64_t mgr_event{};
    // inetmib1：SnmpExtensionInitEx 下一個要回報的區域。
    std::size_t mib_next{};
    std::uint64_t next_handle{0x5e0000};std::int32_t next_request{1};
    std::uint64_t handle(){return next_handle+=4;}
    std::int32_t request_id(){const auto id=next_request;next_request=next_request==INT32_MAX?1:next_request+1;return id;}
    void reset(){sessions.clear();entities.clear();contexts.clear();pdus.clear();vbls.clear();traps.reset();}
    bool registered() const {return std::any_of(sessions.begin(),sessions.end(),[](const auto& item){return !item.second.filters.empty();});}
    void close_session(std::uint64_t session){
        std::erase_if(entities,[&](const auto& item){return item.second.session==session;});
        std::erase_if(contexts,[&](const auto& item){return item.second.session==session;});
        std::erase_if(pdus,[&](const auto& item){return item.second.session==session;});
        std::erase_if(vbls,[&](const auto& item){return item.second.session==session;});
        sessions.erase(session);if(!registered())traps.reset();
    }
};

std::span<const WindowsServiceDescriptor> winsnmp_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"wsnmp32.dll","SnmpStartup",5},{"wsnmp32.dll","SnmpStartupEx",5},{"wsnmp32.dll","SnmpCleanup",0},{"wsnmp32.dll","SnmpCleanupEx",0},
        {"wsnmp32.dll","SnmpGetTranslateMode",1},{"wsnmp32.dll","SnmpSetTranslateMode",1,0,0,1},
        {"wsnmp32.dll","SnmpGetRetransmitMode",1},{"wsnmp32.dll","SnmpSetRetransmitMode",1,0,0,1},
        {"wsnmp32.dll","SnmpGetTimeout",3},{"wsnmp32.dll","SnmpSetTimeout",2,0,0,2},{"wsnmp32.dll","SnmpGetRetry",3},{"wsnmp32.dll","SnmpSetRetry",2,0,0,2},
        {"wsnmp32.dll","SnmpGetVendorInfo",1},{"wsnmp32.dll","SnmpOpen",2,0,0,2},{"wsnmp32.dll","SnmpCreateSession",4,0,0,2},{"wsnmp32.dll","SnmpClose",1},
        {"wsnmp32.dll","SnmpSendMsg",5},{"wsnmp32.dll","SnmpRecvMsg",5},{"wsnmp32.dll","SnmpRegister",6,0,0,0x20},
        {"wsnmp32.dll","SnmpListen",2,0,0,2},{"wsnmp32.dll","SnmpListenEx",3,0,0,6},{"wsnmp32.dll","SnmpCancelMsg",2,0,0,2},
        {"wsnmp32.dll","SnmpStrToEntity",2},{"wsnmp32.dll","SnmpEntityToStr",3,0,0,2},{"wsnmp32.dll","SnmpFreeEntity",1},
        {"wsnmp32.dll","SnmpStrToContext",2},{"wsnmp32.dll","SnmpContextToStr",2},{"wsnmp32.dll","SnmpFreeContext",1},{"wsnmp32.dll","SnmpSetPort",2,0,0,2},
        {"wsnmp32.dll","SnmpCreatePdu",6,0,0,0x1e},{"wsnmp32.dll","SnmpGetPduData",6},{"wsnmp32.dll","SnmpSetPduData",6},
        {"wsnmp32.dll","SnmpDuplicatePdu",2},{"wsnmp32.dll","SnmpFreePdu",1},
        {"wsnmp32.dll","SnmpCreateVbl",3},{"wsnmp32.dll","SnmpDuplicateVbl",2},{"wsnmp32.dll","SnmpFreeVbl",1},{"wsnmp32.dll","SnmpCountVbl",1},
        {"wsnmp32.dll","SnmpGetVb",4,0,0,2},{"wsnmp32.dll","SnmpSetVb",4,0,0,2},{"wsnmp32.dll","SnmpDeleteVb",2,0,0,2},{"wsnmp32.dll","SnmpGetLastError",1},
        {"wsnmp32.dll","SnmpStrToOid",2},{"wsnmp32.dll","SnmpOidToStr",3,0,0,2},{"wsnmp32.dll","SnmpOidCopy",2},{"wsnmp32.dll","SnmpOidCompare",4,0,0,4},
        {"wsnmp32.dll","SnmpEncodeMsg",6},{"wsnmp32.dll","SnmpDecodeMsg",6},{"wsnmp32.dll","SnmpFreeDescriptor",2,0,0,1},
        {"mgmtapi.dll","SnmpMgrOpen",4,0,0,0xc},{"mgmtapi.dll","SnmpMgrCtl",7,0,0,0x2a},{"mgmtapi.dll","SnmpMgrClose",1},{"mgmtapi.dll","SnmpMgrRequest",5,0,0,2},
        {"mgmtapi.dll","SnmpMgrStrToOid",2},{"mgmtapi.dll","SnmpMgrOidToStr",2},{"mgmtapi.dll","SnmpMgrTrapListen",1},
        {"mgmtapi.dll","SnmpMgrGetTrap",6},{"mgmtapi.dll","SnmpMgrGetTrapEx",8},
        {"inetmib1.dll","SnmpExtensionInit",3,0,0,1},{"inetmib1.dll","SnmpExtensionInitEx",1},{"inetmib1.dll","SnmpExtensionQuery",4,0,0,1},{"inetmib1.dll","SnmpExtensionTrap",5}};
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_winsnmp(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    using namespace winsnmp;
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!winsnmp_)winsnmp_=std::make_shared<WinSnmpState>();
    auto& s=*winsnmp_;
    std::uint64_t owner=0; // 失敗時一併記錄錯誤的工作階段
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));};
    const auto store32=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},32,v&0xffffffffU);};
    const auto pointer_at=[&](std::uint64_t p){return memory.load(GuestAddress{p},bits);};
    const auto record=[&](std::uint32_t code){s.last_error=code;if(const auto found=s.sessions.find(owner);found!=s.sessions.end())found->second.last_error=code;};
    // mgmtapi.dll（SNMP 管理員 API，SNMPv1）：與 WinSNMP 共用編解碼、UDP 與 Trap 接收 socket。錯誤碼 SNMP_MGMTAPI_*（mgmtapi.h）。
    if(service.family=="mgmtapi.dll"){
        const AsnGuest asn{memory,x86_,[&](std::size_t size){return allocate_heap(memory,size);},[&](std::uint64_t at){(void)free_heap(memory,at,state);}};
        constexpr std::uint32_t mgr_mem_alloc=1,mgr_timeout=40,mgr_fd_errors=41,mgr_trap_errors=42,mgr_trap_dupinit=43,mgr_no_traps=44,mgr_invalid_ctl=46,mgr_invalid_session=47,mgr_invalid_buffer=48;
        const auto fail=[&](std::uint32_t code){last_error_=code;return finish(0);};
        const auto signal=[&](bool on){
            const auto event=runtime_.wait_objects.find(s.mgr_event);
            if(event!=runtime_.wait_objects.end() && event->second.kind==WaitObject::Kind::Event)runtime_.wait_state(event->second).set_signal(on);};
        try{
            if(name=="SnmpMgrOpen"){
                // (lpAgentAddress, lpAgentCommunity, nTimeOut 毫秒, nRetries)：代理程式位址為 IPv4 或主機名稱，埠 161（可用 SnmpMgrCtl 改）。
                // nTimeOut 為 0 或負值時使用 WinSNMP 實體的預設逾時（5 秒）；nRetries 負值視為 0。
                if(!arg(0) || !arg(1))return fail(87);
                const auto address=read_ansi(memory,arg(0),1024);const auto community=read_ansi(memory,arg(1),1024);
                const auto agent=resolve_ipv4(address,runtime_.network.external_io,161);if(!agent)return fail(11001); // WSAHOST_NOT_FOUND
                if(s.mgr_sessions.size()>=256)return fail(mgr_mem_alloc);
                const auto timeout=static_cast<std::int32_t>(u32(2)),retries=static_cast<std::int32_t>(u32(3));
                MgrSession session;session.agent=*agent;session.community.assign(community.begin(),community.end());
                session.timeout_ms=timeout>0?static_cast<std::uint32_t>(timeout):5000U;
                session.retries=retries>0?static_cast<std::uint32_t>(std::min(retries,100)):0U;
                const auto h=s.handle();s.mgr_sessions.emplace(h,std::move(session));return finish(h);
            }
            const auto session=[&]()->MgrSession*{const auto f=s.mgr_sessions.find(arg(0));return f==s.mgr_sessions.end()?nullptr:&f->second;};
            if(name=="SnmpMgrClose"){if(!s.mgr_sessions.erase(arg(0)))return fail(mgr_invalid_session);return finish(1);}
            if(name=="SnmpMgrCtl"){
                // MGMCTL_SETAGENTPORT（1）：lpvInBuffer 為 UINT 埠號。沒有輸出資料。
                auto* m=session();if(!m)return fail(mgr_invalid_session);
                if(u32(1)!=1)return fail(mgr_invalid_ctl);
                if(!arg(2) || u32(3)<4)return fail(mgr_invalid_buffer);
                const auto port=load32(arg(2));if(!port || port>65535)return fail(mgr_invalid_buffer);
                if(arg(6))store32(arg(6),0);
                m->agent.port=static_cast<std::uint16_t>(port);return finish(1);
            }
            if(name=="SnmpMgrRequest"){
                // (session, requestType, RFC1157VarBindList*, errorStatus*, errorIndex*)：成功時以回應的變數繫結取代呼叫端的清單（舊清單以程序堆積釋放）。
                auto* m=session();if(!m)return fail(mgr_invalid_session);
                const auto type=static_cast<std::uint8_t>(arg(1));
                if(type!=snmp::GetRequest && type!=snmp::GetNextRequest && type!=snmp::SetRequest)return fail(87);
                if(!arg(2) || !arg(3) || !arg(4))return fail(87);
                memory.check(GuestAddress{arg(2)},asn.list_size(),Access::Write);
                memory.check(GuestAddress{arg(3)},4,Access::Write);memory.check(GuestAddress{arg(4)},4,Access::Write);
                if(!runtime_.network.external_io)return fail(65);
                snmp::Message request;request.version=0;request.community=m->community;
                request.pdu.type=type;request.pdu.request_id=s.request_id();request.pdu.bindings=asn.read_list(arg(2));
                std::vector<std::uint8_t> packet;
                try{packet=snmp::encode(request);}catch(const snmp::BerError&){return fail(87);}
                if(packet.size()>65507)return fail(87);
                if(!m->socket)m->socket=open_udp({});
                const auto reply=exchange(*m->socket,m->agent,packet,request.pdu.request_id,m->timeout_ms,m->retries,s.buffer);
                if(!reply)return fail(mgr_timeout);
                const auto list=asn.build_list(reply->pdu.bindings);
                try{asn.free_list(arg(2));}catch(...){asn.free_items(list,reply->pdu.bindings.size());if(list)(void)free_heap(memory,list,state);throw;}
                asn.store_list(arg(2),list,reply->pdu.bindings.size());
                store32(arg(3),static_cast<std::uint32_t>(reply->pdu.error_status));store32(arg(4),static_cast<std::uint32_t>(reply->pdu.error_index));
                return finish(1);
            }
            if(name=="SnmpMgrStrToOid"){
                // 沒有 MIB 名稱資料庫（mib.bin），只接受數字形式；開頭不是 '.' 的字串相對於 mib-2（1.3.6.1.2.1）。
                if(!arg(0) || !arg(1))return finish(0);
                const auto text=read_ansi(memory,arg(0),2048);const std::string_view view=text;
                const bool absolute=!view.empty() && view.front()=='.';
                const auto parsed=parse_dotted(absolute?view.substr(1):view);if(!parsed)return finish(0);
                OidValue oid=absolute?OidValue{}:OidValue{1,3,6,1,2,1};oid.insert(oid.end(),parsed->begin(),parsed->end());
                if(oid.size()>snmp::max_oid_length)return finish(0);
                memory.check(GuestAddress{arg(1)},asn.oid_size(),Access::Write);asn.write_oid(arg(1),oid);return finish(1);
            }
            if(name=="SnmpMgrOidToStr"){
                // 沒有 MIB 名稱資料庫：輸出完整數字形式（開頭 '.'，可再交給 SnmpMgrStrToOid）；字串以 SnmpUtilMemFree 釋放。
                if(!arg(0) || !arg(1))return finish(0);
                const auto oid=asn.read_oid(arg(0));if(oid.empty())return finish(0);
                const auto text="."+dotted(oid);
                memory.check(GuestAddress{arg(1)},asn.unit(),Access::Write);
                const auto at=asn.block(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.c_str()),text.size()+1));
                memory.store(GuestAddress{arg(1)},asn.bits(),at);return finish(1);
            }
            if(name=="SnmpMgrTrapListen"){
                // 在 UDP 162 接收 Trap（與 WinSNMP 的 SnmpRegister 共用 socket）；*phTrapAvailable 在有 Trap 可取時觸發（手動重設事件）。
                if(!arg(0))return fail(87);
                memory.check(GuestAddress{arg(0)},asn.unit(),Access::Write);
                if(s.mgr_event)return fail(mgr_trap_dupinit);
                if(!runtime_.network.external_io)return fail(mgr_trap_errors);
                std::shared_ptr<Socket> socket;
                try{socket=s.traps?s.traps:open_udp({{},162},true);}catch(const Error&){return fail(mgr_trap_errors);}
                // 程式庫保留自己的事件 handle，交給呼叫端的是複本：呼叫端關閉它不影響之後的通知。
                const auto event=nested_service(state,memory,"kernel32.dll","CreateEventW",{0,1,0,0});if(!event)return fail(mgr_trap_errors);
                const std::uint64_t self=x86_?UINT32_MAX:UINT64_MAX;
                if(!nested_service(state,memory,"kernel32.dll","DuplicateHandle",{self,event,self,arg(0),0,0,2})){
                    (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{event});return fail(mgr_trap_errors);
                }
                s.mgr_socket=std::move(socket);s.mgr_event=event;return finish(1);
            }
            if(name=="SnmpMgrGetTrap" || name=="SnmpMgrGetTrapEx"){
                // GetTrap(enterprise, IPAddress, genericTrap, specificTrap, timeStamp, list)；
                // GetTrapEx(enterprise, agentAddress, sourceAddress, genericTrap, specificTrap, community, timeStamp, list)。NULL 的輸出略過。
                if(!s.mgr_event)return fail(mgr_trap_errors);
                if(s.mgr_traps.empty()){signal(false);return fail(mgr_no_traps);}
                const bool ex=name=="SnmpMgrGetTrapEx";
                const unsigned agent_at=1,source_at=ex?2U:0U,generic_at=ex?3U:2U,specific_at=ex?4U:3U,community_at=ex?5U:0U,stamp_at=ex?6U:4U,list_at=ex?7U:5U;
                if(arg(0))memory.check(GuestAddress{arg(0)},asn.oid_size(),Access::Write);
                for(const auto i:{agent_at,source_at,community_at})if(i && arg(i))memory.check(GuestAddress{arg(i)},asn.octets_size(),Access::Write);
                for(const auto i:{generic_at,specific_at,stamp_at})if(arg(i))memory.check(GuestAddress{arg(i)},4,Access::Write);
                if(arg(list_at))memory.check(GuestAddress{arg(list_at)},asn.list_size(),Access::Write);
                const auto& trap=s.mgr_traps.front();
                if(arg(0))asn.write_oid(arg(0),trap.pdu.enterprise);
                if(arg(agent_at))asn.write_octets(arg(agent_at),OctetValue(trap.pdu.agent.begin(),trap.pdu.agent.end()));
                if(source_at && arg(source_at))asn.write_octets(arg(source_at),OctetValue(trap.source.address.begin(),trap.source.address.end()));
                if(arg(generic_at))store32(arg(generic_at),static_cast<std::uint32_t>(trap.pdu.generic));
                if(arg(specific_at))store32(arg(specific_at),static_cast<std::uint32_t>(trap.pdu.specific));
                if(community_at && arg(community_at))asn.write_octets(arg(community_at),trap.community);
                if(arg(stamp_at))store32(arg(stamp_at),trap.pdu.timestamp);
                if(arg(list_at))asn.store_list(arg(list_at),asn.build_list(trap.pdu.bindings),trap.pdu.bindings.size());
                s.mgr_traps.pop_front();if(s.mgr_traps.empty())signal(false);
                return finish(1);
            }
            return fail(1);
        }catch(const MemoryFault&){return fail(998);}
         catch(const HostCallFault&){return fail(87);}
         catch(const std::invalid_argument&){return fail(87);}
         catch(const std::bad_alloc&){return fail(mgr_mem_alloc);}
         catch(const Error&){return fail(mgr_fd_errors);}
    }
    // inetmib1.dll：MIB-II（RFC 1213）延伸代理程式。資料取自本程序的 IP Helper（GetIfTable、GetIpStatistics 等，與一般呼叫相同的沙箱網路設定），
    // 每次查詢重新取得快照。全部物件唯讀（SET 回 SNMP_ERRORSTATUS_READONLY）；沒有 Trap。
    if(service.family=="inetmib1.dll"){
        const AsnGuest asn{memory,x86_,[&](std::size_t size){return allocate_heap(memory,size);},[&](std::uint64_t at){(void)free_heap(memory,at,state);}};
        static const OidValue regions[]{{1,3,6,1,2,1,1},{1,3,6,1,2,1,2},{1,3,6,1,2,1,4},{1,3,6,1,2,1,5},{1,3,6,1,2,1,6},{1,3,6,1,2,1,7}};
        // 透過本程序的 IP Helper 服務取得資料；暫存緩衝區配置在程序堆積，用完即釋放。
        const auto release=[&](std::uint64_t at){if(at)(void)free_heap(memory,at,state);};
        const auto fixed=[&](const char* symbol,std::size_t size)->std::vector<std::uint8_t>{
            const auto buffer=allocate_heap(memory,size);if(!buffer)throw std::bad_alloc();
            std::vector<std::uint8_t> bytes(size);
            try{if(nested_service(state,memory,"iphlpapi.dll",symbol,{buffer})!=0)bytes.clear();else memory.read(GuestAddress{buffer},bytes);}
            catch(...){release(buffer);throw;}
            release(buffer);return bytes;
        };
        // (pTable, PULONG pdwSize, bOrder=TRUE)：先取得需要的大小，再以足夠的緩衝區取回排序後的表格；表格在呼叫之間變大時重試。
        const auto table=[&](const char* symbol)->std::vector<std::uint8_t>{
            const auto cell=allocate_heap(memory,4);if(!cell)throw std::bad_alloc();
            std::vector<std::uint8_t> bytes;std::uint64_t buffer=0;std::uint32_t size=0;
            try{
                memory.store(GuestAddress{cell},32,0);
                for(unsigned attempt=0;attempt<4;++attempt){
                    const auto status=static_cast<std::uint32_t>(nested_service(state,memory,"iphlpapi.dll",symbol,{buffer,cell,1}));
                    if(status==0){if(buffer){bytes.resize(size);memory.read(GuestAddress{buffer},bytes);}break;}
                    if(status!=122)break; // ERROR_NO_DATA 等：沒有資料列
                    const auto need=static_cast<std::uint32_t>(memory.load(GuestAddress{cell},32));
                    if(!need || need>(16U<<20))break;
                    release(buffer);buffer=0;buffer=allocate_heap(memory,need);if(!buffer)throw std::bad_alloc();
                    size=need;memory.store(GuestAddress{cell},32,need);
                }
            }catch(...){release(buffer);release(cell);throw;}
            release(buffer);release(cell);return bytes;
        };
        const auto d32=[](const std::vector<std::uint8_t>& b,std::size_t at){
            return std::uint32_t{b[at]}|(std::uint32_t{b[at+1]}<<8)|(std::uint32_t{b[at+2]}<<16)|(std::uint32_t{b[at+3]}<<24);};
        const auto rows=[&](const std::vector<std::uint8_t>& b,std::size_t stride)->std::size_t{return b.size()<4?0:std::min<std::size_t>(d32(b,0),(b.size()-4)/stride);};
        const auto number=[](std::uint32_t syntax,std::uint64_t value){snmp::Value v;v.syntax=syntax;v.number=value;return v;};
        const auto octets=[](std::span<const std::uint8_t> bytes){snmp::Value v;v.syntax=snmp::Octets;v.octets.assign(bytes.begin(),bytes.end());return v;};
        const auto text=[&](std::string_view s){return octets(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(s.data()),s.size()));};
        const auto address=[](const std::vector<std::uint8_t>& b,std::size_t at){
            snmp::Value v;v.syntax=snmp::IpAddress;v.octets.assign(b.begin()+static_cast<std::ptrdiff_t>(at),b.begin()+static_cast<std::ptrdiff_t>(at+4));return v;};
        const auto oid_value=[](OidValue o){snmp::Value v;v.syntax=snmp::Oid;v.oid=std::move(o);return v;};
        const auto port=[](const std::vector<std::uint8_t>& b,std::size_t at){return (std::uint32_t{b[at]}<<8)|b[at+1];}; // 網路位元組順序的低 16 位元
        const auto key=[](std::initializer_list<std::uint32_t> tail){OidValue o{1,3,6,1,2,1};o.insert(o.end(),tail);return o;};
        const auto append_ip=[](OidValue& o,const std::vector<std::uint8_t>& b,std::size_t at){for(unsigned i=0;i<4;++i)o.push_back(b[at+i]);};
        const auto mib2_snapshot=[&]{
            std::map<OidValue,snmp::Value> mib;
            // system（1）：sysContact／sysLocation／sysServices 取自 SNMP 服務的 RFC1156Agent 設定（沒有設定時為空字串與 76＝applications＋end-to-end＋internet）。
            std::string contact,location,identifier;std::uint32_t services=76;
            if(registry_file_.empty() || runtime_.network.external_io){
                RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
                if(!transaction.error){
                    // 處理器 Identifier 是登錄服務每次開交易後重建的產生鍵（不寫入登錄檔），讀取前同樣重建。
                    refresh_processor_registry(runtime_.registry,memory.processor_count(),guest_processor_information(memory));
                    const auto find=[&](std::u16string_view path,std::u16string_view value_name)->const RegistryValue*{
                        const auto entry=runtime_.registry.keys.find(std::u16string(1,u'\2')+std::u16string(path));if(entry==runtime_.registry.keys.end())return nullptr;
                        const auto value=entry->second.find(std::u16string(value_name));return value==entry->second.end()?nullptr:&value->second;};
                    const auto string=[](const RegistryValue* v)->std::string{
                        if(!v || (v->type!=1 && v->type!=2))return {};
                        std::u16string s;for(std::size_t i=0;i+1<v->bytes.size();i+=2){const auto c=static_cast<char16_t>(v->bytes[i]|(v->bytes[i+1]<<8));if(!c)break;s.push_back(c);}
                        return utf16_to_utf8_lossy(s);};
                    constexpr std::u16string_view agent=u"\\system\\currentcontrolset\\services\\snmp\\parameters\\rfc1156agent";
                    contact=string(find(agent,u"syscontact"));location=string(find(agent,u"syslocation"));
                    if(const auto* v=find(agent,u"sysservices");v && v->type==4 && v->bytes.size()>=4)services=v->bytes[0]&0x7fU;
                    identifier=string(find(u"\\hardware\\description\\system\\centralprocessor\\0",u"identifier"));
                }
            }
            // 與 Windows 10 的 inetmib1 相同，軟體版本以相容版本 6.3 加實際組建編號表示。
            std::string description="Hardware: ";if(!identifier.empty())description+=identifier+" ";
            description+="AT/AT COMPATIBLE - Software: Windows Version 6.3 (Build "+std::to_string(windows_version_build)+" Multiprocessor Free)";
            mib[key({1,1,0})]=text(description);
            mib[key({1,2,0})]=oid_value({0,0}); // 沒有登錄的企業識別碼（zeroDotZero），不冒用廠商的 sysObjectID
            mib[key({1,3,0})]=number(snmp::TimeTicks,static_cast<std::uint32_t>(nested_service(state,memory,"snmpapi.dll","SnmpSvcGetUptime",{})));
            mib[key({1,4,0})]=text(contact);
            mib[key({1,5,0})]=text(utf16_to_utf8_lossy(guest_computer_name));
            mib[key({1,6,0})]=text(location);
            mib[key({1,7,0})]=number(snmp::Integer,services);
            // interfaces（2）：MIB_IFTABLE｛dwNumEntries; MIB_IFROW[860 位元組]｝。
            const auto interfaces=table("GetIfTable");const auto if_count=rows(interfaces,860);
            mib[key({2,1,0})]=number(snmp::Integer,if_count);
            for(std::size_t i=0;i<if_count;++i){
                const std::size_t r=4+i*860;const auto index=d32(interfaces,r+512);
                const auto put=[&](std::uint32_t column,snmp::Value v){mib[key({2,2,1,column,index})]=std::move(v);};
                std::size_t descr=std::min<std::uint32_t>(d32(interfaces,r+600),256);while(descr && !interfaces[r+604+descr-1])--descr; // 去掉結尾 NUL
                put(1,number(snmp::Integer,index));
                put(2,octets(std::span<const std::uint8_t>(interfaces).subspan(r+604,descr)));
                put(3,number(snmp::Integer,d32(interfaces,r+516)));
                put(4,number(snmp::Integer,d32(interfaces,r+520)));
                put(5,number(snmp::Gauge32,d32(interfaces,r+524)));
                put(6,octets(std::span<const std::uint8_t>(interfaces).subspan(r+532,std::min<std::uint32_t>(d32(interfaces,r+528),8))));
                put(7,number(snmp::Integer,d32(interfaces,r+540)));
                put(8,number(snmp::Integer,d32(interfaces,r+544)>=4?1U:2U)); // IF_OPER_STATUS CONNECTED／OPERATIONAL→up(1)，其餘 down(2)
                put(9,number(snmp::TimeTicks,d32(interfaces,r+548)));
                for(std::uint32_t c=10;c<=20;++c)put(c,number(snmp::Counter32,d32(interfaces,r+552+(c-10)*4))); // ifInOctets～ifOutErrors
                put(21,number(snmp::Gauge32,d32(interfaces,r+596)));
                put(22,oid_value({0,0}));
            }
            // ip（4）：MIB_IPSTATS 的 dwRoutingDiscards 位於 dwOutRequests 之後，對應 ipRoutingDiscards（23）。
            const auto ip=fixed("GetIpStatistics",92);
            if(ip.size()==92){
                for(std::uint32_t k=1;k<=19;++k)mib[key({4,k,0})]=number(k<=2 || k==13?snmp::Integer:snmp::Counter32,d32(ip,(k<=10?k-1:k)*4));
                mib[key({4,23,0})]=number(snmp::Counter32,d32(ip,40));
            }
            const auto addresses=table("GetIpAddrTable"); // MIB_IPADDRROW 24 位元組，索引 ipAdEntAddr
            for(std::size_t i=0,n=rows(addresses,24);i<n;++i){
                const std::size_t r=4+i*24;
                const auto put=[&](std::uint32_t column,snmp::Value v){auto o=key({4,20,1,column});append_ip(o,addresses,r);mib[std::move(o)]=std::move(v);};
                put(1,address(addresses,r));put(2,number(snmp::Integer,d32(addresses,r+4)));put(3,address(addresses,r+8));
                put(4,number(snmp::Integer,d32(addresses,r+12)&1U));put(5,number(snmp::Integer,std::min<std::uint32_t>(d32(addresses,r+16),65535)));
            }
            const auto routes=table("GetIpForwardTable"); // MIB_IPFORWARDROW 56 位元組，索引 ipRouteDest（同一目的地只取第一筆）
            std::set<std::array<std::uint8_t,4>> destinations;
            for(std::size_t i=0,n=rows(routes,56);i<n;++i){
                const std::size_t r=4+i*56;
                if(!destinations.insert({routes[r],routes[r+1],routes[r+2],routes[r+3]}).second)continue;
                const auto put=[&](std::uint32_t column,snmp::Value v){auto o=key({4,21,1,column});append_ip(o,routes,r);mib[std::move(o)]=std::move(v);};
                const auto proto=d32(routes,r+24);
                put(1,address(routes,r));put(2,number(snmp::Integer,d32(routes,r+16)));
                for(std::uint32_t c=3;c<=6;++c)put(c,number(snmp::Integer,d32(routes,r+36+(c-3)*4))); // ipRouteMetric1～4
                put(7,address(routes,r+12));put(8,number(snmp::Integer,d32(routes,r+20)));
                put(9,number(snmp::Integer,proto>=1 && proto<=14?proto:1U)); // NT 專屬的通訊協定值不在 MIB-II 列舉內，回 other(1)
                put(10,number(snmp::Integer,d32(routes,r+28)));put(11,address(routes,r+4));put(12,number(snmp::Integer,d32(routes,r+52)));
                put(13,oid_value({0,0}));
            }
            const auto neighbors=table("GetIpNetTable"); // MIB_IPNETROW 24 位元組，索引 ifIndex.位址
            for(std::size_t i=0,n=rows(neighbors,24);i<n;++i){
                const std::size_t r=4+i*24;const auto index=d32(neighbors,r);
                const auto put=[&](std::uint32_t column,snmp::Value v){auto o=key({4,22,1,column,index});append_ip(o,neighbors,r+16);mib[std::move(o)]=std::move(v);};
                put(1,number(snmp::Integer,index));
                put(2,octets(std::span<const std::uint8_t>(neighbors).subspan(r+8,std::min<std::uint32_t>(d32(neighbors,r+4),8))));
                put(3,address(neighbors,r+16));put(4,number(snmp::Integer,d32(neighbors,r+20)));
            }
            // icmp（5）：MIB_ICMP 的輸入、輸出統計順序與 icmpInMsgs～icmpOutAddrMaskReps 相同。
            const auto icmp=fixed("GetIcmpStatistics",104);
            if(icmp.size()==104)for(std::uint32_t k=1;k<=26;++k)mib[key({5,k,0})]=number(snmp::Counter32,d32(icmp,(k-1)*4));
            // tcp（6）：tcpRtoAlgorithm～tcpMaxConn 為 INTEGER、tcpCurrEstab 為 Gauge32；tcpInErrs（14）、tcpOutRsts（15）位於 dwRetransSegs 之後。
            const auto tcp=fixed("GetTcpStatistics",60);
            if(tcp.size()==60){
                for(std::uint32_t k=1;k<=12;++k)mib[key({6,k,0})]=number(k<=4?snmp::Integer:k==9?snmp::Gauge32:snmp::Counter32,d32(tcp,(k-1)*4));
                mib[key({6,14,0})]=number(snmp::Counter32,d32(tcp,48));mib[key({6,15,0})]=number(snmp::Counter32,d32(tcp,52));
            }
            const auto connections=table("GetTcpTable"); // MIB_TCPROW 20 位元組，索引 本地位址.本地埠.遠端位址.遠端埠
            for(std::size_t i=0,n=rows(connections,20);i<n;++i){
                const std::size_t r=4+i*20;
                const auto put=[&](std::uint32_t column,snmp::Value v){
                    auto o=key({6,13,1,column});append_ip(o,connections,r+4);o.push_back(port(connections,r+8));append_ip(o,connections,r+12);o.push_back(port(connections,r+16));
                    mib[std::move(o)]=std::move(v);};
                // MIB_TCP_STATE 的 CLOSING＝9、LAST_ACK＝10，RFC 1213 的 tcpConnState 是 lastAck(9)、closing(10)，其餘值相同。
                const auto tcp_state=d32(connections,r);
                put(1,number(snmp::Integer,tcp_state==9?10U:tcp_state==10?9U:tcp_state));put(2,address(connections,r+4));put(3,number(snmp::Integer,port(connections,r+8)));
                put(4,address(connections,r+12));put(5,number(snmp::Integer,port(connections,r+16)));
            }
            // udp（7）
            const auto udp=fixed("GetUdpStatistics",20);
            if(udp.size()==20)for(std::uint32_t k=1;k<=4;++k)mib[key({7,k,0})]=number(snmp::Counter32,d32(udp,(k-1)*4));
            const auto listeners=table("GetUdpTable"); // MIB_UDPROW 8 位元組，索引 本地位址.本地埠
            for(std::size_t i=0,n=rows(listeners,8);i<n;++i){
                const std::size_t r=4+i*8;
                const auto put=[&](std::uint32_t column,snmp::Value v){auto o=key({7,5,1,column});append_ip(o,listeners,r);o.push_back(port(listeners,r+4));mib[std::move(o)]=std::move(v);};
                put(1,address(listeners,r));put(2,number(snmp::Integer,port(listeners,r+4)));
            }
            return mib;
        };
        try{
            if(name=="SnmpExtensionInit"){
                // (dwUptimeReference, HANDLE* phSubagentTrapEvent, AsnObjectIdentifier* pFirstSupportedRegion)：沒有 Trap 事件（NULL）。
                if(!arg(1) || !arg(2))return finish(0);
                memory.check(GuestAddress{arg(1)},asn.unit(),Access::Write);memory.check(GuestAddress{arg(2)},asn.oid_size(),Access::Write);
                memory.store(GuestAddress{arg(1)},asn.bits(),0);asn.write_oid(arg(2),regions[0]);
                s.mib_next=1;return finish(1);
            }
            if(name=="SnmpExtensionInitEx"){
                // 依序回報其餘支援的區域；沒有更多區域時回 FALSE。
                if(!arg(0) || s.mib_next>=std::size(regions))return finish(0);
                memory.check(GuestAddress{arg(0)},asn.oid_size(),Access::Write);asn.write_oid(arg(0),regions[s.mib_next++]);return finish(1);
            }
            if(name=="SnmpExtensionTrap")return finish(0); // 沒有待送的 Trap
            // SnmpExtensionQuery(bPduType, SnmpVarBindList*, AsnInteger32* pErrorStatus, AsnInteger32* pErrorIndex)
            const auto type=static_cast<std::uint8_t>(arg(0));
            if(!arg(1) || !arg(2) || !arg(3))return finish(0);
            memory.check(GuestAddress{arg(2)},4,Access::Write);memory.check(GuestAddress{arg(3)},4,Access::Write);
            const auto list=asn.ptr(arg(1));const auto count=asn.u32(arg(1)+asn.unit());
            if(count>4096 || (count && !list))return finish(0);
            std::uint32_t status=0,index=0;
            if(type!=snmp::GetRequest && type!=snmp::GetNextRequest && type!=snmp::SetRequest)status=5; // SNMP_ERRORSTATUS_GENERR
            else{
                const auto mib=mib2_snapshot();
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=list+i*asn.bind_size();const auto oid=asn.read_oid(at);
                    if(type==snmp::SetRequest){status=mib.contains(oid)?4U:2U;index=i+1;break;} // READONLY／NOSUCHNAME
                    const auto found=type==snmp::GetRequest?mib.find(oid):mib.upper_bound(oid);
                    if(found==mib.end()){
                        // NOSUCHNAME。GetNext 超出本代理程式支援的區域時，name 改成最後一個區域之後的識別碼（mib-2.8），讓延伸代理程式的呼叫端交給下一個代理程式。
                        if(type==snmp::GetNextRequest){auto after=std::end(regions)[-1];++after.back();asn.free_oid(at);asn.write_oid(at,after);}
                        status=2;index=i+1;break;
                    }
                    if(type==snmp::GetNextRequest){asn.free_oid(at);asn.write_oid(at,found->first);}
                    asn.free_any(at+asn.oid_size());asn.write_any(at+asn.oid_size(),found->second);
                }
            }
            store32(arg(2),status);store32(arg(3),index);return finish(1);
        }catch(const MemoryFault&){return finish(0);}
         catch(const HostCallFault&){return finish(0);}
         catch(const std::invalid_argument&){return finish(0);}
         catch(const std::bad_alloc&){return finish(0);}
    }
    try{
        if(name=="SnmpStartup" || name=="SnmpStartupEx"){
            // (major*, minor*, level*, translateMode*, retransmitMode*) → 2.0、SNMPAPI_V2_SUPPORT（2）、目前的轉換與重送模式。
            for(unsigned i=0;i<5;++i){if(!arg(i))throw Error{other_error};memory.check(GuestAddress{arg(i)},4,Access::Write);}
            if(s.startups==UINT32_MAX)throw Error{alloc_error};
            if(!s.startups){s.translate=1;s.retransmit=1;}
            ++s.startups;
            const std::array<std::uint32_t,5> values{2,0,2,s.translate,s.retransmit};
            for(unsigned i=0;i<5;++i)store32(arg(i),values[i]);
            return finish(success);
        }
        if(name=="SnmpCleanup" || name=="SnmpCleanupEx"){
            if(!s.startups)throw Error{not_initialized};
            if(!--s.startups)s.reset();
            return finish(success);
        }
        if(name=="SnmpGetLastError"){
            if(!s.startups)return finish(not_initialized);
            if(!arg(0))return finish(s.last_error);
            const auto found=s.sessions.find(arg(0));return finish(found==s.sessions.end()?session_invalid:found->second.last_error);
        }
        if(!s.startups)throw Error{not_initialized};
        const auto session_of=[&](std::uint64_t h)->Session&{const auto f=s.sessions.find(h);if(f==s.sessions.end())throw Error{session_invalid};if(!owner)owner=h;return f->second;};
        const auto entity_of=[&](std::uint64_t h)->Entity&{const auto f=s.entities.find(h);if(f==s.entities.end())throw Error{entity_invalid};if(!owner)owner=f->second.session;return f->second;};
        const auto context_of=[&](std::uint64_t h)->Context&{const auto f=s.contexts.find(h);if(f==s.contexts.end())throw Error{context_invalid};if(!owner)owner=f->second.session;return f->second;};
        const auto pdu_of=[&](std::uint64_t h)->PduItem&{const auto f=s.pdus.find(h);if(f==s.pdus.end())throw Error{pdu_invalid};if(!owner)owner=f->second.session;return f->second;};
        const auto vbl_of=[&](std::uint64_t h)->Vbl&{const auto f=s.vbls.find(h);if(f==s.vbls.end())throw Error{vbl_invalid};if(!owner)owner=f->second.session;return f->second;};
        const auto room=[&](std::size_t size){if(size>=65536)throw Error{alloc_error};};
        // smiOID｛len, ptr｝／smiOCTETS｛len, ptr｝：ptr 在 x86 位移 4、x64 位移 8。
        const auto read_oid=[&](std::uint64_t p)->OidValue{
            if(!p)throw Error{oid_invalid};
            const auto length=load32(p);const auto ids=pointer_at(p+unit);
            if(!length || length>snmp::max_oid_length || !ids)throw Error{oid_invalid};
            std::vector<std::uint8_t> raw(length*4U);memory.read(GuestAddress{ids},raw);
            OidValue out(length);
            for(std::size_t i=0;i<length;++i)out[i]=std::uint32_t{raw[i*4]}|(std::uint32_t{raw[i*4+1]}<<8)|(std::uint32_t{raw[i*4+2]}<<16)|(std::uint32_t{raw[i*4+3]}<<24);
            return out;
        };
        const auto read_octets=[&](std::uint64_t p)->OctetValue{
            const auto length=load32(p);const auto data=pointer_at(p+unit);
            if(!length)return {};
            if(length>65535)throw Error{size_invalid};
            if(!data)throw Error{other_error};
            OctetValue out(length);memory.read(GuestAddress{data},out);return out;
        };
        // smiVALUE｛syntax, union（x86 位移 4、x64 位移 8）｝；NULL 指標表示 NULL 值。
        const auto read_value=[&](std::uint64_t p)->snmp::Value{
            snmp::Value v;if(!p)return v;
            v.syntax=load32(p);const auto at=p+unit;
            switch(v.syntax){
                case snmp::Integer:case snmp::Counter32:case snmp::Gauge32:case snmp::TimeTicks:case snmp::Unsigned32:v.number=load32(at);break;
                case snmp::Counter64:v.number=(std::uint64_t{load32(at)}<<32)|load32(at+4);break; // smiCNTR64｛hipart, lopart｝
                case snmp::Octets:case snmp::Bits:case snmp::IpAddress:case snmp::Opaque:case snmp::NsapAddress:v.octets=read_octets(at);break;
                case snmp::Oid:v.oid=read_oid(at);break;
                case snmp::Null:case snmp::NoSuchObject:case snmp::NoSuchInstance:case snmp::EndOfMibView:break;
                default:throw Error{syntax_invalid};
            }
            return v;
        };
        const auto descriptor=[&](std::span<const std::uint8_t> bytes)->std::uint64_t{
            if(bytes.empty())return 0;
            const auto block=allocate_heap(memory,bytes.size());if(!block)throw Error{alloc_error};
            memory.write(GuestAddress{block},bytes);s.descriptors.insert(block);return block;
        };
        const auto oid_bytes=[](const OidValue& oid){
            std::vector<std::uint8_t> raw;raw.reserve(oid.size()*4);
            for(const auto id:oid)for(unsigned b=0;b<4;++b)raw.push_back(static_cast<std::uint8_t>(id>>(b*8)));
            return raw;
        };
        const auto write_oid=[&](std::uint64_t p,const OidValue& oid){
            memory.check(GuestAddress{p},2*unit,Access::Write);
            const auto block=descriptor(oid_bytes(oid));store32(p,oid.size());memory.store(GuestAddress{p+unit},bits,block);
        };
        const auto write_value=[&](std::uint64_t p,const snmp::Value& v){
            memory.check(GuestAddress{p},x86_?12U:24U,Access::Write);
            store32(p,v.syntax);const auto at=p+unit;
            switch(v.syntax){
                case snmp::Integer:case snmp::Counter32:case snmp::Gauge32:case snmp::TimeTicks:case snmp::Unsigned32:store32(at,v.number);break;
                case snmp::Counter64:store32(at,v.number>>32);store32(at+4,v.number);break;
                case snmp::Octets:case snmp::Bits:case snmp::IpAddress:case snmp::Opaque:case snmp::NsapAddress:
                    store32(at,v.octets.size());memory.store(GuestAddress{at+unit},bits,descriptor(v.octets));break;
                case snmp::Oid:write_oid(at,v.oid);break;
                default:memory.store(GuestAddress{at},8,0);break; // smiVALUE.value.empty
            }
        };
        const auto new_vbl=[&](std::uint64_t session,std::vector<snmp::VarBind> bindings){
            room(s.vbls.size());const auto h=s.handle();s.vbls.emplace(h,Vbl{session,std::move(bindings)});return h;};
        const auto new_pdu=[&](std::uint64_t session,snmp::Pdu pdu){
            room(s.pdus.size());const auto h=s.handle();s.pdus.emplace(h,PduItem{session,std::move(pdu)});return h;};
        const auto new_entity=[&](std::uint64_t session,const Endpoint& endpoint,std::uint32_t version){
            room(s.entities.size());const auto h=s.handle();Entity e;e.session=session;e.endpoint=endpoint;e.version=version;s.entities.emplace(h,std::move(e));return h;};
        const auto new_context=[&](std::uint64_t session,OctetValue community){
            room(s.contexts.size());const auto h=s.handle();s.contexts.emplace(h,Context{session,std::move(community)});return h;};
        const auto valid_pdu_type=[](std::uint32_t type){return type==snmp::GetRequest || type==snmp::GetNextRequest || type==snmp::Response || type==snmp::SetRequest ||
            type==snmp::GetBulkRequest || type==snmp::InformRequest || type==snmp::V2Trap;};
        // 依目的實體的版本組成訊息：SNMPv1 不支援 Inform；GetBulk 轉 GetNext；SNMPv2 通知轉 Trap-PDU（RFC 3584 第 3.2 節）。
        const auto build=[&](std::uint64_t src,std::uint64_t dst,std::uint64_t ctx,std::uint64_t pdu,snmp::Pdu* sent){
            const auto& target=entity_of(dst);
            // agent-addr：來源實體的位址；沒有來源實體或為 0.0.0.0 時，用送往目的實體實際使用的本機位址（RFC 3584 第 3.2 節）。
            std::array<std::uint8_t,4> agent{};if(src)agent=entity_of(src).endpoint.address;
            if(agent==std::array<std::uint8_t,4>{} && target.version==1 && runtime_.network.external_io)agent=route_source(target.endpoint);
            const auto& context=context_of(ctx);auto p=pdu_of(pdu).pdu;
            snmp::Message m;m.version=target.version==1?0U:1U;m.community=context.community;
            if(!m.version){
                if(p.type==snmp::InformRequest)throw Error{pdu_invalid};
                if(p.type==snmp::GetBulkRequest){p.type=snmp::GetNextRequest;p.error_status=0;p.error_index=0;}
                else if(p.type==snmp::V2Trap){try{p=snmp::trap_to_v1(p,agent);}catch(const snmp::BerError&){throw Error{pdu_invalid};}}
                for(const auto& b:p.bindings)if(b.value.syntax==snmp::Counter64 || b.value.syntax>=snmp::NoSuchObject)throw Error{syntax_invalid};
            }
            m.pdu=p;
            std::vector<std::uint8_t> packet;
            try{packet=snmp::encode(m);}catch(const snmp::BerError&){throw Error{pdu_invalid};}
            if(sent)*sent=std::move(p);
            return packet;
        };

        if(name=="SnmpGetTranslateMode" || name=="SnmpGetRetransmitMode"){
            if(!arg(0))throw Error{other_error};
            store32(arg(0),name=="SnmpGetTranslateMode"?s.translate:s.retransmit);return finish(success);
        }
        if(name=="SnmpSetTranslateMode"){if(u32(0)>2)throw Error{mode_invalid};s.translate=u32(0);return finish(success);}
        if(name=="SnmpSetRetransmitMode"){if(u32(0)>1)throw Error{mode_invalid};s.retransmit=u32(0);return finish(success);}
        if(name=="SnmpGetTimeout" || name=="SnmpGetRetry"){
            const auto& e=entity_of(arg(0));const auto value=name=="SnmpGetTimeout"?e.timeout:e.retry;
            if(arg(1))store32(arg(1),value);
            if(arg(2))store32(arg(2),value); // 實際值與政策值相同
            return finish(success);
        }
        if(name=="SnmpSetTimeout"){entity_of(arg(0)).timeout=std::max(1U,u32(1));return finish(success);}
        if(name=="SnmpSetRetry"){entity_of(arg(0)).retry=std::min(u32(1),100U);return finish(success);}
        if(name=="SnmpGetVendorInfo"){
            // smiVENDORINFO｛vendorName[64], vendorContact[64], vendorVersionId[32], vendorVersionDate[32], vendorEnterprise｝；沒有 IANA 企業編號。
            if(!arg(0))throw Error{other_error};
            std::vector<std::uint8_t> info(196);
            const auto put=[&](std::size_t at,std::size_t size,std::string_view text){std::copy_n(text.begin(),std::min(text.size(),size-1),info.begin()+static_cast<std::ptrdiff_t>(at));};
            put(0,64,"AppleJuice");put(128,32,"2.0");put(160,32,"2026-12-11");
            memory.write(GuestAddress{arg(0)},info);return finish(success);
        }
        if(name=="SnmpOpen" || name=="SnmpCreateSession"){
            const bool create=name=="SnmpCreateSession";const auto callback=create?arg(2):0;
            if(callback)memory.check(GuestAddress{callback},1,Access::Execute);
            else if(!arg(0) || !nested_service(state,memory,"user32.dll","IsWindow",{arg(0)}))throw Error{hwnd_invalid};
            if(s.sessions.size()>=256)throw Error{alloc_error};
            Session x;x.window=arg(0);x.message=u32(1);x.callback=callback;x.client=create?arg(3):0;
            const auto h=s.handle();s.sessions.emplace(h,std::move(x));return finish(h);
        }
        if(name=="SnmpClose"){(void)session_of(arg(0));s.close_session(arg(0));return finish(success);}
        if(name=="SnmpStrToEntity"){
            (void)session_of(arg(0));
            if(!arg(1))throw Error{entity_unknown};
            const auto text=read_ansi(memory,arg(1),1024);
            if(s.translate==0 || text.empty())throw Error{entity_unknown};
            const auto endpoint=resolve_ipv4(text,runtime_.network.external_io,161);if(!endpoint)throw Error{entity_unknown};
            return finish(new_entity(arg(0),*endpoint,s.translate==2?2U:1U));
        }
        if(name=="SnmpEntityToStr"){
            const auto& e=entity_of(arg(0));const auto text=address_text(e.endpoint);
            if(!u32(1) || !arg(2))throw Error{size_invalid};
            if(text.size()+1>u32(1))throw Error{output_truncated};
            memory.write(GuestAddress{arg(2)},std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.c_str()),text.size()+1));
            return finish(success);
        }
        if(name=="SnmpFreeEntity"){(void)entity_of(arg(0));s.entities.erase(arg(0));return finish(success);}
        if(name=="SnmpSetPort"){
            auto& e=entity_of(arg(0));if(u32(1)>65535)throw Error{tl_invalid_param};
            if(e.listener)throw Error{operation_invalid}; // 接聽中的實體不能改埠
            e.endpoint.port=static_cast<std::uint16_t>(u32(1));return finish(success);
        }
        if(name=="SnmpStrToContext"){
            (void)session_of(arg(0));if(!arg(1))throw Error{context_invalid};
            if(s.translate==0)throw Error{context_unknown};
            return finish(new_context(arg(0),read_octets(arg(1))));
        }
        if(name=="SnmpContextToStr"){
            const auto community=context_of(arg(0)).community;if(!arg(1))throw Error{other_error};
            memory.check(GuestAddress{arg(1)},2*unit,Access::Write);
            store32(arg(1),community.size());memory.store(GuestAddress{arg(1)+unit},bits,descriptor(community));return finish(success);
        }
        if(name=="SnmpFreeContext"){(void)context_of(arg(0));s.contexts.erase(arg(0));return finish(success);}
        if(name=="SnmpCreatePdu"){
            (void)session_of(arg(0));
            snmp::Pdu p;p.type=u32(1)?u32(1):snmp::GetNextRequest; // PDU_type 為 NULL 時預設 SNMP_PDU_GETNEXT
            if(!valid_pdu_type(p.type))throw Error{pdu_invalid};
            if(arg(5))p.bindings=vbl_of(arg(5)).bindings;
            p.request_id=static_cast<std::int32_t>(u32(2));if(!p.request_id)p.request_id=s.request_id();
            p.error_status=static_cast<std::int32_t>(u32(3));p.error_index=static_cast<std::int32_t>(u32(4)); // GetBulk：non_repeaters／max_repetitions
            return finish(new_pdu(arg(0),std::move(p)));
        }
        if(name=="SnmpGetPduData"){
            const auto& item=pdu_of(arg(0));
            for(unsigned i=1;i<=4;++i)if(arg(i))memory.check(GuestAddress{arg(i)},4,Access::Write);
            if(arg(5))memory.check(GuestAddress{arg(5)},unit,Access::Write);
            if(arg(1))store32(arg(1),item.pdu.type);
            if(arg(2))store32(arg(2),static_cast<std::uint32_t>(item.pdu.request_id));
            if(arg(3))store32(arg(3),static_cast<std::uint32_t>(item.pdu.error_status));
            if(arg(4))store32(arg(4),static_cast<std::uint32_t>(item.pdu.error_index));
            if(arg(5))memory.store(GuestAddress{arg(5)},bits,new_vbl(item.session,item.pdu.bindings)); // 新的清單，由應用程式以 SnmpFreeVbl 釋放
            return finish(success);
        }
        if(name=="SnmpSetPduData"){
            auto& item=pdu_of(arg(0));auto p=item.pdu;
            if(arg(1)){p.type=load32(arg(1));if(!valid_pdu_type(p.type))throw Error{pdu_invalid};}
            if(arg(2))p.request_id=static_cast<std::int32_t>(load32(arg(2)));
            if(arg(3))p.error_status=static_cast<std::int32_t>(load32(arg(3)));
            if(arg(4))p.error_index=static_cast<std::int32_t>(load32(arg(4)));
            if(arg(5)){const auto h=pointer_at(arg(5));p.bindings=h?vbl_of(h).bindings:std::vector<snmp::VarBind>{};}
            item.pdu=std::move(p);return finish(success);
        }
        if(name=="SnmpDuplicatePdu"){(void)session_of(arg(0));auto copy=pdu_of(arg(1)).pdu;return finish(new_pdu(arg(0),std::move(copy)));}
        if(name=="SnmpFreePdu"){(void)pdu_of(arg(0));s.pdus.erase(arg(0));return finish(success);}
        if(name=="SnmpCreateVbl"){
            (void)session_of(arg(0));std::vector<snmp::VarBind> bindings;
            if(arg(1))bindings.push_back({read_oid(arg(1)),read_value(arg(2))});
            return finish(new_vbl(arg(0),std::move(bindings)));
        }
        if(name=="SnmpDuplicateVbl"){(void)session_of(arg(0));auto copy=vbl_of(arg(1)).bindings;return finish(new_vbl(arg(0),std::move(copy)));}
        if(name=="SnmpFreeVbl"){(void)vbl_of(arg(0));s.vbls.erase(arg(0));return finish(success);}
        if(name=="SnmpCountVbl"){
            const auto count=vbl_of(arg(0)).bindings.size();if(!count)throw Error{noop};
            return finish(count);
        }
        if(name=="SnmpGetVb"){
            const auto& v=vbl_of(arg(0));const auto index=u32(1);
            if(!index || index>v.bindings.size())throw Error{index_invalid};
            const auto& b=v.bindings[index-1];
            if(arg(2))write_oid(arg(2),b.name);
            if(arg(3))write_value(arg(3),b.value);
            return finish(success);
        }
        if(name=="SnmpSetVb"){
            // index 0 附加新項目（必須提供名稱）；其他 index 取代該項目，名稱為 NULL 時保留原名稱。回傳項目的位置。
            auto& v=vbl_of(arg(0));const auto index=u32(1);
            if(index>v.bindings.size())throw Error{index_invalid};
            if(!index){
                if(!arg(2))throw Error{oid_invalid};
                if(v.bindings.size()>=4096)throw Error{alloc_error};
                auto binding=snmp::VarBind{read_oid(arg(2)),read_value(arg(3))};v.bindings.push_back(std::move(binding));return finish(v.bindings.size());
            }
            auto name_value=arg(2)?read_oid(arg(2)):v.bindings[index-1].name;auto value=read_value(arg(3));
            v.bindings[index-1]={std::move(name_value),std::move(value)};return finish(index);
        }
        if(name=="SnmpDeleteVb"){
            auto& v=vbl_of(arg(0));const auto index=u32(1);
            if(!index || index>v.bindings.size())throw Error{index_invalid};
            v.bindings.erase(v.bindings.begin()+static_cast<std::ptrdiff_t>(index-1));return finish(success);
        }
        if(name=="SnmpStrToOid"){
            // 點分十進位（可有開頭的 '.'）；回傳子識別碼個數，ptr 由 SnmpFreeDescriptor 釋放。
            if(!arg(0) || !arg(1))throw Error{oid_invalid};
            const auto source=read_ansi(memory,arg(0),2048);std::string_view text=source;
            if(!text.empty() && text.front()=='.')text.remove_prefix(1);
            const auto oid=parse_dotted(text);if(!oid)throw Error{oid_invalid};
            write_oid(arg(1),*oid);return finish(oid->size());
        }
        if(name=="SnmpOidToStr"){
            const auto oid=read_oid(arg(0));if(!u32(1))throw Error{size_invalid};if(!arg(2))throw Error{other_error};
            const auto text=dotted(oid);
            if(text.size()+1>u32(1))throw Error{output_truncated};
            memory.write(GuestAddress{arg(2)},std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.c_str()),text.size()+1));
            return finish(text.size()+1); // 寫入的位元組數（含結尾 NUL）
        }
        if(name=="SnmpOidCopy"){
            const auto oid=read_oid(arg(0));if(!arg(1))throw Error{oid_invalid};
            write_oid(arg(1),oid);return finish(oid.size());
        }
        if(name=="SnmpOidCompare"){
            // maxlen 為比較的子識別碼個數（0 表示完整比較）；前段相同時較短者較小。
            const auto limit=u32(2);if(limit>snmp::max_oid_length)throw Error{size_invalid};
            const auto x=read_oid(arg(0)),y=read_oid(arg(1));if(!arg(3))throw Error{other_error};
            const std::size_t lx=limit?std::min<std::size_t>(x.size(),limit):x.size(),ly=limit?std::min<std::size_t>(y.size(),limit):y.size();
            int result=0;
            for(std::size_t i=0;i<std::min(lx,ly) && !result;++i)if(x[i]!=y[i])result=x[i]<y[i]?-1:1;
            if(!result)result=(lx>ly)-(lx<ly);
            store32(arg(3),static_cast<std::uint32_t>(result));return finish(success);
        }
        if(name=="SnmpFreeDescriptor"){
            const auto syntax=u32(0);
            if(syntax!=snmp::Octets && syntax!=snmp::IpAddress && syntax!=snmp::Opaque && syntax!=snmp::NsapAddress && syntax!=snmp::Bits && syntax!=snmp::Oid)throw Error{syntax_invalid};
            if(!arg(1))throw Error{operation_invalid};
            const auto block=pointer_at(arg(1)+unit);
            if(block){
                if(!s.descriptors.contains(block))throw Error{operation_invalid};
                (void)free_heap(memory,block,state);s.descriptors.erase(block);
            }
            store32(arg(1),0);memory.store(GuestAddress{arg(1)+unit},bits,0);return finish(success);
        }
        if(name=="SnmpEncodeMsg"){
            (void)session_of(arg(0));if(!arg(5))throw Error{other_error};
            const auto packet=build(arg(1),arg(2),arg(3),arg(4),nullptr);
            memory.check(GuestAddress{arg(5)},2*unit,Access::Write);
            store32(arg(5),packet.size());memory.store(GuestAddress{arg(5)+unit},bits,descriptor(packet));return finish(success);
        }
        if(name=="SnmpDecodeMsg"){
            (void)session_of(arg(0));if(!arg(5))throw Error{message_invalid};
            const auto bytes=read_octets(arg(5));
            snmp::Message m;
            try{m=snmp::decode(bytes);if(m.pdu.type==snmp::V1Trap)m.pdu=snmp::trap_from_v1(m.pdu,m.community);}catch(const snmp::BerError&){throw Error{message_invalid};}
            for(unsigned i=1;i<=4;++i)if(arg(i))memory.check(GuestAddress{arg(i)},unit,Access::Write);
            // 訊息本身不含傳輸位址，來源與目的實體回 NULL。
            if(arg(1))memory.store(GuestAddress{arg(1)},bits,0);
            if(arg(2))memory.store(GuestAddress{arg(2)},bits,0);
            if(arg(3))memory.store(GuestAddress{arg(3)},bits,new_context(arg(0),m.community));
            if(arg(4))memory.store(GuestAddress{arg(4)},bits,new_pdu(arg(0),std::move(m.pdu)));
            return finish(success);
        }
        if(name=="SnmpSendMsg"){
            auto& x=session_of(arg(0));
            if(!runtime_.network.external_io)throw Error{tl_not_available};
            snmp::Pdu sent;const auto packet=build(arg(1),arg(2),arg(3),arg(4),&sent);
            if(packet.size()>65507)throw Error{tl_pdu_too_big};
            const auto& target=entity_of(arg(2));
            std::shared_ptr<Socket> socket;Endpoint source{};
            if(arg(1)){const auto& from=entity_of(arg(1));source=from.endpoint;socket=from.listener;}
            if(!socket){if(!x.socket)x.socket=open_udp({});socket=x.socket;}
            // 請求先確認能登錄再送出：失敗時不會有已送出卻沒有追蹤的請求。同一 request id 的舊請求被新請求取代。
            const bool tracked=request_type(sent.type);
            if(tracked){
                const auto same=static_cast<std::size_t>(std::count_if(x.requests.begin(),x.requests.end(),[&](const Request& r){return r.id==sent.request_id;}));
                if(x.requests.size()-same>=1024)throw Error{alloc_error};
                x.requests.reserve(x.requests.size()-same+1);
            }
            if(!send_to(*socket,target.endpoint,packet))throw Error{tl_undeliverable};
            if(tracked){
                std::erase_if(x.requests,[&](const Request& r){return r.id==sent.request_id;});
                Request r;r.id=sent.request_id;r.target=target.endpoint;r.source=source;r.packet=packet;r.socket=socket;
                r.timeout_ticks=std::uint64_t{target.timeout}*100000U; // 百分之一秒→100 奈秒
                if(s.retransmit){r.retries=target.retry;r.deadline=ticks_after(runtime_.clock_ticks,r.timeout_ticks);}
                x.requests.push_back(std::move(r));
            }
            return finish(success);
        }
        if(name=="SnmpRecvMsg"){
            auto& x=session_of(arg(0));if(x.inbox.empty())throw Error{noop};
            for(unsigned i=1;i<=4;++i)if(arg(i))memory.check(GuestAddress{arg(i)},unit,Access::Write);
            room(s.entities.size()+1);room(s.contexts.size());room(s.pdus.size());
            auto r=std::move(x.inbox.front());x.inbox.pop_front();
            const auto version=r.version==0?1U:2U;
            if(arg(1))memory.store(GuestAddress{arg(1)},bits,new_entity(arg(0),r.source,version));
            if(arg(2))memory.store(GuestAddress{arg(2)},bits,new_entity(arg(0),r.destination,version));
            if(arg(3))memory.store(GuestAddress{arg(3)},bits,new_context(arg(0),std::move(r.community)));
            if(arg(4))memory.store(GuestAddress{arg(4)},bits,new_pdu(arg(0),std::move(r.pdu)));
            return finish(success);
        }
        if(name=="SnmpRegister"){
            auto& x=session_of(arg(0));const auto on=u32(5);if(on>1)throw Error{mode_invalid};
            Filter f;
            if(arg(1))f.source=entity_of(arg(1)).endpoint;
            if(arg(2))f.destination=entity_of(arg(2)).endpoint;
            if(arg(3))f.community=context_of(arg(3)).community;
            if(arg(4))f.notification=read_oid(arg(4));
            if(on){
                if(!runtime_.network.external_io)throw Error{tl_not_available};
                if(std::find(x.filters.begin(),x.filters.end(),f)!=x.filters.end())return finish(success);
                if(x.filters.size()>=256)throw Error{alloc_error};
                if(!s.traps)s.traps=s.mgr_socket?s.mgr_socket:open_udp({{},162},true);
                x.filters.push_back(std::move(f));
            }else{
                if(!arg(1) && !arg(2) && !arg(3) && !arg(4))x.filters.clear(); // 全部為 NULL：取消這個工作階段的所有登錄
                else{const auto removed=std::erase(x.filters,f);if(!removed)throw Error{noop};}
                if(!s.registered())s.traps.reset();
            }
            return finish(success);
        }
        if(name=="SnmpListen" || name=="SnmpListenEx"){
            auto& e=entity_of(arg(0));const auto on=u32(1);if(on>1)throw Error{mode_invalid};
            if(on){
                if(e.listener)throw Error{noop};
                if(!runtime_.network.external_io)throw Error{tl_not_available};
                Endpoint local{};local.port=e.endpoint.port;
                if(name=="SnmpListenEx" && u32(2)==0)local.address=e.endpoint.address; // SNMPLISTEN_USEENTITY_ADDR（0）只接聽實體的位址；SNMPLISTEN_ALL_ADDR（1）接聽全部位址
                // 停止接聽後，未完成的請求仍持有原 socket（之後的回應照常收取）；在同一位址重新接聽時沿用它，不重新綁定。
                // 仍是其他實體接聽中的 socket 不沿用（與重新綁定相同回 SNMPAPI_TL_IN_USE）。埠為 0 時每次綁定都取得新的暫用埠，
                // Socket::local 只記錄要求的位址，不能據以判斷是同一位址，直接重新綁定。
                std::shared_ptr<Socket> held;
                if(local.port)for(const auto& [handle,x]:s.sessions)for(const auto& r:x.requests)if(r.socket && r.socket!=x.socket && r.socket->local==local)held=r.socket;
                if(held)for(const auto& [handle,other]:s.entities)if(other.listener==held)throw Error{tl_in_use};
                e.listener=held?held:open_udp(local);
            }else{if(!e.listener)throw Error{noop};e.listener.reset();}
            return finish(success);
        }
        if(name=="SnmpCancelMsg"){
            auto& x=session_of(arg(0));const auto id=static_cast<std::int32_t>(u32(1));
            if(!std::erase_if(x.requests,[&](const Request& r){return r.id==id;}))throw Error{pdu_invalid};
            return finish(success);
        }
        throw Error{other_error};
    }catch(const Error& error){record(error.code);return finish(failure);}
     catch(const MemoryFault&){record(other_error);return finish(failure);}
     catch(const HostCallFault&){record(other_error);return finish(failure);}
     catch(const std::bad_alloc&){record(alloc_error);return finish(failure);}
}

// 有外部事件來源時（未完成的請求、接聽中的實體、Trap 接收）讓排程器持續輪詢，最早的請求期限併入排程的下一個期限。
bool WindowsServices::winsnmp_waiting()const{
    if(!winsnmp_ || !runtime_.network.external_io)return false;
    const auto& s=*winsnmp_;
    if(s.traps || s.mgr_socket)return true;
    for(const auto& [handle,e]:s.entities)if(e.listener)return true;
    for(const auto& [handle,x]:s.sessions)if(!x.requests.empty())return true;
    return false;
}
std::uint64_t WindowsServices::winsnmp_next_deadline()const{
    std::uint64_t next=UINT64_MAX;
    if(winsnmp_ && runtime_.network.external_io)for(const auto& [handle,x]:winsnmp_->sessions)for(const auto& r:x.requests)next=std::min(next,r.deadline);
    return next;
}
// 收取回應、代理程式請求與 Trap，再處理逾時重送（先收取：期限內已到達的回應不會被判為逾時），並把通知交給依序通知派送器。
void WindowsServices::poll_winsnmp(GuestMemory& memory){
    using namespace winsnmp;
    if(!winsnmp_ || !runtime_.network.external_io)return;
    auto& s=*winsnmp_;
    // 每個 socket 只收一次：工作階段 socket、未完成請求持有的 socket（來源實體已停止接聽或已釋放時仍要收它的回應）、接聽中的實體。
    struct Source {std::shared_ptr<Socket> socket;std::uint64_t entity{};};
    std::vector<Source> sources;
    const auto add=[&](const std::shared_ptr<Socket>& socket,std::uint64_t entity){
        if(!socket)return;
        for(auto& source:sources)if(source.socket==socket){if(entity)source.entity=entity;return;}
        sources.push_back({socket,entity});
    };
    for(const auto& [handle,x]:s.sessions){add(x.socket,0);for(const auto& r:x.requests)add(r.socket,0);}
    for(const auto& [handle,e]:s.entities)if(e.listener && s.sessions.contains(e.session))add(e.listener,handle);
    const auto traps=s.traps?s.traps:s.mgr_socket;
    if(sources.empty() && !traps)return;
    if(s.buffer.size()!=65536)s.buffer.resize(65536);
    std::size_t queued=0;bool trap_ready=false;
    const auto notify=[&](std::uint64_t handle,const Session& x,std::uint32_t code,std::int32_t id){
        const auto lparam=static_cast<std::uint64_t>(static_cast<std::int64_t>(id));
        try{
            if(x.callback)wave_callbacks_.push_back({x.callback,{handle,x.window,x.message,code,lparam,x.client}});
            else if(x.window)wave_callbacks_.push_back({resolve("user32.dll","PostMessageW").value,{x.window,x.message,code,lparam}});
            else return;
            ++queued;
        }catch(const std::bad_alloc&){}
    };
    const auto deliver=[&](std::uint64_t handle,Session& x,Received&& r){
        if(x.inbox.size()>=1024)return;
        const auto id=r.pdu.request_id;x.inbox.push_back(std::move(r));notify(handle,x,0,id);
    };
    const auto parse=[](std::span<const std::uint8_t> data)->std::optional<snmp::Message>{
        try{auto m=snmp::decode(data);if(m.pdu.type==snmp::V1Trap)m.pdu=snmp::trap_from_v1(m.pdu,m.community);return m;}catch(const snmp::BerError&){return std::nullopt;}
    };
    // 回應必須來自請求的目的位址與埠、經送出請求的 socket，且 request id 相同。待取訊息已滿時保留請求，之後照常重送或逾時通知。
    const auto answer=[&](const Socket& socket,const Endpoint& from,snmp::Message& m){
        for(auto& [handle,x]:s.sessions){
            const auto found=std::find_if(x.requests.begin(),x.requests.end(),[&](const Request& r){return r.id==m.pdu.request_id && r.target==from && r.socket.get()==&socket;});
            if(found==x.requests.end())continue;
            if(x.inbox.size()>=1024)return;
            Received r{from,found->source,m.version,std::move(m.community),std::move(m.pdu)};
            x.requests.erase(found);deliver(handle,x,std::move(r));return;
        }
    };
    for(const auto& source:sources){
        drain(*source.socket,s.buffer,[&](const Endpoint& from,std::span<const std::uint8_t> data,const std::array<std::uint8_t,4>&){
            auto m=parse(data);if(!m)return;
            if(m->pdu.type==snmp::Response){answer(*source.socket,from,*m);return;}
            if(!source.entity)return; // 只有接聽中的實體接受代理程式請求與通知
            const auto entity=s.entities.find(source.entity);if(entity==s.entities.end())return;
            const auto session=s.sessions.find(entity->second.session);if(session==s.sessions.end())return;
            deliver(session->first,session->second,Received{from,entity->second.endpoint,m->version,std::move(m->community),std::move(m->pdu)});
        });
    }
    if(traps){
        drain(*traps,s.buffer,[&](const Endpoint& from,std::span<const std::uint8_t> data,const std::array<std::uint8_t,4>& to){
            snmp::Message raw;
            try{raw=snmp::decode(data);}catch(const snmp::BerError&){return;}
            // mgmtapi：SNMPv1 Trap 原樣保存；SNMPv2 通知依 RFC 3584 轉成 Trap-PDU 欄位（含 Counter64 等無法轉換者略過）。
            if(s.mgr_socket && s.mgr_traps.size()<1024 && (raw.pdu.type==snmp::V1Trap || raw.pdu.type==snmp::V2Trap)){
                try{
                    auto pdu=raw.pdu.type==snmp::V1Trap?raw.pdu:snmp::trap_to_v1(raw.pdu,from.address);
                    s.mgr_traps.push_back({from,raw.community,std::move(pdu)});trap_ready=true;
                }catch(const snmp::BerError&){}
            }
            if(!s.traps)return;
            auto m=std::move(raw);
            if(m.pdu.type==snmp::V1Trap){try{m.pdu=snmp::trap_from_v1(m.pdu,m.community);}catch(const snmp::BerError&){return;}}
            if(m.pdu.type!=snmp::V2Trap && m.pdu.type!=snmp::InformRequest)return;
            OidValue id;
            if(m.pdu.bindings.size()>=2 && m.pdu.bindings[1].name==snmp::trap_oid && m.pdu.bindings[1].value.syntax==snmp::Oid)id=m.pdu.bindings[1].value.oid;
            constexpr std::array<std::uint8_t,4> any{};
            const Endpoint local{to,162};
            for(auto& [handle,x]:s.sessions){
                // dstEntity 比對 Trap 實際送達的本機位址（IP_RECVDSTADDR；取不到時不比對），0.0.0.0 為萬用；Trap 一律送達 UDP 162，不比對實體的埠。
                const bool match=std::any_of(x.filters.begin(),x.filters.end(),[&](const Filter& f){
                    if(f.source && f.source->address!=any && f.source->address!=from.address)return false;
                    if(f.destination && f.destination->address!=any && to!=any && f.destination->address!=to)return false;
                    if(f.community && *f.community!=m.community)return false;
                    if(f.notification && (id.size()<f.notification->size() || !std::equal(f.notification->begin(),f.notification->end(),id.begin())))return false;
                    return true;});
                if(match)deliver(handle,x,Received{from,local,m.version,m.community,m.pdu});
            }
        });
    }
    const auto now=runtime_.clock_ticks;
    for(auto& [handle,x]:s.sessions)
        for(auto it=x.requests.begin();it!=x.requests.end();){
            if(now<it->deadline){++it;continue;}
            if(it->retries){--it->retries;it->deadline=ticks_after(now,it->timeout_ticks);(void)send_to(*it->socket,it->target,it->packet);++it;continue;}
            const auto id=it->id;it=x.requests.erase(it);notify(handle,x,tl_timeout,id);
        }
    if(trap_ready)if(const auto event=runtime_.wait_objects.find(s.mgr_event);event!=runtime_.wait_objects.end() && event->second.kind==WaitObject::Kind::Event)
        runtime_.wait_state(event->second).set_signal(true);
    if(queued)(void)dispatch_wave_callbacks(memory,false);
}
}
