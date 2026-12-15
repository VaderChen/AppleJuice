// wsdapi.dll（Web Services on Devices）的通用物件與工具函式：wsdbase.h、wsdxml.h、wsdutil.h、wsdattachment.h。
// 連結記憶體與 XML 元素輔助函式在 wsd_linked_memory.inc／wsd_xml_helpers.inc（windows_compatibility.cpp），本檔需要配置
// 呼叫端以 WSDFreeLinkedMemory 釋放的結構時，經同一個 WSDAllocateLinkedMemory 配置。
// - 位址：WSDCreateUdpAddress（IWSDUdpAddress）、WSDCreateHttpAddress（IWSDHttpAddress）。UDP 位址保存 IPv4／IPv6 sockaddr，
//   字串格式與 WSAAddressToString 相同（socket_address_text.hpp 共用）：IPv4 a.b.c.d、IPv6 不加方括號，有 port 時加 :port（IPv6 先加
//   方括號）；fSafe 為真時略過 IPv6 的 scope ID。UDP 位址不解析主機名稱。HTTP 位址保存主機（IPv4、IPv6 或主機名稱）、port、
//   TLS 與路徑，SetTransportAddress／Deserialize 接受完整 URL（http／https）或「主機[:port]」，Serialize 輸出 URL。
//   Serialize 的 cchLength 依官方文件以位元組計：字串放不下時回 E_ABORT，不會寫出界。GetTransportAddress／GetPath 傳回的字串屬於
//   物件，到下一次修改或物件釋放前有效。
// - 訊息參數：WSDCreateUdpMessageParameters、WSDCreateHttpMessageParameters。本機／遠端位址與 HTTP 內容物件持有參考（AddRef），
//   未設定時 Get 回 E_ABORT；GetLowerParameters 依官方文件回 E_NOTIMPL。重送參數依 WSDUdpRetransmitParams 規則檢查，未設定時
//   只送一次（ulRepeat 1、其餘為 0）。HTTP 標頭與 ID 未設定時 Get 回 E_FAIL。
// - XML 內容：WSDXMLCreateContext（IWSDXMLContext）。內容先含內建命名空間，AddNamespace／AddNameToNamespace 新增的命名空間沿用
//   內容已有的前綴，建議前綴與其他命名空間重複時改用 un0、un1…；傳回的 WSDXML_NAMESPACE／WSDXML_NAME 是連結記憶體的複本
//   （複本的 Names／NamesCount 為 0），呼叫端以 WSDFreeLinkedMemory 釋放。SetNamespaces／SetTypes 依層（0～15）登錄產生程式碼的
//   命名空間與型別表：命名空間併入內容（同一層再次登錄時取代），型別表保存指標供序列化使用。
// - WSDXMLGetNameFromBuiltinNamespace：內建命名空間是 WSDAPI 自身通訊協定使用的 SOAP 1.2、WS-Addressing（2004/08）、
//   WS-Discovery（2005/04 與 1.1）、WS-Eventing、WS-MetadataExchange、DPWS（devprof）與 xml 命名空間及其元素名稱；結構常駐，
//   呼叫端不可釋放。
// - WSDGenerateFault／WSDGenerateFaultEx：WSDGenerateFault 的 Code 只接受 SOAP 1.2 的 VersionMismatch、MustUnderstand、DataEncodingUnknown、
//   Sender、Receiver；WSDGenerateFaultEx 照 pCode 複製（SOAP 1.2 命名空間的標準代碼指向內建名稱）。WSDGenerateFault 的子代碼可寫成「前綴:名稱」（依 XML 內容的命名空間前綴）或只寫名稱（在內容的命名空間中尋找含此
//   名稱者，內建命名空間優先）；pContext 不是本引擎建立的內容時只查內建命名空間。原因的語言為使用者預設地區（en-US，與
//   GetUserDefaultLocaleName 一致），Detail 為含文字的 soap:Detail 元素。錯誤結構整棵以 WSDFreeLinkedMemory 釋放（內建名稱除外）。
// - WSDGetConfigurationOption／WSDSetConfigurationOption：WSDAPI_OPTION_MAX_INBOUND_MESSAGE_SIZE（32768～1048576，預設 32768），
//   程序範圍的設定，供裝置主機／代理的訊息讀取使用。
// - WSDCreateOutboundAttachment：IWSDOutboundAttachment。Write 依序累積到附件的傳送緩衝區（上限 64 MiB，超過時回 STG_S_BLOCK、
//   不接受資料），Close 結束串流、Abort 丟棄資料；Write 之前呼叫 Close／Abort、Close 或 Abort 之後再寫入都是
//   HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION)。附件的資料由送出訊息的裝置主機／代理以 MIME 傳送。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "socket_address_text.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace x64arm {
namespace {
using Bytes=std::vector<std::uint8_t>;
using Iid=std::array<std::uint8_t,16>;
constexpr std::uint32_t e_invalidarg=0x80070057U,e_pointer=0x80004003U,e_outofmemory=0x8007000EU,e_fail=0x80004005U,e_abort=0x80004004U,
    e_notimpl=0x80004001U,e_nointerface=0x80004002U,s_false=1U,wsa_einval=0x80072726U,invalid_operation=0x800710DDU,stg_s_block=0x00030201U;
constexpr std::size_t text_limit=8192;           // WSD_MAX_TEXT_LENGTH
constexpr unsigned context_layers=16;             // WSD_XMLCONTEXT_NUM_LAYERS
constexpr std::size_t attachment_limit=64U*1024U*1024U;
constexpr std::uint32_t option_max_inbound=1U,inbound_minimum=32768U,inbound_maximum=1048576U;
struct Failure {std::uint32_t code;};

constexpr Iid guid(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){
    return {static_cast<std::uint8_t>(a),static_cast<std::uint8_t>(a>>8),static_cast<std::uint8_t>(a>>16),static_cast<std::uint8_t>(a>>24),
        static_cast<std::uint8_t>(b),static_cast<std::uint8_t>(b>>8),static_cast<std::uint8_t>(c),static_cast<std::uint8_t>(c>>8),
        d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7]};
}
constexpr Iid iid_unknown=guid(0,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Iid iid_address=guid(0xb9574c6cU,0x12a6,0x4f74,{0x93,0xa1,0x33,0x18,0xff,0x60,0x57,0x59});
constexpr Iid iid_transport_address=guid(0x70d23498U,0x4ee6,0x4340,{0xa3,0xdf,0xd8,0x45,0xd2,0x23,0x54,0x67});
constexpr Iid iid_udp_address=guid(0x74d6124aU,0xa441,0x4f78,{0xa1,0xeb,0x97,0xa8,0xd1,0x99,0x68,0x93});
constexpr Iid iid_http_address=guid(0xd09ac7bdU,0x2a3e,0x4b85,{0x86,0x05,0x27,0x37,0xff,0x3e,0x4e,0xa0});
constexpr Iid iid_message_parameters=guid(0x1fafe8a2U,0xe6fc,0x4b80,{0xb6,0xcf,0xb7,0xd4,0x5c,0x41,0x6d,0x7c});
constexpr Iid iid_udp_parameters=guid(0x9934149fU,0x8f0c,0x447b,{0xaa,0x0b,0x73,0x12,0x4b,0x0c,0xa7,0xf0});
constexpr Iid iid_http_parameters=guid(0x540bd122U,0x5c83,0x4dec,{0xb3,0x96,0xea,0x62,0xa2,0x69,0x7f,0xdf});
constexpr Iid iid_xml_context=guid(0x75d8f3eeU,0x3e5a,0x43b4,{0xa1,0x5a,0xbc,0xf6,0x88,0x74,0x60,0xc0});
constexpr Iid iid_attachment=guid(0x5d55a616U,0x9df8,0x4b09,{0xb1,0x56,0x9b,0xa3,0x51,0xa4,0x8b,0x76});
constexpr Iid iid_outbound_attachment=guid(0xaa302f8dU,0x5a22,0x4ba5,{0xb3,0x92,0xaa,0x84,0x86,0xf4,0xc1,0x5d});

// 內建命名空間（WSDAPI 通訊協定層使用的命名空間與元素名稱）。順序即 Encoding 編號；WSDGenerateFault 依此順序尋找沒有前綴的子代碼。
struct BuiltinSpace {std::u16string_view uri,prefix;std::vector<std::u16string_view> names;};
const std::vector<BuiltinSpace>& builtin_table(){
    static const std::vector<BuiltinSpace> table{
        {u"http://www.w3.org/2003/05/soap-envelope",u"soap",{u"Envelope",u"Header",u"Body",u"Fault",u"Code",u"Subcode",u"Value",u"Reason",u"Text",
            u"Node",u"Role",u"Detail",u"mustUnderstand",u"relay",u"role",u"NotUnderstood",u"Upgrade",u"SupportedEnvelope",u"VersionMismatch",
            u"MustUnderstand",u"DataEncodingUnknown",u"Sender",u"Receiver"}},
        {u"http://schemas.xmlsoap.org/ws/2004/08/addressing",u"wsa",{u"Action",u"To",u"From",u"ReplyTo",u"FaultTo",u"MessageID",u"RelatesTo",
            u"RelationshipType",u"EndpointReference",u"Address",u"ReferenceProperties",u"ReferenceParameters",u"PortType",u"ServiceName",u"PortName",
            u"InvalidMessageInformationHeader",u"MessageInformationHeaderRequired",u"DestinationUnreachable",u"ActionNotSupported",u"EndpointUnavailable"}},
        {u"http://schemas.xmlsoap.org/ws/2005/04/discovery",u"wsd",{u"Hello",u"Bye",u"Probe",u"ProbeMatches",u"ProbeMatch",u"Resolve",u"ResolveMatches",
            u"ResolveMatch",u"Types",u"Scopes",u"XAddrs",u"MetadataVersion",u"AppSequence",u"InstanceId",u"SequenceId",u"MessageNumber",u"MatchBy",
            u"MatchingRuleNotSupported",u"SupportedMatchingRules"}},
        {u"http://docs.oasis-open.org/ws-dd/ns/discovery/2009/01",u"wsd11",{u"Hello",u"Bye",u"Probe",u"ProbeMatches",u"ProbeMatch",u"Resolve",
            u"ResolveMatches",u"ResolveMatch",u"Types",u"Scopes",u"XAddrs",u"MetadataVersion",u"AppSequence",u"InstanceId",u"SequenceId",
            u"MessageNumber",u"MatchBy",u"MatchingRuleNotSupported",u"SupportedMatchingRules"}},
        {u"http://schemas.xmlsoap.org/ws/2004/08/eventing",u"wse",{u"Subscribe",u"SubscribeResponse",u"Renew",u"RenewResponse",u"GetStatus",
            u"GetStatusResponse",u"Unsubscribe",u"UnsubscribeResponse",u"SubscriptionEnd",u"Delivery",u"NotifyTo",u"EndTo",u"Expires",u"Filter",
            u"Identifier",u"SubscriptionManager",u"Status",u"Reason",u"Code",u"Mode",u"DeliveryModeRequestedUnavailable",u"InvalidExpirationTime",
            u"UnsupportedExpirationType",u"FilteringNotSupported",u"FilteringRequestedUnavailable",u"EventSourceUnableToProcess",u"UnableToRenew",
            u"InvalidMessage"}},
        {u"http://schemas.xmlsoap.org/ws/2004/09/mex",u"mex",{u"Metadata",u"MetadataSection",u"MetadataReference",u"Location",u"GetMetadata",
            u"Dialect",u"Identifier"}},
        {u"http://schemas.xmlsoap.org/ws/2006/02/devprof",u"wsdp",{u"ThisModel",u"ThisDevice",u"Relationship",u"Host",u"Hosted",u"Manufacturer",
            u"ManufacturerUrl",u"ModelName",u"ModelNumber",u"ModelUrl",u"PresentationUrl",u"FriendlyName",u"FirmwareVersion",u"SerialNumber",
            u"ServiceId",u"Types",u"Device"}},
        {u"http://www.w3.org/XML/1998/namespace",u"xml",{u"lang",u"space",u"base"}},
    };
    return table;
}
constexpr std::u16string_view soap_uri=u"http://www.w3.org/2003/05/soap-envelope";
bool fault_code(std::u16string_view name){
    return name==u"VersionMismatch" || name==u"MustUnderstand" || name==u"DataEncodingUnknown" || name==u"Sender" || name==u"Receiver";
}

std::optional<std::string> ascii(std::u16string_view text){
    std::string out;out.reserve(text.size());
    for(const auto c:text){if(c<=32 || c>=127)return std::nullopt;out.push_back(static_cast<char>(c));}
    return out;
}
std::u16string widen(std::string_view text){std::u16string out;out.reserve(text.size());for(const char c:text)out.push_back(static_cast<char16_t>(static_cast<unsigned char>(c)));return out;}
std::u16string number(std::uint32_t value){return widen(std::to_string(value));}
std::uint16_t port_of(const socket_detail::Address& a){
    return a.storage.ss_family==AF_INET6?static_cast<std::uint16_t>(ntohs(reinterpret_cast<const sockaddr_in6*>(&a.storage)->sin6_port))
                                        :static_cast<std::uint16_t>(ntohs(reinterpret_cast<const sockaddr_in*>(&a.storage)->sin_port));
}
void set_port(socket_detail::Address& a,std::uint16_t port){
    if(a.storage.ss_family==AF_INET6)reinterpret_cast<sockaddr_in6*>(&a.storage)->sin6_port=htons(port);
    else reinterpret_cast<sockaddr_in*>(&a.storage)->sin_port=htons(port);
}
// IPv4 a.b.c.d[:port]、IPv6 addr[%scope] 或 [addr[%scope]][:port]（WSAStringToAddress 的格式）；不解析主機名稱。
std::optional<socket_detail::Address> parse_ip(std::u16string_view wide){
    const auto text=ascii(wide);if(!text || text->empty())return std::nullopt;
    if(auto address=socket_detail::parse_address_text(2,*text))return address;
    return socket_detail::parse_address_text(23,*text);
}
// HTTP 位址：http://／https:// 開頭的 URL，或「主機[:port][/路徑]」。主機為 IPv4、[IPv6]（不帶 port 時也可不加方括號）或主機名稱。
struct HttpTarget {std::u16string host;bool ipv6{};std::optional<std::uint16_t> port;std::optional<bool> secure;std::optional<std::u16string> path;};
std::optional<HttpTarget> parse_http(std::u16string_view wide){
    const auto text=ascii(wide);if(!text || text->empty())return std::nullopt;
    std::string_view rest=*text;HttpTarget out;
    const auto scheme=[&](std::string_view prefix){
        if(rest.size()<prefix.size())return false;
        for(std::size_t i=0;i<prefix.size();++i)if(std::tolower(static_cast<unsigned char>(rest[i]))!=prefix[i])return false;
        return true;};
    if(scheme("https://")){out.secure=true;rest.remove_prefix(8);}else if(scheme("http://")){out.secure=false;rest.remove_prefix(7);}
    const auto slash=rest.find('/');const auto authority=rest.substr(0,slash);
    if(slash!=std::string_view::npos)out.path=widen(rest.substr(slash));else if(out.secure)out.path=u"/";
    if(authority.empty() || authority.find('@')!=std::string_view::npos)return std::nullopt;
    std::string_view host=authority,port_text;bool has_port=false;
    const auto ipv6_host=[&](std::string_view literal)->bool{
        const auto address=socket_detail::parse_address_text(23,literal);if(!address)return false;
        const auto canonical=socket_detail::address_text(*address);if(!canonical)return false;out.host=widen(*canonical);out.ipv6=true;return true;};
    if(authority.front()=='['){
        const auto close=authority.find(']');if(close==std::string_view::npos)return std::nullopt;
        host=authority.substr(1,close-1);const auto suffix=authority.substr(close+1);
        if(!suffix.empty()){if(suffix.front()!=':')return std::nullopt;port_text=suffix.substr(1);has_port=true;}
        if(!ipv6_host(host))return std::nullopt;
    }else if(std::count(authority.begin(),authority.end(),':')>1){
        if(!ipv6_host(authority))return std::nullopt; // 沒有方括號的 IPv6 不帶 port
    }else{
        if(const auto colon=authority.find(':');colon!=std::string_view::npos){host=authority.substr(0,colon);port_text=authority.substr(colon+1);has_port=true;}
        if(host.empty() || host.size()>255)return std::nullopt;
        bool empty_label=true;
        for(const char c:host){
            if(c=='.'){if(empty_label)return std::nullopt;empty_label=true;continue;}
            if(!std::isalnum(static_cast<unsigned char>(c)) && c!='-' && c!='_')return std::nullopt;
            empty_label=false;
        }
        if(empty_label)return std::nullopt;
        out.host=widen(host);
    }
    if(!has_port && out.secure)out.port=0; // 完整 URL 沒寫 port：各組成部分都由這次解析決定，不沿用舊 port
    if(has_port){
        if(port_text.empty() || port_text.size()>5 || !std::all_of(port_text.begin(),port_text.end(),[](char c){return c>='0' && c<='9';}))return std::nullopt;
        const auto value=std::stoul(std::string(port_text));if(!value || value>65535)return std::nullopt;
        out.port=static_cast<std::uint16_t>(value);
    }
    return out;
}
}

