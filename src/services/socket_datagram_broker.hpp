#pragma once
#include "socket_datagram_queue.hpp"
#include "socket_receive_options.hpp"
#include <cstdlib>
#include <ifaddrs.h>
#include <net/if.h>
#include <string_view>
#include <utility>

namespace x64arm::socket_detail {
enum class DatagramPump {Drained,Deferred,Full,Error,Delivered};

// Winsock 在接收端控制本機多播，不能在傳送端關閉 Darwin 的迴送。
// 只在明確停用且遇到多播時才查詢介面。IPv4 映射來源沿用 IPv4 政策。
inline int multicast_local_source(const sockaddr_storage& source,unsigned index){
    if(source.ss_family==AF_INET){
        if((ntohl(reinterpret_cast<const sockaddr_in&>(source).sin_addr.s_addr)>>24)==127)return 1;
    }else if(source.ss_family==AF_INET6){
        const auto& ip=reinterpret_cast<const sockaddr_in6&>(source).sin6_addr;
        if(IN6_IS_ADDR_LOOPBACK(&ip))return 1;
        if(IN6_IS_ADDR_V4MAPPED(&ip)){
            sockaddr_storage v4{};auto& a=reinterpret_cast<sockaddr_in&>(v4);
            a.sin_family=AF_INET;std::memcpy(&a.sin_addr,ip.s6_addr+12,sizeof a.sin_addr);
            return multicast_local_source(v4,index);
        }
    }else{errno=EAFNOSUPPORT;return -1;}
    ifaddrs* interfaces{};
    if(::getifaddrs(&interfaces)<0)return -1;
    bool local=false;
    for(auto* p=interfaces;p;p=p->ifa_next){
        if(!p->ifa_addr || p->ifa_addr->sa_family!=source.ss_family)continue;
        sockaddr_storage candidate{};
        std::memcpy(&candidate,p->ifa_addr,source.ss_family==AF_INET?sizeof(sockaddr_in):sizeof(sockaddr_in6));
        if(!multicast_same_source(source,candidate))continue;
        if(source.ss_family==AF_INET6 && IN6_IS_ADDR_LINKLOCAL(&reinterpret_cast<const sockaddr_in6&>(source).sin6_addr)
           && ::if_nametoindex(p->ifa_name)!=index)continue;
        local=true;break;
    }
    ::freeifaddrs(interfaces);return local?1:0;
}

// 同一鎖涵蓋原生收包、來源判斷、排隊與消耗。已提交封包不重新套用之後
// 的來源政策；readiness、payload 總量與 recvmsg 共用同一份佇列。
class DatagramBroker {
    int fd_;
    int state_fd_;
    DatagramQueue queue_;
public:
    explicit DatagramBroker(int fd,int state_fd,std::uint64_t base=4096,std::uint64_t capacity=0):fd_(fd),state_fd_(state_fd),queue_(state_fd,base,capacity){}
    explicit operator bool()const{return bool(queue_);}
    DatagramSnapshot snapshot()const{return queue_.snapshot();}
    DatagramPump pump(unsigned budget=128){return collect(budget,nullptr);}
private:
    // 只有空佇列上的消耗式接收可以取走第一個允許的封包。後續資料仍在
    // 核心內，預覽、可讀檢查、統計及變更來源政策之前仍循原路排隊。
    DatagramPump collect(unsigned budget,DatagramRecord* direct){
        if(!queue_)return DatagramPump::Error;
        std::uint32_t receive_options{};if(!receive_options_read(state_fd_,receive_options))return DatagramPump::Error;
        for(unsigned i=0;i<budget;++i){
            // 本文只複製成功接收且未截短的範圍。控制訊息含對齊填充，仍需清零。
            std::array<std::uint8_t,65536> bytes;alignas(cmsghdr) std::array<std::uint8_t,65536> controls{};sockaddr_storage source{};
            iovec vector{bytes.data(),bytes.size()};msghdr message{};message.msg_iov=&vector;message.msg_iovlen=1;message.msg_name=&source;message.msg_namelen=sizeof source;message.msg_control=controls.data();message.msg_controllen=controls.size();
            const auto size=::recvmsg(fd_,&message,MSG_DONTWAIT|MSG_PEEK);
            if(size<0){if(errno==EAGAIN || errno==EWOULDBLOCK)return DatagramPump::Drained;if(errno==EINTR){errno=EINPROGRESS;return DatagramPump::Deferred;}return DatagramPump::Error;}
            if((message.msg_flags&(MSG_TRUNC|MSG_CTRUNC)) || static_cast<std::size_t>(size)>bytes.size() ||
               message.msg_namelen>sizeof source || message.msg_controllen>controls.size()){errno=EMSGSIZE;return DatagramPump::Error;}
            const auto packet=multicast_packet(message);if(!packet.complete){errno=EPROTO;return DatagramPump::Error;}
            bool allowed=true;
            if(packet.multicast){
                MulticastFilter filter;
                if(multicast_read_filter(fd_,packet.interface,packet.group,filter)<0)return DatagramPump::Error;
                allowed=multicast_filter_permits(filter,source);
                const auto bit=packet.group.ss_family==AF_INET?suppress_loop4:suppress_loop6;
                if(allowed && (receive_options&bit)){
                    const auto local=multicast_local_source(source,packet.interface);
                    if(local<0)return DatagramPump::Error;
                    allowed=!local;
                }
            }
            DatagramRecord record;
            if(allowed){
                record.name.assign(reinterpret_cast<std::uint8_t*>(&source),reinterpret_cast<std::uint8_t*>(&source)+message.msg_namelen);
                record.control.assign(controls.begin(),controls.begin()+message.msg_controllen);record.data.assign(bytes.begin(),bytes.begin()+size);record.flags=static_cast<std::uint32_t>(message.msg_flags);
                receive_policy_append(record.control,receive_options&~(suppress_loop4|suppress_loop6));
                if(!queue_.fits(record))return errno==ENOBUFS?DatagramPump::Full:DatagramPump::Error;
            }
            // PEEK 後仍在同一鎖內；不允許其他入口直接讀取這個 descriptor。
            message.msg_namelen=sizeof source;message.msg_controllen=controls.size();
            if(::recvmsg(fd_,&message,MSG_DONTWAIT)<0)return DatagramPump::Error;
            if(allowed && direct){*direct=std::move(record);return DatagramPump::Delivered;}
            if(allowed && !queue_.push(record))return DatagramPump::Error;
        }errno=EINPROGRESS;return DatagramPump::Deferred;
    }
public:
    MulticastReadiness readable(){
        if(!queue_)return errno==EINPROGRESS?MulticastReadiness::Deferred:MulticastReadiness::Error;
        if(queue_.snapshot().packets)return MulticastReadiness::Ready;
        const auto status=pump();if(queue_.snapshot().packets)return MulticastReadiness::Ready;
        if(status==DatagramPump::Drained)return MulticastReadiness::Empty;
        return status==DatagramPump::Deferred?MulticastReadiness::Deferred:MulticastReadiness::Error;
    }
    ssize_t receive(msghdr& output,int flags){
        if(!queue_)return -1;
        if(flags&~(MSG_PEEK|MSG_DONTWAIT)){errno=EOPNOTSUPP;return -1;}
        if(output.msg_iovlen<0 || (output.msg_iovlen && !output.msg_iov) || (output.msg_namelen && !output.msg_name) || (output.msg_controllen && !output.msg_control)){errno=EFAULT;return -1;}
        std::size_t capacity=0;for(int i=0;i<output.msg_iovlen;++i){const auto& vector=output.msg_iov[i];if((vector.iov_len && !vector.iov_base) || vector.iov_len>std::size_t(SSIZE_MAX)-capacity){errno=EINVAL;return -1;}capacity+=vector.iov_len;}
        DatagramRecord record;
        const bool peek=(flags&MSG_PEEK)!=0;
        bool delivered=false;
        if(!queue_.snapshot().packets){
            static const bool direct=[]{
                const char* value=std::getenv("X64ARM_DATAGRAM_DIRECT");
                return !value || std::string_view(value)!="0";
            }();
            const auto status=direct && !peek?collect(128,&record):pump();
            delivered=status==DatagramPump::Delivered;
            if(!delivered && !queue_.snapshot().packets){
                if(status==DatagramPump::Drained)errno=EAGAIN;
                return -1;
            }
        }
        // pop 已讀取並校驗佇列首筆，不再先 peek 一次。
        if(!delivered && !(peek?queue_.peek(record):queue_.pop(record)))return -1;
        const auto copied=std::min(capacity,record.data.size());std::size_t offset=0;
        for(int i=0;i<output.msg_iovlen && offset<copied;++i){const auto count=std::min(output.msg_iov[i].iov_len,copied-offset);std::memcpy(output.msg_iov[i].iov_base,record.data.data()+offset,count);offset+=count;}
        if(output.msg_name)std::memcpy(output.msg_name,record.name.data(),std::min<std::size_t>(output.msg_namelen,record.name.size()));output.msg_namelen=static_cast<socklen_t>(record.name.size());
        const auto control=std::min<std::size_t>(output.msg_controllen,record.control.size());if(control)std::memcpy(output.msg_control,record.control.data(),control);
        output.msg_flags=static_cast<int>(record.flags)|(copied<record.data.size()?MSG_TRUNC:0)|(control<record.control.size()?MSG_CTRUNC:0);output.msg_controllen=static_cast<socklen_t>(control);
        return static_cast<ssize_t>(copied);
    }
};
} // namespace x64arm::socket_detail
