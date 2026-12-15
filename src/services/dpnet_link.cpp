// DirectPlay 8 傳輸層：socket、[MC-DPL8R] 連線與框架處理、介面卡列舉（說明見 dpnet_session.hpp）。
#include "dpnet_session.hpp"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <random>
#include <utility>
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace x64arm::dpnet {
namespace {
using namespace std::chrono_literals;
constexpr std::size_t frame_payload=1372;                // 框架酬載上限（含遮罩仍在一般 MTU 內）
constexpr std::size_t window_limit=32;                   // 規格上限 64；保守使用一半
constexpr auto ack_delay=100ms,ack_delay_short=20ms,send_mask_delay=40ms;
constexpr auto end_stream_wait=5s;                       // 送出的 END_STREAM 被確認後等待對方 END_STREAM 的上限
constexpr std::size_t assembly_limit=std::size_t{64}<<20;
constexpr unsigned max_datagrams_per_pump=4096;

sockaddr_in to_host(const Addr& a){
    sockaddr_in s{};s.sin_len=sizeof s;s.sin_family=AF_INET;s.sin_port=htons(a.port);std::memcpy(&s.sin_addr,a.ip.data(),4);return s;
}
Addr from_host(const sockaddr_in& s){Addr a;std::memcpy(a.ip.data(),&s.sin_addr,4);a.port=ntohs(s.sin_port);return a;}
std::shared_ptr<Socket> make_udp(){
    const int fd=::socket(AF_INET,SOCK_DGRAM,0);if(fd<0)return nullptr;
    auto s=std::make_shared<Socket>(fd);
    const int flags=::fcntl(fd,F_GETFL,0);
    if(flags<0 || ::fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0 || ::fcntl(fd,F_SETFD,FD_CLOEXEC)<0)return nullptr;
    int one=1;(void)::setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof one);
    return s;
}
bool bind_to(int fd,std::uint16_t port){
    const auto a=to_host(Addr{{},port});
    return ::bind(fd,reinterpret_cast<const sockaddr*>(&a),sizeof a)==0;
}
std::uint32_t tick(){return static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());}
std::uint32_t random_u32(){std::random_device rd;return static_cast<std::uint32_t>(rd());}
// 8 位元序號的距離（b 在 a 之後幾個）
std::uint8_t ahead(std::uint8_t a,std::uint8_t b){return static_cast<std::uint8_t>(b-a);}
// 傳送視窗的序號跨度：最舊的未確認框架（含已放棄但對方的 bNRcv 尚未越過者）到下一個序號。
// 非保證框架逾時後會移出 window，只看 window.size() 會讓跨度超過對方接受的範圍。
std::size_t window_span(const auto& l){
    std::size_t span=0;
    for(const auto& f:l.window)span=std::max<std::size_t>(span,ahead(f.seq,l.next_send));
    for(const auto d:l.dropped)span=std::max<std::size_t>(span,ahead(d,l.next_send));
    return span;
}
}

Socket::~Socket(){if(fd>=0)::close(fd);}

Guid adapter_guid(const std::array<std::uint8_t,4>& ip){
    // 固定前綴＋位址：同一位址每次得到相同 GUID（TCP/IP 服務提供者的 device 元件）
    Guid g{0x3d,0x8f,0x52,0xa1,0x6c,0x47,0x5e,0x4b,0x91,0x0a,0x00,0x00,ip[0],ip[1],ip[2],ip[3]};
    return g;
}
std::vector<Adapter> adapters(){
    std::vector<Adapter> out;
    ifaddrs* list=nullptr;
    if(::getifaddrs(&list)==0){
        for(auto* i=list;i;i=i->ifa_next){
            if(!i->ifa_addr || i->ifa_addr->sa_family!=AF_INET || !(i->ifa_flags&IFF_UP) || (i->ifa_flags&IFF_LOOPBACK))continue;
            sockaddr_in in{};std::memcpy(&in,i->ifa_addr,sizeof in);
            Adapter a;std::memcpy(a.ip.data(),&in.sin_addr,4);
            if(std::any_of(out.begin(),out.end(),[&](const Adapter& x){return x.ip==a.ip;}))continue;
            a.guid=adapter_guid(a.ip);
            const std::string label=std::string(i->ifa_name?i->ifa_name:"")+" - IPv4 - "+dotted(Addr{a.ip,0});
            a.name.assign(label.begin(),label.end());
            out.push_back(std::move(a));
        }
        ::freeifaddrs(list);
    }
    if(out.empty()){
        Adapter a;a.ip={127,0,0,1};a.guid=adapter_guid(a.ip);
        const std::string label="Loopback - IPv4 - 127.0.0.1";a.name.assign(label.begin(),label.end());
        out.push_back(std::move(a));
    }
    return out;
}

