// dpnaddr.dll：DirectPlay8 位址物件（DirectPlay8AddressCreate、DllGetClassObject／DllCanUnloadNow 與 CLSID_DirectPlay8Address
// 的類別工廠；同一物件提供 IDirectPlay8Address 與 IDirectPlay8AddressIP）。
// - 位址是有序的元件清單（名稱不分大小寫；同名再加入時取代原值、保留位置）加上選用的使用者資料。元件型別：
//   STRING（UTF-16，含結尾 NUL）、DWORD、GUID、BINARY；STRING_ANSI 以程序 ANSI 碼頁轉成 Unicode 後存成 STRING。
//   已知鍵的型別會檢查：provider／device／applicationinstance 必須是 GUID，port／baud／traversalmode 必須是 DWORD，
//   hostname／phonenumber／stopbits／parity／flowcontrol／nameinfo／scope 必須是字串；字串大小必須剛好是（長度＋1）字元。
// - URL：x-directplay:/key=value;key=value#userdata。GUID 寫成 %7B…%7D（大寫十六進位），DWORD 為十進位；
//   %、#、;、=、{、}、空白、控制字元以 %XX 跳脫。解析時已知鍵依其型別解讀，未知鍵依值的形式判斷 GUID、DWORD 或字串；
//   BINARY 元件在 URL 中以位元組跳脫表示，解析回來會是字串。
// - IDirectPlay8AddressIP：BuildFromSockAddr 支援 AF_INET／AF_INET6；GetSockAddress 先解析數字位址，否則以宿主
//   getaddrinfo 解析主機名稱（優先 IPv4）。
// - BuildFromDirectPlay4Address 轉換 DPAID_ServiceProvider（TCP/IP、IPX、數據機、序列埠）、INet／INetW、INetPort（WORD）、
//   Phone／PhoneW、ComPort（鮑率、停止位元、同位、流量控制；COM 埠號沒有對應的 DirectPlay8 裝置 GUID，不轉換）；
//   TotalSize、LobbyProvider、Modem 名稱與未知區塊略過。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_runtime.hpp"
#include "ansi_codepage.hpp"
#include "dpnaddr_classes.hpp"
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace x64arm {
namespace {
using Guid=std::array<std::uint8_t,16>;
using Bytes=std::vector<std::uint8_t>;
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
void need(bool ok,std::uint32_t code){if(!ok)fail(code);}

constexpr std::uint32_t s_ok=0,s_false=1,e_invalidarg=0x80070057U,e_pointer=0x80004003U,e_nointerface=0x80004002U,e_outofmemory=0x8007000EU,
    class_e_noaggregation=0x80040110U,class_e_classnotavailable=0x80040111U;
constexpr std::uint32_t dpnerr_buffertoosmall=0x80158100U,dpnerr_doesnotexist=0x80158180U,dpnerr_incompleteaddress=0x80158280U,
    dpnerr_invalidhostaddress=0x80158370U,dpnerr_invalidobject=0x80158400U,dpnerr_invalidurl=0x80158450U,
    dpnsuccess_equal=0x00158005U,dpnsuccess_notequal=0x0015800AU;
constexpr std::uint32_t type_string=1,type_dword=2,type_guid=3,type_binary=4,type_string_ansi=5;

constexpr Guid make_guid(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){
    return {static_cast<std::uint8_t>(a),static_cast<std::uint8_t>(a>>8),static_cast<std::uint8_t>(a>>16),static_cast<std::uint8_t>(a>>24),
        static_cast<std::uint8_t>(b),static_cast<std::uint8_t>(b>>8),static_cast<std::uint8_t>(c),static_cast<std::uint8_t>(c>>8),
        d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7]};
}
constexpr Guid iid_unknown=make_guid(0,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Guid iid_class_factory=make_guid(1,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Guid iid_address=make_guid(0x83783300,0x4063,0x4c8a,{0x9d,0xb3,0x82,0x83,0x0a,0x7f,0xeb,0x31});
constexpr Guid iid_address_ip=make_guid(0xe5a0e990,0x2bad,0x430b,{0x87,0xda,0xa1,0x42,0xcf,0x75,0xde,0x58});
constexpr Guid sp_tcpip=make_guid(0xebfe7ba0,0x628d,0x11d2,{0xae,0x0f,0x00,0x60,0x97,0xb0,0x14,0x11});
constexpr Guid sp_ipx=make_guid(0x53934290,0x628d,0x11d2,{0xae,0x0f,0x00,0x60,0x97,0xb0,0x14,0x11});
constexpr Guid sp_serial=make_guid(0x743b5d60,0x628d,0x11d2,{0xae,0x0f,0x00,0x60,0x97,0xb0,0x14,0x11});
constexpr Guid sp_modem=make_guid(0x6d4a3650,0x628d,0x11d2,{0xae,0x0f,0x00,0x60,0x97,0xb0,0x14,0x11});
// DirectPlay 4 位址區塊
constexpr Guid dpaid_service_provider=make_guid(0x07d916c0,0xe0af,0x11cf,{0x9c,0x4e,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid dpaid_phone=make_guid(0x78ec89a0,0xe0af,0x11cf,{0x9c,0x4e,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid dpaid_phone_w=make_guid(0xba5a7a70,0x9dbf,0x11d0,{0x9c,0xc1,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid dpaid_inet=make_guid(0xc4a54da0,0xe0af,0x11cf,{0x9c,0x4e,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid dpaid_inet_w=make_guid(0xe63232a0,0x9dbf,0x11d0,{0x9c,0xc1,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid dpaid_inet_port=make_guid(0xe4524541,0x8ea5,0x11d1,{0x8a,0x96,0x00,0x60,0x97,0xb0,0x14,0x11});
constexpr Guid dpaid_com_port=make_guid(0xf2f0ce00,0xe0af,0x11cf,{0x9c,0x4e,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid dpsp_tcpip=make_guid(0x36e95ee0,0x8577,0x11cf,{0x96,0x0c,0x00,0x80,0xc7,0x53,0x4e,0x82});
constexpr Guid dpsp_ipx=make_guid(0x685bc400,0x9d2c,0x11cf,{0xa9,0xcd,0x00,0xaa,0x00,0x68,0x86,0xe3});
constexpr Guid dpsp_serial=make_guid(0x0f1d6860,0x88d9,0x11cf,{0x9c,0x4e,0x00,0xa0,0xc9,0x05,0x42,0x5e});
constexpr Guid dpsp_modem=make_guid(0x44eaa760,0xcb68,0x11cf,{0x9c,0x4e,0x00,0xa0,0xc9,0x05,0x42,0x5e});

constexpr std::u16string_view key_provider=u"provider",key_device=u"device",key_hostname=u"hostname",key_port=u"port",
    key_baud=u"baud",key_stopbits=u"stopbits",key_parity=u"parity",key_flowcontrol=u"flowcontrol",key_phonenumber=u"phonenumber";
constexpr std::array<std::u16string_view,3> guid_keys{u"provider",u"device",u"applicationinstance"};
constexpr std::array<std::u16string_view,3> dword_keys{u"port",u"baud",u"traversalmode"};
constexpr std::array<std::u16string_view,7> string_keys{u"hostname",u"phonenumber",u"stopbits",u"parity",u"flowcontrol",u"nameinfo",u"scope"};

bool same_key(std::u16string_view a,std::u16string_view b){
    if(a.size()!=b.size())return false;
    for(std::size_t i=0;i<a.size();++i)if(unicode_case_unit(a[i],false)!=unicode_case_unit(b[i],false))return false;
    return true;
}
template<std::size_t N> bool listed(const std::array<std::u16string_view,N>& keys,std::u16string_view name){
    return std::any_of(keys.begin(),keys.end(),[&](std::u16string_view k){return same_key(k,name);});
}
Bytes string_bytes(std::u16string_view text){return utf16_bytes(text);} // 含結尾 NUL
std::u16string bytes_text(const Bytes& data){
    std::u16string out;for(std::size_t i=0;i+1<data.size();i+=2)out.push_back(static_cast<char16_t>(data[i]|(data[i+1]<<8)));
    while(!out.empty() && out.back()==0)out.pop_back();
    return out;
}
Bytes dword_bytes(std::uint32_t v){return {static_cast<std::uint8_t>(v),static_cast<std::uint8_t>(v>>8),static_cast<std::uint8_t>(v>>16),static_cast<std::uint8_t>(v>>24)};}
std::uint32_t le32(const std::uint8_t* p){
    return static_cast<std::uint32_t>(p[0])|(static_cast<std::uint32_t>(p[1])<<8)|(static_cast<std::uint32_t>(p[2])<<16)|(static_cast<std::uint32_t>(p[3])<<24);
}
std::uint32_t bytes_dword(const Bytes& d){return d.size()<4?0U:le32(d.data());}

struct Component {std::u16string name;std::uint32_t type{};Bytes data;};
struct Address {
    std::vector<Component> components;std::optional<Bytes> user;
    const Component* find(std::u16string_view name) const {
        for(const auto& c:components)if(same_key(c.name,name))return &c;
        return nullptr;
    }
    void set(std::u16string_view name,std::uint32_t type,Bytes data){
        for(auto& c:components)if(same_key(c.name,name)){c.type=type;c.data=std::move(data);return;}
        components.push_back({std::u16string(name),type,std::move(data)});
    }
};

// 已知鍵的型別檢查；字串與 ANSI 字串都算字串。
bool type_allowed(std::u16string_view name,std::uint32_t type){
    if(listed(guid_keys,name))return type==type_guid;
    if(listed(dword_keys,name))return type==type_dword;
    if(listed(string_keys,name))return type==type_string || type==type_string_ansi;
    return true;
}
bool reserved(char16_t c){return c<=0x20 || c==0x7f || c==u'%' || c==u'#' || c==u';' || c==u'=' || c==u'{' || c==u'}';}
void escape_unit(std::u16string& out,char16_t c){
    if(c<0x100 && reserved(c)){
        constexpr char16_t hex[]=u"0123456789ABCDEF";
        out.push_back(u'%');out.push_back(hex[(c>>4)&15]);out.push_back(hex[c&15]);
    }else out.push_back(c);
}
void escape_byte(std::u16string& out,std::uint8_t b){
    if(b>=0x80){constexpr char16_t hex[]=u"0123456789ABCDEF";out.push_back(u'%');out.push_back(hex[b>>4]);out.push_back(hex[b&15]);}
    else escape_unit(out,b);
}
std::u16string guid_text(const Guid& g){
    // {XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}，大寫
    constexpr char16_t hex[]=u"0123456789ABCDEF";
    constexpr std::array<unsigned,16> order{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    std::u16string out=u"{";
    for(unsigned i=0;i<16;++i){if(i==4 || i==6 || i==8 || i==10)out.push_back(u'-');out.push_back(hex[g[order[i]]>>4]);out.push_back(hex[g[order[i]]&15]);}
    out.push_back(u'}');return out;
}
std::optional<Guid> parse_guid(std::u16string_view t){
    if(t.size()!=38 || t.front()!=u'{' || t.back()!=u'}')return std::nullopt;
    constexpr std::array<unsigned,16> order{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    Guid g{};std::size_t at=1;
    for(unsigned i=0;i<16;++i){
        if(i==4 || i==6 || i==8 || i==10){if(t[at]!=u'-')return std::nullopt;++at;}
        unsigned v=0;
        for(int k=0;k<2;++k){
            const auto c=t[at++];unsigned d=0;
            if(c>=u'0' && c<=u'9')d=c-u'0';else if(c>=u'a' && c<=u'f')d=c-u'a'+10;else if(c>=u'A' && c<=u'F')d=c-u'A'+10;else return std::nullopt;
            v=v*16+d;
        }
        g[order[i]]=static_cast<std::uint8_t>(v);
    }
    return at==37?std::optional<Guid>{g}:std::nullopt;
}
std::optional<std::uint32_t> parse_dword(std::u16string_view t){
    if(t.empty() || t.size()>10)return std::nullopt;
    std::uint64_t v=0;for(const auto c:t){if(c<u'0' || c>u'9')return std::nullopt;v=v*10+(c-u'0');}
    if(v>UINT32_MAX)return std::nullopt;
    return static_cast<std::uint32_t>(v);
}
std::u16string url_of(const Address& a){
    std::u16string out=u"x-directplay:/";bool first=true;
    for(const auto& c:a.components){
        if(!first)out.push_back(u';');first=false;
        for(const auto ch:c.name)escape_unit(out,ch);
        out.push_back(u'=');
        switch(c.type){
        case type_dword:{const auto v=bytes_dword(c.data);const auto s=std::to_string(v);out.append(s.begin(),s.end());break;}
        case type_guid:{Guid g{};std::copy_n(c.data.begin(),std::min<std::size_t>(16,c.data.size()),g.begin());const auto t=guid_text(g);
            out+=u"%7B";out.append(t.substr(1,36));out+=u"%7D";break;}
        case type_string:for(const auto ch:bytes_text(c.data))escape_unit(out,ch);break;
        default:for(const auto b:c.data)escape_byte(out,b);break; // BINARY：逐位元組
        }
    }
    if(a.user){out.push_back(u'#');for(const auto b:*a.user)escape_byte(out,b);}
    return out;
}
// %XX 還原；格式錯誤回空值。
std::optional<std::u16string> unescape(std::u16string_view t){
    std::u16string out;
    for(std::size_t i=0;i<t.size();++i){
        if(t[i]!=u'%'){out.push_back(t[i]);continue;}
        if(i+2>=t.size())return std::nullopt;
        unsigned v=0;
        for(int k=1;k<=2;++k){
            const auto c=t[i+static_cast<std::size_t>(k)];unsigned d=0;
            if(c>=u'0' && c<=u'9')d=c-u'0';else if(c>=u'a' && c<=u'f')d=c-u'a'+10;else if(c>=u'A' && c<=u'F')d=c-u'A'+10;else return std::nullopt;
            v=v*16+d;
        }
        out.push_back(static_cast<char16_t>(v));i+=2;
    }
    return out;
}
std::optional<Address> parse_url(std::u16string_view url){
    constexpr std::u16string_view header=u"x-directplay:/";
    if(url.size()<header.size() || !same_key(url.substr(0,header.size()),header))return std::nullopt;
    url.remove_prefix(header.size());
    Address a;
    if(const auto hash=url.find(u'#');hash!=std::u16string_view::npos){
        const auto user=unescape(url.substr(hash+1));if(!user)return std::nullopt;
        Bytes data;for(const auto c:*user){if(c>0xff)return std::nullopt;data.push_back(static_cast<std::uint8_t>(c));}
        a.user=std::move(data);url=url.substr(0,hash);
    }
    while(!url.empty()){
        const auto end=std::min(url.find(u';'),url.size());
        const auto part=url.substr(0,end);url.remove_prefix(std::min(end+1,url.size()));
        if(part.empty())continue;
        const auto eq=part.find(u'=');if(eq==std::u16string_view::npos || eq==0)return std::nullopt;
        const auto name=unescape(part.substr(0,eq)),value=unescape(part.substr(eq+1));
        if(!name || !value || name->empty() || name->find(u'\0')!=std::u16string::npos)return std::nullopt;
        if(listed(guid_keys,*name)){const auto g=parse_guid(*value);if(!g)return std::nullopt;a.set(*name,type_guid,Bytes(g->begin(),g->end()));}
        else if(listed(dword_keys,*name)){const auto v=parse_dword(*value);if(!v)return std::nullopt;a.set(*name,type_dword,dword_bytes(*v));}
        else if(listed(string_keys,*name)){if(value->find(u'\0')!=std::u16string::npos)return std::nullopt;a.set(*name,type_string,string_bytes(*value));}
        else if(value->find(u'\0')!=std::u16string::npos){
            // 含 NUL 的值只會來自 BINARY 元件的逐位元組跳脫：還原成 BINARY
            Bytes raw;for(const auto c:*value){if(c>0xff)return std::nullopt;raw.push_back(static_cast<std::uint8_t>(c));}
            a.set(*name,type_binary,std::move(raw));
        }
        else if(const auto g=parse_guid(*value))a.set(*name,type_guid,Bytes(g->begin(),g->end()));
        else if(const auto v=parse_dword(*value))a.set(*name,type_dword,dword_bytes(*v));
        else a.set(*name,type_string,string_bytes(*value));
    }
    return a;
}
std::optional<Guid> guid_of(const Address& a,std::u16string_view key){
    const auto* c=a.find(key);if(!c || c->type!=type_guid || c->data.size()!=16)return std::nullopt;
    Guid g{};std::copy(c->data.begin(),c->data.end(),g.begin());return g;
}
std::optional<std::uint32_t> dword_of(const Address& a,std::u16string_view key){
    const auto* c=a.find(key);if(!c || c->type!=type_dword || c->data.size()!=4)return std::nullopt;
    return bytes_dword(c->data);
}
std::optional<std::u16string> string_of(const Address& a,std::u16string_view key){
    const auto* c=a.find(key);if(!c || c->type!=type_string)return std::nullopt;
    return bytes_text(c->data);
}
std::string narrow_ascii(std::u16string_view t){std::string out;for(const auto c:t){if(c>0x7f)return {};out.push_back(static_cast<char>(c));}return out;}

// 主機名稱解析成 SOCKADDR_IN／SOCKADDR_IN6（Windows 版面：family 為小端 WORD）。
std::optional<Bytes> socket_address(std::u16string_view host,std::uint16_t port){
    const auto text=narrow_ascii(host);
    Bytes v4(16,0),v6(28,0);
    const auto fill4=[&](const in_addr& a){v4[0]=2;v4[2]=static_cast<std::uint8_t>(port>>8);v4[3]=static_cast<std::uint8_t>(port);std::memcpy(v4.data()+4,&a,4);return v4;};
    const auto fill6=[&](const in6_addr& a,std::uint32_t scope){
        v6[0]=23;v6[2]=static_cast<std::uint8_t>(port>>8);v6[3]=static_cast<std::uint8_t>(port);std::memcpy(v6.data()+8,&a,16);
        for(unsigned i=0;i<4;++i)v6[24+i]=static_cast<std::uint8_t>(scope>>(8*i));
        return v6;
    };
    if(text.empty())return std::nullopt;
    in_addr a4{};if(inet_pton(AF_INET,text.c_str(),&a4)==1)return fill4(a4);
    in6_addr a6{};if(inet_pton(AF_INET6,text.c_str(),&a6)==1)return fill6(a6,0);
    addrinfo hints{};hints.ai_family=AF_UNSPEC;hints.ai_socktype=SOCK_DGRAM;
    addrinfo* list=nullptr;
    if(getaddrinfo(text.c_str(),nullptr,&hints,&list)!=0 || !list)return std::nullopt;
    std::optional<Bytes> result;
    for(auto* p=list;p && !result;p=p->ai_next)if(p->ai_family==AF_INET)result=fill4(reinterpret_cast<sockaddr_in*>(p->ai_addr)->sin_addr);
    for(auto* p=list;p && !result;p=p->ai_next)if(p->ai_family==AF_INET6){
        const auto* s6=reinterpret_cast<sockaddr_in6*>(p->ai_addr);result=fill6(s6->sin6_addr,s6->sin6_scope_id);
    }
    freeaddrinfo(list);
    return result;
}
}

struct DpnaddrState {
    std::map<std::uint64_t,std::pair<Address,std::uint32_t>> objects; // 區塊位址 → 位址與參考計數
    std::map<std::uint64_t,std::uint32_t> factories;
    std::map<std::string,std::uint64_t,std::less<>> vtables;
    std::uint32_t locks{};
};

std::span<const WindowsServiceDescriptor> dpnaddr_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"dpnaddr.dll","DirectPlay8AddressCreate",3},{"dpnaddr.dll","DllGetClassObject",3},{"dpnaddr.dll","DllCanUnloadNow",0},
        {"internal-dpnaddr-address","QueryInterface",3},{"internal-dpnaddr-address","AddRef",1},{"internal-dpnaddr-address","Release",1},
        {"internal-dpnaddr-address","BuildFromURLW",2},{"internal-dpnaddr-address","BuildFromURLA",2},{"internal-dpnaddr-address","Duplicate",2},
        {"internal-dpnaddr-address","SetEqual",2},{"internal-dpnaddr-address","IsEqual",2},{"internal-dpnaddr-address","Clear",1},
        {"internal-dpnaddr-address","GetURLW",3},{"internal-dpnaddr-address","GetURLA",3},{"internal-dpnaddr-address","GetSP",2},
        {"internal-dpnaddr-address","GetUserData",3},{"internal-dpnaddr-address","SetSP",2},{"internal-dpnaddr-address","SetUserData",3},
        {"internal-dpnaddr-address","GetNumComponents",2},{"internal-dpnaddr-address","GetComponentByName",5},
        {"internal-dpnaddr-address","GetComponentByIndex",7},{"internal-dpnaddr-address","AddComponent",5},
        {"internal-dpnaddr-address","GetDevice",2},{"internal-dpnaddr-address","SetDevice",2},
        {"internal-dpnaddr-address","BuildFromDirectPlay4Address",3},
        {"internal-dpnaddr-ip","QueryInterface",3},{"internal-dpnaddr-ip","AddRef",1},{"internal-dpnaddr-ip","Release",1},
        {"internal-dpnaddr-ip","BuildFromSockAddr",2},{"internal-dpnaddr-ip","BuildAddress",3},{"internal-dpnaddr-ip","BuildLocalAddress",3},
        {"internal-dpnaddr-ip","GetSockAddress",3},{"internal-dpnaddr-ip","GetLocalAddress",3},{"internal-dpnaddr-ip","GetAddress",4},
        {"internal-dpnaddr-factory","QueryInterface",3},{"internal-dpnaddr-factory","AddRef",1},{"internal-dpnaddr-factory","Release",1},
        {"internal-dpnaddr-factory","CreateInstance",4},{"internal-dpnaddr-factory","LockServer",2},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_dpnaddr(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const std::string_view family=service.family,name=service.symbol;
    const auto done=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!dpnaddr_)dpnaddr_=std::make_shared<DpnaddrState>();
    auto& s=*dpnaddr_;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));};
    const auto store32=[&](std::uint64_t p,std::uint32_t v){memory.store(GuestAddress{p},32,v);};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},bits,v);};
    const auto read_guid=[&](std::uint64_t p){Guid g{};memory.read(GuestAddress{p},g);return g;};
    const auto read_bytes=[&](std::uint64_t p,std::size_t n){Bytes b(n);if(n)memory.read(GuestAddress{p},b);return b;};
    const auto write_bytes=[&](std::uint64_t p,const Bytes& b){if(!b.empty())memory.write(GuestAddress{p},b);};
    const auto vtable=[&](std::string_view f)->std::uint64_t{const auto table=dpnaddr_vtable(memory,f);need(table!=0,e_outofmemory);return table;};
    // 物件區塊：[IDirectPlay8Address vtable][IDirectPlay8AddressIP vtable]
    const auto create=[&](Address address)->std::uint64_t{
        need(s.objects.size()<65536,e_outofmemory);
        const auto first=vtable("internal-dpnaddr-address"),second=vtable("internal-dpnaddr-ip");
        const auto block=allocate_heap(memory,2ULL*unit);need(block!=0,e_outofmemory);
        put_pointer(block,first);put_pointer(block+unit,second);
        s.objects.emplace(block,std::pair{std::move(address),1U});
        return block;
    };
    const auto interface_of=[&](std::uint64_t block,const Guid& iid)->std::uint64_t{
        if(iid==iid_unknown || iid==iid_address)return block;
        if(iid==iid_address_ip)return block+unit;
        return 0;
    };
    const auto release_object=[&](std::uint64_t block){s.objects.erase(block);(void)free_heap(memory,block,state);};
    // 客體指標可以是任一介面；找回物件區塊
    const auto object_of=[&](std::uint64_t p)->decltype(s.objects)::iterator{
        if(auto found=s.objects.find(p);found!=s.objects.end())return found;
        if(p>=unit)if(auto found=s.objects.find(p-unit);found!=s.objects.end())return found;
        return s.objects.end();
    };
    try{
        if(family=="dpnaddr.dll"){
            if(name=="DllCanUnloadNow")return done(s.objects.empty() && s.factories.empty() && !s.locks?s_ok:s_false);
            if(name=="DllGetClassObject"){
                const auto out=arg(2);need(out!=0,e_pointer);put_pointer(out,0);
                need(arg(0)!=0 && arg(1)!=0,e_pointer);
                if(read_guid(arg(0))!=dpnaddr::classes[0].id)return done(class_e_classnotavailable);
                const auto iid=read_guid(arg(1));
                if(iid!=iid_class_factory && iid!=iid_unknown)return done(e_nointerface);
                need(s.factories.size()<65536,e_outofmemory);
                const auto block=allocate_heap(memory,unit);need(block!=0,e_outofmemory);
                put_pointer(block,vtable("internal-dpnaddr-factory"));s.factories.emplace(block,1U);
                put_pointer(out,block);return done(s_ok);
            }
            // DirectPlay8AddressCreate(pcIID, ppvInterface, pUnknown)
            const auto out=arg(1);need(out!=0 && arg(0)!=0,e_pointer);put_pointer(out,0);
            if(arg(2))return done(class_e_noaggregation);
            const auto iid=read_guid(arg(0));
            if(iid!=iid_unknown && iid!=iid_address && iid!=iid_address_ip)return done(e_nointerface);
            const auto block=create({});
            put_pointer(out,interface_of(block,iid));return done(s_ok);
        }
        if(family=="internal-dpnaddr-factory"){
            const auto found=s.factories.find(arg(0));
            if(found==s.factories.end())return done(e_pointer);
            if(name=="AddRef")return done(++found->second);
            if(name=="Release"){
                const auto count=--found->second;
                if(!count){s.factories.erase(found);(void)free_heap(memory,arg(0),state);}
                return done(count);
            }
            if(name=="QueryInterface"){
                const auto out=arg(2);need(out!=0,e_pointer);put_pointer(out,0);need(arg(1)!=0,e_pointer);
                const auto iid=read_guid(arg(1));
                if(iid!=iid_class_factory && iid!=iid_unknown)return done(e_nointerface);
                ++found->second;put_pointer(out,arg(0));return done(s_ok);
            }
            if(name=="LockServer"){if(arg(1))++s.locks;else if(s.locks)--s.locks;return done(s_ok);}
            // CreateInstance(pUnkOuter, riid, ppv)
            const auto out=arg(3);need(out!=0,e_pointer);put_pointer(out,0);
            if(arg(1))return done(class_e_noaggregation);
            need(arg(2)!=0,e_pointer);
            const auto iid=read_guid(arg(2));
            if(iid!=iid_unknown && iid!=iid_address && iid!=iid_address_ip)return done(e_nointerface);
            const auto block=create({});
            put_pointer(out,interface_of(block,iid));return done(s_ok);
        }

        // ── 位址物件 ──
        const bool ip=family=="internal-dpnaddr-ip";
        const auto block=arg(0)-(ip?unit:0U);
        const auto found=s.objects.find(block);
        if(found==s.objects.end())return done(dpnerr_invalidobject);
        auto& address=found->second.first;auto& refs=found->second.second;
        if(name=="AddRef")return done(++refs);
        if(name=="Release"){const auto count=--refs;if(!count)release_object(block);return done(count);}
        if(name=="QueryInterface"){
            const auto out=arg(2);need(out!=0,e_pointer);put_pointer(out,0);need(arg(1)!=0,e_pointer);
            const auto result=interface_of(block,read_guid(arg(1)));
            if(!result)return done(e_nointerface);
            ++refs;put_pointer(out,result);return done(s_ok);
        }
        const auto set_guid=[&](std::u16string_view key,std::uint64_t p){need(p!=0,e_pointer);const auto g=read_guid(p);address.set(key,type_guid,Bytes(g.begin(),g.end()));};
        const auto get_guid=[&](std::u16string_view key,std::uint64_t p){
            need(p!=0,e_pointer);const auto g=guid_of(address,key);if(!g)return dpnerr_doesnotexist;
            memory.write(GuestAddress{p},*g);return s_ok;
        };
        if(ip){
            if(name=="BuildFromSockAddr"){
                const auto p=arg(1);need(p!=0,e_pointer);
                const auto family_code=static_cast<std::uint16_t>(memory.load(GuestAddress{p},16));
                std::u16string host;std::uint16_t port=0;
                char text[INET6_ADDRSTRLEN]{};
                if(family_code==2){
                    const auto raw=read_bytes(p,8);port=static_cast<std::uint16_t>((raw[2]<<8)|raw[3]);
                    in_addr a{};std::memcpy(&a,raw.data()+4,4);need(inet_ntop(AF_INET,&a,text,sizeof text)!=nullptr,e_invalidarg);
                }else if(family_code==23){
                    const auto raw=read_bytes(p,24);port=static_cast<std::uint16_t>((raw[2]<<8)|raw[3]);
                    in6_addr a{};std::memcpy(&a,raw.data()+8,16);need(inet_ntop(AF_INET6,&a,text,sizeof text)!=nullptr,e_invalidarg);
                }else return done(e_invalidarg);
                for(const char* c=text;*c;++c)host.push_back(static_cast<char16_t>(*c));
                Address next;next.set(key_provider,type_guid,Bytes(sp_tcpip.begin(),sp_tcpip.end()));
                next.set(key_hostname,type_string,string_bytes(host));next.set(key_port,type_dword,dword_bytes(port));
                address=std::move(next);return done(s_ok);
            }
            if(name=="BuildAddress"){
                need(arg(1)!=0,e_pointer);const auto host=read_utf16(memory,GuestAddress{arg(1)});
                if(host.empty())return done(e_invalidarg);
                Address next;next.set(key_provider,type_guid,Bytes(sp_tcpip.begin(),sp_tcpip.end()));
                next.set(key_hostname,type_string,string_bytes(host));next.set(key_port,type_dword,dword_bytes(static_cast<std::uint16_t>(arg(2))));
                address=std::move(next);return done(s_ok);
            }
            if(name=="BuildLocalAddress"){
                need(arg(1)!=0,e_pointer);const auto adapter=read_guid(arg(1));
                Address next;next.set(key_provider,type_guid,Bytes(sp_tcpip.begin(),sp_tcpip.end()));
                next.set(key_device,type_guid,Bytes(adapter.begin(),adapter.end()));next.set(key_port,type_dword,dword_bytes(static_cast<std::uint16_t>(arg(2))));
                address=std::move(next);return done(s_ok);
            }
            if(name=="GetSockAddress"){
                const auto p=arg(1),size=arg(2);need(size!=0,e_pointer);
                const auto host=string_of(address,key_hostname);const auto port=dword_of(address,key_port);
                if(!host || !port)return done(dpnerr_incompleteaddress);
                const auto raw=socket_address(*host,static_cast<std::uint16_t>(*port));
                if(!raw)return done(dpnerr_invalidhostaddress);
                const auto capacity=load32(size);store32(size,static_cast<std::uint32_t>(raw->size()));
                if(!p || capacity<raw->size())return done(dpnerr_buffertoosmall);
                write_bytes(p,*raw);return done(s_ok);
            }
            if(name=="GetLocalAddress"){
                need(arg(1)!=0 && arg(2)!=0,e_pointer);
                const auto device=guid_of(address,key_device);const auto port=dword_of(address,key_port);
                if(!device || !port)return done(dpnerr_incompleteaddress);
                memory.write(GuestAddress{arg(1)},*device);memory.store(GuestAddress{arg(2)},16,*port&0xffffU);return done(s_ok);
            }
            if(name=="GetAddress"){
                const auto buffer=arg(1),length=arg(2),port_out=arg(3);need(length!=0 && port_out!=0,e_pointer);
                const auto host=string_of(address,key_hostname);const auto port=dword_of(address,key_port);
                if(!host || !port)return done(dpnerr_incompleteaddress);
                const auto capacity=load32(length);const auto needed=static_cast<std::uint32_t>(host->size()+1);
                store32(length,needed);
                if(!buffer || capacity<needed)return done(dpnerr_buffertoosmall);
                write_bytes(buffer,string_bytes(*host));memory.store(GuestAddress{port_out},16,*port&0xffffU);return done(s_ok);
            }
            throw HostCallFault("DirectPlay8AddressIP 方法不明");
        }
        if(name=="Clear"){address={};return done(s_ok);}
        if(name=="BuildFromURLW" || name=="BuildFromURLA"){
            need(arg(1)!=0,e_pointer);
            std::u16string url;
            if(name=="BuildFromURLW")url=read_utf16(memory,GuestAddress{arg(1)},1U<<20);
            else {std::string narrow;try{narrow=read_ansi(memory,arg(1),1U<<20);}catch(const HostCallFault&){return done(dpnerr_invalidurl);}url=ansi_to_utf16_lossy(narrow);}
            auto parsed=parse_url(url);if(!parsed)return done(dpnerr_invalidurl);
            address=std::move(*parsed);return done(s_ok);
        }
        if(name=="GetURLW" || name=="GetURLA"){
            const auto buffer=arg(1),count=arg(2);need(count!=0,e_pointer);
            const auto url=url_of(address);const auto capacity=load32(count);
            if(name=="GetURLW"){
                const auto needed=static_cast<std::uint32_t>(url.size()+1);store32(count,needed);
                if(!buffer || capacity<needed)return done(dpnerr_buffertoosmall);
                write_bytes(buffer,string_bytes(url));return done(s_ok);
            }
            auto wide_url=url;replace_lone_surrogates(wide_url); // 與 WideCharToMultiByte 不帶嚴格旗標相同：孤立代理字元換成替代字元
            auto text=utf16_to_ansi(wide_url);const auto needed=static_cast<std::uint32_t>(text.size()+1);store32(count,needed);
            if(!buffer || capacity<needed)return done(dpnerr_buffertoosmall);
            Bytes out(text.begin(),text.end());out.push_back(0);write_bytes(buffer,out);return done(s_ok);
        }
        if(name=="Duplicate"){
            const auto out=arg(1);need(out!=0,e_pointer);put_pointer(out,0);
            auto copy=address;put_pointer(out,create(std::move(copy)));return done(s_ok);
        }
        if(name=="SetEqual" || name=="IsEqual"){
            need(arg(1)!=0,e_pointer);
            const auto other=object_of(arg(1));if(other==s.objects.end())return done(dpnerr_invalidobject);
            if(name=="SetEqual"){if(other->first!=block)address=other->second.first;return done(s_ok);}
            const auto a=url_of(address),b=url_of(other->second.first);
            return done(same_key(a,b)?dpnsuccess_equal:dpnsuccess_notequal);
        }
        if(name=="GetSP")return done(get_guid(key_provider,arg(1)));
        if(name=="SetSP"){set_guid(key_provider,arg(1));return done(s_ok);}
        if(name=="GetDevice")return done(get_guid(key_device,arg(1)));
        if(name=="SetDevice"){set_guid(key_device,arg(1));return done(s_ok);}
        if(name=="SetUserData"){
            const auto p=arg(1);const auto size=static_cast<std::uint32_t>(arg(2));
            if(!size){address.user.reset();return done(s_ok);}
            need(p!=0,e_pointer);need(size<=(1U<<20),e_invalidarg);
            address.user=read_bytes(p,size);return done(s_ok);
        }
        if(name=="GetUserData"){
            const auto p=arg(1),size=arg(2);need(size!=0,e_pointer);
            if(!address.user)return done(dpnerr_doesnotexist);
            const auto capacity=load32(size);store32(size,static_cast<std::uint32_t>(address.user->size()));
            if(capacity<address.user->size() || (!p && !address.user->empty()))return done(dpnerr_buffertoosmall);
            write_bytes(p,*address.user);return done(s_ok);
        }
        if(name=="GetNumComponents"){need(arg(1)!=0,e_pointer);store32(arg(1),static_cast<std::uint32_t>(address.components.size()));return done(s_ok);}
        if(name=="GetComponentByName"){
            const auto p=arg(1),buffer=arg(2),size=arg(3),type=arg(4);need(p!=0 && size!=0 && type!=0,e_pointer);
            const auto key=read_utf16(memory,GuestAddress{p});
            const auto* c=address.find(key);if(!c)return done(dpnerr_doesnotexist);
            const auto capacity=load32(size);store32(size,static_cast<std::uint32_t>(c->data.size()));
            if(capacity<c->data.size() || (!buffer && !c->data.empty()))return done(dpnerr_buffertoosmall);
            write_bytes(buffer,c->data);store32(type,c->type);return done(s_ok);
        }
        if(name=="GetComponentByIndex"){
            const auto index=static_cast<std::uint32_t>(arg(1));const auto key=arg(2),key_length=arg(3),buffer=arg(4),size=arg(5),type=arg(6);
            need(key_length!=0 && size!=0 && type!=0,e_pointer);
            if(index>=address.components.size())return done(dpnerr_doesnotexist);
            const auto& c=address.components[index];
            const auto key_capacity=load32(key_length),capacity=load32(size);
            const auto key_needed=static_cast<std::uint32_t>(c.name.size()+1);
            store32(key_length,key_needed);store32(size,static_cast<std::uint32_t>(c.data.size()));
            if(!key || key_capacity<key_needed || capacity<c.data.size() || (!buffer && !c.data.empty()))return done(dpnerr_buffertoosmall);
            write_bytes(key,string_bytes(c.name));write_bytes(buffer,c.data);store32(type,c.type);return done(s_ok);
        }
        if(name=="AddComponent"){
            const auto p=arg(1),data=arg(2);const auto size=static_cast<std::uint32_t>(arg(3)),type=static_cast<std::uint32_t>(arg(4));
            need(p!=0,e_pointer);need(data!=0 || !size,e_pointer);
            const auto key=read_utf16(memory,GuestAddress{p});
            if(key.empty() || type<type_string || type>type_string_ansi || !type_allowed(key,type) || size>(1U<<20))return done(e_invalidarg);
            for(const auto c:key)if(reserved(c) && c!=u' ')return done(e_invalidarg);
            const auto raw=read_bytes(data,size);
            switch(type){
            case type_string:{
                // 大小必須剛好包含字串與結尾 NUL
                if(size<2 || size%2)return done(e_invalidarg);
                const auto text=read_utf16_counted(memory,GuestAddress{data},size/2);
                const auto nul=text.find(u'\0');if(nul!=text.size()-1)return done(e_invalidarg);
                address.set(key,type_string,raw);break;
            }
            case type_string_ansi:{
                if(!size || raw.back()!=0 || std::find(raw.begin(),raw.end(),std::uint8_t{0})!=raw.end()-1)return done(e_invalidarg);
                address.set(key,type_string,string_bytes(ansi_to_utf16_lossy(std::string_view(reinterpret_cast<const char*>(raw.data()),raw.size()-1))));break;
            }
            case type_dword:if(size!=4)return done(e_invalidarg);address.set(key,type_dword,raw);break;
            case type_guid:if(size!=16)return done(e_invalidarg);address.set(key,type_guid,raw);break;
            default:address.set(key,type_binary,raw);break;
            }
            return done(s_ok);
        }
        if(name=="BuildFromDirectPlay4Address"){
            const auto p=arg(1);const auto size=static_cast<std::uint32_t>(arg(2));
            need(p!=0,e_pointer);if(!size || size>(1U<<20))return done(e_invalidarg);
            const auto raw=read_bytes(p,size);
            Address next;bool provider=false;
            for(std::size_t at=0;at+20<=raw.size();){
                Guid g{};std::copy_n(raw.begin()+static_cast<std::ptrdiff_t>(at),16,g.begin());
                const auto length=static_cast<std::size_t>(le32(raw.data()+at+16));
                at+=20;if(length>raw.size()-at)return done(e_invalidarg);
                const Bytes chunk(raw.begin()+static_cast<std::ptrdiff_t>(at),raw.begin()+static_cast<std::ptrdiff_t>(at+length));at+=length;
                const auto ansi=[&]{return ansi_to_utf16_lossy(std::string_view(reinterpret_cast<const char*>(chunk.data()),
                    static_cast<std::size_t>(std::find(chunk.begin(),chunk.end(),std::uint8_t{0})-chunk.begin())));};
                const auto wide=[&]{Bytes c=chunk;if(c.size()%2)c.pop_back();auto t=bytes_text(c);t.resize(std::min(t.size(),t.find(u'\0')));return t;};
                if(g==dpaid_service_provider){
                    if(chunk.size()!=16)return done(e_invalidarg);
                    Guid sp{};std::copy(chunk.begin(),chunk.end(),sp.begin());
                    Guid mapped{};
                    if(sp==dpsp_tcpip)mapped=sp_tcpip;else if(sp==dpsp_ipx)mapped=sp_ipx;else if(sp==dpsp_modem)mapped=sp_modem;
                    else if(sp==dpsp_serial)mapped=sp_serial;else return done(e_invalidarg);
                    next.set(key_provider,type_guid,Bytes(mapped.begin(),mapped.end()));provider=true;
                }
                else if(g==dpaid_inet)next.set(key_hostname,type_string,string_bytes(ansi()));
                else if(g==dpaid_inet_w)next.set(key_hostname,type_string,string_bytes(wide()));
                else if(g==dpaid_inet_port){if(chunk.size()<2)return done(e_invalidarg);next.set(key_port,type_dword,dword_bytes(static_cast<std::uint32_t>(chunk[0]|(chunk[1]<<8))));}
                else if(g==dpaid_phone)next.set(key_phonenumber,type_string,string_bytes(ansi()));
                else if(g==dpaid_phone_w)next.set(key_phonenumber,type_string,string_bytes(wide()));
                else if(g==dpaid_com_port){
                    if(chunk.size()<20)return done(e_invalidarg);
                    const auto field=[&](unsigned i){return le32(chunk.data()+4*i);};
                    static constexpr std::array<std::u16string_view,3> stop{u"1",u"1.5",u"2"};
                    static constexpr std::array<std::u16string_view,5> parity{u"NONE",u"ODD",u"EVEN",u"MARK",u"SPACE"};
                    static constexpr std::array<std::u16string_view,5> flow{u"NONE",u"XONXOFF",u"RTS",u"DTR",u"RTSDTR"};
                    if(field(2)>=stop.size() || field(3)>=parity.size() || field(4)>=flow.size())return done(e_invalidarg);
                    next.set(key_baud,type_dword,dword_bytes(field(1)));next.set(key_stopbits,type_string,string_bytes(stop[field(2)]));
                    next.set(key_parity,type_string,string_bytes(parity[field(3)]));next.set(key_flowcontrol,type_string,string_bytes(flow[field(4)]));
                }
            }
            if(!provider)return done(e_invalidarg);
            address=std::move(next);return done(s_ok);
        }
        throw HostCallFault("DirectPlay8Address 方法不明");
    }catch(const Failure& f){return done(f.code);}
    catch(const std::invalid_argument&){ // 客體字串超過上限或無法轉換
        return done(name=="BuildFromURLW" || name=="BuildFromURLA"?dpnerr_invalidurl:e_invalidarg);
    }
}

std::uint64_t WindowsServices::dpnaddr_vtable(GuestMemory& memory,std::string_view family){
    if(!dpnaddr_)dpnaddr_=std::make_shared<DpnaddrState>();
    auto& s=*dpnaddr_;
    if(const auto found=s.vtables.find(family);found!=s.vtables.end())return found->second;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    std::vector<std::string_view> methods;for(const auto& row:dpnaddr_service_descriptors())if(row.family==family)methods.push_back(row.symbol);
    const auto table=runtime_allocate(memory,Bytes(methods.size()*unit,0));if(!table)return 0;
    for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{table+i*unit},bits,resolve(family,methods[i]).value);
    s.vtables.emplace(std::string(family),table);
    return table;
}

// DirectPlay 8 網路物件（windows_dpnet.cpp）建立回呼訊息與 GetPeerAddress 等傳回的位址物件
std::uint64_t WindowsServices::dpnaddr_from_url(GuestMemory& memory,std::u16string_view url){
    if(!dpnaddr_)dpnaddr_=std::make_shared<DpnaddrState>();
    auto& s=*dpnaddr_;
    auto address=parse_url(url);
    if(!address || s.objects.size()>=65536)return 0;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto first=dpnaddr_vtable(memory,"internal-dpnaddr-address"),second=dpnaddr_vtable(memory,"internal-dpnaddr-ip");
    if(!first || !second)return 0;
    const auto block=allocate_heap(memory,2ULL*unit);if(!block)return 0;
    memory.store(GuestAddress{block},bits,first);memory.store(GuestAddress{block+unit},bits,second);
    s.objects.emplace(block,std::pair{std::move(*address),1U});
    return block;
}
std::optional<std::u16string> WindowsServices::dpnaddr_url_of(std::uint64_t pointer) const {
    if(!dpnaddr_ || !pointer)return std::nullopt;
    const auto& s=*dpnaddr_;const unsigned unit=x86_?4U:8U;
    auto found=s.objects.find(pointer);
    if(found==s.objects.end() && pointer>=unit)found=s.objects.find(pointer-unit);
    if(found==s.objects.end())return std::nullopt;
    return url_of(found->second.first);
}
void WindowsServices::dpnaddr_release(GuestState& state,GuestMemory& memory,std::uint64_t pointer){
    if(!dpnaddr_ || !pointer)return;
    auto& s=*dpnaddr_;const unsigned unit=x86_?4U:8U;
    auto found=s.objects.find(pointer);
    if(found==s.objects.end() && pointer>=unit)found=s.objects.find(pointer-unit);
    if(found==s.objects.end())return;
    if(--found->second.second)return;
    const auto block=found->first;s.objects.erase(found);(void)free_heap(memory,block,state);
}
}
