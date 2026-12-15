#include "upnp_gateway.hpp"
#include "x64arm/http.hpp"
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <cstring>

namespace x64arm::upnp {
namespace {
using Clock=std::chrono::steady_clock;
constexpr std::string_view ssdp_targets[]{
    "urn:schemas-upnp-org:device:InternetGatewayDevice:1","urn:schemas-upnp-org:device:InternetGatewayDevice:2",
    "urn:schemas-upnp-org:service:WANIPConnection:1","urn:schemas-upnp-org:service:WANPPPConnection:1"};

struct Socket {
    int fd{-1};
    explicit Socket(int value):fd(value){}
    Socket(const Socket&)=delete;Socket& operator=(const Socket&)=delete;
    ~Socket(){if(fd>=0)(void)::close(fd);}
};
bool space(char c){return c==' ' || c=='\t' || c=='\r' || c=='\n';}
std::string_view trim(std::string_view s){
    while(!s.empty() && space(s.front()))s.remove_prefix(1);
    while(!s.empty() && space(s.back()))s.remove_suffix(1);
    return s;
}
bool equal_nocase(std::string_view a,std::string_view b){
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](char x,char y){
        return std::tolower(static_cast<unsigned char>(x))==std::tolower(static_cast<unsigned char>(y));});
}
std::string decode_entities(std::string_view s){
    std::string out;out.reserve(s.size());
    for(std::size_t i=0;i<s.size();){
        if(s[i]=='&'){
            constexpr std::pair<std::string_view,char> names[]{{"&amp;",'&'},{"&lt;",'<'},{"&gt;",'>'},{"&quot;",'"'},{"&apos;",'\''}};
            bool matched=false;
            for(const auto& [name,c]:names)if(s.substr(i,name.size())==name){out.push_back(c);i+=name.size();matched=true;break;}
            if(matched)continue;
        }
        out.push_back(s[i++]);
    }
    return out;
}
std::string escape_xml(std::string_view s){
    std::string out;
    for(const auto c:s){
        if(c=='&')out+="&amp;";else if(c=='<')out+="&lt;";else if(c=='>')out+="&gt;";else if(c=='"')out+="&quot;";else out.push_back(c);
    }
    return out;
}
// 開始標記：回傳 {本地名稱, 完整名稱, 標記結尾 '>' 的位置, 是否自我結束}
struct Tag {std::string_view local,full;std::size_t end{};bool empty{};};
std::optional<Tag> open_tag(std::string_view xml,std::size_t at){
    if(at+1>=xml.size() || xml[at]!='<')return std::nullopt;
    const auto c=xml[at+1];if(c=='/' || c=='?' || c=='!')return std::nullopt;
    auto q=at+1;while(q<xml.size() && !space(xml[q]) && xml[q]!='>' && xml[q]!='/')++q;
    const auto close=xml.find('>',q);if(close==std::string_view::npos)return std::nullopt;
    Tag t;t.full=xml.substr(at+1,q-at-1);t.local=t.full;
    if(const auto colon=t.local.find(':');colon!=std::string_view::npos)t.local=t.local.substr(colon+1);
    t.end=close;t.empty=close>0 && xml[close-1]=='/';
    return t;
}
// 名稱為 name 的元素（不巢狀同名）之內容
std::vector<std::string_view> elements(std::string_view xml,std::string_view name){
    std::vector<std::string_view> out;
    for(std::size_t pos=0;(pos=xml.find('<',pos))!=std::string_view::npos;){
        const auto tag=open_tag(xml,pos);
        if(!tag){++pos;continue;}
        if(tag->local!=name){pos=tag->end+1;continue;}
        if(tag->empty){out.push_back({});pos=tag->end+1;continue;}
        const auto closing="</"+std::string(tag->full)+">";
        const auto end=xml.find(closing,tag->end+1);if(end==std::string_view::npos)break;
        out.push_back(xml.substr(tag->end+1,end-tag->end-1));
        pos=end+closing.size();
    }
    return out;
}
struct UrlParts {std::string host;std::uint16_t port{80};};
std::optional<UrlParts> url_parts(std::string_view url){
    const auto scheme=url.find("://");if(scheme==std::string_view::npos)return std::nullopt;
    const bool secure=equal_nocase(url.substr(0,scheme),"https");
    if(!secure && !equal_nocase(url.substr(0,scheme),"http"))return std::nullopt;
    auto rest=url.substr(scheme+3);
    rest=rest.substr(0,std::min(rest.find('/'),rest.size()));
    if(const auto at=rest.rfind('@');at!=std::string_view::npos)rest=rest.substr(at+1);
    UrlParts p;p.port=secure?443:80;
    if(!rest.empty() && rest.front()=='[')return std::nullopt; // IGD 用戶端只處理 IPv4
    if(const auto colon=rest.rfind(':');colon!=std::string_view::npos){
        unsigned value=0;const auto digits=rest.substr(colon+1);
        const auto r=std::from_chars(digits.data(),digits.data()+digits.size(),value);
        if(r.ec!=std::errc{} || r.ptr!=digits.data()+digits.size() || value==0 || value>65535)return std::nullopt;
        p.port=static_cast<std::uint16_t>(value);rest=rest.substr(0,colon);
    }
    if(rest.empty())return std::nullopt;
    p.host=std::string(rest);return p;
}
std::optional<Ipv4> resolve_host(const std::string& host){
    if(const auto numeric=parse_ipv4(host))return numeric;
    addrinfo hints{};hints.ai_family=AF_INET;hints.ai_socktype=SOCK_STREAM;
    addrinfo* list=nullptr;
    if(::getaddrinfo(host.c_str(),nullptr,&hints,&list)!=0 || !list)return std::nullopt;
    Ipv4 out{};std::memcpy(out.data(),&reinterpret_cast<const sockaddr_in*>(list->ai_addr)->sin_addr,4);
    ::freeaddrinfo(list);return out;
}
std::int32_t remaining_ms(Clock::time_point deadline){
    const auto left=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-Clock::now()).count();
    return static_cast<std::int32_t>(std::clamp<long long>(left,1,600000));
}
}