Engine::Engine(Mode m,bool io):mode(m),external_io(io){}
Engine::~Engine(){close_sockets();}

void Engine::close_sockets(){udp_.reset();enum_udp_.reset();port_=0;}
bool Engine::active() const {return udp_ || enum_udp_ || !links_.empty();}
std::optional<Addr> Engine::local_address() const {if(!udp_)return std::nullopt;return Addr{{},port_};}

std::uint32_t Engine::bind_game(std::uint16_t port){
    if(udp_){
        if(!port || port==port_)return hr::ok;
        // 列舉或失敗的連線留下的 socket：引擎閒置（沒有工作階段、列舉與連線）時改綁指定的連接埠
        const bool idle_now=(state==State::idle || state==State::closed) && !joining_ && enums_.empty() &&
            std::all_of(links_.begin(),links_.end(),[](const auto& e){return e.second.state==LinkState::down;});
        if(!idle_now)return hr::invalid_device_address;
        close_sockets();
    }
    if(!external_io)return hr::no_connection;
    const auto open=[&](std::uint16_t p)->bool{
        auto s=make_udp();if(!s)return false;
        int one=1;(void)::setsockopt(s->fd,SOL_SOCKET,SO_BROADCAST,&one,sizeof one);
        if(!bind_to(s->fd,p))return false;
        udp_=std::move(s);port_=p;return true;
    };
    if(port)return open(port)?hr::ok:hr::invalid_device_address;
    for(std::uint32_t p=first_port;p<=last_port;++p)if(open(static_cast<std::uint16_t>(p)))return hr::ok;
    return hr::no_connection;
}
// 主機的共用列舉連接埠（多個主機程序都收得到廣播）
bool Engine::bind_enum(){
    if(enum_udp_)return true;
    if(!external_io)return false;
    auto s=make_udp();if(!s)return false;
    int one=1;
    (void)::setsockopt(s->fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one);
    (void)::setsockopt(s->fd,SOL_SOCKET,SO_REUSEPORT,&one,sizeof one);
    if(!bind_to(s->fd,enum_port))return false;
    enum_udp_=std::move(s);
    return true;
}
void Engine::send_raw(const Addr& to,const Bytes& packet){
    if(!udp_)return;
    const auto a=to_host(to);
    (void)::sendto(udp_->fd,packet.data(),packet.size(),0,reinterpret_cast<const sockaddr*>(&a),sizeof a);
}

Engine::Link* Engine::link(std::uint32_t id){const auto it=links_.find(id);return it==links_.end()?nullptr:&it->second;}
const Engine::Link* Engine::link(std::uint32_t id) const {const auto it=links_.find(id);return it==links_.end()?nullptr:&it->second;}

std::uint32_t Engine::open_link(const Addr& to){
    if(const auto it=by_addr_.find(to);it!=by_addr_.end()){
        if(auto* l=link(it->second);l && l->state!=LinkState::down){
            const bool usable=!l->hard && !l->closing_requested &&
                (l->state==LinkState::connect_out || l->state==LinkState::connect_in || l->state==LinkState::up);
            if(usable)return l->id;
            link_down(*l,false);   // 關閉中的舊連線（例如失敗後立刻重試）：結束它，改用新的工作階段 ID 連線
        }
        by_addr_.erase(to);
    }
    const auto now=Clock::now();
    Link l;l.id=next_link_++;if(!l.id)l.id=next_link_++;
    l.peer=to;l.session=random_u32();l.state=LinkState::connect_out;l.started=now;
    l.connect_due=now+std::chrono::milliseconds(caps.connect_timeout);l.last_receive=now;
    send_raw(to,cframe(cmd::cframe|cmd::poll,op::connect,l.cframe_id++,0,l.session,tick()));
    const auto id=l.id;
    links_.emplace(id,std::move(l));by_addr_[to]=id;
    return id;
}