struct WsdapiState {
    enum class Kind {UdpAddress,HttpAddress,UdpParameters,HttpParameters,Context,Attachment};
    enum class Stream {Idle,Writing,Closed,Aborted};
    // XML 內容中的命名空間；layer：-2 內建、-1 AddNamespace／AddNameToNamespace、0～15 為 SetNamespaces 的層。
    struct Space {std::u16string uri,prefix;std::vector<std::u16string> names;std::uint16_t encoding{};int layer{-1};};
    struct Object {
        Kind kind{};std::uint32_t references{1};
        // 位址
        std::optional<socket_detail::Address> address;std::u16string host,path{u"/"};std::uint16_t port{};bool ipv6{},exclusive{},secure{};
        std::uint32_t message_type{},ttl{1};Iid alias{};
        std::array<std::u16string,2> address_cache;std::array<std::uint64_t,2> address_text{};std::u16string path_cache;std::uint64_t path_text{};
        // 訊息參數
        std::uint64_t local{},remote{},context{};std::array<std::uint32_t,5> retransmit{0,1,0,0,0};
        std::optional<std::u16string> inbound,outbound,id;std::uint64_t inbound_text{},outbound_text{},id_text{};
        // XML 內容
        std::vector<Space> spaces;std::array<std::vector<std::uint64_t>,context_layers> types,namespace_tables;std::uint32_t next_prefix{};std::uint16_t next_encoding{};
        // 外送附件
        Bytes data;Stream stream{Stream::Idle};
    };
    std::map<std::uint64_t,Object> objects;std::map<std::string,std::uint64_t> vtables;
    std::uint32_t max_inbound{inbound_minimum};
    std::vector<std::uint64_t> builtin_spaces; // 內建 WSDXML_NAMESPACE（常駐）
};

