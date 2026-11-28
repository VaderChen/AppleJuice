#pragma once
#include "x64arm/memory.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <climits>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <poll.h>
#include <unistd.h>
#include <vector>

namespace x64arm {
class SharedEvent;
// 每次要求持有自己的 datagram socket；只有引擎的執行緒會寫入客體緩衝區。
struct IcmpRequest {
    using Clock=std::chrono::steady_clock;
    int fd{-1};
    bool v6{},received_reply{};
    std::uint64_t handle{},thread{},reply{},event{},apc{},context{};
    std::shared_ptr<SharedEvent> signal;
    std::uint32_t capacity{},status{},elapsed{};
    std::uint8_t ttl{},tos{};
    sockaddr_storage destination{},sender{};
    Clock::time_point started,deadline;
    std::uint16_t identifier{},sequence{};
    std::vector<std::uint8_t> payload;
    IcmpRequest()=default;
    IcmpRequest(const IcmpRequest&)=delete;
    IcmpRequest& operator=(const IcmpRequest&)=delete;
    ~IcmpRequest(){if(fd>=0)::close(fd);}
    unsigned header(bool win32) const{return v6?36U:win32?28U:40U;}
    static std::uint32_t ip_error(int error){
        switch(error){
        case ENETUNREACH:return 11002;
        case EHOSTUNREACH:return 11003;
        case EMSGSIZE:return 11009;
        case ENOBUFS:case ENOMEM:return 11006;
        case EADDRNOTAVAIL:return 11008;
        case ETIMEDOUT:return 11010;
        default:return 11050;
        }
    }
    void send(std::vector<std::uint8_t>& packet,const sockaddr_storage& source,std::uint32_t timeout,
              std::uint8_t hops,std::uint8_t traffic,std::uint8_t flags,const std::vector<std::uint8_t>& options){
        fd=::socket(v6?AF_INET6:AF_INET,SOCK_DGRAM,v6?IPPROTO_ICMPV6:IPPROTO_ICMP);
        if(fd<0){status=ip_error(errno);return;}
        if(::fcntl(fd,F_SETFD,FD_CLOEXEC)<0 || ::fcntl(fd,F_SETFL,O_NONBLOCK)<0){status=ip_error(errno);return;}
        const auto set=[&](int level,int option,int value){return ::setsockopt(fd,level,option,&value,sizeof value)==0;};
        if((hops && !set(v6?IPPROTO_IPV6:IPPROTO_IP,v6?IPV6_UNICAST_HOPS:IP_TTL,hops)) ||
           (traffic && !set(v6?IPPROTO_IPV6:IPPROTO_IP,v6?IPV6_TCLASS:IP_TOS,traffic)) ||
           (!v6 && (flags&2) && !set(IPPROTO_IP,IP_DONTFRAG,1)) ||
           (!options.empty() && ::setsockopt(fd,IPPROTO_IP,IP_OPTIONS,options.data(),static_cast<socklen_t>(options.size()))<0)){
            status=11007;return;
        }
        if(source.ss_len && ::bind(fd,reinterpret_cast<const sockaddr*>(&source),source.ss_len)<0){status=ip_error(errno);return;}
        static std::atomic<std::uint32_t> serial{};
        const auto token=++serial;
        sequence=static_cast<std::uint16_t>(token);
        identifier=static_cast<std::uint16_t>(static_cast<unsigned>(::getpid())+(token>>16));
        packet[4]=static_cast<std::uint8_t>(identifier>>8);packet[5]=static_cast<std::uint8_t>(identifier);
        packet[0]=v6?128:8;
        packet[6]=static_cast<std::uint8_t>(sequence>>8);
        packet[7]=static_cast<std::uint8_t>(sequence);
        if(!v6){
            std::uint32_t sum=0;
            for(std::size_t i=0;i<packet.size();i+=2)
                sum+=static_cast<unsigned>(packet[i])<<8 | (i+1<packet.size()?packet[i+1]:0U);
            while(sum>>16)sum=(sum&0xffff)+(sum>>16);
            packet[2]=static_cast<std::uint8_t>(~sum>>8);packet[3]=static_cast<std::uint8_t>(~sum);
        }
        started=Clock::now();deadline=started+std::chrono::milliseconds(timeout);
        if(::sendto(fd,packet.data(),packet.size(),0,reinterpret_cast<const sockaddr*>(&destination),destination.ss_len)<0)
            status=ip_error(errno);
    }
    bool receive(bool wait){
        if(status)return true;
        for(;;){
            const auto remaining=std::chrono::ceil<std::chrono::milliseconds>(deadline-Clock::now()).count();
            pollfd entry{fd,POLLIN,0};
            const auto ready=::poll(&entry,1,wait?static_cast<int>(std::clamp<std::int64_t>(remaining,0,INT_MAX)):0);
            if(ready<0 && errno!=EINTR){status=ip_error(errno);return true;}
            if(ready>0){
                std::array<std::uint8_t,65536> bytes;
                socklen_t len=sizeof sender;
                const auto n=::recvfrom(fd,bytes.data(),bytes.size(),0,reinterpret_cast<sockaddr*>(&sender),&len);
                if(n<0 && errno!=EINTR && errno!=EAGAIN && errno!=EWOULDBLOCK){status=ip_error(errno);return true;}
                if(n>=8 && decode(bytes.data(),static_cast<std::size_t>(n)))return true;
            }
            if(Clock::now()>=deadline){status=11010;return true;}
            if(!wait)return false;
        }
    }
    bool decode(const std::uint8_t* bytes,std::size_t size){
        std::size_t pos=0;
        if(!v6 && bytes[0]>>4==4){
            pos=(bytes[0]&15U)*4;
            if(pos<20 || pos+8>size)return false;
            ttl=bytes[8];tos=bytes[1];
        }
        const auto* icmp=bytes+pos;
        const auto type=icmp[0],code=icmp[1];
        const auto same_request=[&](const std::uint8_t* message){
            return (message[4]<<8|message[5])==identifier && (message[6]<<8|message[7])==sequence;
        };
        if(type==(v6?129:0)){
            if(code || !same_request(icmp))return false;
            if(v6){
                if(std::memcmp(&reinterpret_cast<const sockaddr_in6&>(destination).sin6_addr,
                               &reinterpret_cast<const sockaddr_in6&>(sender).sin6_addr,16))return false;
            }else if(reinterpret_cast<const sockaddr_in&>(destination).sin_addr.s_addr!=
                     reinterpret_cast<const sockaddr_in&>(sender).sin_addr.s_addr)return false;
            payload.assign(icmp+8,bytes+size);
        }else{
            // 路由器會附回原始 IP 標頭與 Echo 識別碼。
            const auto* original=icmp+8;
            const auto quoted=size-pos-8;
            const auto offset=v6?40U:quoted?static_cast<unsigned>(original[0]&15U)*4:0U;
            if(offset<(v6?40U:20U) || quoted<offset+8 || original[offset]!=(v6?128:8) ||
               !same_request(original+offset))return false;
            if(v6){
                if((original[0]>>4)!=6 || original[6]!=IPPROTO_ICMPV6 ||
                   std::memcmp(original+24,&reinterpret_cast<const sockaddr_in6&>(destination).sin6_addr,16))return false;
            }else if((original[0]>>4)!=4 || original[9]!=IPPROTO_ICMP ||
                     std::memcmp(original+16,&reinterpret_cast<const sockaddr_in&>(destination).sin_addr,4))return false;
            if(type==(v6?3:11))status=code?11014U:11013U;
            else if(!v6 && type==3){static constexpr unsigned errors[]{11002,11003,11004,11005,11009,11012};status=code<6?errors[code]:11003U;}
            else if(v6 && type==1)status=code==4?11005U:11003U;
            else if(v6 && type==2)status=11009;
            else if(type==(v6?4:12))status=11015;
            else return false;
        }
        received_reply=true;
        elapsed=static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-started).count());
        return true;
    }
    unsigned publish(GuestMemory& memory,bool win32,bool asynchronous) const{
        const auto prefix=header(win32);
        const auto size=static_cast<unsigned>(std::min<std::size_t>(payload.size(),capacity-prefix));
        memory.fill(GuestAddress{reply},0,prefix);
        if(v6){
            const auto& from=reinterpret_cast<const sockaddr_in6&>(sender);
            memory.store(GuestAddress{reply},16,from.sin6_port);
            memory.store(GuestAddress{reply+4},32,from.sin6_flowinfo);
            memory.write(GuestAddress{reply+8},from.sin6_addr.s6_addr);
            memory.store(GuestAddress{reply+24},32,from.sin6_scope_id);
            memory.store(GuestAddress{reply+28},32,status);
            memory.store(GuestAddress{reply+32},32,elapsed);
        }else{
            memory.store(GuestAddress{reply},32,reinterpret_cast<const sockaddr_in&>(sender).sin_addr.s_addr);
            memory.store(GuestAddress{reply+4},32,status);
            memory.store(GuestAddress{reply+8},32,elapsed);
            memory.store(GuestAddress{reply+12},16,size);
            memory.store(GuestAddress{reply+14},16,asynchronous && received_reply?1:0);
            memory.store(GuestAddress{reply+16},win32?32:64,reply+prefix);
            const auto options=reply+(win32?20U:24U);
            memory.store(GuestAddress{options},8,ttl);
            memory.store(GuestAddress{options+1},8,tos);
        }
        if(size)memory.write(GuestAddress{reply+prefix},std::span(payload).first(size));
        return prefix+size;
    }
};
}