std::uint64_t Engine::link_send(std::uint32_t id,Bytes data,bool core,bool reliable,bool sequential,unsigned priority,
                                std::optional<Clock::time_point> deadline){
    auto* l=link(id);
    if(!l || l->state==LinkState::down || l->closing_requested || l->hard)return 0;
    OutMessage m;m.id=next_message_++;m.data=std::move(data);m.core=core;m.reliable=reliable;m.sequential=sequential;
    m.priority=std::min(priority,2U);m.deadline=deadline;
    const auto message=m.id;
    l->queue[m.priority].push_back(std::move(m));
    return message;
}

void Engine::link_close(std::uint32_t id,bool hard){
    auto* l=link(id);
    if(!l || l->state==LinkState::down)return;
    if(l->state==LinkState::connect_out || l->state==LinkState::connect_in){link_down(*l,true);return;}
    const auto now=Clock::now();
    if(hard){
        if(l->hard)return;
        l->hard=true;l->hard_left=std::max(1U,caps.hard_disconnect_sends);l->hard_due=now;
        finish_messages(*l,hr::user_cancel);
        return;
    }
    if(l->closing_requested)return;
    l->closing_requested=true;l->state=LinkState::closing;
}

Clock::duration Engine::retry_timeout(const Link& l,unsigned retries) const {
    double ms=2.5*l.rtt+100.0;
    if(retries>=1 && retries<=2)ms*=retries+1;
    else if(retries>=3)ms*=std::pow(2.0,static_cast<double>(std::min(retries,8U)-1));
    ms=std::min<double>(ms,std::max(caps.max_send_retry_interval,10U));
    return std::chrono::microseconds(static_cast<std::int64_t>(ms*1000.0));
}

// ── 收 ──
bool Engine::pump(){
    const auto before=events.size();
    std::array<std::uint8_t,65536> buffer{};
    for(const bool enum_socket:{false,true}){
        for(unsigned n=0;n<max_datagrams_per_pump;++n){
            const auto& sock=enum_socket?enum_udp_:udp_;
            if(!sock)break;
            sockaddr_in from{};socklen_t length=sizeof from;
            const auto got=::recvfrom(sock->fd,buffer.data(),buffer.size(),0,reinterpret_cast<sockaddr*>(&from),&length);
            if(got<0){if(errno==EINTR)continue;break;}
            if(from.sin_family!=AF_INET)continue;
            receive_datagram(std::span<const std::uint8_t>(buffer.data(),static_cast<std::size_t>(got)),from_host(from),enum_socket);
        }
    }
    const auto now=Clock::now();
    for(auto& [id,l]:links_)if(l.state!=LinkState::down)link_timers(l,now);
    enum_timers(now);
    session_timers(now);
    flush();
    for(auto it=links_.begin();it!=links_.end();){
        if(it->second.state==LinkState::down){
            if(const auto found=by_addr_.find(it->second.peer);found!=by_addr_.end() && found->second==it->first)by_addr_.erase(found);
            it=links_.erase(it);
        }else ++it;
    }
    return events.size()!=before;
}

void Engine::receive_datagram(std::span<const std::uint8_t> data,const Addr& from,bool enum_socket){
    if(data.empty())return;
    if(data[0]==0){
        if(data.size()<2)return;
        if(data[1]==2){if(const auto q=parse_enum_query(data))on_enum_query(from,*q);}
        else if(data[1]==3 && !enum_socket){if(const auto r=parse_enum_response(data))on_enum_response(from,*r);}
        return;
    }
    if(enum_socket)return;
    if(data[0]&cmd::data){
        const auto it=by_addr_.find(from);if(it==by_addr_.end())return;
        auto* l=link(it->second);
        if(!l || (l->state!=LinkState::up && l->state!=LinkState::closing) || l->hard)return;
        receive_dframe(*l,data);
        return;
    }
    if(const auto f=parse_cframe(data))receive_cframe(*f,from);
}

