#include "x64arm/autoproxy.hpp"
#include "x64arm/crypto.hpp"
#include "autoproxy_cache.hpp"
#include <CFNetwork/CFNetwork.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <SystemConfiguration/SCDynamicStoreCopyDHCPInfo.h>
#include <netdb.h>
#include <ifaddrs.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

namespace x64arm {
namespace {
using namespace autoproxy;
template<class T> struct Owned {
    T value{};
    ~Owned(){if(value)CFRelease(value);}
};
std::string string(CFStringRef value){
    if(!value)return {};
    std::vector<char> bytes(static_cast<std::size_t>(CFStringGetMaximumSizeForEncoding(CFStringGetLength(value),kCFStringEncodingUTF8)+1));
    return CFStringGetCString(value,bytes.data(),static_cast<CFIndex>(bytes.size()),kCFStringEncodingUTF8)?std::string(bytes.data()):std::string{};
}
void hash_field(CryptoHash& hash,std::string_view value){
    const auto size=static_cast<std::uint64_t>(value.size());
    hash.update({reinterpret_cast<const std::uint8_t*>(&size),sizeof(size)});
    hash.update({reinterpret_cast<const std::uint8_t*>(value.data()),value.size()});
}
CacheKey digest(CryptoHash& hash){
    CacheKey key{};const auto result=hash.digest();
    std::copy_n(result.begin(),key.size(),key.begin());return key;
}
CacheKey network_key(){
    CryptoHash hash("SHA256",false,{});
    ifaddrs* interfaces=nullptr;
    if(::getifaddrs(&interfaces)==0){
        const std::unique_ptr<ifaddrs,decltype(&::freeifaddrs)> owner(interfaces, ::freeifaddrs);
        std::set<std::string> addresses;
        for(const auto* item=interfaces;item;item=item->ifa_next){
            if(!item->ifa_addr || (item->ifa_addr->sa_family!=AF_INET && item->ifa_addr->sa_family!=AF_INET6))continue;
            char name[NI_MAXHOST]{};
            if(!::getnameinfo(item->ifa_addr,item->ifa_addr->sa_len,name,sizeof(name),nullptr,0,NI_NUMERICHOST))
                addresses.emplace(std::string(item->ifa_name)+":"+name);
        }
        for(const auto& address:addresses)hash_field(hash,address);
    }
    for(const auto entity:{kSCEntNetIPv4,kSCEntNetIPv6,kSCEntNetDNS}){
        const Owned<CFStringRef> path{SCDynamicStoreKeyCreateNetworkGlobalEntity(nullptr,kSCDynamicStoreDomainState,entity)};
        const Owned<CFPropertyListRef> value{path.value?SCDynamicStoreCopyValue(nullptr,path.value):nullptr};
        if(!value.value || CFGetTypeID(value.value)!=CFDictionaryGetTypeID())continue;
        const auto dictionary=static_cast<CFDictionaryRef>(value.value);
        for(const auto field:{kSCDynamicStorePropNetPrimaryInterface,kSCPropNetIPv4Router,kSCPropNetIPv6Router,kSCPropNetDNSSearchDomains,kSCPropNetDNSServerAddresses}){
            const auto element=CFDictionaryGetValue(dictionary,field);
            if(!element)continue;
            hash_field(hash,string(field));
            if(CFGetTypeID(element)==CFStringGetTypeID())hash_field(hash,string(static_cast<CFStringRef>(element)));
            else if(CFGetTypeID(element)==CFArrayGetTypeID()){
                const auto array=static_cast<CFArrayRef>(element);
                for(CFIndex i=0;i<CFArrayGetCount(array);++i){
                    const auto text=CFArrayGetValueAtIndex(array,i);
                    if(text && CFGetTypeID(text)==CFStringGetTypeID())hash_field(hash,string(static_cast<CFStringRef>(text)));
                }
            }
        }
    }
    return digest(hash);
}
CacheKey request_key(const AutoProxyInput& input,std::string_view url){
    CryptoHash hash("SHA256",false,{});
    hash_field(hash,url);
    hash_field(hash,input.http.certificate_roots);
    hash_field(hash,input.http.certificate_authorities);
    hash_field(hash,std::to_string(input.http.certificate_exceptions));
    hash_field(hash,std::to_string(input.http.secure_protocols));
    return digest(hash);
}
std::optional<Clock::time_point> expiry(const HttpResult& response,bool discovered,bool shared){
    std::optional<std::uint64_t> maximum;
    std::uint64_t age=0;
    const auto lower=[](std::string value){for(auto& c:value)if(c>='A' && c<='Z')c=static_cast<char>(c-'A'+'a');return value;};
    const auto trim=[](std::string_view value){
        const auto first=value.find_first_not_of(" \t"),last=value.find_last_not_of(" \t");
        return first==value.npos?std::string_view{}:value.substr(first,last-first+1);
    };
    const auto integer=[](std::string_view text)->std::optional<std::uint64_t>{
        if(text.size()>=2 && text.front()=='"' && text.back()=='"')text=text.substr(1,text.size()-2);
        std::uint64_t value=0;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        if(parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size())return {};
        return value;
    };
    for(const auto& [raw_name,raw_value]:response.headers){
        const auto name=lower(raw_name);
        if(name=="set-cookie" || name=="vary")return {};
        if(name=="age")age=std::max(age,integer(trim(raw_value)).value_or(0));
        if(name=="pragma" && lower(raw_value).find("no-cache")!=std::string::npos)return {};
        if(name!="cache-control")continue;
        const auto value=lower(raw_value);
        std::string_view directives=value;
        for(;;){
            const auto comma=directives.find(',');const auto directive=trim(directives.substr(0,comma));
            const auto split=directive.find('=');const auto key=trim(directive.substr(0,split));
            if(key=="no-store" || key=="no-cache" || (key=="private" && shared))return {};
            if(key=="max-age" && split!=directive.npos){
                const auto limit=integer(trim(directive.substr(split+1)));if(!limit)return {};
                maximum=maximum?std::min(*maximum,*limit):*limit;
            }
            if(comma==directives.npos)break;
            directives.remove_prefix(comma+1);
        }
    }
    const auto duration=std::min<std::uint64_t>(maximum.value_or(discovered?900:0),86400);
    if(age>=duration)return {};
    return Clock::now()+std::chrono::seconds(duration-age);
}
std::string javascript_string(const std::string& value){
    constexpr char digits[]="0123456789abcdef";std::string quoted="\"";
    for(std::size_t i=0;i<value.size();++i){const auto byte=static_cast<unsigned char>(value[i]);
        if(byte=='"' || byte=='\\'){quoted+='\\';quoted+=static_cast<char>(byte);}
        else if(byte<32){quoted+="\\u00";quoted+=digits[byte>>4];quoted+=digits[byte&15];}
        else if(byte==0xe2 && i+2<value.size() && static_cast<unsigned char>(value[i+1])==0x80 && (static_cast<unsigned char>(value[i+2])==0xa8 || static_cast<unsigned char>(value[i+2])==0xa9)){quoted+=static_cast<unsigned char>(value[i+2])==0xa8?"\\u2028":"\\u2029";i+=2;}
        else quoted+=static_cast<char>(byte);
    }
    quoted+='"';return quoted;
}
bool valid_url(const std::string& text){
    if(text.find_first_of("\r\n")!=std::string::npos)return false;
    Owned<CFURLRef> url{CFURLCreateWithBytes(nullptr,reinterpret_cast<const UInt8*>(text.data()),static_cast<CFIndex>(text.size()),kCFStringEncodingUTF8,nullptr)};
    if(!url.value)return false;
    Owned<CFStringRef> scheme{CFURLCopyScheme(url.value)},host{CFURLCopyHostName(url.value)},user{CFURLCopyUserName(url.value)};
    return scheme.value && host.value && !string(host.value).empty() && !user.value && (CFStringCompare(scheme.value,CFSTR("http"),kCFCompareCaseInsensitive)==kCFCompareEqualTo || CFStringCompare(scheme.value,CFSTR("https"),kCFCompareCaseInsensitive)==kCFCompareEqualTo);
}
std::string discover(std::uint32_t flags){
    if(flags&1){
        // 先查宿主主要介面真正取得的 DHCP option 252，不將手動 PAC 設定當成 WPAD。
        Owned<CFDictionaryRef> info{SCDynamicStoreCopyDHCPInfo(nullptr,nullptr)};
        if(info.value)if(const auto data=DHCPInfoGetOptionData(info.value,252)){
            std::string url(reinterpret_cast<const char*>(CFDataGetBytePtr(data)),static_cast<std::size_t>(CFDataGetLength(data)));
            while(!url.empty() && (url.back()==0 || url.back()=='\r' || url.back()=='\n' || url.back()==' '))url.pop_back();
            if(valid_url(url))return url;
        }
    }
    if(flags&2){
        // 使用宿主 resolver 的本機搜尋網域；只有實際解析出 WPAD 位址才交付 URL。
        addrinfo hints{};hints.ai_family=AF_INET;hints.ai_socktype=SOCK_STREAM;addrinfo* addresses=nullptr;
        const auto result=::getaddrinfo("wpad",nullptr,&hints,&addresses);
        if(addresses)::freeaddrinfo(addresses);if(!result)return "http://wpad/wpad.dat";
    }
    return {};
}
struct State {std::atomic<bool> done{},cancel{};AutoProxyResult result;};
class Task final:public NativeAutoProxy {
    std::shared_ptr<State> state_;
public:
    explicit Task(std::shared_ptr<State> state):state_(std::move(state)){}
    ~Task()override{state_->cancel.store(true);}
    bool done()const override{return state_->done.load(std::memory_order_acquire);}
    AutoProxyResult take()override{if(!done())throw std::logic_error("自動代理查詢尚未完成");return std::move(state_->result);}
    void cancel()noexcept override{state_->cancel.store(true);}
};
// 以 CFNetwork 執行 PAC 指令碼：FindProxyForURL 收到完整的 target_url 與 host；回傳清單寫入 result.entries／proxy。
// 失敗時設定 result.error 並回 false（12005 URL 無效、12166 指令碼錯誤、8 結果過多、取消時由 aborted 決定）。
template<class Aborted> bool run_pac(AutoProxyResult& result,const std::string& source,const std::string& target_url,const std::string& host,Aborted aborted){
    // CFNetwork 會省略 HTTPS URL 路徑；WinHTTP 的 PAC 則須收到客體交付的完整 URL。
    auto text=source+"\n;(function(){var original=FindProxyForURL;FindProxyForURL=function(){return original("+javascript_string(target_url)+","+javascript_string(host)+");};})();\n";
    Owned<CFStringRef> script{CFStringCreateWithBytes(nullptr,reinterpret_cast<const UInt8*>(text.data()),static_cast<CFIndex>(text.size()),kCFStringEncodingUTF8,false)};
    if(!script.value){result.error=12166;return false;}
    CFErrorRef error=nullptr;
    // CFNetwork 依目標 URL 將 PROXY 標成 HTTP／HTTPS；WinHTTP 的 scheme 則代表
    // PAC 回傳的代理協定。PAC 仍收到上方包裝保留的完整原始 URL 與 host，
    // 只以 HTTP URL 解析回傳清單，避免把 HTTP CONNECT 代理誤標為 HTTPS。
    const auto colon=target_url.find(':');if(colon==target_url.npos){result.error=12005;return false;}
    const auto parser_url="http"+target_url.substr(colon);
    Owned<CFURLRef> parser_target{CFURLCreateWithBytes(nullptr,reinterpret_cast<const UInt8*>(parser_url.data()),static_cast<CFIndex>(parser_url.size()),kCFStringEncodingUTF8,nullptr)};
    if(!parser_target.value){result.error=12005;return false;}
    Owned<CFArrayRef> proxies{CFNetworkCopyProxiesForAutoConfigurationScript(script.value,parser_target.value,&error)};Owned<CFErrorRef> owned_error{error};
    if(aborted())return false;
    if(!proxies.value){result.error=12166;return false;}
    bool legacy_finished=false;
    if(CFArrayGetCount(proxies.value)>8192){result.error=8;return false;}
    for(CFIndex i=0;i<CFArrayGetCount(proxies.value);++i){
        const auto proxy=static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(proxies.value,i));
        const auto type=static_cast<CFStringRef>(CFDictionaryGetValue(proxy,kCFProxyTypeKey));
        if(type && CFEqual(type,kCFProxyTypeNone)){result.entries.push_back({});legacy_finished=true;continue;}
        if(!type || (!CFEqual(type,kCFProxyTypeHTTP) && !CFEqual(type,kCFProxyTypeHTTPS) && !CFEqual(type,kCFProxyTypeSOCKS)))continue;
        const auto proxy_host=string(static_cast<CFStringRef>(CFDictionaryGetValue(proxy,kCFProxyHostNameKey)));
        const auto port=static_cast<CFNumberRef>(CFDictionaryGetValue(proxy,kCFProxyPortNumberKey));int number=0;
        if(proxy_host.empty() || !port || !CFNumberGetValue(port,kCFNumberIntType,&number) || number<1 || number>65535)continue;
        const auto scheme=CFEqual(type,kCFProxyTypeHTTPS)?2U:CFEqual(type,kCFProxyTypeSOCKS)?4U:1U;
        result.entries.push_back({proxy_host,scheme,static_cast<std::uint16_t>(number),true,false});
        if(!legacy_finished && scheme!=4){if(!result.proxy.empty())result.proxy+=';';result.proxy+=(proxy_host.find(':')!=proxy_host.npos?"["+proxy_host+"]":proxy_host)+":"+std::to_string(number);}
    }
    return true;
}
void evaluate(State& state,AutoProxyInput input){
    const bool service=!input.cache.process && !input.cache.session;
    const bool reusable=!input.cache.directory.empty() && !(input.flags&(service?0x100000U:0x80000U)) && !(service && input.auto_logon);
    Cache cache(input.cache);
    const auto network=input.cache.directory.empty()?CacheKey{}:network_key();
    const auto generation=cache.revision();
    const auto aborted=[&]{
        if(!state.cancel.load() && (!service || cache.revision().discard==generation.discard))return false;
        state.result.error=12017;return true;
    };
    if(input.detect_flags){
        CacheKey key{};key[0]=static_cast<std::uint8_t>(input.detect_flags);
        const auto saved=reusable?cache.read(CacheKind::Discovery,network,key,generation,Clock::now()):std::optional<std::string>{};
        state.result.script_url=saved?*saved:discover(input.detect_flags);
        if(aborted())return;
        if(reusable && !saved && !state.result.script_url.empty())
            cache.store(CacheKind::Discovery,network,key,state.result.script_url,generation,Clock::now()+std::chrono::minutes(15));
    }
    const bool discovered=!state.result.script_url.empty();
    if(state.result.script_url.empty())state.result.script_url=input.script_url;
    if(state.result.script_url.empty()){state.result.error=12180;return;}
    if(input.discovery_only)return;
    if(!valid_url(state.result.script_url)){state.result.error=12006;return;}
    if(!valid_url(input.target_url)){state.result.error=12005;return;}
    const auto kind=discovered?CacheKind::DiscoveredScript:CacheKind::HttpScript;
    const auto key=reusable?request_key(input,state.result.script_url):CacheKey{};
    auto saved=reusable?cache.read(kind,network,key,generation,Clock::now()):std::optional<std::string>{};
    std::optional<Clock::time_point> expires;
    std::string source;
    if(saved)source=std::move(*saved);
    else {
        input.http.url=state.result.script_url;input.http.method="GET";
        const auto request=start_native_http(std::move(input.http));if(!request){state.result.error=50;return;}
        while(!request->done()){if(state.cancel.load()){request->cancel();state.result.error=12017;return;}std::this_thread::sleep_for(std::chrono::milliseconds(5));}
        auto response=request->take();
        if(aborted())return;
        if(response.error || response.status!=200){state.result.error=response.status==401 || response.status==407?12015:12167;return;}
        if(reusable)expires=expiry(response,discovered,service);
        source.assign(response.body.begin(),response.body.end());
    }
    const auto script_bytes=source.size();
    if(input.flags&8){const auto begin=input.target_url.find("://");if(begin!=input.target_url.npos){const auto end=input.target_url.find_first_of("/?#",begin+3);for(auto i=begin+3;i<(end==input.target_url.npos?input.target_url.size():end);++i)if(input.target_url[i]>='A' && input.target_url[i]<='Z')input.target_url[i]+=32;}}
    Owned<CFURLRef> target{CFURLCreateWithBytes(nullptr,reinterpret_cast<const UInt8*>(input.target_url.data()),static_cast<CFIndex>(input.target_url.size()),kCFStringEncodingUTF8,nullptr)};
    if(!target.value){state.result.error=12005;return;}
    Owned<CFStringRef> target_host{CFURLCopyHostName(target.value)};
    if(!run_pac(state.result,source,input.target_url,string(target_host.value),aborted))return;
    if(state.result.entries.empty())state.result.error=12178;
    else if(expires)cache.store(kind,network,key,std::string_view(source).substr(0,script_bytes),generation,*expires);
}
}
AutoProxyResult evaluate_autoproxy_script(const std::string& source,const std::string& target_url,const std::string& host){
    AutoProxyResult result;
    if(target_url.find_first_of("\r\n")!=std::string::npos || host.find_first_of("\r\n")!=std::string::npos){result.error=12005;return result;}
    if(run_pac(result,source,target_url,host,[]{return false;}) && result.entries.empty())result.error=12178;
    return result;
}
std::shared_ptr<NativeAutoProxy> start_native_autoproxy(AutoProxyInput input){
    auto state=std::make_shared<State>();auto task=std::make_shared<Task>(state);
    std::thread([state,input=std::move(input)]()mutable{
        try{evaluate(*state,std::move(input));}catch(...){state->result.error=8;}
        state->done.store(true,std::memory_order_release);
    }).detach();return task;
}
std::uint32_t reset_native_autoproxy(const std::string& directory,std::uint32_t flags){
    Cache cache(AutoProxyCacheScope{directory});
    return cache.reset(flags,network_key(),Clock::now())?0U:12178U;
}
void close_native_autoproxy_session(const AutoProxyCacheScope& scope)noexcept{
    Cache cache(scope,false);cache.close_session();
}
}
