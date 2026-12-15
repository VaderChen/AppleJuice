// DirectPlay 4 協定線上格式（說明見 dplay_wire.hpp）。
#include "dplay_wire.hpp"
#include <algorithm>
#include <limits>

namespace x64arm::dplay {
namespace {
void put16(Bytes& b,std::uint16_t v){b.push_back(static_cast<std::uint8_t>(v));b.push_back(static_cast<std::uint8_t>(v>>8));}
void put32(Bytes& b,std::uint32_t v){for(int i=0;i<4;++i)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
void put_text(Bytes& b,const std::u16string& s){for(const auto c:s)put16(b,static_cast<std::uint16_t>(c));put16(b,0);}
std::uint32_t text_bytes(const std::optional<std::u16string>& s){
    return s?static_cast<std::uint32_t>(std::min<std::size_t>((s->size()+1)*2,UINT32_MAX)):0U;
}
std::uint16_t get16(std::span<const std::uint8_t> b,std::size_t at){return static_cast<std::uint16_t>(b[at]|(b[at+1]<<8));}
std::uint32_t get32(std::span<const std::uint8_t> b,std::size_t at){
    return static_cast<std::uint32_t>(b[at])|(static_cast<std::uint32_t>(b[at+1])<<8)|(static_cast<std::uint32_t>(b[at+2])<<16)|(static_cast<std::uint32_t>(b[at+3])<<24);
}
// 長度碼：1、2、3 對應 1、2、4 位元組
std::uint32_t width_code(std::size_t v){return v<0x100?1U:v<0x10000?2U:3U;}
void put_var(Bytes& b,std::uint32_t code,std::size_t v){
    if(code==1)b.push_back(static_cast<std::uint8_t>(v));else if(code==2)put16(b,static_cast<std::uint16_t>(v));else put32(b,static_cast<std::uint32_t>(v));
}
std::optional<std::uint32_t> get_var(std::span<const std::uint8_t> b,std::size_t& at,std::uint32_t code){
    const std::size_t width=code==1?1:code==2?2:4;
    if(at>b.size() || b.size()-at<width)return std::nullopt;
    const std::uint32_t v=width==1?b[at]:width==2?get16(b,at):get32(b,at);
    at+=width;return v;
}
// 讀取以 NUL 結尾、長度 bytes（含 NUL）的 UTF-16
std::optional<std::u16string> fixed_text(std::span<const std::uint8_t> b,std::size_t at,std::size_t bytes){
    if(bytes<2 || bytes%2 || at>b.size() || b.size()-at<bytes)return std::nullopt;
    std::u16string s;s.reserve(bytes/2-1);
    for(std::size_t i=0;i+2<=bytes;i+=2){const auto c=get16(b,at+i);if(!c)return s;s.push_back(static_cast<char16_t>(c));}
    return std::nullopt; // 沒有 NUL
}
std::optional<std::u16string> open_text(std::span<const std::uint8_t> b,std::size_t& at){
    std::u16string s;
    for(;;){
        if(at>b.size() || b.size()-at<2)return std::nullopt;
        const auto c=get16(b,at);at+=2;
        if(!c)return s;
        if(s.size()>=0x7FFF)return std::nullopt;
        s.push_back(static_cast<char16_t>(c));
    }
}
}

void put_sockaddr(Bytes& b,const SockAddr& a){
    put16(b,2);b.push_back(static_cast<std::uint8_t>(a.port>>8));b.push_back(static_cast<std::uint8_t>(a.port));
    b.insert(b.end(),a.address.begin(),a.address.end());b.insert(b.end(),8,0);
}
std::optional<SockAddr> get_sockaddr(std::span<const std::uint8_t> b){
    if(b.size()<16)return std::nullopt;
    SockAddr a;a.port=static_cast<std::uint16_t>((b[2]<<8)|b[3]);std::copy_n(b.begin()+4,4,a.address.begin());
    return a;
}

void put_session_desc(Bytes& b,const SessionDesc& d){
    put32(b,session_desc_size);put32(b,d.flags);
    b.insert(b.end(),d.instance.begin(),d.instance.end());b.insert(b.end(),d.application.begin(),d.application.end());
    put32(b,d.max_players);put32(b,d.current_players);put32(b,0);put32(b,0); // 名稱與密碼指標位置一律 0
    put32(b,d.reserved1);put32(b,d.reserved2);
    for(const auto v:d.user)put32(b,v);
}
std::optional<SessionDesc> get_session_desc(std::span<const std::uint8_t> b){
    if(b.size()<session_desc_size || get32(b,0)<session_desc_size)return std::nullopt;
    SessionDesc d;d.flags=get32(b,4);
    std::copy_n(b.begin()+8,16,d.instance.begin());std::copy_n(b.begin()+24,16,d.application.begin());
    d.max_players=get32(b,40);d.current_players=get32(b,44);d.reserved1=get32(b,56);d.reserved2=get32(b,60);
    for(std::size_t i=0;i<4;++i)d.user[i]=get32(b,64+4*i);
    return d;
}

Bytes sp_data(const SockAddr& stream,const SockAddr& datagram){Bytes b;put_sockaddr(b,stream);put_sockaddr(b,datagram);return b;}
std::optional<std::pair<SockAddr,SockAddr>> sp_addresses(std::span<const std::uint8_t> b){
    if(b.size()<32)return std::nullopt;
    return std::pair{*get_sockaddr(b.first(16)),*get_sockaddr(b.subspan(16,16))};
}

void put_packed(Bytes& b,const Entry& e){
    const auto short_len=text_bytes(e.short_name),long_len=text_bytes(e.long_name);
    const auto total=packed_fixed+short_len+long_len+e.sp_data.size()+e.data.size()+4*e.members.size();
    put32(b,static_cast<std::uint32_t>(total));put32(b,e.flags);put32(b,e.id);put32(b,short_len);put32(b,long_len);
    put32(b,static_cast<std::uint32_t>(e.sp_data.size()));put32(b,static_cast<std::uint32_t>(e.data.size()));
    put32(b,static_cast<std::uint32_t>(e.members.size()));put32(b,e.system_player);put32(b,packed_fixed);put32(b,e.version);put32(b,e.parent);
    if(e.short_name)put_text(b,*e.short_name);
    if(e.long_name)put_text(b,*e.long_name);
    b.insert(b.end(),e.sp_data.begin(),e.sp_data.end());
    b.insert(b.end(),e.data.begin(),e.data.end());
    for(const auto id:e.members)put32(b,id);
}
std::optional<Entry> get_packed(std::span<const std::uint8_t> b,std::size_t& used){
    if(b.size()<packed_fixed)return std::nullopt;
    const auto size=get32(b,0),fixed=get32(b,36);
    if(fixed<packed_fixed || fixed>b.size())return std::nullopt;
    const std::uint64_t short_len=get32(b,12),long_len=get32(b,16),sp_len=get32(b,20),data_len=get32(b,24),count=get32(b,28);
    const std::uint64_t total=fixed+short_len+long_len+sp_len+data_len+4*count;
    if(total>b.size() || (size!=total && size!=total-4*count))return std::nullopt; // Size 可能含或不含成員清單
    Entry e;e.flags=get32(b,4);e.id=get32(b,8);e.system_player=get32(b,32);e.version=get32(b,40);e.parent=get32(b,44);
    std::size_t at=fixed;
    if(short_len){e.short_name=fixed_text(b,at,short_len);if(!e.short_name)return std::nullopt;at+=short_len;}
    if(long_len){e.long_name=fixed_text(b,at,long_len);if(!e.long_name)return std::nullopt;at+=long_len;}
    e.sp_data.assign(b.begin()+static_cast<std::ptrdiff_t>(at),b.begin()+static_cast<std::ptrdiff_t>(at+sp_len));at+=sp_len;
    e.data.assign(b.begin()+static_cast<std::ptrdiff_t>(at),b.begin()+static_cast<std::ptrdiff_t>(at+data_len));at+=data_len;
    for(std::uint64_t i=0;i<count;++i,at+=4)e.members.push_back(get32(b,at));
    used=static_cast<std::size_t>(total);
    return e;
}

void put_super_packed(Bytes& b,const Entry& e,bool include_members,bool include_shortcuts){
    std::uint32_t mask=0;
    if(e.short_name)mask|=1;
    if(e.long_name)mask|=2;
    if(!e.sp_data.empty())mask|=width_code(e.sp_data.size())<<2;
    if(!e.data.empty())mask|=width_code(e.data.size())<<4;
    if(include_members && !e.members.empty())mask|=width_code(e.members.size())<<6;
    if(e.parent)mask|=0x100;
    if(include_shortcuts && !e.shortcuts.empty())mask|=width_code(e.shortcuts.size())<<9;
    put32(b,16);put32(b,e.flags);put32(b,e.id);put32(b,mask);
    put32(b,(e.flags&player_system)?e.version:e.system_player);
    if(e.short_name)put_text(b,*e.short_name);
    if(e.long_name)put_text(b,*e.long_name);
    if(mask&0x30){put_var(b,(mask>>4)&3,e.data.size());b.insert(b.end(),e.data.begin(),e.data.end());}
    if(mask&0x0C){put_var(b,(mask>>2)&3,e.sp_data.size());b.insert(b.end(),e.sp_data.begin(),e.sp_data.end());}
    if(mask&0xC0){put_var(b,(mask>>6)&3,e.members.size());for(const auto id:e.members)put32(b,id);}
    if(mask&0x100)put32(b,e.parent);
    if(mask&0x600){put_var(b,(mask>>9)&3,e.shortcuts.size());for(const auto id:e.shortcuts)put32(b,id);}
}
std::optional<Entry> get_super_packed(std::span<const std::uint8_t> b,std::size_t& used){
    if(b.size()<20 || get32(b,0)!=16)return std::nullopt;
    Entry e;e.flags=get32(b,4);e.id=get32(b,8);
    const auto mask=get32(b,12),version_or_system=get32(b,16);
    if(e.flags&player_system){e.version=version_or_system;e.system_player=e.id;}else e.system_player=version_or_system;
    std::size_t at=20;
    if(mask&1){e.short_name=open_text(b,at);if(!e.short_name)return std::nullopt;}
    if(mask&2){e.long_name=open_text(b,at);if(!e.long_name)return std::nullopt;}
    const auto take=[&](Bytes& out,std::uint32_t code)->bool{
        const auto n=get_var(b,at,code);if(!n || *n>b.size()-at)return false;
        out.assign(b.begin()+static_cast<std::ptrdiff_t>(at),b.begin()+static_cast<std::ptrdiff_t>(at+*n));at+=*n;return true;
    };
    const auto ids=[&](std::vector<std::uint32_t>& out,std::uint32_t code)->bool{
        const auto n=get_var(b,at,code);if(!n || *n>(b.size()-at)/4)return false;
        for(std::uint32_t i=0;i<*n;++i,at+=4)out.push_back(get32(b,at));return true;
    };
    if((mask&0x30) && !take(e.data,(mask>>4)&3))return std::nullopt;
    if((mask&0x0C) && !take(e.sp_data,(mask>>2)&3))return std::nullopt;
    if((mask&0xC0) && !ids(e.members,(mask>>6)&3))return std::nullopt;
    if(mask&0x100){if(b.size()-at<4)return std::nullopt;e.parent=get32(b,at);at+=4;}
    if((mask&0x600) && !ids(e.shortcuts,(mask>>9)&3))return std::nullopt;
    used=at;
    return e;
}

Builder::Builder(std::uint16_t cmd,const SockAddr& reply,std::uint32_t token):token_(token){
    b_.reserve(128);put32(b_,0);put_sockaddr(b_,reply);put32(b_,signature);put16(b_,cmd);put16(b_,protocol_version);
}
Builder& Builder::u16(std::uint16_t v){put16(b_,v);return *this;}
Builder& Builder::u32(std::uint32_t v){put32(b_,v);return *this;}
Builder& Builder::guid(const Guid& g){b_.insert(b_.end(),g.begin(),g.end());return *this;}
Builder& Builder::bytes(std::span<const std::uint8_t> v){b_.insert(b_.end(),v.begin(),v.end());return *this;}
Builder& Builder::text(const std::u16string& s){put_text(b_,s);return *this;}
std::uint32_t Builder::offset() const {return static_cast<std::uint32_t>(b_.size()-prefix_size);}
void Builder::patch_u32(std::uint32_t at,std::uint32_t v){
    const auto p=prefix_size+at;if(p+4>b_.size())return;
    for(int i=0;i<4;++i)b_[p+static_cast<std::size_t>(i)]=static_cast<std::uint8_t>(v>>(8*i));
}
Bytes Builder::finish(){
    const auto size=static_cast<std::uint32_t>(std::min<std::size_t>(b_.size(),max_message));
    const auto mixed=(size&0xFFFFFU)|(token_<<20);
    for(int i=0;i<4;++i)b_[static_cast<std::size_t>(i)]=static_cast<std::uint8_t>(mixed>>(8*i));
    return std::move(b_);
}

Bytes player_message(const SockAddr& reply,std::optional<std::pair<std::uint32_t,std::uint32_t>> ids,std::span<const std::uint8_t> data,std::uint32_t token){
    Bytes b;b.reserve(prefix_size+8+data.size());
    const auto size=static_cast<std::uint32_t>(prefix_size+(ids?8:0)+data.size());
    put32(b,(size&0xFFFFFU)|(token<<20));put_sockaddr(b,reply);
    if(ids){put32(b,ids->first);put32(b,ids->second);}
    b.insert(b.end(),data.begin(),data.end());
    return b;
}

std::optional<Frame> parse(std::span<const std::uint8_t> m){
    if(m.size()<prefix_size)return std::nullopt;
    const auto mixed=get32(m,0);const std::size_t size=mixed&0xFFFFFU;
    if(size<prefix_size || size>m.size())return std::nullopt;
    m=m.first(size);
    Frame f;f.token=mixed>>20;f.reply=*get_sockaddr(m.subspan(4,16));
    if(size>=header_size && get32(m,prefix_size)==signature){
        f.system=true;f.command=get16(m,24);f.version=get16(m,26);f.body=m.subspan(prefix_size);
    }else f.body=m.subspan(prefix_size);
    return f;
}
std::optional<std::size_t> stream_size(std::span<const std::uint8_t> buffered){
    if(buffered.size()<4)return std::size_t{0};
    const std::size_t size=get32(buffered,0)&0xFFFFFU;
    if(size<prefix_size)return std::nullopt;
    return size;
}

std::optional<std::uint32_t> u32_at(std::span<const std::uint8_t> body,std::size_t at){
    if(at>body.size() || body.size()-at<4)return std::nullopt;return get32(body,at);
}
std::optional<Guid> guid_at(std::span<const std::uint8_t> body,std::size_t at){
    if(at>body.size() || body.size()-at<16)return std::nullopt;Guid g{};std::copy_n(body.begin()+static_cast<std::ptrdiff_t>(at),16,g.begin());return g;
}
std::optional<std::optional<std::u16string>> text_at(std::span<const std::uint8_t> body,std::uint32_t offset){
    if(!offset)return std::optional<std::u16string>{};
    std::size_t at=offset;
    auto s=open_text(body,at);
    if(!s)return std::nullopt;
    return std::optional<std::u16string>{std::move(*s)};
}
}