void Engine::receive_cframe(const CFrame& f,const Addr& from){
    const auto now=Clock::now();
    Link* l=nullptr;
    if(const auto it=by_addr_.find(from);it!=by_addr_.end()){l=link(it->second);if(l && l->state==LinkState::down)l=nullptr;}
    switch(f.opcode){
    case op::connect:{
        if(l && l->session!=f.session && (l->closing_requested || l->hard || l->state==LinkState::closing)){
            // 對方以新的工作階段 ID 重新連線，舊連線正在關閉：結束舊連線、接受新連線
            link_down(*l,false);
            by_addr_.erase(from);l=nullptr;
        }
        if(l){
            if(l->state==LinkState::connect_in && l->session==f.session)
                send_raw(from,cframe(cmd::cframe|cmd::poll,op::connected,l->cframe_id++,f.msg_id,l->session,tick()));
            return;
        }
        if(!accepting_ || !udp_ || (f.version>>16)!=1)return;
        if(by_addr_.contains(from))return; // 舊連線尚未回收
        Link n;n.id=next_link_++;if(!n.id)n.id=next_link_++;
        n.peer=from;n.session=f.session;n.state=LinkState::connect_in;n.started=now;n.remote_version=f.version;n.last_receive=now;
        n.connect_due=now+std::chrono::milliseconds(caps.connect_timeout);
        send_raw(from,cframe(cmd::cframe|cmd::poll,op::connected,n.cframe_id++,f.msg_id,n.session,tick()));
        const auto id=n.id;
        links_.emplace(id,std::move(n));by_addr_[from]=id;
        return;
    }
    case op::connected:{
        if(!l)return;
        if(l->state==LinkState::connect_out){
            if(l->session!=f.session || !(f.command&cmd::poll))return;
            l->remote_version=f.version;
            if(!l->connect_tries){l->rtt=std::max(1.0,std::chrono::duration<double,std::milli>(now-l->started).count());l->rtt_known=true;}
            send_raw(from,cframe(cmd::cframe,op::connected,l->cframe_id++,f.msg_id,l->session,tick()));
            link_up(*l,now);
        }else if(l->state==LinkState::connect_in){
            if(l->session!=f.session || (f.command&cmd::poll))return;
            if(!l->connect_tries){l->rtt=std::max(1.0,std::chrono::duration<double,std::milli>(now-l->started).count());l->rtt_known=true;}
            link_up(*l,now);
        }else if(l->session==f.session && (f.command&cmd::poll)){
            send_raw(from,cframe(cmd::cframe,op::connected,l->cframe_id++,f.msg_id,l->session,tick()));
        }
        return;
    }
    case op::hard_disconnect:{
        if(!l || (l->state!=LinkState::up && l->state!=LinkState::closing))return;
        if(l->session!=f.session)return;
        if(l->hard){link_down(*l,true);return;}
        for(unsigned i=0;i<std::max(1U,caps.hard_disconnect_sends);++i)
            send_raw(from,cframe(cmd::cframe,op::hard_disconnect,l->cframe_id++,f.msg_id,l->session,tick()));
        link_down(*l,true);
        return;
    }
    case op::sack:{
        if(!l || (l->state!=LinkState::up && l->state!=LinkState::closing) || l->hard)return;
        l->last_receive=now;
        process_acks(*l,f.nrcv,f.sack_mask,f.nseq,f.send_mask,now);
        return;
    }
    default:return; // CONNECTED_SIGNED：不支援簽章
    }
}

void Engine::schedule_ack(Link& l,bool poll,bool retry,bool quick,Clock::time_point now){
    const auto due=now+(quick?Clock::duration(ack_delay_short):Clock::duration(ack_delay));
    if(!l.ack_needed || due<l.ack_due)l.ack_due=due;
    l.ack_needed=true;
    if(poll){l.ack_now=true;l.ack_response=true;l.ack_retry=retry;}
}

void Engine::settle(Link& l,std::uint64_t message){
    const auto it=l.inflight.find(message);if(it==l.inflight.end())return;
    if(it->second.first)--it->second.first;
    if(!it->second.first && it->second.second){l.inflight.erase(it);message_done(message,hr::ok);}
}

