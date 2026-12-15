// wsdapi.dll 的 WS-Discovery：WSDCreateDiscoveryPublisher／WSDCreateDiscoveryPublisher2、WSDCreateDiscoveryProvider／
// WSDCreateDiscoveryProvider2 與其介面（IWSDiscoveryPublisher、IWSDiscoveryProvider、IWSDiscoveredService）。
//
// 設計：
// - 協定為 WS-Discovery 2005/04（SOAP 1.2、WS-Addressing 2004/08）。收到 WS-Discovery 1.1（2009/01、WS-Addressing 2005/08）的
//   訊息也接受，回覆（ProbeMatches／ResolveMatches）沿用請求的版本；主動送出的 Hello／Bye／Probe／Resolve 一律用 2005/04。
// - 傳輸經客體的 ws2_32 匯出：UDP 多播 239.255.255.250／FF02::C 連接埠 3702，TTL 1。每則 UDP 訊息依 SOAP-over-UDP 在 50～250
//   毫秒的隨機延遲後重送一次；接收端以 MessageID（最近 128 筆）去除重複。訊息上限為 WSDAPI_OPTION_MAX_INBOUND_MESSAGE_SIZE。
// - 位址族：SetAddressFamily 未設定時同時使用 IPv4 與 IPv6；某一族無法建立 socket 時只用另一族，兩者都失敗才回錯誤。
// - 發布者在第一個通知接收器登錄時開始接聽 3702（加入多播群組），最後一個接收器取消時停止。Probe／Resolve 交給所有接收器的
//   ProbeHandler／ResolveHandler：WSD_SOAP_MESSAGE 以連結記憶體配置、回呼返回後釋放（BodyType 為 NULL；From、FaultTo、
//   RelatesTo 的 RelationshipType 填入標頭欄位，1.1 的 RelationshipType URI 以最後一個「/」或「#」切成名稱），訊息參數為
//   IWSDUdpMessageParameters（遠端位址為來源、本機位址為接收的 socket）。MatchProbe 依型別（探測的型別全部包含）與範圍比對規則
//   決定是否回覆；不符合時回 S_OK、不送訊息。回覆以單播送往訊息參數的遠端位址（不依 ReplyTo）。
// - 範圍比對：rfc2396／rfc3986（scheme、authority 不分大小寫，路徑區段為前綴；區段先做百分比解碼，含「.」「..」不符合）、
//   uuid（不分大小寫）、ldap（RDN 由根起為前綴、不分大小寫）、strcmp0、none（1.1：服務沒有範圍時符合）。RegisterScopeMatchingRule
//   登錄的規則優先（GetScopeRule 與 MatchBy 相同時改用 MatchScopes）。未知的規則不符合；MatchBy 為 NULL 時視為 rfc2396。
// - 提供者在 Attach 時開始：每個位址族一個多播接聽 socket（3702，收 Hello／Bye）與一個送出 socket（臨時連接埠，送 Probe／Resolve
//   並收 ProbeMatches／ResolveMatches）。SearchByType／SearchById 的時限 10 秒，SearchById 收到 ResolveMatches 即完成；時限到時
//   有結果回 SearchComplete，否則 SearchFailed(S_FALSE)。SearchByAddress：http／https 以 WinHTTP 送 directed Probe（另一條客體
//   執行緒，時限 21 秒，傳輸錯誤回 SearchFailed(hr)），soap.udp 以單播送 Probe（只接受 IP 位址，預設連接埠 3702）。
//   Hello 交給 Add、Bye 交給 Remove。
// - 執行緒：每次開始建立一條接收執行緒（CreateThread，進入點 internal-wsd-discovery-thread Run），以 select 每 250 毫秒檢查
//   停止、重送與搜尋時限；回呼都在這條執行緒（directed Probe 在自己的執行緒）。停止（取消最後一個接收器、Detach、最終 Release）
//   會等接收執行緒結束與其他執行緒上的回呼返回（在回呼中呼叫時不等自己，也不等同樣正在停止中等候的執行緒）；socket 由接收
//   執行緒結束時關閉。自訂範圍規則在比對期間持有參考。
// - IWSDiscoveredService 的輸出結構與字串以連結記憶體配置、屬於物件，物件最終 Release 時釋放；Any／延伸標頭轉成 WSDXML 元素樹。
//   本機傳輸位址為接收 socket 的位址，未指定位址（0.0.0.0、::）或來自 HTTP 時為 NULL；GetLocalInterfaceGUID 為全零。
// - 未支援：簽章訊息（WSD_CONFIG_PARAM 7／8，WSDCreate*2 回 E_NOTIMPL）、以 WS-Discovery 1.1 主動送出、Discovery Proxy、
//   AppSequence 順序檢查。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "service_callback_task.hpp"
#include "webservices_codec.hpp"
#include <arpa/inet.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <cstring>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace x64arm {
namespace {
using Bytes=std::vector<std::uint8_t>;
using Iid=std::array<std::uint8_t,16>;
template<class T> using Task=service_callback::Task<T>;
constexpr std::uint32_t e_invalidarg=0x80070057U,e_pointer=0x80004003U,e_outofmemory=0x8007000EU,e_fail=0x80004005U,e_abort=0x80004004U,
    e_notimpl=0x80004001U,e_nointerface=0x80004002U,s_false=1U,no_callback_active=0x80070266U,stg_invalid_function=0x80030001U,
    socket_not_supported=0x8007273CU;
constexpr std::size_t text_limit=8192,long_text_limit=1U<<20,element_limit=4096,list_limit=1024,seen_limit=128;
constexpr unsigned depth_limit=32;
constexpr std::uint64_t value_limit=0xFFFFFFFFULL,match_timeout=10000,directed_timeout=21000,poll_interval=250;
constexpr std::uint16_t discovery_port=3702;
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
bool failed(std::uint32_t hr){return (hr&0x80000000U)!=0;}
std::uint32_t win32(std::uint64_t code){return code?0x80070000U|static_cast<std::uint32_t>(code&0xFFFFU):e_fail;}
std::uint64_t now_ms(){
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

constexpr Iid guid(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){
    return {static_cast<std::uint8_t>(a),static_cast<std::uint8_t>(a>>8),static_cast<std::uint8_t>(a>>16),static_cast<std::uint8_t>(a>>24),
        static_cast<std::uint8_t>(b),static_cast<std::uint8_t>(b>>8),static_cast<std::uint8_t>(c),static_cast<std::uint8_t>(c>>8),
        d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7]};
}
constexpr Iid iid_unknown=guid(0,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Iid iid_publisher=guid(0xae01e1a8U,0x3ff9,0x4148,{0x81,0x16,0x05,0x7c,0xc6,0x16,0xfe,0x13});
constexpr Iid iid_provider=guid(0x8ffc8e55U,0xf0eb,0x480f,{0x88,0xb7,0xb4,0x35,0xdd,0x28,0x1d,0x45});
constexpr Iid iid_service=guid(0x4bad8a3bU,0xb374,0x4420,{0x96,0x32,0xaa,0xc9,0x45,0xb3,0x74,0xaa});
constexpr Iid iid_udp_address=guid(0x74d6124aU,0xa441,0x4f78,{0xa1,0xeb,0x97,0xa8,0xd1,0x99,0x68,0x93});

// ======== 版本與命名空間 ========
struct Version {std::string_view wsd,wsa,to,anonymous,default_rule;};
constexpr Version v2005{"http://schemas.xmlsoap.org/ws/2005/04/discovery","http://schemas.xmlsoap.org/ws/2004/08/addressing",
    "urn:schemas-xmlsoap-org:ws:2005:04:discovery","http://schemas.xmlsoap.org/ws/2004/08/addressing/role/anonymous",
    "http://schemas.xmlsoap.org/ws/2005/04/discovery/rfc2396"};
constexpr Version v2009{"http://docs.oasis-open.org/ws-dd/ns/discovery/2009/01","http://www.w3.org/2005/08/addressing",
    "urn:docs-oasis-open-org:ws-dd:ns:discovery:2009:01","http://www.w3.org/2005/08/addressing/anonymous",
    "http://docs.oasis-open.org/ws-dd/ns/discovery/2009/01/rfc3986"};
constexpr std::string_view soap_ns="http://www.w3.org/2003/05/soap-envelope";

// ======== 字串 ========
std::string to8(std::u16string_view text){return utf16_to_utf8_lossy(text);}
std::u16string to16(std::string_view text){return utf8_to_utf16_lossy(text);}
bool xml_space(char c){return c==' ' || c=='\t' || c=='\n' || c=='\r';}
std::string trim(std::string_view s){
    while(!s.empty() && xml_space(s.front()))s.remove_prefix(1);
    while(!s.empty() && xml_space(s.back()))s.remove_suffix(1);
    return std::string(s);
}
std::vector<std::string> tokens(std::string_view s){
    std::vector<std::string> out;std::size_t i=0;
    while(i<s.size()){
        while(i<s.size() && xml_space(s[i]))++i;
        const auto start=i;while(i<s.size() && !xml_space(s[i]))++i;
        if(i>start)out.emplace_back(s.substr(start,i-start));
    }
    return out;
}
std::string lower(std::string_view s){std::string out(s);for(auto& c:out)if(c>='A' && c<='Z')c=static_cast<char>(c-'A'+'a');return out;}
std::optional<std::uint64_t> decimal(std::string_view s){
    if(s.empty() || s.size()>20)return std::nullopt;
    std::uint64_t value=0;
    for(const char c:s){
        if(c<'0' || c>'9')return std::nullopt;
        const auto digit=static_cast<std::uint64_t>(c-'0');
        if(value>(~0ULL-digit)/10)return std::nullopt;
        value=value*10+digit;
    }
    return value;
}
// XML 跳脫；XML 1.0 不允許的控制字元為 E_INVALIDARG。
std::string escape(std::string_view s,bool attribute=false){
    std::string out;out.reserve(s.size());
    for(const char c:s){
        switch(c){
        case '&':out+="&amp;";break;
        case '<':out+="&lt;";break;
        case '>':out+="&gt;";break;
        case '"':out+=attribute?"&quot;":"\"";break;
        case '\r':out+="&#13;";break;
        case '\t':out+=attribute?"&#9;":"\t";break;
        case '\n':out+=attribute?"&#10;":"\n";break;
        default:
            if(static_cast<unsigned char>(c)<0x20)fail(e_invalidarg);
            out+=c;
        }
    }
    return out;
}
bool absolute_uri(std::string_view s){
    const auto colon=s.find(':');
    if(colon==std::string_view::npos || colon==0)return false;
    if(!((s[0]>='a' && s[0]<='z') || (s[0]>='A' && s[0]<='Z')))return false;
    for(std::size_t i=1;i<colon;++i){
        const char c=s[i];
        if(!((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='+' || c=='-' || c=='.'))return false;
    }
    return true;
}
std::string percent_decode(std::string_view text){
    std::string out;out.reserve(text.size());
    const auto hex=[](char ch)->int{return ch>='0' && ch<='9'?ch-'0':ch>='a' && ch<='f'?ch-'a'+10:ch>='A' && ch<='F'?ch-'A'+10:-1;};
    for(std::size_t i=0;i<text.size();++i){
        if(text[i]=='%' && i+2<text.size() && hex(text[i+1])>=0 && hex(text[i+2])>=0){out.push_back(static_cast<char>(hex(text[i+1])*16+hex(text[i+2])));i+=2;}
        else out.push_back(text[i]);
    }
    return out;
}

// ======== 收到的 XML（簡單 DOM） ========
struct XAttr {std::string ns,local,prefix,value;};
struct XNode {
    bool text{};
    std::string ns,local,prefix,value;               // 元素名稱；文字節點的內容在 value
    std::vector<XAttr> attrs;std::vector<XNode> kids;
    std::vector<std::pair<std::string,std::string>> scope; // 元素位置的命名空間宣告（前綴→命名空間，後宣告者優先）
};
std::optional<XNode> parse_xml(std::string_view bytes){
    try{
        wsxml::TextParser parser(wsxml::Limits{depth_limit,64,64,false},0,true,false);
        parser.feed(bytes);parser.finish();
        std::vector<XNode> stack;std::optional<XNode> root;std::size_t count=0;
        for(;;){
            auto n=parser.next();
            if(n.type==wsxml::node_eof)break;
            if(++count>4*element_limit)return std::nullopt;
            if(n.type==wsxml::node_element){
                XNode e;e.ns=n.ns.bytes;e.local=n.local.bytes;e.prefix=n.prefix.bytes;
                if(!stack.empty())e.scope=stack.back().scope;
                for(const auto& a:n.attributes){
                    if(a.xmlns){e.scope.emplace_back(a.prefix.bytes,a.ns.bytes);continue;}
                    e.attrs.push_back({a.ns.bytes,a.local.bytes,a.prefix.bytes,wsxml::text_string(a.value)});
                }
                stack.push_back(std::move(e));continue;
            }
            if(n.type==wsxml::node_end_element){
                if(stack.empty())return std::nullopt;
                auto e=std::move(stack.back());stack.pop_back();
                if(stack.empty()){if(root)return std::nullopt;root=std::move(e);}
                else stack.back().kids.push_back(std::move(e));
                continue;
            }
            if(n.type==wsxml::node_text && !stack.empty()){
                XNode t;t.text=true;t.value=wsxml::text_string(n.text);
                if(!stack.back().kids.empty() && stack.back().kids.back().text)stack.back().kids.back().value+=t.value;
                else stack.back().kids.push_back(std::move(t));
            }
        }
        return root;
    }catch(const wsxml::Failure&){return std::nullopt;}
}
std::string content(const XNode& e){std::string s;for(const auto& k:e.kids)if(k.text)s+=k.value;return s;}

struct QName {std::string ns,local,prefix;};
bool same(const QName& a,const QName& b){return a.ns==b.ns && a.local==b.local;}
// 以空白分隔的 QName 清單（前綴依元素位置的命名空間宣告解析；無法解析的項目略過）。
std::vector<QName> qnames(const XNode& e,std::string_view text){
    std::vector<QName> out;
    for(const auto& t:tokens(text)){
        const auto colon=t.find(':');
        QName q;q.local=colon==std::string::npos?t:t.substr(colon+1);q.prefix=colon==std::string::npos?std::string():t.substr(0,colon);
        if(!wsxml::ncname(q.local) || (!q.prefix.empty() && !wsxml::ncname(q.prefix)))continue;
        bool bound=false;
        for(auto it=e.scope.rbegin();it!=e.scope.rend();++it)if(it->first==q.prefix){q.ns=it->second;bound=true;break;}
        if(!bound && !q.prefix.empty())continue;
        out.push_back(std::move(q));
        if(out.size()>=list_limit)break;
    }
    return out;
}

// ======== 訊息模型 ========
struct Epr {std::string address;std::vector<XNode> properties,parameters,extra;std::optional<QName> port_type,service_name;};
struct Entry {
    Epr epr;bool has_epr{};
    std::vector<QName> types;std::vector<std::string> scopes,xaddrs;std::string match_by;bool has_scopes{};
    std::uint64_t metadata{};std::vector<XNode> any;
};
struct Message {
    const Version* version{};std::string action,id,relates_to,to;std::optional<Epr> reply_to,from,fault_to;
    std::optional<QName> relationship;            // RelatesTo 的 RelationshipType（缺少時為 NULL）
    bool sequence{};std::uint64_t instance{},number{};std::string sequence_id;
    std::vector<XNode> headers;XNode body;
};
Epr parse_epr(const XNode& e,const Version& v){
    Epr r;
    for(const auto& k:e.kids){
        if(k.text)continue;
        if(k.ns==v.wsa){
            if(k.local=="Address"){r.address=trim(content(k));continue;}
            if(k.local=="ReferenceProperties"){for(const auto& c:k.kids)if(!c.text)r.properties.push_back(c);continue;}
            if(k.local=="ReferenceParameters"){for(const auto& c:k.kids)if(!c.text)r.parameters.push_back(c);continue;}
            if(k.local=="PortType"){auto q=qnames(k,content(k));if(!q.empty())r.port_type=q.front();continue;}
            if(k.local=="ServiceName"){auto q=qnames(k,content(k));if(!q.empty())r.service_name=q.front();continue;}
        }
        r.extra.push_back(k);
    }
    return r;
}
Entry parse_entry(const XNode& e,const Version& v){
    Entry r;
    for(const auto& k:e.kids){
        if(k.text)continue;
        if(k.ns==v.wsa && k.local=="EndpointReference"){r.epr=parse_epr(k,v);r.has_epr=true;continue;}
        if(k.ns==v.wsd){
            if(k.local=="Types"){r.types=qnames(k,content(k));continue;}
            if(k.local=="Scopes"){
                r.scopes=tokens(content(k));r.has_scopes=true;
                for(const auto& a:k.attrs)if(a.ns.empty() && a.local=="MatchBy")r.match_by=trim(a.value);
                continue;
            }
            if(k.local=="XAddrs"){r.xaddrs=tokens(content(k));continue;}
            if(k.local=="MetadataVersion"){r.metadata=decimal(trim(content(k))).value_or(0);continue;}
        }
        r.any.push_back(k);
    }
    return r;
}
// SOAP 標頭的 WS-Addressing 欄位與 AppSequence（m.version 決定命名空間）；其他標頭留在 m.headers。
void header_fields(const XNode* header,Message& m){
    const auto& v=*m.version;
    if(header)for(const auto& h:header->kids){
        if(h.text)continue;
        if(h.ns==v.wsa && h.local=="Action")m.action=trim(content(h));
        else if(h.ns==v.wsa && h.local=="MessageID")m.id=trim(content(h));
        else if(h.ns==v.wsa && h.local=="RelatesTo"){
            m.relates_to=trim(content(h));
            // 2004/08 的 RelationshipType 是 QName；2005/08 是 URI，以最後一個「/」或「#」切成命名空間與本地名稱（自訂對應）。
            for(const auto& a:h.attrs){
                if(!a.ns.empty() || a.local!="RelationshipType")continue;
                const auto value=trim(a.value);
                if(&v==&v2005){auto q=qnames(h,value);if(!q.empty())m.relationship=q.front();}
                else if(const auto cut=value.find_last_of("/#");cut!=std::string::npos && cut+1<value.size() && wsxml::ncname(value.substr(cut+1)))
                    m.relationship=QName{value.substr(0,cut+1),value.substr(cut+1),{}};
            }
        }
        else if(h.ns==v.wsa && h.local=="To")m.to=trim(content(h));
        else if(h.ns==v.wsa && h.local=="ReplyTo")m.reply_to=parse_epr(h,v);
        else if(h.ns==v.wsa && h.local=="From")m.from=parse_epr(h,v);
        else if(h.ns==v.wsa && h.local=="FaultTo")m.fault_to=parse_epr(h,v);
        else if(h.ns==v.wsd && h.local=="AppSequence"){
            m.sequence=true;
            for(const auto& a:h.attrs){
                if(!a.ns.empty())continue;
                if(a.local=="InstanceId")m.instance=decimal(trim(a.value)).value_or(0);
                else if(a.local=="MessageNumber")m.number=decimal(trim(a.value)).value_or(0);
                else if(a.local=="SequenceId")m.sequence_id=trim(a.value);
            }
        }
        else m.headers.push_back(h);
    }
}
struct EnvelopeParts {std::optional<XNode> root;const XNode* header{};const XNode* body{};};
EnvelopeParts envelope_parts(std::string_view bytes){
    EnvelopeParts p;p.root=parse_xml(bytes);
    if(!p.root || p.root->ns!=soap_ns || p.root->local!="Envelope"){p.root.reset();return p;}
    for(const auto& k:p.root->kids){
        if(k.text || k.ns!=soap_ns)continue;
        if(k.local=="Header" && !p.header)p.header=&k;
        else if(k.local=="Body" && !p.body)p.body=&k;
    }
    return p;
}
std::optional<Message> parse_message(std::string_view bytes){
    const auto p=envelope_parts(bytes);
    if(!p.root || !p.body)return std::nullopt;
    const XNode* first=nullptr;for(const auto& k:p.body->kids)if(!k.text){first=&k;break;}
    if(!first)return std::nullopt;
    Message m;
    if(first->ns==v2005.wsd)m.version=&v2005;else if(first->ns==v2009.wsd)m.version=&v2009;else return std::nullopt;
    header_fields(p.header,m);
    m.body=*first;
    return m;
}
// DPWS 的 SOAP 訊息：WS-Addressing 版本由標頭判斷（2005/08 為 1.1，否則 2004/08）；本體可為空（body.local 為空字串）。
std::optional<Message> parse_soap(std::string_view bytes){
    const auto p=envelope_parts(bytes);
    if(!p.root || !p.body)return std::nullopt;
    Message m;m.version=&v2005;
    if(p.header)for(const auto& h:p.header->kids)if(!h.text && h.ns==v2009.wsa){m.version=&v2009;break;}
    header_fields(p.header,m);
    for(const auto& k:p.body->kids)if(!k.text){m.body=k;break;}
    return m;
}

// ======== 送出的訊息 ========
std::string types_xml(const std::vector<QName>& types){
    if(types.empty())return {};
    std::vector<std::string> spaces;std::string list;
    for(const auto& t:types){
        std::string token=t.local;
        if(!t.ns.empty()){
            auto it=std::find(spaces.begin(),spaces.end(),t.ns);
            if(it==spaces.end()){spaces.push_back(t.ns);it=std::prev(spaces.end());}
            token="i"+std::to_string(it-spaces.begin())+":"+t.local;
        }
        if(!list.empty())list+=' ';
        list+=token;
    }
    std::string declarations;
    for(std::size_t i=0;i<spaces.size();++i)declarations+=" xmlns:i"+std::to_string(i)+"=\""+escape(spaces[i],true)+"\"";
    return "<wsd:Types"+declarations+">"+list+"</wsd:Types>";
}
std::string list_xml(std::string_view element,const std::vector<std::string>& items,std::string_view match_by={}){
    std::string out="<wsd:"+std::string(element);
    if(!match_by.empty())out+=" MatchBy=\""+escape(match_by,true)+"\"";
    out+=">";
    for(std::size_t i=0;i<items.size();++i){if(i)out+=' ';out+=escape(items[i]);}
    return out+"</wsd:"+std::string(element)+">";
}
std::string epr_xml(std::string_view address,const std::string& parameters,const std::string& extra){
    std::string out="<wsa:EndpointReference><wsa:Address>"+escape(address)+"</wsa:Address>";
    if(!parameters.empty())out+="<wsa:ReferenceParameters>"+parameters+"</wsa:ReferenceParameters>";
    return out+extra+"</wsa:EndpointReference>";
}
struct Sequence {std::uint64_t instance{},number{};std::string id;};
std::string envelope(const Version& v,std::string_view to,std::string_view action,std::string_view id,std::string_view relates,
                     const std::optional<Sequence>& sequence,const std::string& headers,const std::string& body){
    std::string out="<?xml version=\"1.0\" encoding=\"utf-8\"?><soap:Envelope xmlns:soap=\""+std::string(soap_ns)+"\" xmlns:wsa=\""+
        std::string(v.wsa)+"\" xmlns:wsd=\""+std::string(v.wsd)+"\"><soap:Header><wsa:To>"+escape(to)+"</wsa:To><wsa:Action>"+
        escape(action)+"</wsa:Action><wsa:MessageID>"+escape(id)+"</wsa:MessageID>";
    if(!relates.empty())out+="<wsa:RelatesTo>"+escape(relates)+"</wsa:RelatesTo>";
    if(sequence){
        out+="<wsd:AppSequence InstanceId=\""+std::to_string(sequence->instance)+"\"";
        if(!sequence->id.empty())out+=" SequenceId=\""+escape(sequence->id,true)+"\"";
        out+=" MessageNumber=\""+std::to_string(sequence->number)+"\"/>";
    }
    return out+headers+"</soap:Header><soap:Body>"+body+"</soap:Body></soap:Envelope>";
}
std::string action_of(const Version& v,std::string_view name){return std::string(v.wsd)+"/"+std::string(name);}

// ======== 範圍比對 ========
struct UriParts {std::string scheme,authority;std::vector<std::string> segments;bool ok{};};
UriParts split_uri(std::string_view s){
    UriParts p;
    const auto colon=s.find(':');if(colon==std::string_view::npos || colon==0)return p;
    p.scheme=lower(s.substr(0,colon));auto rest=s.substr(colon+1);
    rest=rest.substr(0,rest.find_first_of("?#"));
    if(rest.substr(0,2)=="//"){
        const auto slash=rest.find('/',2);
        p.authority=lower(rest.substr(2,slash==std::string_view::npos?std::string_view::npos:slash-2));
        rest=slash==std::string_view::npos?std::string_view():rest.substr(slash);
    }
    std::size_t i=0;
    while(i<=rest.size()){
        const auto next=rest.find('/',i);
        const auto segment=rest.substr(i,next==std::string_view::npos?std::string_view::npos:next-i);
        if(!segment.empty()){
            auto decoded=percent_decode(segment);
            if(decoded=="." || decoded=="..")return p;
            p.segments.push_back(std::move(decoded));
        }
        if(next==std::string_view::npos)break;
        i=next+1;
    }
    p.ok=true;return p;
}
bool rfc_match(std::string_view wanted,std::string_view have){
    const auto a=split_uri(wanted),b=split_uri(have);
    if(!a.ok || !b.ok || a.scheme!=b.scheme || a.authority!=b.authority || a.segments.size()>b.segments.size())return false;
    return std::equal(a.segments.begin(),a.segments.end(),b.segments.begin());
}
std::optional<std::string> uuid_of(std::string_view s){
    const auto l=lower(s);std::string_view v=l;
    if(v.substr(0,9)=="urn:uuid:")v.remove_prefix(9);else if(v.substr(0,5)=="uuid:")v.remove_prefix(5);else return std::nullopt;
    if(v.size()!=36)return std::nullopt;
    for(std::size_t i=0;i<v.size();++i){
        const char c=v[i];
        if(i==8 || i==13 || i==18 || i==23){if(c!='-')return std::nullopt;}
        else if(!((c>='0' && c<='9') || (c>='a' && c<='f')))return std::nullopt;
    }
    return std::string(v);
}
bool ldap_match(std::string_view wanted,std::string_view have){
    const auto a=split_uri(wanted),b=split_uri(have);
    if(!a.ok || !b.ok || a.scheme!="ldap" || b.scheme!="ldap" || a.authority!=b.authority)return false;
    const auto rdns=[](const UriParts& p){
        std::string dn;for(const auto& s:p.segments){if(!dn.empty())dn+='/';dn+=s;}
        std::vector<std::string> out;std::size_t i=0;
        while(i<=dn.size()){
            const auto comma=dn.find(',',i);
            auto part=lower(trim(std::string_view(dn).substr(i,comma==std::string::npos?std::string::npos:comma-i)));
            if(!part.empty())out.push_back(std::move(part));
            if(comma==std::string::npos)break;
            i=comma+1;
        }
        std::reverse(out.begin(),out.end());return out;
    };
    const auto x=rdns(a),y=rdns(b);
    return x.size()<=y.size() && std::equal(x.begin(),x.end(),y.begin());
}
// 內建規則；未知的規則為 nullopt。
std::optional<bool> builtin_scopes(std::string_view rule,const std::vector<std::string>& wanted,const std::vector<std::string>& have){
    const auto each=[&](auto&& match){
        for(const auto& w:wanted){
            bool found=false;
            for(const auto& h:have)if(match(w,h)){found=true;break;}
            if(!found)return false;
        }
        return true;
    };
    for(const auto* v:{&v2005,&v2009}){
        const auto base=std::string(v->wsd)+"/";
        if(rule==v->default_rule || rule==base+"rfc2396" || rule==base+"rfc3986")return each([](const std::string& a,const std::string& b){return rfc_match(a,b);});
        if(rule==base+"uuid")return each([](const std::string& a,const std::string& b){const auto x=uuid_of(a),y=uuid_of(b);return x && y && *x==*y;});
        if(rule==base+"ldap")return each([](const std::string& a,const std::string& b){return ldap_match(a,b);});
        if(rule==base+"strcmp0")return each([](const std::string& a,const std::string& b){return a==b;});
        if(v==&v2009 && rule==base+"none")return have.empty();
    }
    return std::nullopt;
}

// ======== 通訊端位址 ========
std::uint16_t family_of(const Bytes& sockaddr){return sockaddr.size()<2?0:static_cast<std::uint16_t>(sockaddr[0]|(sockaddr[1]<<8));}
Bytes socket_address(std::uint32_t family,const std::uint8_t* address,std::uint16_t port){
    Bytes b(family==2?16:28,0);
    b[0]=static_cast<std::uint8_t>(family);b[2]=static_cast<std::uint8_t>(port>>8);b[3]=static_cast<std::uint8_t>(port);
    if(address)std::memcpy(b.data()+(family==2?4:8),address,family==2?4:16);
    return b;
}
Bytes group_address(std::uint32_t family){
    static constexpr std::uint8_t v4[4]{239,255,255,250};
    static constexpr std::uint8_t v6[16]{0xff,0x02,0,0,0,0,0,0,0,0,0,0,0,0,0,0x0c};
    return socket_address(family,family==2?v4:v6,discovery_port);
}
// 位址文字（不含連接埠；IPv6 不加方括號）；未指定位址時 empty_unspecified 為真則回空字串。
std::string address_text(const Bytes& sockaddr,bool empty_unspecified){
    char text[INET6_ADDRSTRLEN]{};
    const auto family=family_of(sockaddr);
    if(family==2 && sockaddr.size()>=8){
        if(empty_unspecified && !sockaddr[4] && !sockaddr[5] && !sockaddr[6] && !sockaddr[7])return {};
        return ::inet_ntop(AF_INET,sockaddr.data()+4,text,sizeof text)?std::string(text):std::string();
    }
    if(family==23 && sockaddr.size()>=24){
        if(empty_unspecified && std::all_of(sockaddr.begin()+8,sockaddr.begin()+24,[](std::uint8_t b){return b==0;}))return {};
        return ::inet_ntop(AF_INET6,sockaddr.data()+8,text,sizeof text)?std::string(text):std::string();
    }
    return {};
}
// soap.udp://IP[:port][/...]（IPv6 以方括號包住）。
std::optional<Bytes> udp_target(std::string_view url){
    if(lower(url.substr(0,11))!="soap.udp://")return std::nullopt;
    auto authority=url.substr(11);authority=authority.substr(0,authority.find_first_of("/?#"));
    std::string host;std::uint16_t port=discovery_port;std::string_view port_text;
    if(!authority.empty() && authority.front()=='['){
        const auto close=authority.find(']');if(close==std::string_view::npos)return std::nullopt;
        host=std::string(authority.substr(1,close-1));const auto rest=authority.substr(close+1);
        if(!rest.empty()){if(rest.front()!=':')return std::nullopt;port_text=rest.substr(1);}
    }else{
        const auto colon=authority.find(':');
        host=std::string(authority.substr(0,colon));if(colon!=std::string_view::npos)port_text=authority.substr(colon+1);
    }
    if(!port_text.empty()){const auto p=decimal(port_text);if(!p || !*p || *p>65535)return std::nullopt;port=static_cast<std::uint16_t>(*p);}
    std::uint8_t raw[16]{};
    if(::inet_pton(AF_INET,host.c_str(),raw)==1)return socket_address(2,raw,port);
    if(::inet_pton(AF_INET6,host.c_str(),raw)==1)return socket_address(23,raw,port);
    return std::nullopt;
}
struct HttpUrl {bool secure{};std::u16string host,path;std::uint16_t port{};std::string text;};
std::optional<HttpUrl> http_url(std::string_view url){
    HttpUrl out;out.text=std::string(url);
    const auto l=lower(url.substr(0,8));std::string_view rest;
    if(l.substr(0,7)=="http://"){rest=url.substr(7);out.port=80;}
    else if(l=="https://"){rest=url.substr(8);out.secure=true;out.port=443;}
    else return std::nullopt;
    const auto slash=rest.find_first_of("/?#");
    auto authority=rest.substr(0,slash);
    auto path=slash==std::string_view::npos?std::string_view("/"):rest.substr(slash);
    path=path.substr(0,path.find('#'));
    if(authority.empty() || authority.find('@')!=std::string_view::npos)return std::nullopt;
    std::string_view host=authority,port_text;
    if(authority.front()=='['){
        const auto close=authority.find(']');if(close==std::string_view::npos)return std::nullopt;
        host=authority.substr(1,close-1);const auto suffix=authority.substr(close+1);
        if(!suffix.empty()){if(suffix.front()!=':')return std::nullopt;port_text=suffix.substr(1);}
    }else if(const auto colon=authority.rfind(':');colon!=std::string_view::npos){host=authority.substr(0,colon);port_text=authority.substr(colon+1);}
    if(host.empty())return std::nullopt;
    if(!port_text.empty()){const auto p=decimal(port_text);if(!p || !*p || *p>65535)return std::nullopt;out.port=static_cast<std::uint16_t>(*p);}
    out.host=to16(host);out.path=to16(path.empty() || path.front()=='?'?"/"+std::string(path):std::string(path));
    return out;
}

// ======== 狀態 ========
struct Sock {std::uint64_t handle{};std::uint32_t family{};bool listener{};};
struct Resend {std::uint64_t socket{};Bytes to;std::string payload;std::uint64_t due{};};
struct Search {std::u16string tag;bool has_tag{},by_id{},found{};std::uint64_t deadline{};};
struct Endpoint {
    bool provider{},alive{true},family_set{},running{},starting{};
    std::uint32_t references{1},family{},thread_id{},max_inbound{32768};
    std::uint64_t context{},sink{},generation{},thread{};
    std::vector<std::uint64_t> sinks,rules;       // 發布者的通知接收器與範圍規則（持有參考）
    std::vector<Sock> sockets;std::vector<Resend> resend;std::map<std::string,Search> searches;
    std::deque<std::string> seen;std::deque<std::pair<std::string,const Version*>> versions;
    std::multiset<std::uint32_t> callbacks;       // 正在呼叫提供者接收器的執行緒
    std::multiset<std::uint32_t> stopping;        // 正在 stop 中等候的執行緒（不等它們，避免回呼中雙方各自 Detach 時互等）
};
struct Service {
    std::uint32_t references{1};Entry entry;std::vector<XNode> headers;std::optional<std::u16string> tag;
    std::string remote,local;std::uint64_t instance{};
    std::map<int,std::uint64_t> outputs;          // 已配置的輸出（連結記憶體根區塊）
};
// server 不為 0 時是裝置主機／事件接收的 HTTP 伺服器執行緒（server 為物件，sink 為真時是裝置代理的事件接收）。
struct Job {std::shared_ptr<Endpoint> endpoint;std::uint64_t generation{};std::vector<Sock> sockets;bool http{};HttpUrl url;std::string payload;Search search;
    std::uint64_t server{};bool sink{};};
} // namespace

struct WsdDiscoveryState {
    std::map<std::uint64_t,std::shared_ptr<Endpoint>> endpoints;
    std::map<std::uint64_t,Service> services;
    std::map<std::uint64_t,Job> starting;std::uint64_t next_token{1};
    std::map<std::string,std::uint64_t> vtables;
    std::shared_ptr<struct WsdDeviceState> devices;   // 裝置主機／代理（wsd_device_*.inc）
};

namespace {
// 宿主服務提供給協程的操作（WindowsServices 的私有成員以閉包取得）。
struct Ops {
    WsdDiscoveryState& st;GuestMemory& m;bool x86;
    std::function<std::uint64_t(std::string_view,std::string_view)> entry;   // DLL 匯出
    std::function<std::uint64_t(std::string_view,std::string_view)> method;  // 內部家族的入口
    std::function<std::uint64_t(std::uint64_t,std::uint64_t)> link;          // WSDAllocateLinkedMemory（清為零；失敗為 0）
    std::function<void(std::uint64_t)> unlink;                               // WSDFreeLinkedMemory
    std::function<std::uint64_t(std::uint64_t)> heap;
    std::function<void(std::uint64_t)> release_heap;
    std::function<void(std::span<std::uint8_t>)> random;
    std::function<std::uint64_t(std::string_view)> vtable;
    std::function<WsdContextTables(std::uint64_t)> tables;                   // IWSDXMLContext 的命名空間／型別表
    unsigned u() const{return x86?4U:8U;}
    std::uint64_t mask() const{return x86?0xFFFFFFFFULL:~0ULL;}
    std::uint8_t bits() const{return static_cast<std::uint8_t>(u()*8);}
    std::uint64_t ptr(std::uint64_t a) const{return m.load(GuestAddress{a},bits());}
    std::uint32_t u32(std::uint64_t a) const{return static_cast<std::uint32_t>(m.load(GuestAddress{a},32));}
    std::uint64_t u64(std::uint64_t a) const{return m.load(GuestAddress{a},64);}
    void put(std::uint64_t a,std::uint64_t v){m.store(GuestAddress{a},bits(),v&mask());}
    void put32(std::uint64_t a,std::uint64_t v){m.store(GuestAddress{a},32,v&0xFFFFFFFFU);}
    void put64(std::uint64_t a,std::uint64_t v){m.store(GuestAddress{a},64,v);}
    Bytes read(std::uint64_t a,std::size_t n) const{Bytes b(n);if(n)m.read(GuestAddress{a},b);return b;}
    void write(std::uint64_t a,const Bytes& b){if(!b.empty())m.write(GuestAddress{a},b);}
    void write(std::uint64_t a,std::string_view s){write(a,Bytes(s.begin(),s.end()));}
    // 客體字串：NULL 為 nullopt，超過上限為 E_INVALIDARG。
    std::optional<std::u16string> text(std::uint64_t a,std::size_t limit=text_limit) const{
        if(!a)return std::nullopt;
        auto t=read_utf16_truncated(m,GuestAddress{a},limit+1);if(t.size()>limit)fail(e_invalidarg);return t;
    }
    std::uint64_t method_of(std::uint64_t object,unsigned slot) const{return ptr(ptr(object)+slot*u());}
    std::uint64_t alloc(std::uint64_t parent,std::uint64_t size){const auto a=link(parent,size);if(!a)fail(e_outofmemory);return a;}
    std::uint64_t string(std::uint64_t parent,std::u16string_view s){const auto b=utf16_bytes(s);const auto a=alloc(parent,b.size());write(a,b);return a;}
    std::uint64_t heap_string(std::u16string_view s){const auto b=utf16_bytes(s);const auto a=heap(b.size());if(!a)fail(e_outofmemory);write(a,b);return a;}
};
struct Scratch {
    Ops& o;std::uint64_t at;
    Scratch(Ops& ops,std::uint64_t size):o(ops),at(ops.heap(size)){if(!at)fail(e_outofmemory);o.write(at,Bytes(static_cast<std::size_t>(size),0));}
    Scratch(const Scratch&)=delete;Scratch& operator=(const Scratch&)=delete;
    ~Scratch(){o.release_heap(at);}
};
Task<std::uint64_t> api(Ops& o,std::string_view dll,std::string_view symbol,std::vector<std::uint64_t> args){
    co_return (co_await service_callback::call_value(o.entry(dll,symbol),std::move(args)))&o.mask();
}
Task<std::uint32_t> com(Ops& o,std::uint64_t object,unsigned slot,std::vector<std::uint64_t> args){
    args.insert(args.begin(),object);
    co_return co_await service_callback::call(o.method_of(object,slot),std::move(args));
}
Task<std::uint32_t> current_thread(Ops& o){co_return static_cast<std::uint32_t>(co_await api(o,"kernel32.dll","GetCurrentThreadId",{}));}

// ======== 客體結構：讀取 ========
QName read_name(Ops& o,std::uint64_t name){
    const auto space=o.ptr(name);const auto local=o.text(o.ptr(name+o.u()));
    if(!local || local->empty())fail(e_invalidarg);
    QName q;q.local=to8(*local);if(!wsxml::ncname(q.local))fail(e_invalidarg);
    if(space){
        if(const auto uri=o.text(o.ptr(space)))q.ns=to8(*uri);
        if(const auto prefix=o.text(o.ptr(space+o.u())))q.prefix=to8(*prefix);
    }
    return q;
}
std::vector<QName> read_names(Ops& o,std::uint64_t list){
    std::vector<QName> out;
    for(;list;list=o.ptr(list)){
        if(out.size()>=list_limit)fail(e_invalidarg);
        const auto element=o.ptr(list+o.u());if(!element)fail(e_invalidarg);
        out.push_back(read_name(o,element));
    }
    return out;
}
struct GuestUri {std::string text;std::uint64_t pointer{};};
std::vector<GuestUri> read_uris(Ops& o,std::uint64_t list){
    std::vector<GuestUri> out;
    for(;list;list=o.ptr(list)){
        if(out.size()>=list_limit)fail(e_invalidarg);
        const auto element=o.ptr(list+o.u());const auto text=o.text(element);
        if(!text || text->empty())fail(e_invalidarg);
        auto value=to8(*text);if(std::any_of(value.begin(),value.end(),xml_space))fail(e_invalidarg);
        out.push_back({std::move(value),element});
    }
    return out;
}
std::vector<std::string> texts(const std::vector<GuestUri>& list){std::vector<std::string> out;for(const auto& u:list)out.push_back(u.text);return out;}
// WSDXML_ELEMENT 鏈（含兄弟節點）寫成 XML；命名空間在元素上宣告（前綴 x0、x1…）。
struct AnyWriter {
    Ops& o;std::string out;std::size_t count{};unsigned next{};
    std::vector<std::pair<std::string,std::string>> scope;
    std::string prefix(const std::string& uri,std::string& declarations){
        if(uri==wsxml::xml_namespace)return "xml";
        for(auto it=scope.rbegin();it!=scope.rend();++it)if(it->first==uri)return it->second;
        auto p="x"+std::to_string(next++);
        declarations+=" xmlns:"+p+"=\""+escape(uri,true)+"\"";scope.emplace_back(uri,p);return p;
    }
    void chain(std::uint64_t node,unsigned depth){
        const auto u=o.u();
        for(;node;node=o.ptr(node+2*u)){
            if(++count>element_limit || depth>depth_limit)fail(e_invalidarg);
            const auto type=o.u32(node);
            if(type==1){if(const auto t=o.text(o.ptr(node+3*u),long_text_limit))out+=escape(to8(*t));continue;}
            if(type!=0)fail(e_invalidarg);
            element(node,depth);
        }
    }
    void element(std::uint64_t e,unsigned depth){
        const auto u=o.u();const auto mark=scope.size();
        const auto n=o.ptr(e+3*u);if(!n)fail(e_invalidarg);
        const auto q=read_name(o,n);
        std::string declarations,attributes;
        const auto tag=q.ns.empty()?q.local:prefix(q.ns,declarations)+":"+q.local;
        std::size_t guard=0;
        for(auto at=o.ptr(e+4*u);at;at=o.ptr(at+u)){
            if(++guard>256)fail(e_invalidarg);
            const auto an=o.ptr(at+2*u);if(!an)fail(e_invalidarg);
            const auto aq=read_name(o,an);const auto value=o.text(o.ptr(at+3*u),long_text_limit);
            attributes+=" "+(aq.ns.empty()?aq.local:prefix(aq.ns,declarations)+":"+aq.local)+"=\""+escape(value?to8(*value):std::string(),true)+"\"";
        }
        out+="<"+tag+declarations+attributes;
        if(const auto first=o.ptr(e+5*u)){out+=">";chain(first,depth+1);out+="</"+tag+">";}
        else out+="/>";
        scope.resize(mark);
    }
};
std::string any_xml(Ops& o,std::uint64_t any){if(!any)return {};AnyWriter w{o,{},0,0,{}};w.chain(any,0);return std::move(w.out);}

// ======== 客體結構：建立（連結記憶體） ========
std::uint64_t space_size(const Ops& o){return o.x86?16U:32U;}
std::uint64_t name_block(Ops& o,std::uint64_t owner,const QName& q){
    const auto u=o.u();const auto n=o.alloc(owner,2ULL*u);const auto root=owner?owner:n;
    if(!q.ns.empty()){
        const auto space=o.alloc(root,space_size(o));
        o.put(space,o.string(root,to16(q.ns)));if(!q.prefix.empty())o.put(space+u,o.string(root,to16(q.prefix)));
        o.put(n,space);
    }
    o.put(n+u,o.string(root,to16(q.local)));
    return n;
}
// XML 節點 → WSDXML 節點鏈（owner 為 0 時第一個節點成為根區塊）；回傳第一個節點。根層級的文字略過。
std::uint64_t elements(Ops& o,std::uint64_t& owner,std::uint64_t parent,const std::vector<XNode>& nodes,std::size_t& budget){
    const auto u=o.u();std::uint64_t first=0,last=0;
    for(const auto& n:nodes){
        if(n.text && !parent)continue;
        if(!budget--)fail(e_outofmemory);
        std::uint64_t block=0;
        if(n.text){
            block=o.alloc(owner,4ULL*u);if(!owner)owner=block;
            o.put32(block,1);o.put(block+u,parent);o.put(block+3*u,o.string(owner,to16(n.value)));
        }else{
            block=o.alloc(owner,7ULL*u);if(!owner)owner=block;
            o.put32(block,0);o.put(block+u,parent);o.put(block+3*u,name_block(o,owner,{n.ns,n.local,n.prefix}));
            std::uint64_t previous=0;
            for(const auto& a:n.attrs){
                const auto at=o.alloc(owner,4ULL*u);
                o.put(at,block);o.put(at+2*u,name_block(o,owner,{a.ns,a.local,a.prefix}));o.put(at+3*u,o.string(owner,to16(a.value)));
                if(previous)o.put(previous+u,at);else o.put(block+4*u,at);
                previous=at;
            }
            o.put(block+5*u,elements(o,owner,block,n.kids,budget));
        }
        if(last)o.put(last+2*u,block);else first=block;
        last=block;
    }
    return first;
}
std::uint64_t name_list(Ops& o,std::uint64_t& owner,const std::vector<QName>& names){
    const auto u=o.u();std::uint64_t first=0,last=0;
    for(const auto& q:names){
        const auto node=o.alloc(owner,2ULL*u);if(!owner)owner=node;
        o.put(node+u,name_block(o,owner,q));
        if(last)o.put(last,node);else first=node;
        last=node;
    }
    return first;
}
std::uint64_t uri_list(Ops& o,std::uint64_t& owner,const std::vector<std::string>& items){
    const auto u=o.u();std::uint64_t first=0,last=0;
    for(const auto& s:items){
        const auto node=o.alloc(owner,2ULL*u);if(!owner)owner=node;
        o.put(node+u,o.string(owner,to16(s)));
        if(last)o.put(last,node);else first=node;
        last=node;
    }
    return first;
}
std::uint64_t epr_block(Ops& o,std::uint64_t& owner,const Epr& epr){
    const auto u=o.u();const auto block=o.alloc(owner,6ULL*u);if(!owner)owner=block;
    std::size_t budget=element_limit;
    o.put(block,o.string(owner,to16(epr.address)));
    o.put(block+u,elements(o,owner,0,epr.properties,budget));
    o.put(block+2*u,elements(o,owner,0,epr.parameters,budget));
    if(epr.port_type)o.put(block+3*u,name_block(o,owner,*epr.port_type));
    if(epr.service_name)o.put(block+4*u,name_block(o,owner,*epr.service_name));
    o.put(block+5*u,elements(o,owner,0,epr.extra,budget));
    return block;
}
// 交給 ProbeHandler／ResolveHandler 的 WSD_SOAP_MESSAGE（呼叫端在回呼返回後以 WSDFreeLinkedMemory 釋放根區塊）。
// WSD_SOAP_MESSAGE 的標頭欄位（root 為已配置的 12 個指標大小區塊）。
void soap_header(Ops& o,std::uint64_t root,const Message& msg){
        const auto u=o.u();
        if(!msg.to.empty())o.put(root,o.string(root,to16(msg.to)));
        if(!msg.action.empty())o.put(root+u,o.string(root,to16(msg.action)));
        if(!msg.id.empty())o.put(root+2*u,o.string(root,to16(msg.id)));
        if(msg.relationship)o.put(root+3*u,name_block(o,root,*msg.relationship));
        if(!msg.relates_to.empty())o.put(root+4*u,o.string(root,to16(msg.relates_to)));
        if(msg.reply_to)o.put(root+5*u,epr_block(o,root,*msg.reply_to));
        if(msg.from)o.put(root+6*u,epr_block(o,root,*msg.from));
        if(msg.fault_to)o.put(root+7*u,epr_block(o,root,*msg.fault_to));
        if(msg.sequence){
            const auto sequence=o.alloc(root,24);
            o.put64(sequence,msg.instance);if(!msg.sequence_id.empty())o.put(sequence+8,o.string(root,to16(msg.sequence_id)));
            o.put64(sequence+16,msg.number);o.put(root+8*u,sequence);
        }
        std::size_t budget=element_limit;
        o.put(root+9*u,elements(o,root,0,msg.headers,budget));
}
std::uint64_t soap_message(Ops& o,const Message& msg,const Entry& entry,bool probe){
    const auto u=o.u();std::uint64_t root=o.alloc(0,12ULL*u);
    try{
        soap_header(o,root,msg);
        std::size_t budget=element_limit;
        std::uint64_t body=0;
        if(probe){
            body=o.alloc(root,3ULL*u);
            o.put(body,name_list(o,root,entry.types));
            if(entry.has_scopes){
                const auto scopes=o.alloc(root,2ULL*u);
                if(!entry.match_by.empty())o.put(scopes,o.string(root,to16(entry.match_by)));
                o.put(scopes+u,uri_list(o,root,entry.scopes));o.put(body+u,scopes);
            }
            o.put(body+2*u,elements(o,root,0,entry.any,budget));
        }else{
            body=o.alloc(root,2ULL*u);
            if(entry.has_epr)o.put(body,epr_block(o,root,entry.epr));
            o.put(body+u,elements(o,root,0,entry.any,budget));
        }
        o.put(root+10*u,body);
    }catch(...){o.unlink(root);throw;}
    return root;
}

// ======== 通訊端 ========
std::string new_id(Ops& o){
    std::array<std::uint8_t,16> b{};o.random(b);
    b[6]=static_cast<std::uint8_t>((b[6]&0x0F)|0x40);b[8]=static_cast<std::uint8_t>((b[8]&0x3F)|0x80);
    static constexpr char hex[]="0123456789abcdef";
    std::string s="urn:uuid:";
    for(std::size_t i=0;i<16;++i){if(i==4 || i==6 || i==8 || i==10)s+='-';s+=hex[b[i]>>4];s+=hex[b[i]&15];}
    return s;
}
Task<std::uint32_t> socket_error(Ops& o){co_return win32(co_await api(o,"ws2_32.dll","WSAGetLastError",{}));}
// 建立 UDP socket：listener 為真時繫結 3702 並加入多播群組（失敗時只收單播），否則繫結臨時連接埠；都設定多播 TTL 1 與迴路。
Task<std::uint32_t> open_socket(Ops& o,std::uint32_t family,bool listener,std::uint64_t& out){
    Scratch s(o,64);
    const auto socket=co_await api(o,"ws2_32.dll","socket",{family,2,17});
    if(socket==o.mask())co_return co_await socket_error(o);
    const std::uint32_t level=family==2?0U:41U;
    o.put32(s.at,1);
    (void)co_await api(o,"ws2_32.dll","setsockopt",{socket,0xFFFF,4,s.at,4});            // SO_REUSEADDR
    if(family==23)(void)co_await api(o,"ws2_32.dll","setsockopt",{socket,41,27,s.at,4}); // IPV6_V6ONLY
    const auto any=socket_address(family,nullptr,listener?discovery_port:0);o.write(s.at+16,any);
    if(static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","bind",{socket,s.at+16,any.size()}))!=0){
        const auto hr=co_await socket_error(o);
        (void)co_await api(o,"ws2_32.dll","closesocket",{socket});
        co_return hr;
    }
    if(listener){
        const auto group=group_address(family);
        Bytes request(family==2?8:20,0);
        if(family==2)std::copy(group.begin()+4,group.begin()+8,request.begin());
        else std::copy(group.begin()+8,group.begin()+24,request.begin());
        o.write(s.at+16,request);
        (void)co_await api(o,"ws2_32.dll","setsockopt",{socket,level,12,s.at+16,request.size()}); // IP(V6)_ADD_MEMBERSHIP
    }
    (void)co_await api(o,"ws2_32.dll","setsockopt",{socket,level,10,s.at,4}); // TTL／hop limit 1
    (void)co_await api(o,"ws2_32.dll","setsockopt",{socket,level,11,s.at,4}); // 多播迴路
    out=socket;
    co_return 0;
}
Task<std::uint32_t> send_to(Ops& o,std::uint64_t socket,Bytes to,std::string payload){
    Scratch s(o,128+payload.size());
    o.write(s.at,to);o.write(s.at+128,payload);
    const auto sent=static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","sendto",{socket,s.at+128,payload.size(),0,s.at,to.size()}));
    if(sent<0)co_return co_await socket_error(o);
    co_return 0;
}
void queue_resend(Ops& o,Endpoint& ep,std::uint64_t socket,Bytes to,std::string payload){
    std::array<std::uint8_t,2> r{};o.random(r);
    const auto due=now_ms()+50+static_cast<std::uint64_t>(r[0]|(r[1]<<8))%201;
    const auto at=std::upper_bound(ep.resend.begin(),ep.resend.end(),due,[](std::uint64_t d,const Resend& x){return d<x.due;});
    ep.resend.insert(at,Resend{socket,std::move(to),std::move(payload),due});
}
// 發布者從接聽 socket、提供者從送出 socket 多播；至少一個位址族送出成功即成功。
Task<std::uint32_t> multicast(Ops& o,std::shared_ptr<Endpoint> ep,std::string payload){
    const auto sockets=ep->sockets;const auto generation=ep->generation;
    std::uint32_t error=socket_not_supported;bool sent=false;
    for(const auto& s:sockets){
        if(s.listener==ep->provider)continue;
        const auto to=group_address(s.family);
        if(const auto hr=co_await send_to(o,s.handle,to,payload)){error=hr;continue;}
        sent=true;
        if(ep->running && ep->generation==generation)queue_resend(o,*ep,s.handle,to,payload);
    }
    co_return sent?0U:error;
}
Task<std::uint32_t> unicast(Ops& o,std::shared_ptr<Endpoint> ep,Bytes to,std::string payload){
    const auto sockets=ep->sockets;const auto generation=ep->generation;const auto family=family_of(to);
    for(const auto& s:sockets){
        if(s.family!=family || s.listener==ep->provider)continue;
        const auto hr=co_await send_to(o,s.handle,to,payload);
        if(!hr && ep->running && ep->generation==generation)queue_resend(o,*ep,s.handle,to,payload);
        co_return hr;
    }
    co_return socket_not_supported;
}
Task<Bytes> local_address(Ops& o,std::uint64_t socket){
    Scratch s(o,160);o.put32(s.at,128);
    if(static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","getsockname",{socket,s.at+16,s.at}))!=0)co_return Bytes{};
    co_return o.read(s.at+16,std::min<std::uint32_t>(o.u32(s.at),128));
}

// ======== 開始與停止 ========
Task<std::uint32_t> start(Ops& o,std::shared_ptr<Endpoint> ep){
    while(ep->starting)(void)co_await api(o,"kernel32.dll","Sleep",{10});
    if(ep->running)co_return 0;
    if(!ep->alive)co_return e_abort;
    ep->starting=true;
    struct Starting {Endpoint& e;~Starting(){e.starting=false;}} guard{*ep};
    Scratch s(o,640);
    if(const auto code=co_await api(o,"ws2_32.dll","WSAStartup",{0x0202,s.at+64});static_cast<std::uint32_t>(code))co_return win32(code);
    if(!failed(static_cast<std::uint32_t>(co_await api(o,"wsdapi.dll","WSDGetConfigurationOption",{1,s.at,4}))))
        ep->max_inbound=std::max<std::uint32_t>(o.u32(s.at),1024);
    const auto families=ep->family_set?ep->family:3U;
    std::vector<Sock> sockets;std::uint32_t error=socket_not_supported;
    for(const std::uint32_t family:{2U,23U}){
        if(!(families&(family==2?1U:2U)))continue;
        std::uint64_t listener=0;
        if(const auto hr=co_await open_socket(o,family,true,listener)){error=hr;continue;}
        if(ep->provider){
            std::uint64_t sender=0;
            if(const auto hr=co_await open_socket(o,family,false,sender)){
                error=hr;(void)co_await api(o,"ws2_32.dll","closesocket",{listener});continue;
            }
            sockets.push_back({sender,family,false});
        }
        sockets.push_back({listener,family,true});
    }
    std::uint64_t thread=0;
    if(!sockets.empty() && ep->alive){
        const auto generation=++ep->generation;
        const auto token=o.st.next_token++;
        o.st.starting.emplace(token,Job{ep,generation,sockets,false,{},{},{},0,false});
        thread=co_await api(o,"kernel32.dll","CreateThread",{0,0,o.method("internal-wsd-discovery-thread","Run"),token,0,s.at+600});
        if(!thread){o.st.starting.erase(token);error=e_outofmemory;}
    }else if(!ep->alive)error=e_abort;
    if(!thread){
        for(const auto& x:sockets)(void)co_await api(o,"ws2_32.dll","closesocket",{x.handle});
        (void)co_await api(o,"ws2_32.dll","WSACleanup",{});
        co_return error;
    }
    ep->thread=thread;ep->thread_id=o.u32(s.at+600);ep->sockets=std::move(sockets);ep->running=true;ep->resend.clear();
    co_return 0;
}
// 停止：接收執行緒在下一次檢查時結束並關閉 socket；等它結束（呼叫者就是它時不等）與其他執行緒上的回呼返回。
Task<int> stop(Ops& o,std::shared_ptr<Endpoint> ep){
    while(ep->starting)(void)co_await api(o,"kernel32.dll","Sleep",{10});
    const auto self=co_await current_thread(o);
    ep->stopping.insert(self);
    struct Leave {Endpoint& e;std::uint32_t t;~Leave(){if(const auto it=e.stopping.find(t);it!=e.stopping.end())e.stopping.erase(it);}} leave{*ep,self};
    if(ep->running){
        ep->running=false;++ep->generation;ep->sockets.clear();ep->resend.clear();ep->searches.clear();
        const auto thread=std::exchange(ep->thread,0);
        if(thread){
            if(ep->thread_id!=self)(void)co_await api(o,"kernel32.dll","WaitForSingleObject",{thread,0xFFFFFFFFU});
            (void)co_await api(o,"kernel32.dll","CloseHandle",{thread});
        }
    }
    for(;;){
        bool others=false;
        for(const auto t:ep->callbacks)if(t!=self && !ep->stopping.contains(t)){others=true;break;}
        if(!others)break;
        (void)co_await api(o,"kernel32.dll","Sleep",{10});
    }
    co_return 0;
}

// ======== 回呼 ========
// 呼叫提供者的接收器（期間持有參考並記錄回呼中的執行緒，Detach 據此等候）。
Task<int> notify(Ops& o,std::shared_ptr<Endpoint> ep,std::uint64_t generation,std::uint32_t self,unsigned slot,std::vector<std::uint64_t> args){
    if(ep->generation!=generation || !ep->sink)co_return 0;
    const auto sink=ep->sink;
    ep->callbacks.insert(self);
    struct Leave {Endpoint& e;std::uint32_t t;~Leave(){if(const auto it=e.callbacks.find(t);it!=e.callbacks.end())e.callbacks.erase(it);}} leave{*ep,self};
    (void)co_await com(o,sink,1,{});
    (void)co_await com(o,sink,slot,std::move(args));
    (void)co_await com(o,sink,2,{});
    co_return 0;
}
// failure 為 0：有結果時 SearchComplete，否則 SearchFailed(S_FALSE)；不為 0 時 SearchFailed(failure)。
Task<int> finish_search(Ops& o,std::shared_ptr<Endpoint> ep,std::uint64_t generation,std::uint32_t self,Search search,std::uint32_t failure){
    const auto tag=search.has_tag?o.heap_string(search.tag):0;
    if(!failure && search.found)(void)co_await notify(o,ep,generation,self,6,{tag});
    else (void)co_await notify(o,ep,generation,self,5,{failure?failure:s_false,tag});
    if(tag)o.release_heap(tag);
    co_return 0;
}
std::uint64_t create_service(Ops& o,Service service){
    const auto table=o.vtable("internal-wsd-discovered-service");if(!table)fail(e_outofmemory);
    const auto object=o.heap(o.u());if(!object)fail(e_outofmemory);
    o.put(object,table);o.st.services.emplace(object,std::move(service));
    return object;
}
void release_service(Ops& o,std::uint64_t object){
    const auto found=o.st.services.find(object);if(found==o.st.services.end())return;
    if(--found->second.references)return;
    const auto outputs=std::move(found->second.outputs);
    o.st.services.erase(found);o.release_heap(object);
    for(const auto& [kind,block]:outputs)o.unlink(block);
}
// 建立 IWSDiscoveredService 交給 Add（slot 3）或 Remove（slot 4），返回後放開自己的參考。
Task<int> announce(Ops& o,std::shared_ptr<Endpoint> ep,std::uint64_t generation,std::uint32_t self,unsigned slot,Service service){
    if(ep->generation!=generation || !ep->sink)co_return 0;
    const auto object=create_service(o,std::move(service));
    (void)co_await notify(o,ep,generation,self,slot,{object});
    release_service(o,object);
    co_return 0;
}
Task<std::uint64_t> udp_address(Ops& o,Bytes sockaddr){
    Scratch s(o,160);
    const auto hr=co_await service_callback::call(o.entry("wsdapi.dll","WSDCreateUdpAddress"),{s.at});
    const auto address=o.ptr(s.at);
    if(failed(hr) || !address)co_return 0;
    sockaddr.resize(128,0);o.write(s.at+16,sockaddr);
    if(failed(co_await com(o,address,10,{s.at+16}))){(void)co_await com(o,address,2,{});co_return 0;} // SetSockaddr
    co_return address;
}
// IWSDUdpMessageParameters：遠端位址為來源、本機位址為接收的 socket。
Task<std::uint64_t> message_parameters(Ops& o,Bytes remote,Bytes local){
    Scratch s(o,16);
    const auto hr=co_await service_callback::call(o.entry("wsdapi.dll","WSDCreateUdpMessageParameters"),{s.at});
    const auto params=o.ptr(s.at);
    if(failed(hr) || !params)co_return 0;
    if(const auto a=co_await udp_address(o,remote)){(void)co_await com(o,params,6,{a});(void)co_await com(o,a,2,{});}
    if(!local.empty())if(const auto a=co_await udp_address(o,local)){(void)co_await com(o,params,4,{a});(void)co_await com(o,a,2,{});}
    co_return params;
}
// 訊息參數的遠端位址（IWSDUdpAddress::GetSockaddr）。
Task<std::optional<Bytes>> remote_of(Ops& o,std::uint64_t params){
    Scratch s(o,160);
    if(failed(co_await com(o,params,5,{s.at})))co_return std::nullopt;            // GetRemoteAddress
    const auto address=o.ptr(s.at);if(!address)co_return std::nullopt;
    o.write(s.at+16,Bytes(iid_udp_address.begin(),iid_udp_address.end()));
    const auto hr=co_await com(o,address,0,{s.at+16,s.at+8});
    const auto udp=o.ptr(s.at+8);
    (void)co_await com(o,address,2,{});
    if(failed(hr) || !udp)co_return std::nullopt;
    const auto got=co_await com(o,udp,11,{s.at+32});                                  // GetSockaddr
    (void)co_await com(o,udp,2,{});
    if(failed(got))co_return std::nullopt;
    const auto family=static_cast<std::uint16_t>(o.m.load(GuestAddress{s.at+32},16));
    if(family!=2 && family!=23)co_return std::nullopt;
    co_return o.read(s.at+32,family==2?16:28);
}

// ======== 收到的訊息 ========
Task<int> publisher_request(Ops& o,std::shared_ptr<Endpoint> ep,std::uint64_t generation,Sock sock,Message msg,Bytes from,bool probe){
    const auto entry=parse_entry(msg.body,*msg.version);
    if(!probe && !entry.has_epr)co_return 0;
    if(!msg.id.empty()){ep->versions.emplace_back(msg.id,msg.version);if(ep->versions.size()>seen_limit)ep->versions.pop_front();}
    std::uint64_t root=0;
    try{root=soap_message(o,msg,entry,probe);}catch(...){root=0;}
    if(!root)co_return 0;
    const auto local=co_await local_address(o,sock.handle);
    const auto params=co_await message_parameters(o,from,local);
    const auto sinks=ep->sinks;
    for(const auto sink:sinks)(void)co_await com(o,sink,1,{});
    for(const auto sink:sinks){
        if(ep->generation!=generation)break;
        (void)co_await com(o,sink,probe?3:4,{root,params});   // ProbeHandler／ResolveHandler
    }
    for(const auto sink:sinks)(void)co_await com(o,sink,2,{});
    if(params)(void)co_await com(o,params,2,{});
    o.unlink(root);
    co_return 0;
}
Task<int> provider_message(Ops& o,std::shared_ptr<Endpoint> ep,std::uint64_t generation,std::uint32_t self,Sock sock,Message msg,Bytes from){
    const auto& v=*msg.version;
    const auto local=address_text(co_await local_address(o,sock.handle),true);
    const auto remote=address_text(from,false);
    const auto make=[&](Entry entry,const std::optional<std::u16string>& tag){
        Service s;s.entry=std::move(entry);s.headers=msg.headers;s.tag=tag;s.remote=remote;s.local=local;s.instance=msg.instance;return s;};
    const auto& body=msg.body;
    if(body.local=="Hello" || body.local=="Bye"){
        auto entry=parse_entry(body,v);
        if(!entry.has_epr || entry.epr.address.empty())co_return 0;
        (void)co_await announce(o,ep,generation,self,body.local=="Hello"?3U:4U,make(std::move(entry),std::nullopt));
        co_return 0;
    }
    if(body.local!="ProbeMatches" && body.local!="ResolveMatches")co_return 0;
    const bool resolve=body.local=="ResolveMatches";
    const auto found=ep->searches.find(msg.relates_to);
    if(msg.relates_to.empty() || found==ep->searches.end() || found->second.by_id!=resolve)co_return 0;
    auto search=found->second;
    if(resolve)ep->searches.erase(found);
    const std::optional<std::u16string> tag=search.has_tag?std::optional<std::u16string>(search.tag):std::nullopt;
    for(const auto& k:body.kids){
        if(k.text || k.ns!=v.wsd || k.local!=(resolve?"ResolveMatch":"ProbeMatch"))continue;
        auto entry=parse_entry(k,v);
        if(!entry.has_epr || entry.epr.address.empty())continue;
        search.found=true;
        if(const auto again=ep->searches.find(msg.relates_to);again!=ep->searches.end())again->second.found=true;
        (void)co_await announce(o,ep,generation,self,3,make(std::move(entry),tag));
        if(resolve)break;
    }
    if(resolve)(void)co_await finish_search(o,ep,generation,self,search,0);
    co_return 0;
}
Task<int> datagram(Ops& o,std::shared_ptr<Endpoint> ep,std::uint64_t generation,std::uint32_t self,Sock sock,std::string bytes,Bytes from){
    auto msg=parse_message(bytes);
    if(!msg || msg->body.ns!=msg->version->wsd)co_return 0;
    if(!msg->id.empty()){
        if(std::find(ep->seen.begin(),ep->seen.end(),msg->id)!=ep->seen.end())co_return 0;
        ep->seen.push_back(msg->id);if(ep->seen.size()>seen_limit)ep->seen.pop_front();
    }
    if(ep->provider){(void)co_await provider_message(o,ep,generation,self,sock,std::move(*msg),std::move(from));co_return 0;}
    const bool probe=msg->body.local=="Probe";
    if(probe || msg->body.local=="Resolve")(void)co_await publisher_request(o,ep,generation,sock,std::move(*msg),std::move(from),probe);
    co_return 0;
}

// ======== 執行緒 ========
Task<int> receive_loop(Ops& o,Job job){
    const auto ep=job.endpoint;const auto generation=job.generation;const auto u=o.u();
    const auto self=co_await current_thread(o);
    const std::uint64_t offset=u==8?8U:4U;
    Scratch s(o,65536+128+16+16+(u==8?520U:260U));
    const auto buffer=s.at,from=s.at+65536,length=from+128,wait=length+16,set=wait+16;
    while(ep->generation==generation){
        // 到期的重送
        while(ep->generation==generation && !ep->resend.empty() && ep->resend.front().due<=now_ms()){
            auto item=std::move(ep->resend.front());ep->resend.erase(ep->resend.begin());
            (void)co_await send_to(o,item.socket,std::move(item.to),std::move(item.payload));
        }
        if(ep->generation!=generation)break;
        // 到期的搜尋
        if(ep->provider){
            const auto now=now_ms();std::vector<Search> expired;
            for(auto it=ep->searches.begin();it!=ep->searches.end();){
                if(it->second.deadline<=now){expired.push_back(it->second);it=ep->searches.erase(it);}else ++it;
            }
            for(const auto& x:expired)(void)co_await finish_search(o,ep,generation,self,x,0);
            if(ep->generation!=generation)break;
        }
        std::uint64_t timeout=poll_interval;const auto now=now_ms();
        if(!ep->resend.empty())timeout=std::min<std::uint64_t>(timeout,ep->resend.front().due>now?ep->resend.front().due-now:0);
        for(const auto& [id,x]:ep->searches)timeout=std::min<std::uint64_t>(timeout,x.deadline>now?x.deadline-now:0);
        o.put32(set,static_cast<std::uint32_t>(job.sockets.size()));
        for(std::size_t i=0;i<job.sockets.size();++i)o.put(set+offset+i*u,job.sockets[i].handle);
        o.put32(wait,timeout/1000);o.put32(wait+4,timeout%1000*1000);
        const auto ready=static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","select",{0,set,0,0,wait}));
        if(ep->generation!=generation)break;
        if(ready<0){(void)co_await api(o,"kernel32.dll","Sleep",{poll_interval});continue;}
        if(!ready)continue;
        std::vector<Sock> readable;
        const auto count=std::min<std::uint32_t>(o.u32(set),64);
        for(std::uint32_t i=0;i<count;++i){
            const auto handle=o.ptr(set+offset+i*u);
            for(const auto& x:job.sockets)if(x.handle==handle)readable.push_back(x);
        }
        for(const auto& x:readable){
            o.put32(length,128);
            const auto got=static_cast<std::int32_t>(co_await api(o,"ws2_32.dll","recvfrom",{x.handle,buffer,65536,0,from,length}));
            if(ep->generation!=generation)break;
            if(got<=0 || static_cast<std::uint32_t>(got)>ep->max_inbound)continue;
            const auto data=o.read(buffer,static_cast<std::size_t>(got));
            auto source=o.read(from,std::min<std::uint32_t>(o.u32(length),128));
            (void)co_await datagram(o,ep,generation,self,x,std::string(data.begin(),data.end()),std::move(source));
            if(ep->generation!=generation)break;
        }
    }
    for(const auto& x:job.sockets)(void)co_await api(o,"ws2_32.dll","closesocket",{x.handle});
    (void)co_await api(o,"ws2_32.dll","WSACleanup",{});
    co_return 0;
}
// directed Probe：以 WinHTTP POST 送到 http／https 位址，讀回應本體（上限為訊息大小上限）。
Task<std::uint32_t> http_post(Ops& o,const HttpUrl& url,const std::string& payload,std::uint32_t limit,std::string& body,std::uint32_t& status){
    const auto agent=utf16_bytes(u"WSDAPI"),host=utf16_bytes(url.host),path=utf16_bytes(url.path),verb=utf16_bytes(u"POST"),
        headers=utf16_bytes(u"Content-Type: application/soap+xml; charset=utf-8");
    const auto rounded=[](std::uint64_t n){return (n+7)&~std::uint64_t{7};};
    Scratch s(o,64+rounded(agent.size())+rounded(host.size())+rounded(path.size())+rounded(verb.size())+rounded(headers.size())+rounded(payload.size())+65536);
    std::uint64_t at=s.at+64;
    const auto place=[&](const Bytes& b){const auto a=at;o.write(a,b);at+=rounded(b.size());return a;};
    const auto p_agent=place(agent),p_host=place(host),p_path=place(path),p_verb=place(verb),p_headers=place(headers);
    const auto p_body=at;o.write(p_body,payload);at+=rounded(payload.size());
    const auto p_buffer=at;
    std::uint32_t hr=0;std::uint64_t connect=0,request=0;
    const auto session=co_await api(o,"winhttp.dll","WinHttpOpen",{p_agent,1,0,0,0});
    if(!session)co_return win32(co_await api(o,"kernel32.dll","GetLastError",{}));
    (void)co_await api(o,"winhttp.dll","WinHttpSetTimeouts",{session,directed_timeout,directed_timeout,directed_timeout,directed_timeout});
    connect=co_await api(o,"winhttp.dll","WinHttpConnect",{session,p_host,url.port,0});
    if(!connect)hr=win32(co_await api(o,"kernel32.dll","GetLastError",{}));
    if(!hr){
        request=co_await api(o,"winhttp.dll","WinHttpOpenRequest",{connect,p_verb,p_path,0,0,0,url.secure?0x00800000U:0U});
        if(!request)hr=win32(co_await api(o,"kernel32.dll","GetLastError",{}));
    }
    if(!hr){
        const auto sent=co_await api(o,"winhttp.dll","WinHttpSendRequest",{request,p_headers,0xFFFFFFFFU,p_body,payload.size(),payload.size(),0});
        if(!sent)hr=win32(co_await api(o,"kernel32.dll","GetLastError",{}));
    }
    if(!hr){
        const auto received=co_await api(o,"winhttp.dll","WinHttpReceiveResponse",{request,0});
        if(!received)hr=win32(co_await api(o,"kernel32.dll","GetLastError",{}));
    }
    if(!hr){
        o.put32(s.at,0);o.put32(s.at+4,4);
        const auto queried=co_await api(o,"winhttp.dll","WinHttpQueryHeaders",{request,0x20000013U,0,s.at,s.at+4,0}); // STATUS_CODE｜FLAG_NUMBER
        if(!queried)hr=win32(co_await api(o,"kernel32.dll","GetLastError",{}));else status=o.u32(s.at);
    }
    while(!hr){
        o.put32(s.at+8,0);
        const auto read=co_await api(o,"winhttp.dll","WinHttpReadData",{request,p_buffer,65536,s.at+8});
        if(!read){hr=win32(co_await api(o,"kernel32.dll","GetLastError",{}));break;}
        const auto got=o.u32(s.at+8);if(!got)break;
        if(body.size()+got>limit){hr=e_fail;break;}
        const auto chunk=o.read(p_buffer,got);body.append(chunk.begin(),chunk.end());
    }
    if(request)(void)co_await api(o,"winhttp.dll","WinHttpCloseHandle",{request});
    if(connect)(void)co_await api(o,"winhttp.dll","WinHttpCloseHandle",{connect});
    (void)co_await api(o,"winhttp.dll","WinHttpCloseHandle",{session});
    co_return hr;
}
Task<int> directed_probe(Ops& o,Job job){
    const auto ep=job.endpoint;const auto generation=job.generation;
    const auto self=co_await current_thread(o);
    std::string body;std::uint32_t status=0;
    auto hr=co_await http_post(o,job.url,job.payload,ep->max_inbound,body,status);
    auto search=job.search;
    if(ep->generation!=generation)co_return 0;
    if(!hr && status!=200 && status!=202)hr=e_fail;
    if(!hr && status==200){
        auto msg=parse_message(body);
        if(msg && msg->body.ns==msg->version->wsd && msg->body.local=="ProbeMatches"){
            const auto& v=*msg->version;
            for(const auto& k:msg->body.kids){
                if(k.text || k.ns!=v.wsd || k.local!="ProbeMatch")continue;
                auto entry=parse_entry(k,v);
                if(!entry.has_epr || entry.epr.address.empty())continue;
                Service service;service.entry=std::move(entry);service.headers=msg->headers;
                if(search.has_tag)service.tag=search.tag;
                service.remote=to8(job.url.host);service.instance=msg->instance;
                search.found=true;
                (void)co_await announce(o,ep,generation,self,3,std::move(service));
            }
        }
    }
    (void)co_await finish_search(o,ep,generation,self,search,hr);
    co_return 0;
}
Task<int> server_loop(Ops& o,Job job);   // 裝置主機／事件接收的 HTTP 伺服器（wsd_device_host.inc）
Task<int> run_thread(Ops& o,std::uint64_t token){
    const auto found=o.st.starting.find(token);if(found==o.st.starting.end())co_return 0;
    auto job=std::move(found->second);o.st.starting.erase(found);
    if(job.server)(void)co_await server_loop(o,std::move(job));
    else if(job.http)(void)co_await directed_probe(o,std::move(job));
    else (void)co_await receive_loop(o,std::move(job));
    co_return 0;
}

// ======== 介面 ========
std::uint32_t query(Ops& o,std::uint64_t object,std::uint64_t riid,std::uint64_t out,const Iid& own,std::uint32_t& references){
    if(!out)return e_pointer;
    o.put(out,0);if(!riid)return e_invalidarg;
    Iid iid{};o.m.read(GuestAddress{riid},iid);
    if(iid!=iid_unknown && iid!=own)return e_nointerface;
    ++references;o.put(out,object);return 0;
}
struct Announcement {std::string id,session;std::uint64_t metadata{},instance{},number{};std::vector<QName> types;std::vector<GuestUri> scopes,xaddrs;};
Announcement read_announcement(Ops& o,std::uint64_t id,std::uint64_t metadata,std::uint64_t instance,std::uint64_t number,std::uint64_t session,
                               std::uint64_t types,std::uint64_t scopes,std::uint64_t xaddrs){
    Announcement r;
    const auto text=o.text(id&o.mask());if(!text || text->empty())fail(e_invalidarg);
    r.id=to8(*text);if(!absolute_uri(r.id) || std::any_of(r.id.begin(),r.id.end(),xml_space))fail(e_invalidarg);
    if(metadata>value_limit || instance>value_limit || number>value_limit)fail(e_invalidarg);
    r.metadata=metadata;r.instance=instance;r.number=number;
    if(const auto s=o.text(session&o.mask()))r.session=to8(*s);
    r.types=read_names(o,types&o.mask());r.scopes=read_uris(o,scopes&o.mask());r.xaddrs=read_uris(o,xaddrs&o.mask());
    return r;
}
std::string entry_xml(std::string_view element,const Announcement& a,const std::string& parameters,const std::string& epr_any,const std::string& any,bool full){
    std::string out="<wsd:"+std::string(element)+">"+epr_xml(a.id,parameters,epr_any);
    if(full){
        out+=types_xml(a.types);
        if(!a.scopes.empty())out+=list_xml("Scopes",texts(a.scopes));
        if(!a.xaddrs.empty())out+=list_xml("XAddrs",texts(a.xaddrs));
        out+="<wsd:MetadataVersion>"+std::to_string(a.metadata)+"</wsd:MetadataVersion>";
    }
    return out+any+"</wsd:"+std::string(element)+">";
}
// 登錄的規則：GetScopeRule（連結記憶體字串，以 WSDFreeLinkedMemory 釋放）與 MatchBy 相同的第一個規則以 MatchScopes 逐一比對；
// 沒有相同的規則時為 nullopt。
Task<std::optional<bool>> custom_scopes(Ops& o,const std::vector<std::uint64_t>& rules,const std::string& rule,
                                        const std::vector<GuestUri>& wanted,const std::vector<GuestUri>& have){
    Scratch s(o,16);
    for(const auto r:rules){
        o.put(s.at,0);
        if(failed(co_await com(o,r,3,{s.at})))continue;
        const auto p=o.ptr(s.at);if(!p)continue;
        std::optional<std::u16string> text;
        try{text=o.text(p);}catch(const Failure&){text.reset();}
        o.unlink(p);
        if(!text || to8(*text)!=rule)continue;
        for(const auto& w:wanted){
            bool any=false;
            for(const auto& h:have){
                o.put32(s.at+8,0);
                if(!failed(co_await com(o,r,4,{w.pointer,h.pointer,s.at+8})) && o.u32(s.at+8)){any=true;break;}
            }
            if(!any)co_return false;
        }
        co_return true;
    }
    co_return std::nullopt;
}
// 登錄的規則優先，否則用內建規則。比對期間持有規則的參考（其他執行緒可能在客體呼叫之間 UnRegister）。
Task<bool> scopes_match(Ops& o,std::shared_ptr<Endpoint> ep,std::string rule,std::vector<GuestUri> wanted,std::vector<GuestUri> have){
    const auto rules=ep->rules;
    for(const auto r:rules)(void)co_await com(o,r,1,{});
    std::optional<bool> result;std::exception_ptr error;
    try{if(!rules.empty())result=co_await custom_scopes(o,rules,rule,wanted,have);}catch(...){error=std::current_exception();}
    for(const auto r:rules)(void)co_await com(o,r,2,{});
    if(error)std::rethrow_exception(error);
    if(result)co_return *result;
    co_return builtin_scopes(rule,texts(wanted),texts(have)).value_or(false);
}
Task<std::uint32_t> publisher_call(Ops& o,std::shared_ptr<Endpoint> ep,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();const auto u=o.u();
    if(name=="RegisterNotificationSink"){
        const auto sink=a[1]&mask;if(!sink)co_return e_invalidarg;
        (void)co_await com(o,sink,1,{});
        std::uint32_t hr=ep->alive?0U:e_abort;
        if(!hr && !ep->running)hr=co_await start(o,ep);
        if(!hr && !ep->alive)hr=e_abort;
        if(hr){(void)co_await com(o,sink,2,{});co_return hr;}
        ep->sinks.push_back(sink);co_return 0;
    }
    if(name=="UnRegisterNotificationSink"){
        const auto sink=a[1]&mask;if(!sink)co_return e_invalidarg;
        const auto it=std::find(ep->sinks.begin(),ep->sinks.end(),sink);if(it==ep->sinks.end())co_return e_fail;
        ep->sinks.erase(it);
        if(ep->sinks.empty())(void)co_await stop(o,ep);
        (void)co_await com(o,sink,2,{});
        co_return 0;
    }
    if(name=="RegisterScopeMatchingRule"){
        const auto rule=a[1]&mask;if(!rule)co_return e_invalidarg;
        (void)co_await com(o,rule,1,{});ep->rules.push_back(rule);co_return 0;
    }
    if(name=="UnRegisterScopeMatchingRule"){
        const auto rule=a[1]&mask;if(!rule)co_return e_invalidarg;
        const auto it=std::find(ep->rules.begin(),ep->rules.end(),rule);if(it==ep->rules.end())co_return e_invalidarg;
        ep->rules.erase(it);(void)co_await com(o,rule,2,{});co_return 0;
    }
    if(name=="Publish" || name=="PublishEx"){
        // (pszId, ullMetadataVersion, ullInstanceId, ullMessageNumber, pszSessionId, pTypesList, pScopesList, pXAddrsList
        //  [, pHeaderAny, pReferenceParameterAny, pPolicyAny, pEndpointReferenceAny, pAny])
        const bool ex=name=="PublishEx";
        const auto ann=read_announcement(o,a[1],a[2],a[3],a[4],a[5],a[6],a[7],a[8]);
        const auto headers=ex?any_xml(o,a[9]&mask):std::string(),parameters=ex?any_xml(o,a[10]&mask):std::string(),
            epr_any=ex?any_xml(o,a[12]&mask):std::string(),any=ex?any_xml(o,a[13]&mask):std::string();
        if(ep->sinks.empty() || !ep->running)co_return no_callback_active;
        co_return co_await multicast(o,ep,envelope(v2005,v2005.to,action_of(v2005,"Hello"),new_id(o),{},Sequence{ann.instance,ann.number,ann.session},
            headers,entry_xml("Hello",ann,parameters,epr_any,any,true)));
    }
    if(name=="UnPublish"){
        // (pszId, ullInstanceId, ullMessageNumber, pszSessionId, pAny)
        const auto ann=read_announcement(o,a[1],0,a[2],a[3],a[4],0,0,0);
        const auto any=any_xml(o,a[5]&mask);
        if(!ep->running)co_return e_abort;
        co_return co_await multicast(o,ep,envelope(v2005,v2005.to,action_of(v2005,"Bye"),new_id(o),{},Sequence{ann.instance,ann.number,ann.session},
            {},entry_xml("Bye",ann,{},{},any,false)));
    }
    if(name=="MatchProbe" || name=="MatchProbeEx" || name=="MatchResolve" || name=="MatchResolveEx"){
        // (pMessage, pMessageParameters, pszId, ullMetadataVersion, ullInstanceId, ullMessageNumber, pszSessionId, pTypesList,
        //  pScopesList, pXAddrsList[, pHeaderAny, pReferenceParameterAny, pPolicyAny, pEndpointReferenceAny, pAny])
        const bool probe=name.starts_with("MatchProbe"),ex=name.ends_with("Ex");
        const auto message=a[1]&mask,params=a[2]&mask;
        if(!message || !params)co_return e_invalidarg;
        const auto ann=read_announcement(o,a[3],a[4],a[5],a[6],a[7],a[8],a[9],a[10]);
        if(!probe && ann.xaddrs.empty())co_return e_invalidarg;
        const auto headers=ex?any_xml(o,a[11]&mask):std::string(),parameters=ex?any_xml(o,a[12]&mask):std::string(),
            epr_any=ex?any_xml(o,a[14]&mask):std::string(),any=ex?any_xml(o,a[15]&mask):std::string();
        if(!ep->running)co_return e_abort;
        const auto id=o.text(o.ptr(message+2*u));const auto body=o.ptr(message+10*u);
        bool match=false;
        if(probe){
            std::vector<QName> wanted;std::vector<GuestUri> scopes;std::string rule(v2005.default_rule);bool has_scopes=false;
            if(body){
                wanted=read_names(o,o.ptr(body));
                if(const auto block=o.ptr(body+u)){
                    has_scopes=true;
                    if(const auto by=o.text(o.ptr(block));by && !by->empty())rule=to8(*by);
                    scopes=read_uris(o,o.ptr(block+u));
                }
            }
            match=std::all_of(wanted.begin(),wanted.end(),[&](const QName& w){
                return std::any_of(ann.types.begin(),ann.types.end(),[&](const QName& t){return same(w,t);});});
            if(match && has_scopes)match=co_await scopes_match(o,ep,rule,scopes,ann.scopes);
        }else{
            if(!body)co_return e_invalidarg;
            const auto epr=o.ptr(body);
            const auto address=epr?o.text(o.ptr(epr)):std::nullopt;
            match=address && to8(*address)==ann.id;
        }
        if(!match)co_return 0;
        const auto remote=co_await remote_of(o,params);
        if(!remote)co_return e_invalidarg;
        const Version* v=&v2005;const auto relates=id?to8(*id):std::string();
        for(const auto& [key,version]:ep->versions)if(!relates.empty() && key==relates)v=version;
        const std::string element=probe?"ProbeMatch":"ResolveMatch";
        co_return co_await unicast(o,ep,*remote,envelope(*v,v->anonymous,action_of(*v,element+"es"),new_id(o),relates,
            Sequence{ann.instance,ann.number,ann.session},headers,"<wsd:"+element+"es>"+entry_xml(element,ann,parameters,epr_any,any,true)+"</wsd:"+element+"es>"));
    }
    co_return e_notimpl;
}
Task<std::uint32_t> provider_call(Ops& o,std::shared_ptr<Endpoint> ep,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();
    if(name=="Attach"){
        const auto sink=a[1]&mask;if(!sink)co_return e_pointer;
        if(ep->sink)co_return e_abort;
        (void)co_await com(o,sink,1,{});
        if(ep->sink){(void)co_await com(o,sink,2,{});co_return e_abort;}
        ep->sink=sink;
        if(const auto hr=co_await start(o,ep)){
            if(ep->sink==sink)ep->sink=0;
            (void)co_await com(o,sink,2,{});co_return hr;
        }
        co_return 0;
    }
    if(name=="Detach"){
        if(!ep->sink)co_return e_abort;
        (void)co_await stop(o,ep);
        if(const auto sink=std::exchange(ep->sink,0))(void)co_await com(o,sink,2,{});
        co_return 0;
    }
    if(name=="SearchById"){
        // (pszId, pszTag)
        const auto id=o.text(a[1]&mask);if(!id || id->empty())co_return e_invalidarg;
        const auto tag=o.text(a[2]&mask);
        if(!ep->sink || !ep->running)co_return e_abort;
        const auto message_id=new_id(o);
        auto payload=envelope(v2005,v2005.to,action_of(v2005,"Resolve"),message_id,{},std::nullopt,{},
            "<wsd:Resolve>"+epr_xml(to8(*id),{},{})+"</wsd:Resolve>");
        ep->searches[message_id]=Search{tag.value_or(u""),tag.has_value(),true,false,now_ms()+match_timeout};
        const auto hr=co_await multicast(o,ep,std::move(payload));
        if(hr)ep->searches.erase(message_id);
        co_return hr;
    }
    if(name=="SearchByType"){
        // (pTypesList, pScopesList, pszMatchBy, pszTag)
        const auto types=read_names(o,a[1]&mask);const auto scopes=read_uris(o,a[2]&mask);
        const auto match_by=o.text(a[3]&mask);const auto tag=o.text(a[4]&mask);
        if(match_by && !(a[2]&mask))co_return e_invalidarg;
        if(!ep->sink || !ep->running)co_return e_abort;
        std::string body="<wsd:Probe>"+types_xml(types);
        if(a[2]&mask)body+=list_xml("Scopes",texts(scopes),match_by?to8(*match_by):std::string());
        body+="</wsd:Probe>";
        const auto message_id=new_id(o);
        ep->searches[message_id]=Search{tag.value_or(u""),tag.has_value(),false,false,now_ms()+match_timeout};
        const auto hr=co_await multicast(o,ep,envelope(v2005,v2005.to,action_of(v2005,"Probe"),message_id,{},std::nullopt,{},body));
        if(hr)ep->searches.erase(message_id);
        co_return hr;
    }
    if(name=="SearchByAddress"){
        // (pszAddress, pszTag)
        const auto address=o.text(a[1]&mask);if(!address || address->empty())co_return e_invalidarg;
        const auto tag=o.text(a[2]&mask);
        const auto text=to8(*address);
        const auto url=http_url(text);const auto target=url?std::nullopt:udp_target(text);
        if(!url && !target)co_return e_invalidarg;
        if(!ep->sink || !ep->running)co_return e_abort;
        const auto message_id=new_id(o);
        Search search{tag.value_or(u""),tag.has_value(),false,false,now_ms()+(url?directed_timeout:match_timeout)};
        if(url){
            Job job{ep,ep->generation,{},true,*url,envelope(v2005,text,action_of(v2005,"Probe"),message_id,{},std::nullopt,{},"<wsd:Probe/>"),search,0,false};
            const auto token=o.st.next_token++;o.st.starting.emplace(token,std::move(job));
            const auto thread=co_await api(o,"kernel32.dll","CreateThread",{0,0,o.method("internal-wsd-discovery-thread","Run"),token,0,0});
            if(!thread){o.st.starting.erase(token);co_return e_outofmemory;}
            (void)co_await api(o,"kernel32.dll","CloseHandle",{thread});
            co_return 0;
        }
        ep->searches[message_id]=search;
        const auto hr=co_await unicast(o,ep,*target,envelope(v2005,v2005.to,action_of(v2005,"Probe"),message_id,{},std::nullopt,{},"<wsd:Probe/>"));
        if(hr)ep->searches.erase(message_id);
        co_return hr;
    }
    co_return e_notimpl;
}
Task<std::uint32_t> endpoint_call(Ops& o,bool provider,std::string_view name,std::vector<std::uint64_t> a){
    const auto mask=o.mask();const auto object=a[0]&mask;
    const auto found=o.st.endpoints.find(object);
    if(found==o.st.endpoints.end() || found->second->provider!=provider)co_return name=="AddRef" || name=="Release"?0U:e_invalidarg;
    const auto ep=found->second;
    if(name=="QueryInterface")co_return query(o,object,a[1]&mask,a[2]&mask,provider?iid_provider:iid_publisher,ep->references);
    if(name=="AddRef")co_return ++ep->references;
    if(name=="Release"){
        if(--ep->references)co_return ep->references;
        // 最終 Release：停止（含隱含的 Detach），放開接收器、範圍規則與 XML 內容。
        ep->alive=false;
        (void)co_await stop(o,ep);
        std::vector<std::uint64_t> held=ep->sinks;held.insert(held.end(),ep->rules.begin(),ep->rules.end());
        if(ep->sink)held.push_back(ep->sink);
        if(ep->context)held.push_back(ep->context);
        ep->sinks.clear();ep->rules.clear();ep->sink=ep->context=0;
        o.st.endpoints.erase(object);o.release_heap(object);
        for(const auto h:held)(void)co_await com(o,h,2,{});
        co_return 0;
    }
    if(name=="SetAddressFamily"){
        const auto family=static_cast<std::uint32_t>(a[1]);
        if(!family || (family&~3U))co_return e_invalidarg;
        if(ep->family_set || ep->running || ep->sink || !ep->sinks.empty())co_return stg_invalid_function;
        ep->family=family;ep->family_set=true;co_return 0;
    }
    if(name=="GetXMLContext"){
        const auto out=a[1]&mask;if(!out)co_return e_invalidarg;
        if(!provider && !ep->running)co_return e_abort;
        o.put(out,0);
        if(!ep->context)co_return e_abort;
        (void)co_await com(o,ep->context,1,{});o.put(out,ep->context);co_return 0;
    }
    if(provider)co_return co_await provider_call(o,ep,name,std::move(a));
    co_return co_await publisher_call(o,ep,name,std::move(a));
}
// 物件擁有的輸出：第一次取用時以連結記憶體建立（根區塊即傳回的指標），物件最終 Release 時釋放。
std::uint64_t service_output(Ops& o,Service& svc,int kind,const std::function<std::uint64_t(std::uint64_t&)>& build){
    if(const auto found=svc.outputs.find(kind);found!=svc.outputs.end())return found->second;
    std::uint64_t owner=0,value=0;
    try{value=build(owner);}catch(...){if(owner)o.unlink(owner);throw;}
    if(owner)svc.outputs.emplace(kind,owner);
    return value;
}
std::uint32_t service_call(Ops& o,std::string_view name,const std::vector<std::uint64_t>& a){
    const auto mask=o.mask();const auto object=a[0]&mask;
    const auto found=o.st.services.find(object);
    if(found==o.st.services.end())return name=="AddRef" || name=="Release"?0U:e_invalidarg;
    auto& svc=found->second;
    if(name=="QueryInterface")return query(o,object,a[1]&mask,a[2]&mask,iid_service,svc.references);
    if(name=="AddRef")return ++svc.references;
    if(name=="Release"){const auto left=svc.references-1;release_service(o,object);return left;}
    const auto out=a[1]&mask;if(!out)return e_pointer;
    const auto text=[&](int kind,const std::string& value)->std::uint64_t{
        if(value.empty())return 0;
        return service_output(o,svc,kind,[&](std::uint64_t& owner){owner=o.string(0,to16(value));return owner;});};
    if(name=="GetEndpointReference"){o.put(out,service_output(o,svc,0,[&](std::uint64_t& owner){return epr_block(o,owner,svc.entry.epr);}));return 0;}
    if(name=="GetTypes"){o.put(out,service_output(o,svc,1,[&](std::uint64_t& owner){return name_list(o,owner,svc.entry.types);}));return 0;}
    if(name=="GetScopes"){o.put(out,service_output(o,svc,2,[&](std::uint64_t& owner){return uri_list(o,owner,svc.entry.scopes);}));return 0;}
    if(name=="GetXAddrs"){o.put(out,service_output(o,svc,3,[&](std::uint64_t& owner){return uri_list(o,owner,svc.entry.xaddrs);}));return 0;}
    if(name=="GetMetadataVersion"){o.put64(out,svc.entry.metadata);return 0;}
    if(name=="GetExtendedDiscoXML"){
        const auto body=a[2]&mask;if(!body)return e_pointer;
        std::size_t budget=element_limit;
        const auto header_any=service_output(o,svc,4,[&](std::uint64_t& owner){return elements(o,owner,0,svc.headers,budget);});
        const auto body_any=service_output(o,svc,5,[&](std::uint64_t& owner){return elements(o,owner,0,svc.entry.any,budget);});
        o.put(out,header_any);o.put(body,body_any);return 0;
    }
    if(name=="GetProbeResolveTag"){
        o.put(out,svc.tag?service_output(o,svc,6,[&](std::uint64_t& owner){owner=o.string(0,*svc.tag);return owner;}):0);return 0;
    }
    if(name=="GetRemoteTransportAddress"){o.put(out,text(7,svc.remote));return 0;}
    if(name=="GetLocalTransportAddress"){o.put(out,text(8,svc.local));return 0;}
    if(name=="GetLocalInterfaceGUID"){o.write(out,Bytes(16,0));return 0;}
    if(name=="GetInstanceId"){o.put64(out,svc.instance);return 0;}
    return e_notimpl;
}
// WSDCreateDiscoveryPublisher(pContext, ppPublisher)／WSDCreateDiscoveryPublisher2(pContext, pConfigParams, dwConfigParamCount,
// ppPublisher)，提供者相同。
Task<std::uint32_t> create_endpoint(Ops& o,bool provider,bool extended,std::vector<std::uint64_t> a){
    const auto mask=o.mask();const auto context=a[0]&mask;const auto out=(extended?a[3]:a[1])&mask;
    if(!out)co_return e_pointer;
    o.put(out,0);
    if(extended){
        const auto params=a[1]&mask;const auto count=static_cast<std::uint32_t>(a[2]);
        if(count && !params)co_return e_invalidarg;
        if(count>64)co_return e_invalidarg;
        for(std::uint32_t i=0;i<count;++i){
            // WSD_CONFIG_PARAM｛configParamType, pConfigData, dwConfigDataSize｝：簽章（7 發布者、8 提供者）未支援。
            const auto type=o.u32(params+std::uint64_t{i}*(o.x86?12U:24U));
            co_return type==(provider?8U:7U)?e_notimpl:e_invalidarg;
        }
    }
    const auto table=o.vtable(provider?"internal-wsd-provider":"internal-wsd-publisher");if(!table)co_return e_outofmemory;
    std::uint64_t held=context;
    if(context)(void)co_await com(o,context,1,{});
    else{
        Scratch s(o,16);
        const auto hr=co_await service_callback::call(o.entry("wsdapi.dll","WSDXMLCreateContext"),{s.at});
        if(failed(hr))co_return hr;
        held=o.ptr(s.at);if(!held)co_return e_outofmemory;
    }
    const auto object=o.heap(o.u());
    if(!object){(void)co_await com(o,held,2,{});co_return e_outofmemory;}
    o.put(object,table);
    auto ep=std::make_shared<Endpoint>();ep->provider=provider;ep->context=held;
    o.st.endpoints.emplace(object,std::move(ep));
    o.put(out,object);
    co_return 0;
}
#include "wsd_device_types.inc"
#include "wsd_device_host.inc"
#include "wsd_device_proxy.inc"

Task<std::uint32_t> discovery_call(Ops& o,std::string_view family,std::string_view name,std::vector<std::uint64_t> a){
    std::uint32_t result=0;std::optional<std::uint32_t> error;
    try{
        if(family=="wsdapi.dll" && name.starts_with("WSDCreateDevice"))result=co_await device_call(o,family,name,std::move(a));
        else if(family=="wsdapi.dll")result=co_await create_endpoint(o,name.starts_with("WSDCreateDiscoveryProvider"),name.ends_with("2"),std::move(a));
        else if(family=="internal-wsd-publisher" || family=="internal-wsd-provider")result=co_await endpoint_call(o,family=="internal-wsd-provider",name,std::move(a));
        else if(family=="internal-wsd-discovered-service")result=service_call(o,name,a);
        else result=co_await device_call(o,family,name,std::move(a));
    }
    catch(const Failure& f){error=f.code;}
    catch(const MemoryFault&){error=e_pointer;}
    catch(const std::bad_alloc&){error=e_outofmemory;}
    co_return error?*error:result;
}
} // namespace

std::span<const WindowsServiceDescriptor> wsd_discovery_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"wsdapi.dll","WSDCreateDiscoveryPublisher",2},{"wsdapi.dll","WSDCreateDiscoveryPublisher2",4,0,0,0x4},
        {"wsdapi.dll","WSDCreateDiscoveryProvider",2},{"wsdapi.dll","WSDCreateDiscoveryProvider2",4,0,0,0x4},
        // IWSDiscoveryPublisher（ULONGLONG 參數在 x86 佔兩個堆疊槽）
        {"internal-wsd-publisher","QueryInterface",3},{"internal-wsd-publisher","AddRef",1},{"internal-wsd-publisher","Release",1},
        {"internal-wsd-publisher","SetAddressFamily",2,0,0,0x2},{"internal-wsd-publisher","RegisterNotificationSink",2},
        {"internal-wsd-publisher","UnRegisterNotificationSink",2},{"internal-wsd-publisher","Publish",9,0x1c},
        {"internal-wsd-publisher","UnPublish",6,0xc},{"internal-wsd-publisher","MatchProbe",11,0x70},
        {"internal-wsd-publisher","MatchResolve",11,0x70},{"internal-wsd-publisher","PublishEx",14,0x1c},
        {"internal-wsd-publisher","MatchProbeEx",16,0x70},{"internal-wsd-publisher","MatchResolveEx",16,0x70},
        {"internal-wsd-publisher","RegisterScopeMatchingRule",2},{"internal-wsd-publisher","UnRegisterScopeMatchingRule",2},
        {"internal-wsd-publisher","GetXMLContext",2},
        // IWSDiscoveryProvider
        {"internal-wsd-provider","QueryInterface",3},{"internal-wsd-provider","AddRef",1},{"internal-wsd-provider","Release",1},
        {"internal-wsd-provider","SetAddressFamily",2,0,0,0x2},{"internal-wsd-provider","Attach",2},{"internal-wsd-provider","Detach",1},
        {"internal-wsd-provider","SearchById",3},{"internal-wsd-provider","SearchByAddress",3},{"internal-wsd-provider","SearchByType",5},
        {"internal-wsd-provider","GetXMLContext",2},
        // IWSDiscoveredService
        {"internal-wsd-discovered-service","QueryInterface",3},{"internal-wsd-discovered-service","AddRef",1},
        {"internal-wsd-discovered-service","Release",1},{"internal-wsd-discovered-service","GetEndpointReference",2},
        {"internal-wsd-discovered-service","GetTypes",2},{"internal-wsd-discovered-service","GetScopes",2},
        {"internal-wsd-discovered-service","GetXAddrs",2},{"internal-wsd-discovered-service","GetMetadataVersion",2},
        {"internal-wsd-discovered-service","GetExtendedDiscoXML",3},{"internal-wsd-discovered-service","GetProbeResolveTag",2},
        {"internal-wsd-discovered-service","GetRemoteTransportAddress",2},{"internal-wsd-discovered-service","GetLocalTransportAddress",2},
        {"internal-wsd-discovered-service","GetLocalInterfaceGUID",2},{"internal-wsd-discovered-service","GetInstanceId",2},
        // 裝置主機與代理（wsd_device_*.inc）
        {"wsdapi.dll","WSDCreateDeviceHost",3},{"wsdapi.dll","WSDCreateDeviceHost2",5,0,0,0x8},
        {"wsdapi.dll","WSDCreateDeviceHostAdvanced",5,0,0,0x8},{"wsdapi.dll","WSDCreateDeviceProxy",4},
        {"wsdapi.dll","WSDCreateDeviceProxy2",6,0,0,0x10},{"wsdapi.dll","WSDCreateDeviceProxyAdvanced",5},
        // IWSDDeviceHost（Start 的 ULONGLONG 在 x86 佔兩個堆疊槽）
        {"internal-wsd-device-host","QueryInterface",3},{"internal-wsd-device-host","AddRef",1},{"internal-wsd-device-host","Release",1},
        {"internal-wsd-device-host","Init",5,0,0,0x10},{"internal-wsd-device-host","Start",4,0x2},{"internal-wsd-device-host","Stop",1},
        {"internal-wsd-device-host","Terminate",1},{"internal-wsd-device-host","RegisterPortType",2},{"internal-wsd-device-host","SetMetadata",5},
        {"internal-wsd-device-host","RegisterService",3},{"internal-wsd-device-host","RetireService",2},
        {"internal-wsd-device-host","AddDynamicService",7},{"internal-wsd-device-host","RemoveDynamicService",2},
        {"internal-wsd-device-host","SetServiceDiscoverable",3,0,0,0x4},{"internal-wsd-device-host","SignalEvent",4},
        // 裝置主機內部的 IWSDiscoveryPublisherNotify
        {"internal-wsd-host-sink","QueryInterface",3},{"internal-wsd-host-sink","AddRef",1},{"internal-wsd-host-sink","Release",1},
        {"internal-wsd-host-sink","ProbeHandler",3},{"internal-wsd-host-sink","ResolveHandler",3},
        // IWSDServiceMessaging
        {"internal-wsd-messaging","QueryInterface",3},{"internal-wsd-messaging","AddRef",1},{"internal-wsd-messaging","Release",1},
        {"internal-wsd-messaging","SendResponse",4},{"internal-wsd-messaging","FaultRequest",4},
        // IWSDDeviceProxy
        {"internal-wsd-device-proxy","QueryInterface",3},{"internal-wsd-device-proxy","AddRef",1},{"internal-wsd-device-proxy","Release",1},
        {"internal-wsd-device-proxy","Init",6},{"internal-wsd-device-proxy","BeginGetMetadata",2},{"internal-wsd-device-proxy","EndGetMetadata",2},
        {"internal-wsd-device-proxy","GetHostMetadata",2},{"internal-wsd-device-proxy","GetThisModelMetadata",2},
        {"internal-wsd-device-proxy","GetThisDeviceMetadata",2},{"internal-wsd-device-proxy","GetAllMetadata",2},
        {"internal-wsd-device-proxy","GetServiceProxyById",3},{"internal-wsd-device-proxy","GetServiceProxyByType",3},
        {"internal-wsd-device-proxy","GetEndpointProxy",2},
        // IWSDServiceProxyEventing（含 IWSDMetadataExchange 與 IWSDServiceProxy；作業數為 DWORD）
        {"internal-wsd-service-proxy","QueryInterface",3},{"internal-wsd-service-proxy","AddRef",1},{"internal-wsd-service-proxy","Release",1},
        {"internal-wsd-service-proxy","GetMetadata",2},{"internal-wsd-service-proxy","BeginGetMetadata",2},
        {"internal-wsd-service-proxy","EndGetMetadata",3},{"internal-wsd-service-proxy","GetServiceMetadata",2},
        {"internal-wsd-service-proxy","SubscribeToOperation",5},{"internal-wsd-service-proxy","UnsubscribeToOperation",2},
        {"internal-wsd-service-proxy","SetEventingStatusCallback",2},{"internal-wsd-service-proxy","GetEndpointProxy",2},
        {"internal-wsd-service-proxy","SubscribeToMultipleOperations",8,0,0,0x4},
        {"internal-wsd-service-proxy","BeginSubscribeToMultipleOperations",9,0,0,0x4},
        {"internal-wsd-service-proxy","EndSubscribeToMultipleOperations",6,0,0,0x4},
        {"internal-wsd-service-proxy","UnsubscribeToMultipleOperations",4,0,0,0x4},
        {"internal-wsd-service-proxy","BeginUnsubscribeToMultipleOperations",7,0,0,0x4},
        {"internal-wsd-service-proxy","EndUnsubscribeToMultipleOperations",4,0,0,0x4},
        {"internal-wsd-service-proxy","RenewMultipleOperations",7,0,0,0x4},
        {"internal-wsd-service-proxy","BeginRenewMultipleOperations",8,0,0,0x4},
        {"internal-wsd-service-proxy","EndRenewMultipleOperations",6,0,0,0x4},
        {"internal-wsd-service-proxy","GetStatusForMultipleOperations",6,0,0,0x4},
        {"internal-wsd-service-proxy","BeginGetStatusForMultipleOperations",7,0,0,0x4},
        {"internal-wsd-service-proxy","EndGetStatusForMultipleOperations",6,0,0,0x4},
        // IWSDEndpointProxy
        {"internal-wsd-endpoint-proxy","QueryInterface",3},{"internal-wsd-endpoint-proxy","AddRef",1},{"internal-wsd-endpoint-proxy","Release",1},
        {"internal-wsd-endpoint-proxy","SendOneWayRequest",3},{"internal-wsd-endpoint-proxy","SendTwoWayRequest",4},
        {"internal-wsd-endpoint-proxy","SendTwoWayRequestAsync",6},{"internal-wsd-endpoint-proxy","AbortAsyncOperation",2},
        {"internal-wsd-endpoint-proxy","ProcessFault",2},{"internal-wsd-endpoint-proxy","GetErrorInfo",2},
        {"internal-wsd-endpoint-proxy","GetFaultInfo",2},
        // IWSDAsyncResult
        {"internal-wsd-async-result","QueryInterface",3},{"internal-wsd-async-result","AddRef",1},{"internal-wsd-async-result","Release",1},
        {"internal-wsd-async-result","SetCallback",3},{"internal-wsd-async-result","SetWaitHandle",2},
        {"internal-wsd-async-result","HasCompleted",1},{"internal-wsd-async-result","GetAsyncState",2},
        {"internal-wsd-async-result","Abort",1},{"internal-wsd-async-result","GetEvent",2},{"internal-wsd-async-result","GetEndpointProxy",2},
        // 接收執行緒、directed Probe 執行緒與 HTTP 伺服器執行緒（CreateThread 的進入點，參數為啟動代號）
        {"internal-wsd-discovery-thread","Run",1},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_wsd_discovery(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!wsd_discovery_)wsd_discovery_=std::make_shared<WsdDiscoveryState>();
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(gs,m,service);
        const bool x86=x86_;const unsigned unit=x86?4U:8U;const std::uint64_t mask=x86?0xFFFFFFFFULL:~0ULL;
        const auto holder=wsd_discovery_;
        Ops o{*holder,m,x86,
            [this](std::string_view dll,std::string_view symbol){const auto stub=host_service_stub(dll,symbol);return stub.value?stub.value:resolve(dll,symbol).value;},
            [this](std::string_view family,std::string_view symbol){return resolve(family,symbol).value;},
            [this,&gs,&m,mask](std::uint64_t parent,std::uint64_t size)->std::uint64_t{
                const auto a=nested_service(gs,m,"wsdapi.dll","WSDAllocateLinkedMemory",{parent,size})&mask;
                if(a)m.write(GuestAddress{a},Bytes(static_cast<std::size_t>(size),0));
                return a;},
            [this,&gs,&m](std::uint64_t block){if(block)(void)nested_service(gs,m,"wsdapi.dll","WSDFreeLinkedMemory",{block});},
            [this,&m](std::uint64_t size){return allocate_heap(m,size);},
            [this,&gs,&m](std::uint64_t block){if(block)(void)free_heap(m,block,gs);},
            [this](std::span<std::uint8_t> bytes){(void)random_bytes(bytes);},
            [this,&m,unit,holder](std::string_view kind)->std::uint64_t{
                if(const auto found=holder->vtables.find(std::string(kind));found!=holder->vtables.end())return found->second;
                std::vector<std::string_view> methods;
                for(const auto& row:wsd_discovery_service_descriptors())if(row.family==kind)methods.push_back(row.symbol);
                const auto table=runtime_allocate(m,Bytes(methods.size()*unit,0));if(!table)return 0;
                for(std::size_t i=0;i<methods.size();++i)m.store(GuestAddress{table+i*unit},static_cast<std::uint8_t>(unit*8),resolve(kind,methods[i]).value);
                holder->vtables.emplace(std::string(kind),table);
                return table;},
            [this](std::uint64_t context){return wsdapi_context_tables(context);}};
        std::vector<std::uint64_t> a;for(unsigned i=0;i<service.arguments;++i)a.push_back(call(i));
        std::uint64_t result=0;
        if(service.family=="internal-wsd-discovery-thread")(void)co_await run_thread(o,a[0]&mask);
        else result=co_await discovery_call(o,service.family,service.symbol,std::move(a));
        call.return_to(gs,result);
        co_return std::nullopt;
    });
}

} // namespace x64arm
