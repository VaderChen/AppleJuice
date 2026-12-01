#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <utility>

namespace x64arm::ddcci {
using Byte=std::uint8_t;
enum class Status:std::uint32_t {
    ok=0,invalid_parameter=0xc000000d,small_buffer=0xc0000023,no_memory=0xc0000017,access_fault=0xc0000005,
    no_bus=0xc01e0580,no_device=0xc01e0581,send_error=0xc01e0582,read_error=0xc01e0583,
    unsupported_code=0xc01e0584,invalid_data=0xc01e0585,invalid_timing=0xc01e0586,
    invalid_capabilities=0xc01e0587,wrong_command=0xc01e0589,wrong_length=0xc01e058a,
    wrong_checksum=0xc01e058b,invalid_handle=0xc01e058c
};
class Channel {
public:
    virtual ~Channel()=default;
    std::mutex mutex;
    // 送出資料從來源位址 0x51 起算，回覆從顯示器位址 0x6e 起算。空回覆代表單向寫入。
    virtual Status transfer(std::span<const Byte> request,std::span<Byte> reply,std::size_t& received)=0;
};
// HMONITOR 依客體實際的螢幕順序轉為固定的實體端點。無硬體匯流排的客體顯示器傳回空值。
std::shared_ptr<Channel> native_monitor_channel(std::uint64_t monitor);
inline std::uint32_t windows_error(Status status){
    const auto value=static_cast<std::uint32_t>(status);
    if(value>=0xc01e0580 && value<=0xc01e058d)return 0xc0262580+(value-0xc01e0580);
    switch(status){
    case Status::ok:return 0;
    case Status::small_buffer:return 122;
    case Status::access_fault:return 998;
    case Status::no_memory:return 8;
    default:return 87;
    }
}

struct Message {std::array<Byte,38> bytes{};std::size_t length{};};
inline Status decode(std::span<const Byte> raw,Byte expected,std::size_t capacity,Message& response){
    if(raw.size()<3)return Status::wrong_length;
    Status first=Status::invalid_data;bool saw_header=false;
    for(std::size_t at=0;at+3<=raw.size();++at){
        if(raw[at]!=0x6e)continue;
        const auto frame=raw.subspan(at);
        const std::size_t length=frame[1]&0x7f,size=length+3;
        Status status=Status::wrong_length;
        if(size<=capacity && size<=frame.size()){
            Byte sum=0x50;for(auto byte:frame.first(size))sum^=byte;
            if(sum)status=Status::wrong_checksum;
            else if(!length)status=Status::read_error;
            else if(frame[2]!=expected)status=Status::wrong_command;
            else{
                std::copy_n(frame.begin(),size,response.bytes.begin());
                response.length=length;return Status::ok;
            }
        }
        if(!saw_header){first=status;saw_header=true;}
    }
    return first;
}
inline Status exchange(Channel& bus,std::span<const Byte> payload,Byte expected,Message& response,std::size_t reply_capacity){
    if(payload.empty() || payload.size()>4 || reply_capacity>response.bytes.size())return Status::invalid_parameter;
    std::array<Byte,7> send{0x51,static_cast<Byte>(0x80|payload.size())};
    Byte check=0x6e^send[0]^send[1];
    for(std::size_t i=0;i<payload.size();++i){send[2+i]=payload[i];check^=payload[i];}
    send[2+payload.size()]=check;
    const auto request=std::span(send).first(3+payload.size());
    Status result=Status::read_error;
    std::array<Byte,76> raw{};
    // 未收到回覆的查詢可重送；寫入與儲存指令只能送一次。
    for(unsigned attempt=0;attempt<(reply_capacity?4u:1u);++attempt){
        std::size_t received=0;
        // 部分匯流排先傳一段未完整的封包，再重新傳送。重試時留空間取回完整封包並逐筆核對校驗碼。
        const auto capacity=attempt?2*reply_capacity:reply_capacity;
        result=bus.transfer(request,std::span(raw).first(capacity),received);
        if(result==Status::no_bus || result==Status::no_device || !reply_capacity)return result;
        if(result!=Status::ok)continue;
        result=received>capacity?Status::wrong_length:decode(std::span(raw).first(received),expected,reply_capacity,response);
        if(result==Status::ok)return result;
    }
    return result;
}
struct Feature {std::uint32_t type{},current{},maximum{};};
inline unsigned word(const Byte* p){return (static_cast<unsigned>(p[0])<<8)|p[1];}
inline Status get_feature(Channel& bus,Byte code,Feature& value){
    Message reply;
    const auto status=exchange(bus,std::array<Byte,2>{0x01,code},0x02,reply,11);
    if(status!=Status::ok)return status;
    const auto* p=reply.bytes.data()+2;
    if(reply.length!=8)return Status::wrong_length;
    if(p[2]!=code || p[1]>1)return Status::invalid_data;
    if(p[1])return Status::unsupported_code;
    if(p[3]>1)return Status::invalid_data;
    value={p[3]?0u:1u,word(p+6),word(p+4)}; // MCCS 0 是 set parameter，1 是 momentary。
    return Status::ok;
}
inline Status set_feature(Channel& bus,Byte code,std::uint32_t value){
    if(value>0xffff)return Status::invalid_parameter;
    Message unused;
    return exchange(bus,std::array<Byte,4>{0x03,code,static_cast<Byte>(value>>8),static_cast<Byte>(value)},0,unused,0);
}
inline Status save(Channel& bus){
    Message unused;return exchange(bus,std::array<Byte,1>{0x0c},0,unused,0);
}
inline Status capabilities(Channel& bus,std::string& result){
    std::string text;
    for(;;){
        const auto offset=text.size();
        Message reply;
        auto status=exchange(bus,std::array<Byte,3>{0xf3,static_cast<Byte>(offset>>8),static_cast<Byte>(offset)},0xe3,reply,38);
        if(status!=Status::ok)return status;
        if(reply.length<3 || word(reply.bytes.data()+3)!=offset)return Status::invalid_capabilities;
        const auto count=reply.length-3;
        if(!count){result=std::move(text);return Status::ok;}
        if(count>32 || offset+count>0xffff)return Status::invalid_capabilities;
        const auto* data=reply.bytes.data()+5;
        for(std::size_t i=0;i<count;++i){
            if(!data[i] && i+1==count){result=std::move(text);return Status::ok;}
            if(data[i]>127 || (data[i]<32 && data[i]!=9 && data[i]!=10 && data[i]!=13))return Status::invalid_capabilities;
            text+=static_cast<char>(data[i]);
        }
    }
}
struct Timing {std::uint32_t horizontal{},vertical{};Byte flags{};};
inline Status timing(Channel& bus,Timing& value){
    Message reply;const auto status=exchange(bus,std::array<Byte,1>{0x07},0x4e,reply,9);
    if(status!=Status::ok)return status;
    if(reply.length!=6)return Status::wrong_length;
    const Byte flags=reply.bytes[3];
    if(flags&0x3c)return Status::invalid_timing;
    value={word(reply.bytes.data()+4)*10u,(word(reply.bytes.data()+6)+50u)/100u,flags};
    return Status::ok;
}
}