std::optional<Ipv4> parse_ipv4(std::string_view text){
    const std::string copy(trim(text));in_addr a{};
    if(::inet_pton(AF_INET,copy.c_str(),&a)!=1)return std::nullopt;
    Ipv4 out{};std::memcpy(out.data(),&a,4);return out;
}
std::string format_ipv4(const Ipv4& a){
    return std::to_string(a[0])+"."+std::to_string(a[1])+"."+std::to_string(a[2])+"."+std::to_string(a[3]);
}
std::string resolve_url(std::string_view base,std::string_view relative){
    relative=trim(relative);
    const auto lower_starts=[&](std::string_view prefix){return relative.size()>=prefix.size() && equal_nocase(relative.substr(0,prefix.size()),prefix);};
    if(lower_starts("http://") || lower_starts("https://"))return std::string(relative);
    const auto scheme=base.find("://");
    if(scheme==std::string_view::npos)return std::string(relative);
    const auto host_end=std::min(base.find('/',scheme+3),base.size());
    const auto origin=base.substr(0,host_end);
    if(!relative.empty() && relative.front()=='/')return std::string(origin)+std::string(relative);
    auto path=base.substr(host_end);
    path=path.substr(0,std::min(path.find_first_of("?#"),path.size()));
    const auto slash=path.rfind('/');
    const auto directory=slash==std::string_view::npos?std::string_view{"/"}:path.substr(0,slash+1);
    return std::string(origin)+std::string(directory)+std::string(relative);
}
std::optional<Ipv4> local_address_toward(const Ipv4& target){
    Socket s(::socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP));if(s.fd<0)return std::nullopt;
    sockaddr_in to{};to.sin_family=AF_INET;to.sin_port=htons(1900);std::memcpy(&to.sin_addr,target.data(),4);
    if(::connect(s.fd,reinterpret_cast<const sockaddr*>(&to),sizeof to)!=0)return std::nullopt;
    sockaddr_in me{};socklen_t size=sizeof me;
    if(::getsockname(s.fd,reinterpret_cast<sockaddr*>(&me),&size)!=0)return std::nullopt;
    Ipv4 out{};std::memcpy(out.data(),&me.sin_addr,4);return out;
}
std::optional<std::string> element_text(std::string_view xml,std::string_view name){
    const auto found=elements(xml,name);
    if(found.empty())return std::nullopt;
    return decode_entities(trim(found.front()));
}