void Engine::process_acks(Link& l,std::uint8_t nrcv,std::uint64_t sack_mask,std::uint8_t seq_base,std::uint64_t send_mask,Clock::time_point now){
    // bNRcv：之前的框架都已收到
    while(!l.window.empty()){
        const auto d=ahead(l.window.front().seq,nrcv);
        if(d==0 || d>ahead(l.window.front().seq,l.next_send))break;
        auto f=std::move(l.window.front());l.window.pop_front();
        if(!f.retries && f.sent!=Clock::time_point{}){
            const double sample=std::max(1.0,std::chrono::duration<double,std::milli>(now-f.sent).count());
            l.rtt=l.rtt_known?l.rtt*0.875+sample*0.125:sample;l.rtt_known=true;
        }
        if(f.end_stream)l.end_acked=true;
        if(f.reliable && f.message)settle(l,f.message);
        if(l.state==LinkState::down)return;
    }
    for(auto it=l.dropped.begin();it!=l.dropped.end();){
        const auto d=ahead(*it,nrcv);
        if(d>=1 && d<=128)it=l.dropped.erase(it);else ++it;
    }
    // SACK 遮罩：第 i 位元為 bNRcv+1+i 已收到
    if(sack_mask){
        for(auto& f:l.window){
            const auto off=static_cast<std::uint8_t>(f.seq-nrcv-1);
            if(off<64 && ((sack_mask>>off)&1U))f.sacked=true;
        }
        if(!l.window.empty() && !l.window.front().sacked)l.window.front().due=std::min(l.window.front().due,now+10ms);
    }
    // send 遮罩：第 i 位元為 bSeq-1-i 不會重送
    if(send_mask){
        for(unsigned i=0;i<64;++i){
            if(!((send_mask>>i)&1U))continue;
            const auto s=static_cast<std::uint8_t>(seq_base-1-i);
            if(ahead(l.next_recv,s)<64 && !l.early.contains(s)){InFrame p;p.placeholder=true;l.early.emplace(s,std::move(p));}
        }
        advance_receive(l);
    }
}

void Engine::receive_dframe(Link& l,std::span<const std::uint8_t> data){
    const bool ka_session=l.remote_version>=0x00010005U;
    const auto f=parse_dframe(data,ka_session);if(!f)return;
    if((f->control&ctl::keepalive) && ka_session && (!f->session || *f->session!=l.session))return;
    const auto now=Clock::now();
    l.last_receive=now;
    const bool reliable=f->command&cmd::reliable;
    if(reliable){++l.stats.packets_received_g;l.stats.bytes_received_g+=static_cast<std::uint32_t>(data.size());}
    else{++l.stats.packets_received_ng;l.stats.bytes_received_ng+=static_cast<std::uint32_t>(data.size());}
    process_acks(l,f->nrcv,f->sack_mask,f->seq,f->send_mask,now);
    if(l.state==LinkState::down)return;
    const bool poll=f->command&cmd::poll,retry=f->control&ctl::retry;
    const auto d=ahead(l.next_recv,f->seq);
    if(d>=64 || l.early.contains(f->seq)){schedule_ack(l,poll,retry,true,now);return;}
    schedule_ack(l,poll,retry,d!=0,now);
    const std::uint8_t single=cmd::new_msg|cmd::end_msg;
    if(d==0){
        ++l.next_recv;
        deliver_frame(l,f->command,f->control,f->payload);
        if(l.state!=LinkState::down)advance_receive(l);
        return;
    }
    if(!(f->command&cmd::sequential) && (f->command&single)==single && !(f->control&(ctl::keepalive|ctl::end_stream))){
        InFrame p;p.delivered=true;l.early.emplace(f->seq,std::move(p));
        deliver_frame(l,f->command,f->control,f->payload);
        return;
    }
    InFrame in;in.command=f->command;in.control=f->control;in.payload.assign(f->payload.begin(),f->payload.end());
    l.early.emplace(f->seq,std::move(in));
}

void Engine::advance_receive(Link& l){
    for(;;){
        const auto it=l.early.find(l.next_recv);
        if(it==l.early.end())return;
        auto in=std::move(it->second);l.early.erase(it);
        ++l.next_recv;
        if(in.placeholder){
            if(l.assembling_active){l.assembling.clear();l.assembling_active=false;}
            continue;
        }
        if(in.delivered)continue;
        deliver_frame(l,in.command,in.control,in.payload);
        if(l.state==LinkState::down)return;
    }
}