std::span<const WindowsServiceDescriptor> wsdapi_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"wsdapi.dll","WSDCreateUdpAddress",1},{"wsdapi.dll","WSDCreateHttpAddress",1},
        {"wsdapi.dll","WSDCreateUdpMessageParameters",1},{"wsdapi.dll","WSDCreateHttpMessageParameters",1},
        {"wsdapi.dll","WSDXMLCreateContext",1},{"wsdapi.dll","WSDXMLGetNameFromBuiltinNamespace",3},
        {"wsdapi.dll","WSDGetConfigurationOption",3,0,0,0x5},{"wsdapi.dll","WSDSetConfigurationOption",3,0,0,0x5},
        {"wsdapi.dll","WSDGenerateFault",6},{"wsdapi.dll","WSDGenerateFaultEx",5},{"wsdapi.dll","WSDCreateOutboundAttachment",1},
        // IWSDUdpAddress（IWSDAddress → IWSDTransportAddress → IWSDUdpAddress）
        {"internal-wsd-udp-address","QueryInterface",3},{"internal-wsd-udp-address","AddRef",1},{"internal-wsd-udp-address","Release",1},
        {"internal-wsd-udp-address","Serialize",4,0,0,0xc},{"internal-wsd-udp-address","Deserialize",2},
        {"internal-wsd-udp-address","GetPort",2},{"internal-wsd-udp-address","SetPort",2,0,0,0x2},
        {"internal-wsd-udp-address","GetTransportAddress",2},{"internal-wsd-udp-address","GetTransportAddressEx",3,0,0,0x2},
        {"internal-wsd-udp-address","SetTransportAddress",2},
        {"internal-wsd-udp-address","SetSockaddr",2},{"internal-wsd-udp-address","GetSockaddr",2},
        {"internal-wsd-udp-address","SetExclusive",2,0,0,0x2},{"internal-wsd-udp-address","GetExclusive",1},
        {"internal-wsd-udp-address","SetMessageType",2,0,0,0x2},{"internal-wsd-udp-address","GetMessageType",2},
        {"internal-wsd-udp-address","SetTTL",2,0,0,0x2},{"internal-wsd-udp-address","GetTTL",2},
        {"internal-wsd-udp-address","SetAlias",2},{"internal-wsd-udp-address","GetAlias",2},
        // IWSDHttpAddress
        {"internal-wsd-http-address","QueryInterface",3},{"internal-wsd-http-address","AddRef",1},{"internal-wsd-http-address","Release",1},
        {"internal-wsd-http-address","Serialize",4,0,0,0xc},{"internal-wsd-http-address","Deserialize",2},
        {"internal-wsd-http-address","GetPort",2},{"internal-wsd-http-address","SetPort",2,0,0,0x2},
        {"internal-wsd-http-address","GetTransportAddress",2},{"internal-wsd-http-address","GetTransportAddressEx",3,0,0,0x2},
        {"internal-wsd-http-address","SetTransportAddress",2},
        {"internal-wsd-http-address","GetSecure",1},{"internal-wsd-http-address","SetSecure",2,0,0,0x2},
        {"internal-wsd-http-address","GetPath",2},{"internal-wsd-http-address","SetPath",2},
        // IWSDUdpMessageParameters（IWSDMessageParameters → IWSDUdpMessageParameters）
        {"internal-wsd-udp-parameters","QueryInterface",3},{"internal-wsd-udp-parameters","AddRef",1},{"internal-wsd-udp-parameters","Release",1},
        {"internal-wsd-udp-parameters","GetLocalAddress",2},{"internal-wsd-udp-parameters","SetLocalAddress",2},
        {"internal-wsd-udp-parameters","GetRemoteAddress",2},{"internal-wsd-udp-parameters","SetRemoteAddress",2},
        {"internal-wsd-udp-parameters","GetLowerParameters",2},
        {"internal-wsd-udp-parameters","SetRetransmitParams",2},{"internal-wsd-udp-parameters","GetRetransmitParams",2},
        // IWSDHttpMessageParameters
        {"internal-wsd-http-parameters","QueryInterface",3},{"internal-wsd-http-parameters","AddRef",1},{"internal-wsd-http-parameters","Release",1},
        {"internal-wsd-http-parameters","GetLocalAddress",2},{"internal-wsd-http-parameters","SetLocalAddress",2},
        {"internal-wsd-http-parameters","GetRemoteAddress",2},{"internal-wsd-http-parameters","SetRemoteAddress",2},
        {"internal-wsd-http-parameters","GetLowerParameters",2},
        {"internal-wsd-http-parameters","SetInboundHttpHeaders",2},{"internal-wsd-http-parameters","GetInboundHttpHeaders",2},
        {"internal-wsd-http-parameters","SetOutboundHttpHeaders",2},{"internal-wsd-http-parameters","GetOutboundHttpHeaders",2},
        {"internal-wsd-http-parameters","SetID",2},{"internal-wsd-http-parameters","GetID",2},
        {"internal-wsd-http-parameters","SetContext",2},{"internal-wsd-http-parameters","GetContext",2},
        {"internal-wsd-http-parameters","Clear",1},
        // IWSDXMLContext
        {"internal-wsd-xml-context","QueryInterface",3},{"internal-wsd-xml-context","AddRef",1},{"internal-wsd-xml-context","Release",1},
        {"internal-wsd-xml-context","AddNamespace",4},{"internal-wsd-xml-context","AddNameToNamespace",4},
        {"internal-wsd-xml-context","SetNamespaces",4,0,0,0xc},{"internal-wsd-xml-context","SetTypes",4,0,0,0xc},
        // IWSDOutboundAttachment（IWSDAttachment → IWSDOutboundAttachment）
        {"internal-wsd-outbound-attachment","QueryInterface",3},{"internal-wsd-outbound-attachment","AddRef",1},
        {"internal-wsd-outbound-attachment","Release",1},{"internal-wsd-outbound-attachment","Write",4,0,0,0x4},
        {"internal-wsd-outbound-attachment","Close",1},{"internal-wsd-outbound-attachment","Abort",1},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_wsdapi(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    using Kind=WsdapiState::Kind;using Space=WsdapiState::Space;using Stream=WsdapiState::Stream;
    const WindowsCall arg(state,memory,service);const auto& name=service.symbol;const auto& family=service.family;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const std::uint64_t mask=x86_?0xffffffffULL:~0ULL;
    const std::uint64_t space_size=x86_?16U:32U,name_size=2ULL*unit;
    const auto done=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!wsdapi_)wsdapi_=std::make_shared<WsdapiState>();
    auto& s=*wsdapi_;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto load=[&](std::uint64_t p){return memory.load(GuestAddress{p},bits);};
    const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));};
    const auto store=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},bits,v&mask);};
    const auto store32=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},32,v&0xffffffffU);};
    const auto store16=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},16,v&0xffffU);};
    const auto put=[&](std::uint64_t at,unsigned slot,std::uint64_t v){store(at+slot*unit,v);};
    const auto field=[&](std::uint64_t at,unsigned slot){return load(at+slot*unit);};
    const auto output=[&](std::uint64_t p,std::uint64_t size){memory.check(GuestAddress{p},size,Access::Write);};
    // 客體字串（不超過 WSD_MAX_TEXT_LENGTH；超過為 nullopt）
    const auto read_text=[&](std::uint64_t p)->std::optional<std::u16string>{
        auto text=read_utf16_truncated(memory,GuestAddress{p},text_limit+1);if(text.size()>text_limit)return std::nullopt;return text;};
    const auto terminated=[](std::u16string_view text){return utf16_bytes(text);}; // 含結尾 NUL
    // 物件擁有的客體字串（客體 heap，物件釋放或內容變更時釋放）。
    const auto heap_text=[&](std::u16string_view text)->std::uint64_t{
        const auto b=terminated(text);const auto a=allocate_heap(memory,b.size());if(!a)throw Failure{e_outofmemory};memory.write(GuestAddress{a},b);return a;};
    const auto drop=[&](std::uint64_t& a){if(a){(void)free_heap(memory,a,state);a=0;}};
    // 連結記憶體（呼叫端以 WSDFreeLinkedMemory 釋放；本體不清為零，配置後逐欄寫入）。
    const auto linked=[&](std::uint64_t parent,std::uint64_t size)->std::uint64_t{
        const auto a=nested_service(state,memory,"wsdapi.dll","WSDAllocateLinkedMemory",{parent,size})&mask;if(!a)throw Failure{e_outofmemory};
        memory.write(GuestAddress{a},Bytes(static_cast<std::size_t>(size),0));return a;};
    const auto free_linked=[&](std::uint64_t block){if(block)(void)nested_service(state,memory,"wsdapi.dll","WSDFreeLinkedMemory",{block});};
    const auto linked_text=[&](std::uint64_t parent,std::u16string_view text){
        const auto b=terminated(text);const auto a=linked(parent,b.size());memory.write(GuestAddress{a},b);return a;};
    // 先配置根區塊再填內容；填入失敗時連同已掛上的子區塊一起釋放。
    const auto build=[&](std::uint64_t root,const auto& fill)->std::uint64_t{try{fill(root);}catch(...){free_linked(root);throw;}return root;};
    // 同一家族共用的方法表（依描述元順序）。
    const auto vtable=[&](std::string_view kind)->std::uint64_t{
        if(const auto found=s.vtables.find(std::string(kind));found!=s.vtables.end())return found->second;
        std::vector<std::string_view> methods;for(const auto& row:wsdapi_service_descriptors())if(row.family==kind)methods.push_back(row.symbol);
        const auto table=runtime_allocate(memory,Bytes(methods.size()*unit,0));if(!table)return 0;
        for(std::size_t i=0;i<methods.size();++i)store(table+i*unit,resolve(kind,methods[i]).value);
        s.vtables.emplace(std::string(kind),table);return table;};
    const auto guest_method=[&](std::uint64_t object,unsigned slot){return load(load(object)+slot*unit);};
    // 內建命名空間的常駐結構：WSDXML_NAMESPACE｛Uri, PreferredPrefix, Names, NamesCount, Encoding｝與 WSDXML_NAME 陣列｛Space, LocalName｝。
    const auto builtins=[&]{
        if(!s.builtin_spaces.empty())return;
        const auto resident=[&](std::u16string_view text){const auto a=runtime_allocate(memory,terminated(text));if(!a)throw Failure{e_outofmemory};return a;};
        const auto& table=builtin_table();std::vector<std::uint64_t> spaces;
        for(std::size_t i=0;i<table.size();++i){
            const auto& entry=table[i];
            const auto ns=runtime_allocate(memory,Bytes(static_cast<std::size_t>(space_size),0));
            const auto names=runtime_allocate(memory,Bytes(static_cast<std::size_t>(entry.names.size()*name_size),0));
            if(!ns || !names)throw Failure{e_outofmemory};
            put(ns,0,resident(entry.uri));put(ns,1,resident(entry.prefix));put(ns,2,names);
            store16(ns+3ULL*unit,entry.names.size());store16(ns+3ULL*unit+2,i);
            for(std::size_t j=0;j<entry.names.size();++j){put(names+j*name_size,0,ns);put(names+j*name_size,1,resident(entry.names[j]));}
            spaces.push_back(ns);
        }
        s.builtin_spaces=std::move(spaces);};
    // 內建名稱的常駐 WSDXML_NAME 位址（找不到為 0）。
    const auto builtin_name=[&](std::u16string_view uri,std::u16string_view local)->std::uint64_t{
        builtins();const auto& table=builtin_table();
        for(std::size_t i=0;i<table.size();++i){
            if(table[i].uri!=uri)continue;
            for(std::size_t j=0;j<table[i].names.size();++j)if(table[i].names[j]==local)return field(s.builtin_spaces[i],2)+j*name_size;
        }
        return 0;};
    // 連結記憶體的 WSDXML_NAMESPACE／WSDXML_NAME 複本（複本不帶 Names 陣列）。
    const auto copy_space=[&](std::uint64_t parent,const Space& space)->std::uint64_t{
        return build(linked(parent,space_size),[&](std::uint64_t ns){
            put(ns,0,linked_text(ns,space.uri));if(!space.prefix.empty())put(ns,1,linked_text(ns,space.prefix));
            store16(ns+3ULL*unit+2,space.encoding);});};
    const auto copy_name=[&](std::uint64_t parent,const Space& space,std::u16string_view local)->std::uint64_t{
        return build(linked(parent,name_size),[&](std::uint64_t n){put(n,0,copy_space(n,space));put(n,1,linked_text(n,local));});};
    // XML 內容：新內容先含內建命名空間。
    const auto builtin_spaces_model=[&]{
        std::vector<Space> out;const auto& table=builtin_table();
        for(std::size_t i=0;i<table.size();++i){
            Space space{std::u16string(table[i].uri),std::u16string(table[i].prefix),{},static_cast<std::uint16_t>(i),-2};
            for(const auto n:table[i].names)space.names.emplace_back(n);
            out.push_back(std::move(space));
        }
        return out;};
    const auto find_space=[](std::vector<Space>& spaces,std::u16string_view uri)->Space*{
        for(auto& space:spaces)if(space.uri==uri)return &space;return nullptr;};
    const auto prefix_used=[](const std::vector<Space>& spaces,std::u16string_view prefix){
        return std::any_of(spaces.begin(),spaces.end(),[&](const Space& space){return space.prefix==prefix;});};
    const auto generated_prefix=[&](WsdapiState::Object& o){
        for(;;){auto prefix=u"un"+number(o.next_prefix++);if(!prefix_used(o.spaces,prefix))return prefix;}};
    // AddNamespace／AddNameToNamespace 自建命名空間的 Encoding：從內建命名空間之後單調遞增，略過已使用的值
    // （SetNamespaces 登錄的命名空間保留產生程式碼給的 WSDXML_NAMESPACE_ENCODING(索引, 層)）。
    const auto next_encoding=[](WsdapiState::Object& o){
        for(unsigned guard=0;guard<0x10000U;++guard){
            const auto value=o.next_encoding++;
            if(std::none_of(o.spaces.begin(),o.spaces.end(),[&](const Space& space){return space.encoding==value;}))return value;
        }
        throw Failure{e_outofmemory};};
    const auto choose_prefix=[&](WsdapiState::Object& o,std::u16string_view suggested)->std::u16string{
        if(!suggested.empty() && !prefix_used(o.spaces,suggested))return std::u16string(suggested);return generated_prefix(o);};
    // 位址字串
    const auto udp_text=[&](const WsdapiState::Object& o,bool safe)->std::optional<std::u16string>{
        if(!o.address)return std::nullopt;auto copy=*o.address;set_port(copy,o.port);
        const auto text=socket_detail::address_text(copy,!safe);if(!text)return std::nullopt;return widen(*text);};
    const auto http_host=[&](const WsdapiState::Object& o,bool safe){
        auto host=o.host;if(o.ipv6 && safe)if(const auto percent=host.find(u'%');percent!=std::u16string::npos)host.resize(percent);return host;};
    const auto http_text=[&](const WsdapiState::Object& o,bool safe)->std::optional<std::u16string>{
        if(o.host.empty())return std::nullopt;auto host=http_host(o,safe);
        if(o.port){if(o.ipv6)host=u"["+host+u"]";host+=u":"+number(o.port);}
        return host;};
    const auto http_url=[&](const WsdapiState::Object& o,bool safe)->std::optional<std::u16string>{
        if(o.host.empty())return std::nullopt;auto host=http_host(o,safe);if(o.ipv6)host=u"["+host+u"]";
        std::u16string url=o.secure?u"https://":u"http://";url+=host;if(o.port)url+=u":"+number(o.port);url+=o.path;return url;};
    const auto apply_udp=[&](WsdapiState::Object& o,std::u16string_view text)->bool{
        auto address=parse_ip(text);if(!address)return false;
        if(const auto port=port_of(*address))o.port=port;set_port(*address,0);o.address=*address;return true;};
    const auto apply_http=[&](WsdapiState::Object& o,std::u16string_view text)->bool{
        const auto target=parse_http(text);if(!target)return false;
        o.host=target->host;o.ipv6=target->ipv6;if(target->port)o.port=*target->port;
        if(target->secure)o.secure=*target->secure;if(target->path)o.path=target->path->empty()?u"/":*target->path;return true;};
    const auto supports=[](Kind kind,const Iid& iid){
        if(iid==iid_unknown)return true;
        switch(kind){
        case Kind::UdpAddress:return iid==iid_address || iid==iid_transport_address || iid==iid_udp_address;
        case Kind::HttpAddress:return iid==iid_address || iid==iid_transport_address || iid==iid_http_address;
        case Kind::UdpParameters:return iid==iid_message_parameters || iid==iid_udp_parameters;
        case Kind::HttpParameters:return iid==iid_message_parameters || iid==iid_http_parameters;
        case Kind::Context:return iid==iid_xml_context;
        case Kind::Attachment:return iid==iid_attachment || iid==iid_outbound_attachment;
        }
        return false;};

    try{
        if(family=="wsdapi.dll"){
            static const std::map<std::string_view,std::pair<std::string_view,Kind>> creators{
                {"WSDCreateUdpAddress",{"internal-wsd-udp-address",Kind::UdpAddress}},{"WSDCreateHttpAddress",{"internal-wsd-http-address",Kind::HttpAddress}},
                {"WSDCreateUdpMessageParameters",{"internal-wsd-udp-parameters",Kind::UdpParameters}},
                {"WSDCreateHttpMessageParameters",{"internal-wsd-http-parameters",Kind::HttpParameters}},
                {"WSDXMLCreateContext",{"internal-wsd-xml-context",Kind::Context}},
                {"WSDCreateOutboundAttachment",{"internal-wsd-outbound-attachment",Kind::Attachment}},
            };
            if(const auto creator=creators.find(name);creator!=creators.end()){
                // 官方文件：WSDCreateHttpMessageParameters 的輸出指標為 NULL 時回 E_INVALIDARG，其餘回 E_POINTER。
                if(!arg(0))return done(name=="WSDCreateHttpMessageParameters"?e_invalidarg:e_pointer);
                output(arg(0),unit);store(arg(0),0);
                const auto table=vtable(creator->second.first);if(!table)return done(e_outofmemory);
                const auto object=allocate_heap(memory,unit);if(!object)return done(e_outofmemory);
                store(object,table);WsdapiState::Object o;o.kind=creator->second.second;
                if(o.kind==Kind::Context){o.spaces=builtin_spaces_model();o.next_encoding=static_cast<std::uint16_t>(o.spaces.size());}
                s.objects.emplace(object,std::move(o));store(arg(0),object);return done(0);
            }
            if(name=="WSDXMLGetNameFromBuiltinNamespace"){
                // (pszNamespace, pszName, ppName)：傳回常駐結構，呼叫端不可釋放。
                if(!arg(0) || !arg(1))return done(e_invalidarg);
                const auto uri=read_text(arg(0)),local=read_text(arg(1));if(!uri || !local)return done(e_invalidarg);
                if(!arg(2))return done(e_pointer);output(arg(2),unit);store(arg(2),0);
                const auto found=builtin_name(*uri,*local);if(!found)return done(e_invalidarg);
                store(arg(2),found);return done(0);
            }
            if(name=="WSDGetConfigurationOption" || name=="WSDSetConfigurationOption"){
                // (dwOption, pVoid, cbBuffer)：目前唯一的選項是 DWORD 的 WSDAPI_OPTION_MAX_INBOUND_MESSAGE_SIZE。
                const bool set=name=="WSDSetConfigurationOption";
                if(u32(0)!=option_max_inbound)return done(e_invalidarg);
                if(!arg(1))return done(set?e_invalidarg:e_pointer);
                if(u32(2)!=4U)return done(e_invalidarg);
                if(!set){output(arg(1),4);store32(arg(1),s.max_inbound);return done(0);}
                const auto value=load32(arg(1));if(value<inbound_minimum || value>inbound_maximum)return done(e_invalidarg);
                s.max_inbound=value;return done(0);
            }
            if(name=="WSDGenerateFault" || name=="WSDGenerateFaultEx"){
                const bool ex=name=="WSDGenerateFaultEx";const auto out=arg(ex?4:5);
                struct NameInput {std::u16string uri,prefix,local;std::uint16_t encoding{};bool has_space{};std::uint64_t builtin{};};
                struct Reason {std::optional<std::u16string> lang;std::u16string text;};
                NameInput code,sub;bool has_sub=false;std::vector<Reason> reasons;std::optional<std::u16string> detail;
                // 輸入全部讀完並檢查後才配置結構。
                const auto read_name=[&](std::uint64_t p)->std::optional<NameInput>{
                    NameInput n;const auto local=field(p,1);if(!local)return std::nullopt;const auto text=read_text(local);if(!text || text->empty())return std::nullopt;n.local=*text;
                    if(const auto ns=field(p,0)){
                        const auto uri=field(ns,0);if(!uri)return std::nullopt;const auto uri_text=read_text(uri);if(!uri_text)return std::nullopt;
                        n.uri=*uri_text;n.has_space=true;n.encoding=static_cast<std::uint16_t>(memory.load(GuestAddress{ns+3ULL*unit+2},16));
                        if(const auto prefix=field(ns,1)){const auto prefix_text=read_text(prefix);if(!prefix_text)return std::nullopt;n.prefix=*prefix_text;}
                    }
                    return n;};
                if(!ex){
                    // (pszCode, pszSubCode, pszReason, pszDetail, pContext, ppFault)
                    if(!arg(0) || !arg(2) || !arg(4))return done(e_invalidarg);
                    if(!out)return done(e_pointer);output(out,unit);store(out,0);
                    const auto code_text=read_text(arg(0)),reason=read_text(arg(2));if(!code_text || !reason || !fault_code(*code_text))return done(e_invalidarg);
                    code.uri=std::u16string(soap_uri);code.local=*code_text;code.has_space=true;code.builtin=builtin_name(soap_uri,code.local);
                    reasons.push_back({std::u16string(u"en-US"),*reason});
                    if(arg(3)){const auto text=read_text(arg(3));if(!text)return done(e_invalidarg);detail=*text;}
                    if(arg(1)){
                        const auto text=read_text(arg(1));if(!text || text->empty())return done(e_invalidarg);
                        // 子代碼的命名空間：本引擎的 XML 內容依前綴或名稱尋找；其他實作的內容只查內建命名空間。
                        const auto context=s.objects.find(arg(4));
                        auto* spaces=context!=s.objects.end() && context->second.kind==Kind::Context?&context->second.spaces:nullptr;
                        const auto builtin_model=spaces?std::vector<Space>{}:builtin_spaces_model();
                        const auto& candidates=spaces?*spaces:builtin_model;
                        const Space* chosen=nullptr;std::u16string local=*text;
                        if(const auto colon=text->find(u':');colon!=std::u16string::npos){
                            const auto prefix=text->substr(0,colon);local=text->substr(colon+1);if(local.empty())return done(e_invalidarg);
                            for(const auto& space:candidates)if(space.prefix==prefix){chosen=&space;break;}
                        }else{
                            for(const auto& space:candidates)if(space.layer==-2 && std::find(space.names.begin(),space.names.end(),local)!=space.names.end()){chosen=&space;break;}
                            if(!chosen)for(const auto& space:candidates)if(std::find(space.names.begin(),space.names.end(),local)!=space.names.end()){chosen=&space;break;}
                        }
                        if(!chosen)return done(e_invalidarg);
                        sub={chosen->uri,chosen->prefix,local,chosen->encoding,true,0};
                        if(chosen->layer==-2)sub.builtin=builtin_name(chosen->uri,local);
                        // 本引擎的內容：名稱加入該命名空間（與 AddNameToNamespace 相同）。
                        if(spaces){if(auto* target=find_space(*spaces,chosen->uri);target && std::find(target->names.begin(),target->names.end(),local)==target->names.end())target->names.push_back(local);}
                        has_sub=true;
                    }
                }else{
                    // (pCode, pSubCode, pReasons, pszDetail, ppFault)
                    if(!arg(0) || !arg(2))return done(e_invalidarg);
                    if(!out)return done(e_pointer);output(out,unit);store(out,0);
                    // 代碼照呼叫端給的名稱複製；SOAP 1.2 命名空間的標準代碼直接指向內建名稱。
                    const auto code_in=read_name(arg(0));if(!code_in)return done(e_invalidarg);
                    code=*code_in;if(code.has_space && code.uri==soap_uri)code.builtin=builtin_name(soap_uri,code.local);
                    if(arg(1)){const auto sub_in=read_name(arg(1));if(!sub_in)return done(e_invalidarg);sub=*sub_in;has_sub=true;}
                    std::uint64_t item=arg(2);
                    for(unsigned count=0;item;++count){
                        if(count>=256)return done(e_invalidarg);
                        const auto element=field(item,1);if(!element)return done(e_invalidarg);
                        Reason reason;const auto text_at=field(element,1);if(!text_at)return done(e_invalidarg);
                        const auto text=read_text(text_at);if(!text)return done(e_invalidarg);reason.text=*text;
                        if(const auto lang=field(element,0)){const auto lang_text=read_text(lang);if(!lang_text)return done(e_invalidarg);reason.lang=*lang_text;}
                        reasons.push_back(std::move(reason));item=field(item,0);
                    }
                    if(arg(3)){const auto text=read_text(arg(3));if(!text)return done(e_invalidarg);detail=*text;}
                }
                // WSD_SOAP_FAULT｛Code, Reason, Node, Role, Detail｝；CODE／SUBCODE｛Value, Subcode｝；REASON｛Text｝；
                // WSD_LOCALIZED_STRING_LIST｛Next, Element｝；WSD_LOCALIZED_STRING｛lang, String｝。
                const auto name_value=[&](std::uint64_t parent,const NameInput& n)->std::uint64_t{
                    if(n.builtin)return n.builtin;
                    if(!n.has_space)return build(linked(parent,name_size),[&](std::uint64_t v){put(v,1,linked_text(v,n.local));});
                    return copy_name(parent,Space{n.uri,n.prefix,{},n.encoding,-1},n.local);};
                const auto fault=build(linked(0,5ULL*unit),[&](std::uint64_t f){
                    const auto code_block=linked(f,2ULL*unit);put(code_block,0,name_value(f,code));put(f,0,code_block);
                    if(has_sub){const auto sub_block=linked(f,2ULL*unit);put(sub_block,0,name_value(f,sub));put(code_block,1,sub_block);}
                    const auto reason_block=linked(f,unit);put(f,1,reason_block);std::uint64_t previous=0;
                    for(const auto& reason:reasons){
                        const auto entry=linked(f,2ULL*unit),value=linked(f,2ULL*unit);
                        if(reason.lang)put(value,0,linked_text(f,*reason.lang));put(value,1,linked_text(f,reason.text));put(entry,1,value);
                        if(previous)put(previous,0,entry);else put(reason_block,0,entry);previous=entry;
                    }
                    if(detail){
                        // soap:Detail 元素（WSDXML_ELEMENT｛Node｛Type, Parent, Next｝, Name, FirstAttribute, FirstChild, PrefixMappings｝）與文字子節點。
                        const auto element=linked(f,7ULL*unit),node=linked(element,4ULL*unit);
                        put(element,3,builtin_name(soap_uri,u"Detail"));put(element,5,node);
                        store32(node,1);put(node,1,element);put(node,3,linked_text(node,*detail));put(f,4,element);
                    }});
                store(out,fault);return done(0);
            }
            return done(e_invalidarg);
        }

        // 物件方法（this 為 arg(0)）
        const auto found=s.objects.find(arg(0));
        if(found==s.objects.end())return done(name=="AddRef" || name=="Release"?0U:e_invalidarg);
        auto& o=found->second;
        if(name=="QueryInterface"){
            if(!arg(2))return done(e_pointer);output(arg(2),unit);store(arg(2),0);if(!arg(1))return done(e_invalidarg);
            Iid iid{};memory.read(GuestAddress{arg(1)},iid);if(!supports(o.kind,iid))return done(e_nointerface);
            ++o.references;store(arg(2),arg(0));return done(0);
        }
        if(name=="AddRef")return done(++o.references);
        if(name=="Release"){
            if(--o.references)return done(o.references);
            // 釋放持有的介面（客體 Release）與物件擁有的字串。
            std::vector<GuestCallback> callbacks;
            for(const auto held:{o.local,o.remote,o.context}){if(!held)continue;try{callbacks.push_back({guest_method(held,2),{held}});}catch(const MemoryFault&){}}
            for(auto* text:{&o.address_text[0],&o.address_text[1],&o.path_text,&o.inbound_text,&o.outbound_text,&o.id_text})drop(*text);
            s.objects.erase(found);(void)free_heap(memory,arg(0),state);
            if(callbacks.empty())return done(0);
            start_callbacks(state,memory,std::move(callbacks),Continuation::Return,0);return std::nullopt;
        }

        if(o.kind==Kind::UdpAddress || o.kind==Kind::HttpAddress){
            const bool udp=o.kind==Kind::UdpAddress;
            if(name=="Serialize"){
                // (pszBuffer, cchLength, fSafe)：cchLength 依官方文件以位元組計。
                if(!arg(1))return done(e_pointer);
                const auto text=udp?udp_text(o,u32(3)!=0):http_url(o,u32(3)!=0);if(!text)return done(e_abort);
                const auto b=terminated(*text);if(b.size()>u32(2))return done(e_abort);
                memory.write(GuestAddress{arg(1)},b);return done(0);
            }
            if(name=="Deserialize" || name=="SetTransportAddress"){
                if(!arg(1))return done(e_invalidarg);const auto text=read_text(arg(1));if(!text)return done(e_invalidarg);
                return done((udp?apply_udp(o,*text):apply_http(o,*text))?0U:e_invalidarg);
            }
            if(name=="GetPort"){if(!arg(1))return done(e_pointer);output(arg(1),2);store16(arg(1),o.port);return done(0);}
            if(name=="SetPort"){o.port=static_cast<std::uint16_t>(u32(1));return done(0);}
            if(name=="GetTransportAddress" || name=="GetTransportAddressEx"){
                // 字串屬於物件（不可釋放）；未設定位址時 S_FALSE。GetTransportAddress 等同 fSafe 為 FALSE。
                const bool ex=name=="GetTransportAddressEx";const auto out=arg(ex?2:1);const bool safe=ex && u32(1)!=0;
                if(!out)return done(e_pointer);output(out,unit);store(out,0);
                const auto text=udp?udp_text(o,safe):http_text(o,safe);if(!text)return done(s_false);
                const auto slot=safe?1U:0U;
                if(!o.address_text[slot] || o.address_cache[slot]!=*text){const auto fresh=heap_text(*text);drop(o.address_text[slot]);o.address_text[slot]=fresh;o.address_cache[slot]=*text;}
                store(out,o.address_text[slot]);return done(0);
            }
            if(udp){
                if(name=="SetSockaddr"){
                    if(!arg(1))return done(e_invalidarg);auto address=socket_detail::read_address(memory,arg(1),128);if(!address.size)return done(wsa_einval);
                    o.port=port_of(address);set_port(address,0);o.address=address;return done(0);
                }
                if(name=="GetSockaddr"){
                    if(!arg(1))return done(e_pointer);if(!o.address)return done(e_fail);
                    auto copy=*o.address;set_port(copy,o.port);auto b=socket_detail::address_bytes(reinterpret_cast<const sockaddr*>(&copy.storage));
                    b.resize(128,0);memory.write(GuestAddress{arg(1)},b);return done(0);
                }
                if(name=="SetExclusive"){o.exclusive=u32(1)!=0;return done(0);}
                if(name=="GetExclusive")return done(o.exclusive?0U:s_false);
                if(name=="SetMessageType"){if(u32(1)>1)return done(e_invalidarg);o.message_type=u32(1);return done(0);} // ONE_WAY 0、TWO_WAY 1
                if(name=="GetMessageType"){if(!arg(1))return done(e_pointer);output(arg(1),4);store32(arg(1),o.message_type);return done(0);}
                if(name=="SetTTL"){if(u32(1)>255)return done(e_invalidarg);o.ttl=u32(1);return done(0);}
                if(name=="GetTTL"){if(!arg(1))return done(e_pointer);output(arg(1),4);store32(arg(1),o.ttl);return done(0);}
                // 官方文件：別名保留給系統內部使用；本引擎只保存與傳回。
                if(name=="SetAlias"){if(!arg(1))return done(e_invalidarg);Iid alias{};memory.read(GuestAddress{arg(1)},alias);o.alias=alias;return done(0);}
                if(name=="GetAlias"){if(!arg(1))return done(e_pointer);memory.write(GuestAddress{arg(1)},o.alias);return done(0);}
            }else{
                if(name=="GetSecure")return done(o.secure?0U:s_false);
                if(name=="SetSecure"){o.secure=u32(1)!=0;return done(0);}
                if(name=="GetPath"){
                    if(!arg(1))return done(e_pointer);output(arg(1),unit);
                    if(!o.path_text || o.path_cache!=o.path){const auto fresh=heap_text(o.path);drop(o.path_text);o.path_text=fresh;o.path_cache=o.path;}
                    store(arg(1),o.path_text);return done(0);
                }
                if(name=="SetPath"){
                    // 路徑只接受可見的 ASCII 字元；沒有開頭的 / 時補上。
                    if(!arg(1))return done(e_invalidarg);const auto text=read_text(arg(1));if(!text)return done(e_invalidarg);
                    if(!text->empty() && !ascii(*text))return done(e_invalidarg);
                    o.path=text->empty() || text->front()!=u'/'?u"/"+*text:*text;return done(0);
                }
            }
            return done(e_notimpl);
        }

        if(o.kind==Kind::UdpParameters || o.kind==Kind::HttpParameters){
            if(name=="GetLocalAddress" || name=="GetRemoteAddress" || name=="GetContext"){
                // 傳回持有的介面並 AddRef（呼叫端釋放）。未設定：位址回 E_ABORT，HTTP 內容物件回 E_FAIL。
                const bool context=name=="GetContext";
                if(!arg(1))return done(context?e_invalidarg:e_pointer);output(arg(1),unit);store(arg(1),0);
                const auto held=name=="GetLocalAddress"?o.local:name=="GetRemoteAddress"?o.remote:o.context;
                if(!held)return done(context?e_fail:e_abort);
                std::vector<GuestCallback> callbacks;callbacks.push_back({guest_method(held,1),{held}});
                store(arg(1),held);start_callbacks(state,memory,std::move(callbacks),Continuation::Return,0);return std::nullopt;
            }
            if(name=="SetLocalAddress" || name=="SetRemoteAddress" || name=="SetContext"){
                // 新介面先 AddRef 再釋放舊的；HTTP 內容物件可設為 NULL。
                const bool context=name=="SetContext";if(!arg(1) && !context)return done(e_pointer);
                auto& slot=name=="SetLocalAddress"?o.local:name=="SetRemoteAddress"?o.remote:o.context;
                std::vector<GuestCallback> callbacks;
                if(arg(1))callbacks.push_back({guest_method(arg(1),1),{arg(1)}});
                if(slot)callbacks.push_back({guest_method(slot,2),{slot}});
                slot=arg(1);if(callbacks.empty())return done(0);
                start_callbacks(state,memory,std::move(callbacks),Continuation::Return,0);return std::nullopt;
            }
            if(name=="GetLowerParameters"){if(arg(1)){output(arg(1),unit);store(arg(1),0);}return done(e_notimpl);}
            if(o.kind==Kind::UdpParameters){
                if(name=="SetRetransmitParams"){
                    // WSDUdpRetransmitParams｛ulSendDelay, ulRepeat, ulRepeatMinDelay, ulRepeatMaxDelay, ulRepeatUpperDelay｝：
                    // 延遲都不可為 INFINITE，ulRepeat 為 1～256，MinDelay ≤ MaxDelay ≤ UpperDelay。
                    if(!arg(1))return done(e_invalidarg);std::array<std::uint32_t,5> p{};for(unsigned i=0;i<5;++i)p[i]=load32(arg(1)+4ULL*i);
                    constexpr std::uint32_t infinite=0xffffffffU;
                    if(p[0]==infinite || p[2]==infinite || p[3]==infinite || p[4]==infinite || p[1]<1 || p[1]>256 || p[2]>p[3] || p[3]>p[4])return done(e_invalidarg);
                    o.retransmit=p;return done(0);
                }
                if(name=="GetRetransmitParams"){
                    if(!arg(1))return done(e_pointer);output(arg(1),20);for(unsigned i=0;i<5;++i)store32(arg(1)+4ULL*i,o.retransmit[i]);return done(0);
                }
            }else{
                if(name=="SetInboundHttpHeaders" || name=="SetOutboundHttpHeaders" || name=="SetID"){
                    // 標頭可設為 NULL（清除）；ID 不可為 NULL。超過 8192 字元為 E_INVALIDARG。
                    const bool id=name=="SetID";if(!arg(1) && id)return done(e_invalidarg);
                    std::optional<std::u16string> value;if(arg(1)){value=read_text(arg(1));if(!value)return done(e_invalidarg);}
                    auto& target=id?o.id:name=="SetInboundHttpHeaders"?o.inbound:o.outbound;
                    auto& text=id?o.id_text:name=="SetInboundHttpHeaders"?o.inbound_text:o.outbound_text;
                    drop(text);target=std::move(value);return done(0);
                }
                if(name=="GetInboundHttpHeaders" || name=="GetOutboundHttpHeaders" || name=="GetID"){
                    if(!arg(1))return done(e_invalidarg);output(arg(1),unit);store(arg(1),0);
                    const bool id=name=="GetID";const auto& value=id?o.id:name=="GetInboundHttpHeaders"?o.inbound:o.outbound;
                    auto& text=id?o.id_text:name=="GetInboundHttpHeaders"?o.inbound_text:o.outbound_text;
                    if(!value)return done(e_fail);if(!text)text=heap_text(*value);store(arg(1),text);return done(0);
                }
                if(name=="Clear"){drop(o.inbound_text);drop(o.outbound_text);o.inbound.reset();o.outbound.reset();return done(0);}
            }
            return done(e_notimpl);
        }

        if(o.kind==Kind::Context){
            if(name=="AddNamespace" || name=="AddNameToNamespace"){
                // AddNamespace(pszUri, pszSuggestedPrefix, ppNamespace)／AddNameToNamespace(pszUri, pszName, ppName)；輸出指標可省略。
                if(!arg(1) || !arg(2))return done(e_invalidarg);
                const auto uri=read_text(arg(1)),second=read_text(arg(2));if(!uri || !second)return done(e_invalidarg);
                const bool add_name=name=="AddNameToNamespace";if(add_name && second->empty())return done(e_invalidarg);
                if(arg(3)){output(arg(3),unit);store(arg(3),0);}
                auto* space=find_space(o.spaces,*uri);
                if(!space){
                    auto prefix=choose_prefix(o,add_name?std::u16string_view{}:std::u16string_view{*second});const auto encoding=next_encoding(o);
                    o.spaces.push_back(Space{*uri,std::move(prefix),{},encoding,-1});
                    space=&o.spaces.back();
                }
                else if(space->prefix.empty())space->prefix=choose_prefix(o,add_name?std::u16string_view{}:std::u16string_view{*second});
                if(add_name && std::find(space->names.begin(),space->names.end(),*second)==space->names.end())space->names.push_back(*second);
                if(arg(3))store(arg(3),add_name?copy_name(0,*space,*second):copy_space(0,*space));
                return done(0);
            }
            if(name=="SetNamespaces"){
                // (pNamespaces, wNamespacesCount, bLayerNumber)：pNamespaces 是 WSDXML_NAMESPACE 指標陣列。輸入讀完並檢查後才修改內容。
                const auto count=u32(2)&0xffffU,layer=u32(3)&0xffU;if(!arg(1) || layer>=context_layers)return done(e_invalidarg);
                std::vector<Space> incoming;std::vector<std::uint64_t> pointers;
                for(std::uint32_t i=0;i<count;++i){
                    const auto ns=load(arg(1)+i*unit);if(!ns)return done(e_invalidarg);
                    pointers.push_back(ns);
                    const auto uri_at=field(ns,0);if(!uri_at)return done(e_invalidarg);const auto uri=read_text(uri_at);if(!uri || uri->empty())return done(e_invalidarg);
                    Space space{*uri,{},{},static_cast<std::uint16_t>(memory.load(GuestAddress{ns+3ULL*unit+2},16)),static_cast<int>(layer)};
                    if(const auto prefix_at=field(ns,1)){const auto prefix=read_text(prefix_at);if(!prefix)return done(e_invalidarg);space.prefix=*prefix;}
                    const auto names=field(ns,2);const auto name_count=static_cast<std::uint32_t>(memory.load(GuestAddress{ns+3ULL*unit},16));
                    if(name_count && !names)return done(e_invalidarg);
                    for(std::uint32_t j=0;j<name_count;++j){
                        const auto local_at=field(names+j*name_size,1);if(!local_at)return done(e_invalidarg);
                        const auto local=read_text(local_at);if(!local || local->empty())return done(e_invalidarg);
                        if(std::find(space.names.begin(),space.names.end(),*local)==space.names.end())space.names.push_back(*local);
                    }
                    incoming.push_back(std::move(space));
                }
                const auto layer_value=static_cast<int>(layer);
                o.spaces.erase(std::remove_if(o.spaces.begin(),o.spaces.end(),[&](const Space& space){return space.layer==layer_value;}),o.spaces.end());
                o.namespace_tables[layer]=std::move(pointers); // 型別表的名稱編碼以此陣列的索引解析（裝置主機／代理）
                for(auto& space:incoming){
                    if(auto* existing=find_space(o.spaces,space.uri)){
                        for(const auto& n:space.names)if(std::find(existing->names.begin(),existing->names.end(),n)==existing->names.end())existing->names.push_back(n);
                        if(existing->prefix.empty())existing->prefix=choose_prefix(o,space.prefix);
                        continue;
                    }
                    space.prefix=choose_prefix(o,space.prefix);o.spaces.push_back(std::move(space)); // Encoding 沿用客體結構
                }
                return done(0);
            }
            if(name=="SetTypes"){
                // (pTypes, dwTypesCount, bLayerNumber)：WSDXML_TYPE 指標陣列（產生程式碼的常駐表），保存供序列化使用。
                const auto count=u32(2),layer=u32(3)&0xffU;if(!arg(1) || layer>=context_layers || count>65536U)return done(e_invalidarg);
                std::vector<std::uint64_t> types;
                for(std::uint32_t i=0;i<count;++i){const auto type=load(arg(1)+i*unit);if(!type)return done(e_invalidarg);types.push_back(type);}
                o.types[layer]=std::move(types);return done(0);
            }
            return done(e_notimpl);
        }

        if(o.kind==Kind::Attachment){
            if(name=="Write"){
                // (pBuffer, dwBytesToWrite, pdwNumberOfBytesWritten)
                if(!arg(3))return done(e_pointer);output(arg(3),4);store32(arg(3),0);if(!arg(1))return done(e_invalidarg);
                if(o.stream==Stream::Closed || o.stream==Stream::Aborted)return done(invalid_operation);
                // 超過傳送緩衝上限回 STG_S_BLOCK；這次 Write 已開啟附件串流，之後可以 Abort（或 Close）。
                const auto count=u32(2);if(o.data.size()+count>attachment_limit){if(o.stream==Stream::Idle)o.stream=Stream::Writing;return done(stg_s_block);}
                Bytes piece(count);if(count)memory.read(GuestAddress{arg(1)},piece);
                o.data.insert(o.data.end(),piece.begin(),piece.end());o.stream=Stream::Writing;store32(arg(3),count);return done(0);
            }
            if(name=="Close"){
                if(o.stream==Stream::Writing){o.stream=Stream::Closed;return done(0);}
                return done(o.stream==Stream::Closed?0U:invalid_operation);
            }
            if(name=="Abort"){
                if(o.stream!=Stream::Writing)return done(invalid_operation);
                o.stream=Stream::Aborted;o.data.clear();o.data.shrink_to_fit();return done(0);
            }
            return done(e_notimpl);
        }
        return done(e_notimpl);
    }catch(const Failure& f){return done(f.code);}
    catch(const MemoryFault&){return done(e_invalidarg);}
    catch(const std::bad_alloc&){return done(e_outofmemory);}
    catch(const std::invalid_argument&){return done(e_invalidarg);}
    catch(const std::out_of_range&){return done(e_invalidarg);}
}
WsdContextTables WindowsServices::wsdapi_context_tables(std::uint64_t context) const{
    WsdContextTables out;
    for(const auto& entry:builtin_table()){
        WsdContextTables::Space space{std::u16string(entry.uri),std::u16string(entry.prefix),{}};
        for(const auto n:entry.names)space.names.emplace_back(n);
        out.builtin.push_back(std::move(space));
    }
    if(!wsdapi_)return out;
    const auto found=wsdapi_->objects.find(context);
    if(found==wsdapi_->objects.end() || found->second.kind!=WsdapiState::Kind::Context){out.spaces=out.builtin;return out;}
    const auto& o=found->second;
    for(unsigned layer=0;layer<context_layers;++layer){out.namespaces[layer]=o.namespace_tables[layer];out.types[layer]=o.types[layer];}
    for(const auto& space:o.spaces)out.spaces.push_back({space.uri,space.prefix,space.names});
    return out;
}
}