namespace {
// 描述檔中全部 WANIPConnection／WANPPPConnection 服務（文件順序），由連線狀態決定使用哪一個
std::vector<Gateway> candidates(const std::string& location,Clock::time_point deadline){
    std::vector<Gateway> out;
    const auto parts=url_parts(location);if(!parts || Clock::now()>=deadline)return out;
    HttpInput input;input.url=location;input.method="GET";
    const auto ms=remaining_ms(deadline);input.timeouts={ms,ms,ms,ms};
    const auto response=fetch_native_http(std::move(input),deadline);
    if(response.error || response.status!=200 || response.body.empty())return out;
    const std::string xml(response.body.begin(),response.body.end());
    std::string base=location;
    if(const auto url_base=element_text(xml,"URLBase");url_base && !url_base->empty())base=*url_base;
    const auto address=resolve_host(parts->host);if(!address)return out;
    const auto local=local_address_toward(*address);
    for(const auto service:elements(xml,"service")){
        const auto type=element_text(service,"serviceType");const auto control=element_text(service,"controlURL");
        if(!type || !control || control->empty())continue;
        if(!type->starts_with("urn:schemas-upnp-org:service:WANIPConnection:") && !type->starts_with("urn:schemas-upnp-org:service:WANPPPConnection:"))continue;
        if(out.size()>=8)break;
        Gateway g;g.location=location;g.service_type=*type;g.control_url=resolve_url(base,*control);g.address=*address;
        if(local)g.local=*local;
        out.push_back(std::move(g));
    }
    return out;
}
// 服務可用程度：-1 無法連線；否則 2×已連線＋有公開位址。不支援 GetStatusInfo 的服務以公開位址判斷。
int rank(const Gateway& g,Clock::time_point deadline){
    const auto step=[&]{return std::chrono::milliseconds(std::clamp<std::int32_t>(remaining_ms(deadline),1,1500));};
    if(Clock::now()>=deadline)return -1;
    const auto status=call(g,"GetStatusInfo",{},step());
    if(status.error==transport_error)return -1;
    bool connected=true;
    if(!status.error)if(const auto it=status.values.find("NewConnectionStatus");it!=status.values.end())connected=it->second=="Connected";
    if(Clock::now()>=deadline)return connected?2:0;
    const auto ip=call(g,"GetExternalIPAddress",{},step());
    if(ip.error==transport_error)return -1;
    bool external=false;
    if(!ip.error)if(const auto it=ip.values.find("NewExternalIPAddress");it!=ip.values.end())
        if(const auto parsed=parse_ipv4(it->second);parsed && *parsed!=Ipv4{})external=true;
    return (connected?2:0)+(external?1:0);
}
// 依序評估候選服務，取可用程度最高者（同分取先出現者）；已連線且有公開位址即停止
std::optional<Gateway> best(const std::vector<Gateway>& list,Clock::time_point deadline,int& score){
    std::optional<Gateway> chosen;
    for(const auto& g:list){
        const auto value=rank(g,deadline);
        if(value>score){score=value;chosen=g;}
        if(score>=3 || Clock::now()>=deadline)break;
    }
    return chosen;
}
}

std::optional<Gateway> from_description(const std::string& location,Clock::time_point deadline){
    int score=-1;
    return best(candidates(location,deadline),deadline,score);
}