void Engine::deliver_frame(Link& l,std::uint8_t command,std::uint8_t control,std::span<const std::uint8_t> payload){
    const bool end_stream=control&ctl::end_stream;
    if(!(control&ctl::keepalive)){
        if(control&ctl::coalesce){
            if(const auto pieces=split_coalesced(payload))
                for(const auto& p:*pieces){deliver_piece(l,p.command,p.data,true);if(l.state==LinkState::down)return;}
        }else{
            const bool first=command&cmd::new_msg,last=command&cmd::end_msg;
            if(first && last){if(!(end_stream && payload.empty()))deliver_piece(l,command,payload,false);}
            else if(first){
                l.assembling.assign(payload.begin(),payload.end());l.assembling_active=true;
                l.assembling_user=static_cast<std::uint8_t>(command&(cmd::user1|cmd::user2|cmd::reliable));
            }else if(l.assembling_active){
                if(l.assembling.size()+payload.size()>std::min<std::size_t>(assembly_limit,caps.max_recv_message)){
                    l.assembling.clear();l.assembling_active=false;
                }else{
                    l.assembling.insert(l.assembling.end(),payload.begin(),payload.end());
                    if(last){
                        auto whole=std::move(l.assembling);l.assembling.clear();l.assembling_active=false;
                        deliver_piece(l,l.assembling_user,whole,false);
                    }
                }
            }
        }
    }
    if(l.state==LinkState::down)return;
    if(end_stream && !l.got_end){
        l.got_end=true;
        if(!l.closing_requested){l.closing_requested=true;l.state=LinkState::closing;}
        if(!l.reported){l.reported=true;on_link_down(l.id,true);}
    }
}

void Engine::deliver_piece(Link& l,std::uint8_t command,std::span<const std::uint8_t> data,bool coalesced){
    if(command&cmd::user2)return; // 語音
    ++l.stats.messages_received;
    if(command&cmd::user1)core_message(l.id,data);
    else app_message(l.id,Bytes(data.begin(),data.end()),command&cmd::reliable,coalesced);
}

// ── 送 ──
std::uint64_t Engine::sack_mask_of(const Link& l) const {
    std::uint64_t mask=0;
    for(const auto& [seq,in]:l.early){
        if(in.placeholder)continue;
        const auto off=static_cast<std::uint8_t>(seq-l.next_recv-1);
        if(off<64)mask|=std::uint64_t{1}<<off;
    }
    return mask;
}
std::uint64_t Engine::send_mask_of(const Link& l,std::uint8_t seq) const {
    std::uint64_t mask=0;
    for(const auto d:l.dropped){
        const auto off=static_cast<std::uint8_t>(seq-1-d);
        if(off<64)mask|=std::uint64_t{1}<<off;
    }
    return mask;
}

void Engine::transmit(Link& l,Frame& f,bool retry,Clock::time_point now){
    const auto control=static_cast<std::uint8_t>(f.control|(retry?ctl::retry:0));
    std::optional<std::uint32_t> session;
    if(f.keepalive && l.remote_version>=0x00010005U)session=l.session;
    const auto packet=dframe(f.command,control,f.seq,l.next_recv,sack_mask_of(l),send_mask_of(l,f.seq),session,f.payload);
    send_raw(l.peer,packet);
    f.sent=now;f.due=now+retry_timeout(l,f.retries);
    l.last_send=now;l.ack_needed=false;l.ack_now=false;l.ack_response=false;
    const auto size=static_cast<std::uint32_t>(packet.size());
    if(retry){++l.stats.packets_retried;l.stats.bytes_retried+=size;}
    else if(f.reliable){++l.stats.packets_sent_g;l.stats.bytes_sent_g+=size;}
    else{++l.stats.packets_sent_ng;l.stats.bytes_sent_ng+=size;}
    l.bytes_window_start+=size;
    if(!retry && !f.reliable && f.message)settle(l,f.message);
}

void Engine::send_sack(Link& l,Clock::time_point now){
    send_raw(l.peer,sack_frame(l.ack_response,l.ack_retry,l.next_send,l.next_recv,sack_mask_of(l),send_mask_of(l,l.next_send),tick()));
    l.ack_needed=l.ack_now=l.ack_response=l.ack_retry=false;l.last_send=now;
}

void Engine::fill_window(Link& l,Clock::time_point now){
    if(l.state!=LinkState::up && l.state!=LinkState::closing)return;
    if(l.hard)return;
    // 逾時：只取消還沒開始送的訊息
    for(auto& q:l.queue){
        for(auto it=q.begin();it!=q.end();){
            if(it->deadline && now>=*it->deadline){const auto id=it->id;it=q.erase(it);message_done(id,hr::timed_out);}
            else ++it;
        }
    }
    const auto more=[&]{
        if(window_span(l)>=window_limit)return false;
        if(l.current)return true;
        return std::any_of(l.queue.begin(),l.queue.end(),[](const auto& q){return !q.empty();});
    };
    while(window_span(l)<window_limit){
        if(!l.current){
            for(auto& q:l.queue)if(!q.empty()){l.current=std::move(q.front());q.pop_front();break;}
            if(!l.current)break;
            l.inflight[l.current->id]={0,false};
        }
        auto& m=*l.current;
        const auto chunk=std::min(frame_payload,m.data.size()-m.framed);
        const bool first=m.framed==0,last=m.framed+chunk==m.data.size();
        Frame f;f.seq=l.next_send++;f.reliable=m.reliable;f.message=m.id;f.last=last;
        f.command=static_cast<std::uint8_t>(cmd::data|(m.reliable?cmd::reliable:0)|(m.sequential?cmd::sequential:0)|
                                            (first?cmd::new_msg:0)|(last?cmd::end_msg:0)|(m.core?cmd::user1:0));
        f.payload.assign(m.data.begin()+static_cast<std::ptrdiff_t>(m.framed),m.data.begin()+static_cast<std::ptrdiff_t>(m.framed+chunk));
        m.framed+=chunk;
        auto& track=l.inflight[m.id];++track.first;
        if(last){track.second=true;l.current.reset();}
        l.window.push_back(std::move(f));
        if(!more())l.window.back().command|=cmd::poll;
        transmit(l,l.window.back(),false,now);
        if(l.state==LinkState::down || l.hard)return;
    }
    if(l.closing_requested && !l.sent_end && !l.current && window_span(l)<window_limit &&
       std::all_of(l.queue.begin(),l.queue.end(),[](const auto& q){return q.empty();})){
        Frame f;f.seq=l.next_send++;f.reliable=true;f.end_stream=true;
        f.command=cmd::data|cmd::reliable|cmd::sequential|cmd::poll|cmd::new_msg|cmd::end_msg;f.control=ctl::end_stream;
        l.window.push_back(std::move(f));
        transmit(l,l.window.back(),false,now);
        l.sent_end=true;l.end_deadline=now+end_stream_wait;
    }
}

void Engine::flush(){
    const auto now=Clock::now();
    for(auto& [id,l]:links_)if(l.state==LinkState::up || l.state==LinkState::closing)fill_window(l,now);
}