std::optional<Gateway> discover(std::chrono::milliseconds budget){
    const auto start=Clock::now(),deadline=start+budget;
    // 診斷：直接使用指定的描述檔（不送 SSDP）
    if(const char* url=std::getenv("X64ARM_UPNP_GATEWAY_URL");url && *url)return from_description(url,deadline);
    Socket s(::socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP));if(s.fd<0)return std::nullopt;
    const unsigned char ttl=2;(void)::setsockopt(s.fd,IPPROTO_IP,IP_MULTICAST_TTL,&ttl,sizeof ttl);
    sockaddr_in group{};group.sin_family=AF_INET;group.sin_port=htons(1900);
    if(::inet_pton(AF_INET,"239.255.255.250",&group.sin_addr)!=1)return std::nullopt;
    // MX: 1：裝置在 0～1 秒內隨機延遲回應，收聽至少 1.2 秒；300 毫秒後重送一次以降低多播掉包
    const auto search=[&]{
        for(const auto target:ssdp_targets){
            std::string message="M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: ";
            message.append(target);message+="\r\n\r\n";
            (void)::sendto(s.fd,message.data(),message.size(),0,reinterpret_cast<const sockaddr*>(&group),sizeof group);
        }
    };
    search();
    bool resent=false;
    const auto listen_until=start+std::min<std::chrono::milliseconds>(std::max<std::chrono::milliseconds>(budget/2,std::chrono::milliseconds(1200)),budget);
    std::vector<std::string> locations;
    for(;;){
        const auto now=Clock::now();if(now>=listen_until)break;
        if(!resent && now-start>=std::chrono::milliseconds(300)){resent=true;search();}
        const auto until=resent?listen_until:std::min(listen_until,start+std::chrono::milliseconds(300));
        pollfd p{s.fd,POLLIN,0};
        const auto wait=static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(until-now).count())+1;
        if(::poll(&p,1,wait)<=0)continue;
        char buffer[2048];
        const auto n=::recv(s.fd,buffer,sizeof buffer,0);if(n<=0)continue;
        const std::string_view text(buffer,static_cast<std::size_t>(n));
        if(!text.starts_with("HTTP/1.1 200") && !text.starts_with("HTTP/1.0 200"))continue;
        for(std::size_t pos=0;pos<text.size();){
            const auto end=std::min(text.find("\r\n",pos),text.size());
            const auto line=text.substr(pos,end-pos);pos=end+2;
            const auto colon=line.find(':');if(colon==std::string_view::npos)continue;
            if(!equal_nocase(trim(line.substr(0,colon)),"location"))continue;
            const std::string value(trim(line.substr(colon+1)));
            if(!value.empty() && locations.size()<8 && std::find(locations.begin(),locations.end(),value)==locations.end())locations.push_back(value);
        }
    }
    // 各描述檔的候選服務一起評估：優先已連線且有公開位址者
    int score=-1;std::optional<Gateway> chosen;
    for(const auto& location:locations){
        if(Clock::now()>=deadline)break;
        int value=score;
        if(auto g=best(candidates(location,deadline),deadline,value);g && value>score){score=value;chosen=std::move(g);}
        if(score>=3)break;
    }
    return chosen;
}

Reply call(const Gateway& g,std::string_view action,const Arguments& arguments,std::chrono::milliseconds timeout){
    Reply reply;
    std::string body="<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
        "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:";
    body.append(action);body+=" xmlns:u=\"";body+=escape_xml(g.service_type);body+="\">";
    for(const auto& [name,value]:arguments){body+="<"+name+">";body+=escape_xml(value);body+="</"+name+">";}
    body+="</u:";body.append(action);body+="></s:Body></s:Envelope>\r\n";
    HttpInput input;input.url=g.control_url;input.method="POST";input.follow_redirects=false;
    input.headers={{"Content-Type","text/xml; charset=\"utf-8\""},{"SOAPAction","\""+g.service_type+"#"+std::string(action)+"\""}};
    input.body.assign(body.begin(),body.end());
    const auto deadline=Clock::now()+timeout;const auto ms=remaining_ms(deadline);input.timeouts={ms,ms,ms,ms};
    const auto response=fetch_native_http(std::move(input),deadline);
    if(response.error){reply.error=transport_error;return reply;}
    const std::string xml(response.body.begin(),response.body.end());
    if(response.status==200){
        const auto found=elements(xml,std::string(action)+"Response");
        if(found.empty()){reply.error=transport_error;return reply;}
        const auto inner=found.front();
        for(std::size_t pos=0;(pos=inner.find('<',pos))!=std::string_view::npos;){
            const auto tag=open_tag(inner,pos);
            if(!tag){++pos;continue;}
            if(tag->empty){reply.values[std::string(tag->local)]={};pos=tag->end+1;continue;}
            const auto closing="</"+std::string(tag->full)+">";
            const auto end=inner.find(closing,tag->end+1);if(end==std::string_view::npos)break;
            reply.values[std::string(tag->local)]=decode_entities(trim(inner.substr(tag->end+1,end-tag->end-1)));
            pos=end+closing.size();
        }
        return reply;
    }
    if(response.status==500)if(const auto code=element_text(xml,"errorCode")){
        unsigned value=0;const auto r=std::from_chars(code->data(),code->data()+code->size(),value);
        if(r.ec==std::errc{} && value){reply.error=value;return reply;}
    }
    reply.error=transport_error;return reply;
}
}