void Engine::link_timers(Link& l,Clock::time_point now){
    if(l.state==LinkState::connect_out || l.state==LinkState::connect_in){
        if(now<l.connect_due)return;
        if(l.connect_tries>=caps.connect_retries){link_down(l,false);return;}
        ++l.connect_tries;
        if(l.state==LinkState::connect_out)send_raw(l.peer,cframe(cmd::cframe|cmd::poll,op::connect,l.cframe_id++,0,l.session,tick()));
        else send_raw(l.peer,cframe(cmd::cframe|cmd::poll,op::connected,l.cframe_id++,0,l.session,tick()));
        const auto interval=std::min<std::uint64_t>(5000,std::uint64_t{std::max(caps.connect_timeout,1U)}<<std::min(l.connect_tries,16U));
        l.connect_due=now+std::chrono::milliseconds(interval);
        return;
    }
    if(l.hard){
        if(l.hard_left && now>=l.hard_due){
            send_raw(l.peer,cframe(cmd::cframe,op::hard_disconnect,l.cframe_id++,0,l.session,tick()));
            --l.hard_left;
            const auto spacing=std::clamp(l.rtt/2.0,10.0,static_cast<double>(std::max(caps.max_hard_disconnect_period,10U)));
            l.hard_due=now+std::chrono::microseconds(static_cast<std::int64_t>(spacing*1000.0));
        }else if(!l.hard_left && now>=l.hard_due)link_down(l,true);
        return;
    }
    // 重送與放棄
    for(std::size_t i=0;i<l.window.size();){
        auto& f=l.window[i];
        if(now<f.due){++i;continue;}
        if(f.sacked){f.due=now+retry_timeout(l,f.retries);++i;continue;}
        if(!f.reliable){
            l.dropped.insert(f.seq);++l.stats.packets_dropped;l.stats.bytes_dropped+=static_cast<std::uint32_t>(f.payload.size());
            l.window.erase(l.window.begin()+static_cast<std::ptrdiff_t>(i));
            if(!l.ack_needed || now+send_mask_delay<l.ack_due){l.ack_due=now+send_mask_delay;}
            l.ack_needed=true;
            continue;
        }
        if(f.retries>=caps.send_retries){link_down(l,false);return;}
        ++f.retries;transmit(l,f,true,now);
        if(l.state==LinkState::down)return;
        ++i;
    }
    if(l.ack_needed && (l.ack_now || now>=l.ack_due))send_sack(l,now);
    // KeepAlive
    const bool idle_queue=!l.current && std::all_of(l.queue.begin(),l.queue.end(),[](const auto& q){return q.empty();});
    if(l.window.empty() && idle_queue && !l.sent_end && now-l.last_receive>=std::chrono::milliseconds(caps.keepalive) &&
       now-l.last_send>=std::chrono::milliseconds(std::min(caps.keepalive,4000U))){
        Frame f;f.seq=l.next_send++;f.reliable=true;f.keepalive=true;
        f.command=cmd::data|cmd::reliable|cmd::sequential|cmd::poll|cmd::new_msg|cmd::end_msg;f.control=ctl::keepalive;
        l.window.push_back(std::move(f));transmit(l,l.window.back(),false,now);
    }
    // 正常關閉
    if(l.sent_end && l.end_acked && (l.got_end || now>=l.end_deadline))link_down(l,true);
    else if(l.sent_end && now>=l.end_deadline)link_down(l,true);
    // 吞吐量（每秒）
    if(now-l.throughput_start>=1s){
        const auto seconds=std::chrono::duration<double>(now-l.throughput_start).count();
        l.stats.throughput=static_cast<std::uint32_t>(static_cast<double>(l.bytes_window_start)/std::max(seconds,0.001));
        l.stats.peak_throughput=std::max(l.stats.peak_throughput,l.stats.throughput);
        l.bytes_window_start=0;l.throughput_start=now;
    }
}

void Engine::link_up(Link& l,Clock::time_point now){
    l.state=LinkState::up;l.last_receive=now;l.notified_up=true;l.throughput_start=now;
    // 交握完成後送一次 KeepAlive 量測 RTT（規格範例 4.1）
    Frame f;f.seq=l.next_send++;f.reliable=true;f.keepalive=true;
    f.command=cmd::data|cmd::reliable|cmd::sequential|cmd::poll|cmd::new_msg|cmd::end_msg;f.control=ctl::keepalive;
    l.window.push_back(std::move(f));transmit(l,l.window.back(),false,now);
    on_link_up(l.id);
}

void Engine::finish_messages(Link& l,std::uint32_t result){
    std::vector<std::uint64_t> ids;
    for(const auto& [id,t]:l.inflight)ids.push_back(id);
    if(l.current && !l.inflight.contains(l.current->id))ids.push_back(l.current->id);
    for(auto& q:l.queue){for(const auto& m:q)ids.push_back(m.id);q.clear();}
    l.inflight.clear();l.current.reset();
    l.window.erase(std::remove_if(l.window.begin(),l.window.end(),[](const Frame& f){return !f.end_stream && !f.keepalive;}),l.window.end());
    for(const auto id:ids)message_done(id,result);
}

void Engine::link_down(Link& l,bool graceful){
    if(l.state==LinkState::down)return;
    const bool was_up=l.notified_up;
    l.state=LinkState::down;l.graceful=graceful;l.failed=!graceful;
    finish_messages(l,hr::connection_lost);
    l.window.clear();l.early.clear();
    if(!l.reported){l.reported=true;on_link_down(l.id,was_up && graceful);}
}
}
