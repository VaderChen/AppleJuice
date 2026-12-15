// DirectPlay 4 工作階段引擎（說明見 dplay_session.hpp）。
#include "dplay_session.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <random>
#include <utility>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace x64arm::dplay {
namespace {
using namespace std::chrono_literals;
constexpr auto name_table_timeout=15s;   // 主機等待 ADDFORWARDACK
constexpr auto connect_timeout=10s;
constexpr auto ping_interval=35s;
constexpr unsigned max_missed_pings=8;
constexpr auto fragment_timeout=15s;
constexpr std::size_t stream_buffer_limit=std::size_t{16}<<20;
constexpr std::size_t max_streams=256;
constexpr std::uint32_t max_fragment_message=16U<<20;
constexpr std::size_t fragment_chunk=0xF000;             // 每段資料量（遠小於 size 欄位上限）
constexpr std::uint32_t fragment_data_offset=48;         // PacketData 相對 Signature 的位置

sockaddr_in to_host(const SockAddr& a){
    sockaddr_in s{};s.sin_len=sizeof s;s.sin_family=AF_INET;s.sin_port=htons(a.port);std::memcpy(&s.sin_addr,a.address.data(),4);return s;
}
SockAddr from_host(const sockaddr_in& s){SockAddr a;std::memcpy(a.address.data(),&s.sin_addr,4);a.port=ntohs(s.sin_port);return a;}
bool configure(int fd){
    const int flags=::fcntl(fd,F_GETFL,0);
    if(flags<0 || ::fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0 || ::fcntl(fd,F_SETFD,FD_CLOEXEC)<0)return false;
    int one=1;(void)::setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof one);
    return true;
}
std::shared_ptr<Socket> make_socket(int type){
    const int fd=::socket(AF_INET,type,0);if(fd<0)return nullptr;
    auto s=std::make_shared<Socket>(fd);
    if(!configure(fd))return nullptr;
    return s;
}
bool bind_to(int fd,std::uint16_t port){
    const auto a=to_host(SockAddr{{},port});
    return ::bind(fd,reinterpret_cast<const sockaddr*>(&a),sizeof a)==0;
}
bool unspecified(const SockAddr& a){return a.address==std::array<std::uint8_t,4>{};}
SockAddr fix(SockAddr a,const SockAddr& source){if(unspecified(a))a.address=source.address;return a;}
Guid random_guid(){
    std::random_device rd;Guid g{};
    for(auto& b:g)b=static_cast<std::uint8_t>(rd());
    g[7]=static_cast<std::uint8_t>((g[7]&0x0F)|0x40);g[8]=static_cast<std::uint8_t>((g[8]&0x3F)|0x80);
    return g;
}
std::uint32_t random_u32(){std::random_device rd;return static_cast<std::uint32_t>(rd());}
std::uint32_t tick(){return static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());}
std::optional<SockAddr> resolve(const std::optional<std::string>& name,std::uint16_t port){
    if(!name || name->empty())return SockAddr{{255,255,255,255},port}; // 沒有指定：廣播
    SockAddr a;a.port=port;
    in_addr parsed{};
    if(::inet_pton(AF_INET,name->c_str(),&parsed)==1){std::memcpy(a.address.data(),&parsed,4);return a;}
    addrinfo hints{};hints.ai_family=AF_INET;addrinfo* list=nullptr;
    if(::getaddrinfo(name->c_str(),nullptr,&hints,&list)!=0 || !list)return std::nullopt;
    sockaddr_in in{};std::memcpy(&in,list->ai_addr,std::min<std::size_t>(sizeof in,list->ai_addrlen));
    ::freeaddrinfo(list);
    std::memcpy(a.address.data(),&in.sin_addr,4);
    return a;
}
std::u16string text_or_empty(const std::optional<std::u16string>& s){return s?*s:std::u16string{};}
std::uint32_t u32(std::span<const std::uint8_t> body,std::size_t at){return u32_at(body,at).value_or(0);}
}

Socket::~Socket(){if(fd>=0)::close(fd);}

Engine::Engine(bool io):external_io(io){}
Engine::~Engine(){close_sockets();}

void Engine::close_sockets(){listen_.reset();udp_.reset();enum_udp_.reset();streams_.clear();port_=enum_bound_=0;}
SockAddr Engine::reply_address() const {return SockAddr{{},port_};}
bool Engine::active() const {return listen_ || udp_ || enum_udp_ || !streams_.empty();}

std::uint32_t Engine::player_count() const {
    return static_cast<std::uint32_t>(std::count_if(players.begin(),players.end(),[](const auto& e){return !e.second.group && !e.second.system;}));
}

std::uint32_t Engine::bind_ports(){
    if(listen_ && udp_)return hr::ok;
    if(!external_io)return hr::unavailable;
    for(std::uint32_t port=first_port;port<=last_port;++port){
        auto tcp=make_socket(SOCK_STREAM),udp=make_socket(SOCK_DGRAM);
        if(!tcp || !udp)return hr::generic;
        int one=1;
        (void)::setsockopt(tcp->fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one);
        (void)::setsockopt(udp->fd,SOL_SOCKET,SO_BROADCAST,&one,sizeof one);
        const auto value=static_cast<std::uint16_t>(port);
        if(!bind_to(tcp->fd,value) || ::listen(tcp->fd,32)!=0 || !bind_to(udp->fd,value))continue;
        listen_=std::move(tcp);udp_=std::move(udp);port_=value;
        return hr::ok;
    }
    return hr::no_connection;
}
// 主機的列舉接收埠：多個主機（不同程序）可共用，廣播都收得到
bool Engine::bind_enum(){
    if(enum_udp_)return true;
    auto s=make_socket(SOCK_DGRAM);if(!s)return false;
    int one=1;
    (void)::setsockopt(s->fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one);
    (void)::setsockopt(s->fd,SOL_SOCKET,SO_REUSEPORT,&one,sizeof one);
    const auto port=target_port?target_port:enum_port;
    if(!bind_to(s->fd,port))return false;
    enum_udp_=std::move(s);enum_bound_=port;
    return true;
}

// ── ID 配置（主機） ──
std::uint32_t Engine::make_id(bool server){
    if(server)return players.contains(id_server)?0:id_server;
    std::uint32_t index=1;
    while(index<0x10000U && indices_.contains(static_cast<std::uint16_t>(index)))++index;
    if(index>=0x10000U)return 0;
    for(int attempt=0;attempt<64;++attempt){
        const auto raw=((uniqueness_&0xFFFFU)<<16)|index;
        uniqueness_=uniqueness_+1;
        const auto id=raw^session.reserved1;
        if(id==0 || id==id_server || id==id_unknown || players.contains(id))continue;
        indices_.insert(static_cast<std::uint16_t>(index));
        return id;
    }
    return 0;
}
void Engine::release_id(std::uint32_t id){
    if(!host || id==id_server)return;
    indices_.erase(static_cast<std::uint16_t>((id^session.reserved1)&0xFFFFU));
}

// ── 傳送 ──
Stream* Engine::stream_to(const SockAddr& target){
    for(auto& s:streams_)if(s.outgoing && !s.failed && s.peer==target)return &s;
    if(streams_.size()>=max_streams || !target.port)return nullptr;
    auto socket=make_socket(SOCK_STREAM);if(!socket)return nullptr;
    const auto a=to_host(target);
    Stream s;s.socket=socket;s.peer=target;s.outgoing=true;s.started=Clock::now();
    if(::connect(socket->fd,reinterpret_cast<const sockaddr*>(&a),sizeof a)==0)s.connected=true;
    else if(errno!=EINPROGRESS)s.failed=true;
    streams_.push_back(std::move(s));
    return &streams_.back();
}
void Engine::send_tcp(const SockAddr& target,Bytes message){
    if(message.size()>max_message){
        // size 欄位只有 20 位元：去掉服務提供者前置後切成 DPSP_MSG_PACKET，收端重組後重新交給接收流程
        if(message.size()-prefix_size>max_fragment_message)return;
        const std::span<const std::uint8_t> payload(message.data()+prefix_size,message.size()-prefix_size);
        const auto id=random_guid();
        const auto total=(payload.size()+fragment_chunk-1)/fragment_chunk;
        for(std::size_t i=0;i<total;++i){
            const auto at=i*fragment_chunk;const auto n=std::min(fragment_chunk,payload.size()-at);
            Builder b(command::packet,reply_address());
            b.guid(id).u32(static_cast<std::uint32_t>(i)).u32(static_cast<std::uint32_t>(n)).u32(static_cast<std::uint32_t>(at))
             .u32(static_cast<std::uint32_t>(total)).u32(static_cast<std::uint32_t>(payload.size())).u32(fragment_data_offset).bytes(payload.subspan(at,n));
            send_tcp(target,b.finish());
        }
        return;
    }
    auto* s=stream_to(target);if(!s || s->failed)return;
    if(s->out.size()+message.size()>stream_buffer_limit){s->failed=true;return;}
    s->out.insert(s->out.end(),message.begin(),message.end());
    if(s->connected)while(!s->out.empty()){
        const auto n=::send(s->socket->fd,s->out.data(),s->out.size(),0);
        if(n>0){s->out.erase(s->out.begin(),s->out.begin()+n);continue;}
        if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR))break;
        s->failed=true;break;
    }
}
void Engine::send_udp(const SockAddr& target,const Bytes& message){
    if(!udp_ || !target.port)return;
    const auto a=to_host(target);
    (void)::sendto(udp_->fd,message.data(),message.size(),0,reinterpret_cast<const sockaddr*>(&a),sizeof a);
}
void Engine::send_system(std::uint32_t system_player,Bytes message){
    const auto it=players.find(system_player);
    if(it==players.end() || it->second.local || !it->second.system)return;
    send_tcp(it->second.stream,std::move(message));
}
void Engine::broadcast(const Bytes& message,std::uint32_t except){
    std::vector<SockAddr> targets;
    for(const auto& [id,p]:players)if(p.system && !p.local && id!=except)targets.push_back(p.stream);
    for(const auto& t:targets)send_tcp(t,message);
}

// ── 佇列 ──
void Engine::enqueue(Message m){
    if(queue.size()>=queue_limit_messages)return;
    if(m.to==0 || m.to==id_unknown)notify_all=true;else notify_players.insert(m.to);
    queue.push_back(std::move(m));
}
void Engine::sys_message(SystemMessage s){
    if((s.type==sys::set_data || s.type==sys::set_name) && (session.flags&session_no_data_messages))return;
    Message m;m.from=id_sysmsg;m.to=0;m.system=true;m.sys=std::move(s);
    enqueue(std::move(m));
}
// 本機動作產生的系統訊息只給其他本機玩家：沒有其他本機玩家時不放進佇列
void Engine::local_sys_message(SystemMessage s,std::uint32_t subject){
    const bool others=std::any_of(players.begin(),players.end(),[&](const auto& e){
        return e.second.local && !e.second.system && !e.second.group && e.first!=subject;});
    if(others)sys_message(std::move(s));
}
bool Engine::matches(const Message& m,std::uint32_t flags,std::uint32_t from,std::uint32_t to) const {
    constexpr std::uint32_t to_player=2,from_player=4;
    if(flags&to_player){
        if(m.to!=to){
            if(m.to!=0 && m.to!=id_unknown)return false;
            const auto it=players.find(to);
            if(it==players.end() || !it->second.local || it->second.system || it->second.group)return false;
        }
    }
    if((flags&from_player) && m.from!=from)return false;
    return true;
}
std::set<std::uint32_t> Engine::recipients(std::uint32_t to) const {
    std::set<std::uint32_t> out;
    if(to==id_all){
        for(const auto& [id,p]:players)if(!p.group && !p.system)out.insert(id);
        return out;
    }
    const auto it=players.find(to);if(it==players.end())return out;
    if(!it->second.group){if(!it->second.system)out.insert(to);return out;}
    // 群組：成員與捷徑群組（遞迴）的成員
    std::set<std::uint32_t> visited;std::vector<std::uint32_t> pending{to};
    while(!pending.empty()){
        const auto g=pending.back();pending.pop_back();
        if(!visited.insert(g).second)continue;
        const auto found_group=players.find(g);if(found_group==players.end() || !found_group->second.group)continue;
        for(const auto member:found_group->second.members)if(const auto p=players.find(member);p!=players.end() && !p->second.system)out.insert(member);
        for(const auto child:found_group->second.shortcuts)pending.push_back(child);
    }
    return out;
}

// ── 名稱表 ──
Entry Engine::entry_of(const Player& p,bool for_wire) const {
    Entry e;e.id=p.id;e.system_player=p.system?p.id:p.system_player;e.version=p.version;e.parent=p.parent;
    e.flags=p.flags&(flag_server_player|flag_spectator|flag_staging_area|flag_hidden);
    if(p.system){e.flags|=player_system|player_in_group;if(p.id==name_server)e.flags|=player_name_server;}
    if(p.local && for_wire)e.flags|=player_local;
    for(const auto& [id,g]:players){
        if(!g.group)continue;
        if((!p.group && g.members.contains(p.id)) || (p.group && g.shortcuts.contains(p.id))){e.flags|=player_in_group;break;}
    }
    e.short_name=p.name.short_name;e.long_name=p.name.long_name;
    if(p.system)e.sp_data=p.local?sp_data(reply_address(),reply_address()):sp_data(p.stream,p.datagram);
    e.data=p.remote_data;
    if(p.group){e.members.assign(p.members.begin(),p.members.end());e.shortcuts.assign(p.shortcuts.begin(),p.shortcuts.end());}
    return e;
}
Player Engine::player_of(const Entry& e,bool group) const {
    Player p;p.id=e.id;p.group=group;p.system=!group && (e.flags&player_system)!=0;
    p.flags=e.flags&(flag_server_player|flag_spectator|flag_staging_area|flag_hidden);
    if(!group && e.id==id_server)p.flags|=flag_server_player;
    p.system_player=p.system?e.id:e.system_player;p.version=e.version;p.parent=e.parent;
    p.name.short_name=e.short_name;p.name.long_name=e.long_name;p.remote_data=e.data;
    if(group){p.members.insert(e.members.begin(),e.members.end());p.shortcuts.insert(e.shortcuts.begin(),e.shortcuts.end());}
    if(const auto a=sp_addresses(e.sp_data)){p.stream=a->first;p.datagram=a->second;}
    p.last_seen=Clock::now();
    return p;
}
void Engine::remove_player(std::uint32_t id,bool notify){
    const auto it=players.find(id);if(it==players.end())return;
    Player p=std::move(it->second);players.erase(it);
    for(auto& [gid,g]:players)if(g.group){g.members.erase(id);g.shortcuts.erase(id);}
    release_id(id);
    session.current_players=player_count();
    if(notify && !p.system){
        SystemMessage m;m.type=sys::destroy;m.player_type=p.group?0U:1U;m.id=id;m.local_data=std::move(p.local_data);m.data=std::move(p.remote_data);
        m.name=std::move(p.name);m.parent=p.parent;m.flags=p.flags|(p.local?flag_local:0U);
        sys_message(std::move(m));
    }
}
void Engine::lose_system_player(std::uint32_t system){
    if(system==system_id)return;
    std::vector<std::uint32_t> owned;
    for(const auto& [id,p]:players)if(!p.system && !p.group && p.system_player==system)owned.push_back(id);
    for(const auto id:owned)remove_player(id,true);
    const bool was_name_server=system==name_server;
    remove_player(system,false);
    for(auto it=joins_.begin();it!=joins_.end();){
        it->waiting.erase(system);
        if(it->joiner==system){it=joins_.erase(it);continue;}
        ++it;
    }
    if(!was_name_server || host)return;
    if(session.flags&session_migrate_host){
        std::uint32_t lowest=0;bool any=false;
        for(const auto& [id,p]:players)if(p.system && (!any || id<lowest)){lowest=id;any=true;}
        if(any && lowest==system_id){become_host();return;}
        if(any){name_server=lowest;return;}
    }
    lost=true;
    SystemMessage m;m.type=sys::session_lost;sys_message(std::move(m));
}
// 主機宣告某系統玩家離開（連線中斷或保持連線逾時）
void Engine::drop_system(std::uint32_t system){
    std::vector<std::uint32_t> owned;
    for(const auto& [id,p]:players)if(!p.system && !p.group && p.system_player==system)owned.push_back(id);
    const auto announce=[&](std::uint32_t id){
        Builder b(command::delete_player,reply_address());b.u32(0).u32(id).u32(0).u32(0).u32(0);
        broadcast(b.finish(),system);
    };
    for(const auto id:owned)announce(id);
    announce(system);
    lose_system_player(system);
}
void Engine::become_host(){
    host=true;name_server=system_id;
    indices_.clear();std::uint32_t top=0;
    for(const auto& [id,p]:players){
        if(id==id_server)continue;
        const auto raw=id^session.reserved1;
        indices_.insert(static_cast<std::uint16_t>(raw&0xFFFFU));top=std::max(top,raw>>16);
    }
    uniqueness_=top+1;
    (void)bind_enum();
    Builder b(command::i_am_name_server,reply_address());
    b.u32(0).u32(system_id).u32(player_system|player_name_server|player_in_group).u32(32).bytes(sp_data(reply_address(),reply_address()));
    broadcast(b.finish());
    SystemMessage m;m.type=sys::host;sys_message(std::move(m));
}

// 名稱表訊息的共同部分：計數、位移、工作階段描述、名稱與密碼
Bytes Engine::name_table(std::uint16_t cmd,bool super_packed,bool include_password){
    Builder b(cmd,reply_address());
    std::vector<const Player*> list_players,list_groups,list_shortcuts;
    for(const auto& [id,p]:players){
        if(!p.group){list_players.push_back(&p);continue;}
        list_groups.push_back(&p);
        if(!p.shortcuts.empty())list_shortcuts.push_back(&p);
    }
    b.u32(static_cast<std::uint32_t>(list_players.size())).u32(static_cast<std::uint32_t>(list_groups.size()));
    const auto packed_at=b.offset();b.u32(0);
    b.u32(super_packed?static_cast<std::uint32_t>(list_shortcuts.size()):0U);
    const auto desc_at=b.offset();b.u32(0);
    const auto name_at=b.offset();b.u32(0);
    const auto password_at=b.offset();b.u32(0);
    b.patch_u32(desc_at,b.offset());
    SessionDesc d=session;d.current_players=player_count();
    if(session.password && !session.password->empty())d.flags|=session_password_required;
    Bytes raw;put_session_desc(raw,d);b.bytes(raw);
    if(session.name){b.patch_u32(name_at,b.offset());b.text(*session.name);}
    if(include_password && session.password && !session.password->empty()){b.patch_u32(password_at,b.offset());b.text(*session.password);}
    b.patch_u32(packed_at,b.offset());
    Bytes entries;
    if(super_packed){
        for(const auto* p:list_players)put_super_packed(entries,entry_of(*p,true),false,false);
        for(const auto* g:list_groups)put_super_packed(entries,entry_of(*g,true),true,false);
        for(const auto* g:list_shortcuts){auto e=entry_of(*g,true);e.members.clear();put_super_packed(entries,e,false,true);}
    }else{
        for(const auto* p:list_players)put_packed(entries,entry_of(*p,true));
        for(const auto* g:list_groups)put_packed(entries,entry_of(*g,true));
    }
    b.bytes(entries);
    return b.finish();
}

// ── 操作 ──
std::uint32_t Engine::start_enum(const Guid& app,std::uint32_t flags,const std::optional<std::u16string>& password){
    if(!external_io)return hr::unavailable;
    if(const auto r=bind_ports();r!=hr::ok)return r;
    const auto target=resolve(target_host,target_port?target_port:enum_port);
    if(!target)return hr::no_connection;
    enumerating=true;enum_started=Clock::now();enum_app=app;enum_flags=flags;enum_password=password;
    Builder b(command::enum_sessions,reply_address());
    b.guid(app);
    const auto password_at=b.offset();b.u32(0);
    b.u32(flags&(enum_available|enum_all|enum_password_required));
    if(password && !password->empty()){b.patch_u32(password_at,b.offset());b.text(*password);}
    send_udp(*target,b.finish());
    return hr::ok;
}
void Engine::stop_enum(){enumerating=false;}
void Engine::prune_found(Clock::time_point now,Clock::duration max_age){
    for(auto it=found.begin();it!=found.end();)if(now-it->second.seen>max_age)it=found.erase(it);else ++it;
}

std::uint32_t Engine::create_session(const SessionDesc& desc,bool keep_instance){
    if(open)return hr::already_initialized;
    if(!external_io)return hr::unavailable;
    if(bind_ports()!=hr::ok)return hr::cant_create_session;
    (void)bind_enum();
    session=desc;if(!keep_instance || session.instance==Guid{})session.instance=random_guid();session.reserved1=random_u32();session.current_players=0;
    session.flags&=~session_password_required;
    if(session.password && !session.password->empty())session.flags|=session_password_required;
    host=true;open=true;lost=false;indices_.clear();uniqueness_=1+(random_u32()&0xFFU);players.clear();
    const auto id=make_id(false);
    if(!id){close();return hr::cant_create_session;}
    Player sp;sp.id=id;sp.system=true;sp.local=true;sp.system_player=id;sp.stream=sp.datagram=reply_address();sp.last_seen=Clock::now();
    players.emplace(id,std::move(sp));
    system_id=name_server=id;
    last_ping_=Clock::now();
    return hr::ok;
}
std::uint32_t Engine::begin_join(const Guid& instance,const std::optional<std::u16string>& password,std::uint32_t& request){
    if(open)return hr::already_initialized;
    if(!external_io)return hr::unavailable;
    const auto it=found.find(instance);if(it==found.end())return hr::no_sessions;
    if(bind_ports()!=hr::ok)return hr::no_connection;
    session=it->second.desc;host=false;lost=false;host_address_=it->second.host;join_password_=password;players.clear();
    Request r;r.kind=2;r.deadline=Clock::now()+name_table_timeout+5s;
    request=next_request++;requests[request]=std::move(r);
    join_request=request;join_stage_=1;
    Builder b(command::request_player_id,reply_address());b.u32(player_system);
    send_tcp(host_address_,b.finish());
    return hr::pending;
}
void Engine::finish_join(bool ok){
    if(join_request){
        if(auto it=requests.find(*join_request);it!=requests.end() && !it->second.done){it->second.done=true;it->second.result=ok?hr::ok:hr::timeout;}
    }
    join_request.reset();join_stage_=0;
    if(!ok){open=false;players.clear();system_id=name_server=0;}
}
std::uint32_t Engine::begin_request_id(bool group,std::uint32_t& request){
    if(!open || lost)return hr::session_lost;
    if(id_request)return hr::busy;
    const auto it=players.find(name_server);
    if(it==players.end())return hr::no_name_server_found;
    Request r;r.kind=1;r.deadline=Clock::now()+5s;
    request=next_request++;requests[request]=std::move(r);id_request=request;
    Builder b(group?command::request_group_id:command::request_player_id,reply_address());b.u32(0);
    send_tcp(it->second.stream,b.finish());
    return hr::pending;
}
std::uint32_t Engine::allocate_id(bool group,std::uint32_t flags,std::uint32_t& id){
    id=0;
    if(!open || lost)return hr::session_lost;
    if(!group){
        if(session.flags&session_new_players_disabled)return hr::no_new_players;
        if(session.max_players && player_count()>=session.max_players)return hr::no_new_players;
        if(flags&flag_server_player){
            if(!host)return hr::access_denied;
            id=make_id(true);return id?hr::ok:hr::cant_create_player;
        }
    }
    id=make_id(false);
    return id?hr::ok:(group?hr::cant_create_group:hr::cant_create_player);
}
std::uint32_t Engine::add_local_player(std::uint32_t id,const Name& name,const Bytes& data,std::uint32_t flags,std::uint64_t event){
    if(!open || lost)return hr::session_lost;
    Player p;p.id=id;p.local=true;p.system_player=system_id;p.flags=flags&(flag_server_player|flag_spectator);
    if(id==id_server)p.flags|=flag_server_player;
    p.name=name;p.remote_data=data;p.event=event;p.last_seen=Clock::now();
    players[id]=p;
    session.current_players=player_count();
    Builder b(command::create_player,reply_address());b.u32(0).u32(id).u32(0).u32(28).u32(0);
    Bytes packed;put_packed(packed,entry_of(p,true));b.bytes(packed).u32(0).u32(0);
    broadcast(b.finish());
    SystemMessage m;m.type=sys::create;m.player_type=1;m.id=id;m.current_players=session.current_players;m.data=data;m.name=name;
    m.flags=p.flags|flag_local;
    local_sys_message(std::move(m),id);
    return hr::ok;
}
std::uint32_t Engine::add_local_group(std::uint32_t id,std::uint32_t parent,const Name& name,const Bytes& data,std::uint32_t flags){
    if(!open || lost)return hr::session_lost;
    if(parent){const auto it=players.find(parent);if(it==players.end() || !it->second.group)return hr::invalid_group;}
    Player g;g.id=id;g.group=true;g.local=true;g.system_player=system_id;g.parent=parent;g.flags=flags&(flag_staging_area|flag_hidden);
    g.name=name;g.remote_data=data;
    players[id]=g;
    Builder b(command::create_group,reply_address());b.u32(0).u32(id).u32(0).u32(28).u32(0);
    Bytes packed;put_packed(packed,entry_of(g,true));b.bytes(packed).u32(0).u32(0);
    broadcast(b.finish());
    SystemMessage m;m.type=sys::create;m.player_type=0;m.id=id;m.current_players=player_count();m.data=data;m.name=name;m.parent=parent;
    m.flags=g.flags|flag_local;
    local_sys_message(std::move(m),0);
    return hr::ok;
}
std::uint32_t Engine::destroy(std::uint32_t id,bool group){
    if(!open || lost)return hr::session_lost;
    const auto it=players.find(id);
    if(it==players.end() || it->second.group!=group || it->second.system)return group?hr::invalid_group:hr::invalid_player;
    if(!group && !it->second.local)return hr::access_denied;
    if(group){
        // 在此群組內建立的群組一併刪除
        std::vector<std::uint32_t> children;
        for(const auto& [child,p]:players)if(p.group && p.parent==id)children.push_back(child);
        for(const auto child:children)(void)destroy(child,true);
    }
    Builder b(group?command::delete_group:command::delete_player,reply_address());
    b.u32(0).u32(group?0U:id).u32(group?id:0U).u32(0).u32(0);
    broadcast(b.finish());
    // 本機的其他玩家收到 DPSYS_DESTROYPLAYERORGROUP；被刪除的本機玩家自己不會收到
    const auto it2=players.find(id);
    if(it2==players.end())return hr::ok;
    Player p=std::move(it2->second);players.erase(it2);
    for(auto& [gid,g]:players)if(g.group){g.members.erase(id);g.shortcuts.erase(id);}
    release_id(id);session.current_players=player_count();
    std::erase_if(queue,[&](const Message& m){return !p.group && m.to==id;});
    SystemMessage m;m.type=sys::destroy;m.player_type=group?0U:1U;m.id=id;m.local_data=std::move(p.local_data);m.data=std::move(p.remote_data);
    m.name=std::move(p.name);m.parent=p.parent;m.flags=p.flags|(p.local?flag_local:0U);
    local_sys_message(std::move(m),id);
    return hr::ok;
}
std::uint32_t Engine::add_to_group(std::uint32_t group,std::uint32_t player){
    if(!open || lost)return hr::session_lost;
    const auto g=players.find(group);if(g==players.end() || !g->second.group)return hr::invalid_group;
    const auto p=players.find(player);if(p==players.end() || p->second.group || p->second.system)return hr::invalid_player;
    if(!g->second.members.insert(player).second)return hr::ok;
    Builder b(command::add_player_to_group,reply_address());b.u32(0).u32(player).u32(group).u32(0).u32(0);
    broadcast(b.finish());
    SystemMessage m;m.type=sys::add_player_to_group;m.group=group;m.player=player;local_sys_message(std::move(m),0);
    return hr::ok;
}
std::uint32_t Engine::remove_from_group(std::uint32_t group,std::uint32_t player){
    if(!open || lost)return hr::session_lost;
    const auto g=players.find(group);if(g==players.end() || !g->second.group)return hr::invalid_group;
    if(!g->second.members.erase(player))return hr::invalid_player;
    Builder b(command::delete_player_from_group,reply_address());b.u32(0).u32(player).u32(group).u32(0).u32(0);
    broadcast(b.finish());
    SystemMessage m;m.type=sys::delete_player_from_group;m.group=group;m.player=player;local_sys_message(std::move(m),0);
    return hr::ok;
}
std::uint32_t Engine::add_group_to_group(std::uint32_t parent,std::uint32_t group){
    if(!open || lost)return hr::session_lost;
    const auto pg=players.find(parent);const auto g=players.find(group);
    if(pg==players.end() || !pg->second.group || g==players.end() || !g->second.group || parent==group)return hr::invalid_group;
    if(!pg->second.shortcuts.insert(group).second)return hr::ok;
    Builder b(command::add_shortcut_to_group,reply_address());b.u32(0).u32(group).u32(parent).u32(0).u32(0);
    broadcast(b.finish());
    SystemMessage m;m.type=sys::add_group_to_group;m.group=parent;m.player=group;local_sys_message(std::move(m),0);
    return hr::ok;
}
std::uint32_t Engine::remove_group_from_group(std::uint32_t parent,std::uint32_t group){
    if(!open || lost)return hr::session_lost;
    const auto pg=players.find(parent);
    if(pg==players.end() || !pg->second.group)return hr::invalid_group;
    if(!pg->second.shortcuts.erase(group))return hr::invalid_group;
    Builder b(command::delete_group_from_group,reply_address());b.u32(0).u32(group).u32(parent).u32(0).u32(0);
    broadcast(b.finish());
    SystemMessage m;m.type=sys::delete_group_from_group;m.group=parent;m.player=group;local_sys_message(std::move(m),0);
    return hr::ok;
}
std::uint32_t Engine::set_data(std::uint32_t id,bool group,const Bytes& data,bool local,bool guaranteed){
    (void)guaranteed; // 系統訊息一律經 TCP
    if(!open || lost)return hr::session_lost;
    const auto it=players.find(id);
    if(it==players.end() || it->second.group!=group || it->second.system)return group?hr::invalid_group:hr::invalid_player;
    if(local){it->second.local_data=data;return hr::ok;}
    if(!group && !it->second.local)return hr::access_denied;
    it->second.remote_data=data;
    Builder b(group?command::group_data_changed:command::player_data_changed,reply_address());
    b.u32(0).u32(id).u32(static_cast<std::uint32_t>(data.size()));
    const auto data_at=b.offset();b.u32(0);
    b.patch_u32(data_at,b.offset());b.bytes(data);
    broadcast(b.finish());
    SystemMessage m;m.type=sys::set_data;m.player_type=group?0U:1U;m.id=id;m.data=data;local_sys_message(std::move(m),group?0U:id);
    return hr::ok;
}
std::uint32_t Engine::set_name(std::uint32_t id,bool group,const Name& name,bool local){
    if(!open || lost)return hr::session_lost;
    const auto it=players.find(id);
    if(it==players.end() || it->second.group!=group || it->second.system)return group?hr::invalid_group:hr::invalid_player;
    if(!group && !it->second.local)return hr::access_denied;
    it->second.name=name;
    if(local)return hr::ok;
    Builder b(group?command::group_name_changed:command::player_name_changed,reply_address());
    b.u32(0).u32(id);
    const auto short_at=b.offset();b.u32(0);const auto long_at=b.offset();b.u32(0);
    if(name.short_name){b.patch_u32(short_at,b.offset());b.text(*name.short_name);}
    if(name.long_name){b.patch_u32(long_at,b.offset());b.text(*name.long_name);}
    broadcast(b.finish());
    SystemMessage m;m.type=sys::set_name;m.player_type=group?0U:1U;m.id=id;m.name=name;local_sys_message(std::move(m),group?0U:id);
    return hr::ok;
}
std::uint32_t Engine::set_session_desc(const SessionDesc& desc,bool local){
    if(!open || lost)return hr::session_lost;
    if(!host)return hr::access_denied;
    const auto instance=session.instance,application=session.application;const auto key=session.reserved1;
    session=desc;session.instance=instance;session.application=application;session.reserved1=key;session.current_players=player_count();
    session.flags&=~session_password_required;
    if(session.password && !session.password->empty())session.flags|=session_password_required;
    if(local)return hr::ok;
    Builder b(command::session_desc_changed,reply_address());
    b.u32(0);
    const auto name_at=b.offset();b.u32(0);const auto password_at=b.offset();b.u32(0);
    Bytes raw;put_session_desc(raw,session);b.bytes(raw);
    if(session.name){b.patch_u32(name_at,b.offset());b.text(*session.name);}
    if(session.password && !session.password->empty()){b.patch_u32(password_at,b.offset());b.text(*session.password);}
    broadcast(b.finish());
    return hr::ok;
}
std::uint32_t Engine::send(std::uint32_t from,std::uint32_t to,std::span<const std::uint8_t> data,bool guaranteed,std::uint32_t priority){
    if(!open || lost)return hr::session_lost;
    if(data.size()>max_app_message)return hr::send_too_big;
    if(to!=id_all && !players.contains(to))return hr::invalid_player;
    auto targets=recipients(to);
    if(to==id_all || players.at(to).group)targets.erase(from); // 送給全部或群組時不含寄件者
    const bool no_ids=(session.flags&session_no_message_id)!=0;
    std::set<std::uint32_t> systems_done;
    for(const auto target:targets){
        const auto it=players.find(target);if(it==players.end())continue;
        const auto& p=it->second;
        if(p.local){Message m;m.from=no_ids?id_unknown:from;m.to=target;m.data.assign(data.begin(),data.end());m.priority=priority;enqueue(std::move(m));continue;}
        if(no_ids && !systems_done.insert(p.system_player).second)continue; // 沒有 ID 時每台機器送一份
        const auto sp=players.find(p.system_player);if(sp==players.end())continue;
        auto message=player_message(reply_address(),no_ids?std::nullopt:std::optional<std::pair<std::uint32_t,std::uint32_t>>(std::pair{from,target}),data);
        // 內容在 Signature 位置剛好是 'play'：包成 PLAYERWRAPPER 以免被當成系統訊息
        if(message.size()>=prefix_size+4 && u32(message,prefix_size)==signature){
            Builder w(command::player_wrapper,reply_address());w.bytes(message);message=w.finish();
        }
        if(!guaranteed && message.size()<=udp_limit && sp->second.datagram.port)send_udp(sp->second.datagram,message);
        else send_tcp(sp->second.stream,std::move(message));
    }
    return hr::ok;
}
std::uint32_t Engine::chat(std::uint32_t from,std::uint32_t to,const std::u16string& text,bool guaranteed){
    if(!open || lost)return hr::session_lost;
    if(to!=id_all && !players.contains(to))return hr::invalid_player;
    const bool to_group=to!=id_all && players.at(to).group;
    auto targets=recipients(to);targets.erase(from);
    bool local_target=false;std::set<std::uint32_t> systems;
    for(const auto t:targets){
        const auto it=players.find(t);if(it==players.end())continue;
        if(it->second.local)local_target=true;else systems.insert(it->second.system_player);
    }
    Builder b(command::chat,reply_address());
    b.u32(from).u32(to).u32(guaranteed?1U:0U);
    const auto text_at=b.offset();b.u32(0);
    b.patch_u32(text_at,b.offset());b.text(text);
    const auto message=b.finish();
    for(const auto system:systems)send_system(system,message);
    if(local_target){
        SystemMessage m;m.type=sys::chat;m.player=from;m.id=to_group||to==id_all?0U:to;m.to_group=to_group?to:0U;m.text=text;m.chat_flags=guaranteed?1U:0U;
        sys_message(std::move(m));
    }
    return hr::ok;
}
std::uint32_t Engine::begin_enum_players(const Guid& instance,std::uint32_t& request){
    if(!external_io)return hr::unavailable;
    const auto it=found.find(instance);if(it==found.end())return hr::no_sessions;
    if(bind_ports()!=hr::ok)return hr::no_connection;
    if(enum_players_request)return hr::busy;
    Request r;r.kind=3;r.deadline=Clock::now()+5s;
    request=next_request++;requests[request]=std::move(r);enum_players_request=request;
    Builder b(command::enum_player,reply_address());
    send_tcp(it->second.host,b.finish());
    return hr::pending;
}
void Engine::close(){
    if(open && !lost){
        // 先刪除本機玩家與群組，最後是系統玩家
        std::vector<std::uint32_t> mine;
        for(const auto& [id,p]:players)if(p.local && !p.system && !p.group)mine.push_back(id);
        for(const auto id:mine){Builder b(command::delete_player,reply_address());b.u32(0).u32(id).u32(0).u32(0).u32(0);broadcast(b.finish());}
        Builder b(command::delete_player,reply_address());b.u32(0).u32(system_id).u32(0).u32(0).u32(0);broadcast(b.finish());
        flush(std::chrono::milliseconds(250));
    }
    open=false;host=false;lost=false;players.clear();queue.clear();system_id=name_server=0;joins_.clear();fragments_.clear();
    requests.clear();join_request.reset();id_request.reset();enum_players_request.reset();join_stage_=0;indices_.clear();
    enumerating=false;
    close_sockets();
}

void Engine::flush(std::chrono::milliseconds limit){
    const auto deadline=Clock::now()+limit;
    for(;;){
        std::vector<pollfd> waits;std::vector<Stream*> owners;
        for(auto& s:streams_){
            if(s.failed || s.out.empty())continue;
            if(s.connected){
                while(!s.out.empty()){
                    const auto n=::send(s.socket->fd,s.out.data(),s.out.size(),0);
                    if(n>0){s.out.erase(s.out.begin(),s.out.begin()+n);continue;}
                    if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR))break;
                    s.failed=true;break;
                }
                if(s.failed || s.out.empty())continue;
            }
            waits.push_back(pollfd{s.socket->fd,POLLOUT,0});owners.push_back(&s);
        }
        const auto now=Clock::now();
        if(waits.empty() || now>=deadline)return;
        const auto left=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-now).count();
        if(::poll(waits.data(),static_cast<nfds_t>(waits.size()),static_cast<int>(std::max<long long>(1,left)))<=0)return;
        for(std::size_t i=0;i<waits.size();++i){
            auto& s=*owners[i];
            if(!waits[i].revents || s.connected)continue;
            int error=0;socklen_t size=sizeof error;
            if(::getsockopt(s.socket->fd,SOL_SOCKET,SO_ERROR,&error,&size)!=0 || error)s.failed=true;else s.connected=true;
        }
    }
}

// ── 接收 ──
void Engine::handle(std::span<const std::uint8_t> message,const SockAddr& source,bool tcp){
    const auto f=parse(message);if(!f)return;
    if(f->system)handle_system(*f,source,fix(f->reply,source));
    else handle_app(f->body,tcp);
}
void Engine::handle_app(std::span<const std::uint8_t> body,bool tcp){
    (void)tcp;
    if(!open || lost)return;
    std::uint32_t from=id_unknown,to=0;std::span<const std::uint8_t> data=body;
    if(!(session.flags&session_no_message_id)){
        if(body.size()<8)return;
        from=u32(body,0);to=u32(body,4);data=body.subspan(8);
    }
    if(const auto sender=players.find(from);sender!=players.end())
        if(const auto sp=players.find(sender->second.system_player);sp!=players.end()){sp->second.last_seen=Clock::now();sp->second.missed_pings=0;}
    Message m;m.from=from;m.data.assign(data.begin(),data.end());
    if(to==0 || to==id_unknown){m.to=0;enqueue(std::move(m));return;}
    const auto it=players.find(to);
    if(it==players.end() || it->second.system)return;
    if(it->second.group){
        // 對方每台機器只送一份、IDTo 為群組：分給本機成員（寄件者本身不收）
        for(const auto member:recipients(to)){
            if(member==from)continue;
            const auto p=players.find(member);
            if(p==players.end() || !p->second.local || p->second.system || p->second.group)continue;
            Message copy=m;copy.to=member;enqueue(std::move(copy));
        }
        return;
    }
    if(!it->second.local)return;
    m.to=to;enqueue(std::move(m));
}
void Engine::handle_system(const Frame& f,const SockAddr& source,const SockAddr& reply){
    const auto body=f.body;
    const auto now=Clock::now();
    const auto read_name=[&](std::uint32_t short_at,std::uint32_t long_at)->std::optional<Name>{
        const auto s=text_at(body,short_at);const auto l=text_at(body,long_at);
        if(!s || !l)return std::nullopt;
        return Name{*s,*l};
    };
    switch(f.command){
    case command::enum_sessions:{
        if(!host || !open || lost || body.size()<32)return;
        const auto app=*guid_at(body,8);const auto flags=u32(body,28);
        const auto password=text_at(body,u32(body,24));if(!password)return;
        if(app!=Guid{} && app!=session.application)return;
        if(!(flags&enum_all)){
            if(session.flags&(session_new_players_disabled|session_join_disabled))return;
            if(session.max_players && player_count()>=session.max_players)return;
        }
        const bool protected_session=session.password && !session.password->empty();
        const bool match=protected_session && text_or_empty(*password)==*session.password;
        if(protected_session && !match){
            if(session.flags&session_private)return;
            if(!(flags&enum_password_required))return;
        }
        Builder b(command::enum_sessions_reply,reply_address());
        SessionDesc d=session;d.current_players=player_count();d.password.reset();
        Bytes raw;put_session_desc(raw,d);b.bytes(raw);
        const auto name_at=b.offset();b.u32(0);
        if(session.name){b.patch_u32(name_at,b.offset());b.text(*session.name);}
        send_tcp(reply,b.finish());
        return;
    }
    case command::enum_sessions_reply:{
        if(body.size()<8+session_desc_size+4)return;
        auto d=get_session_desc(body.subspan(8));if(!d)return;
        const auto name=text_at(body,u32(body,8+session_desc_size));if(!name)return;
        d->name=*name;d->password.reset();
        if(found.size()>=1024 && !found.contains(d->instance))return;
        found[d->instance]=FoundSession{*d,reply,now};
        return;
    }
    case command::request_player_id:
    case command::request_group_id:{
        if(!host || !open || lost || body.size()<12)return;
        const auto flags=u32(body,8);
        std::uint32_t result=hr::ok,id=0;
        if(f.command==command::request_player_id && (flags&player_system)){
            if(session.flags&session_join_disabled)result=hr::no_new_players;
            else{id=make_id(false);if(!id)result=hr::no_new_players;}
        }else if(f.command==command::request_player_id){
            result=allocate_id(false,0,id);
            if(result!=hr::ok)result=hr::no_new_players;
        }else{
            id=make_id(false);if(!id)result=hr::cant_create_group;
        }
        Builder b(command::request_player_reply,reply_address());
        b.u32(id).bytes(std::array<std::uint8_t,24>{}).u32(0).u32(0).u32(result);
        send_tcp(reply,b.finish());
        return;
    }
    case command::request_player_reply:{
        if(body.size()<48)return;
        const auto id=u32(body,8),result=u32(body,44);
        if(join_request && join_stage_==1){
            if(result!=hr::ok || !id){
                if(auto it=requests.find(*join_request);it!=requests.end()){it->second.done=true;it->second.result=result!=hr::ok?result:hr::cant_add_player;}
                join_request.reset();join_stage_=0;
                return;
            }
            system_id=id;join_stage_=2;
            Player me;me.id=id;me.system=true;me.local=true;me.system_player=id;
            Builder b(command::add_forward_request,reply_address());
            b.u32(0).u32(id).u32(0).u32(28);
            const auto password_at=b.offset();b.u32(0);
            Bytes packed;put_packed(packed,entry_of(me,true));b.bytes(packed);
            if(join_password_ && !join_password_->empty()){b.patch_u32(password_at,b.offset());b.text(*join_password_);}
            b.u32(tick());
            send_tcp(host_address_,b.finish());
            return;
        }
        if(id_request){
            if(auto it=requests.find(*id_request);it!=requests.end()){it->second.done=true;it->second.result=result;it->second.id=id;}
            id_request.reset();
        }
        return;
    }
    case command::add_forward_request:{
        if(!host || !open || lost || body.size()<28)return;
        const auto create_at=u32(body,20);
        if(create_at<28 || create_at>=body.size())return;
        std::size_t used=0;const auto e=get_packed(body.subspan(create_at),used);if(!e || !(e->flags&player_system))return;
        const auto password=text_at(body,u32(body,24));if(!password)return;
        const auto refuse=[&](std::uint32_t error){
            Builder b(command::add_forward_reply,reply_address());b.u32(error);send_tcp(reply,b.finish());
        };
        if(session.password && !session.password->empty() && text_or_empty(*password)!=*session.password){release_id(e->id);refuse(hr::invalid_password);return;}
        if(session.flags&session_join_disabled){release_id(e->id);refuse(hr::no_new_players);return;}
        auto p=player_of(*e,false);
        p.stream=fix(p.stream,source);p.datagram=fix(p.datagram,source);
        if(!p.stream.port)p.stream=reply;
        if(!p.datagram.port)p.datagram=p.stream;
        p.local=false;p.last_seen=now;
        players[p.id]=p;
        PendingJoin join;join.joiner=p.id;join.reply=p.stream;join.deadline=now+name_table_timeout;
        Builder b(command::add_forward,reply_address());
        b.u32(0).u32(p.id).u32(0).u32(28).u32(0);
        Bytes packed;put_packed(packed,entry_of(p,true));b.bytes(packed);
        const auto forward=b.finish();
        for(const auto& [id,other]:players)
            if(other.system && !other.local && id!=p.id){join.waiting.insert(id);}
        for(const auto id:join.waiting)send_system(id,forward);
        if(join.waiting.empty())send_tcp(join.reply,name_table(command::super_enum_players_reply,true,true));
        else joins_.push_back(std::move(join));
        return;
    }
    case command::add_forward:{
        if(!open || lost || body.size()<28)return;
        const auto create_at=u32(body,20);
        if(create_at<28 || create_at>=body.size())return;
        std::size_t used=0;const auto e=get_packed(body.subspan(create_at),used);if(!e)return;
        auto p=player_of(*e,false);
        p.stream=fix(p.stream,source);p.datagram=fix(p.datagram,source);p.local=false;
        players[p.id]=p;
        Builder b(command::add_forward_ack,reply_address());b.u32(p.id);
        send_tcp(reply,b.finish());
        return;
    }
    case command::add_forward_ack:{
        if(!host || body.size()<12)return;
        const auto joiner=u32(body,8);
        std::uint32_t acker=0;
        for(const auto& [id,p]:players)if(p.system && !p.local && p.stream==reply){acker=id;break;}
        for(auto it=joins_.begin();it!=joins_.end();++it){
            if(it->joiner!=joiner)continue;
            if(acker)it->waiting.erase(acker);
            if(it->waiting.empty()){
                const auto target=it->reply;joins_.erase(it);
                if(players.contains(joiner))send_tcp(target,name_table(command::super_enum_players_reply,true,true));
            }
            break;
        }
        return;
    }
    case command::add_forward_reply:{
        if(!join_request || body.size()<12)return;
        const auto error=u32(body,8);
        if(auto it=requests.find(*join_request);it!=requests.end()){it->second.done=true;it->second.result=error?error:hr::cant_add_player;}
        join_request.reset();join_stage_=0;open=false;players.clear();
        return;
    }
    case command::super_enum_players_reply:
    case command::enum_players_reply:{
        const bool super=f.command==command::super_enum_players_reply;
        if(super && !(join_request && join_stage_==2))return;
        if(!super && !enum_players_request)return;
        if(body.size()<36)return;
        const auto player_total=u32(body,8),group_total=u32(body,12),packed_at=u32(body,16),shortcut_total=super?u32(body,20):0U;
        const auto desc_at=u32(body,24);
        if(desc_at>=body.size() || packed_at>body.size() || player_total+group_total+shortcut_total>65536U)return;
        auto d=get_session_desc(body.subspan(desc_at));if(!d)return;
        const auto name=text_at(body,u32(body,28));const auto password=text_at(body,u32(body,32));
        if(!name || !password)return;
        d->name=*name;
        std::vector<Player> list;std::size_t at=packed_at;std::uint32_t ns=0;
        const auto take=[&](bool group)->bool{
            std::size_t used=0;
            const auto e=super?get_super_packed(body.subspan(at),used):get_packed(body.subspan(at),used);
            if(!e || !used)return false;
            at+=used;
            if(!group && (e->flags&player_system) && (e->flags&player_name_server))ns=e->id;
            auto p=player_of(*e,group);
            if(p.system){p.stream=fix(p.stream,source);p.datagram=fix(p.datagram,source);}
            list.push_back(std::move(p));
            return true;
        };
        for(std::uint32_t i=0;i<player_total;++i)if(!take(false))return;
        for(std::uint32_t i=0;i<group_total;++i)if(!take(true))return;
        std::vector<std::pair<std::uint32_t,std::vector<std::uint32_t>>> shortcut_lists;
        for(std::uint32_t i=0;i<shortcut_total;++i){
            std::size_t used=0;const auto e=get_super_packed(body.subspan(at),used);if(!e || !used)return;
            at+=used;shortcut_lists.emplace_back(e->id,e->shortcuts);
        }
        if(!super){
            if(auto it=requests.find(*enum_players_request);it!=requests.end()){
                it->second.done=true;it->second.result=hr::ok;it->second.listed=std::move(list);it->second.listed_desc=*d;
            }
            enum_players_request.reset();
            return;
        }
        players.clear();
        for(auto& p:list)players[p.id]=std::move(p);
        for(auto& [id,shortcuts]:shortcut_lists)
            if(auto it=players.find(id);it!=players.end() && it->second.group)it->second.shortcuts.insert(shortcuts.begin(),shortcuts.end());
        // 名稱伺服器：帶 NS 旗標的系統玩家；沒有標示時以主機位址比對
        if(!ns)for(const auto& [id,p]:players)if(p.system && p.stream==host_address_){ns=id;break;}
        name_server=ns;
        if(auto me=players.find(system_id);me!=players.end()){me->second.local=true;me->second.stream=me->second.datagram=reply_address();}
        else{Player me2;me2.id=system_id;me2.system=true;me2.local=true;me2.system_player=system_id;me2.stream=me2.datagram=reply_address();players[system_id]=me2;}
        const auto instance=session.instance;
        session=*d;session.instance=instance;session.password=join_password_;
        open=true;lost=false;last_ping_=now;
        if(auto it=requests.find(*join_request);it!=requests.end()){it->second.done=true;it->second.result=hr::ok;}
        join_request.reset();join_stage_=0;
        return;
    }
    case command::enum_player:{
        if(!host || !open || lost)return;
        send_tcp(reply,name_table(command::enum_players_reply,false,false));
        return;
    }
    case command::create_player:
    case command::create_player_verify:
    case command::create_group:{
        if(!open || lost || body.size()<28)return;
        const auto create_at=u32(body,20);
        if(create_at<28 || create_at>=body.size())return;
        std::size_t used=0;const auto e=get_packed(body.subspan(create_at),used);if(!e)return;
        const bool group=f.command==command::create_group;
        if(players.contains(e->id))return; // CREATEPLAYERVERIFY 或重送
        auto p=player_of(*e,group);p.local=false;
        if(p.system){p.stream=fix(p.stream,source);p.datagram=fix(p.datagram,source);}
        players[p.id]=p;
        session.current_players=player_count();
        if(!p.system){
            SystemMessage m;m.type=sys::create;m.player_type=group?0U:1U;m.id=p.id;m.current_players=session.current_players;m.data=p.remote_data;
            m.name=p.name;m.parent=p.parent;m.flags=p.flags;
            sys_message(std::move(m));
        }
        return;
    }
    case command::delete_player:{
        if(!open || body.size()<28)return;
        const auto id=u32(body,12);
        const auto it=players.find(id);if(it==players.end() || it->second.local)return;
        if(it->second.system)lose_system_player(id);else remove_player(id,true);
        return;
    }
    case command::delete_group:{
        if(!open || body.size()<28)return;
        const auto id=u32(body,16);
        const auto it=players.find(id);if(it==players.end() || !it->second.group)return;
        remove_player(id,true);
        return;
    }
    case command::add_player_to_group:
    case command::delete_player_from_group:{
        if(!open || body.size()<28)return;
        const auto player=u32(body,12),group=u32(body,16);
        const auto g=players.find(group);if(g==players.end() || !g->second.group)return;
        const bool add=f.command==command::add_player_to_group;
        if(add?!g->second.members.insert(player).second:!g->second.members.erase(player))return;
        SystemMessage m;m.type=add?sys::add_player_to_group:sys::delete_player_from_group;m.group=group;m.player=player;sys_message(std::move(m));
        return;
    }
    case command::add_shortcut_to_group:
    case command::delete_group_from_group:{
        if(!open || body.size()<28)return;
        const auto child=u32(body,12),parent=u32(body,16);
        const auto g=players.find(parent);if(g==players.end() || !g->second.group)return;
        const bool add=f.command==command::add_shortcut_to_group;
        if(add?!g->second.shortcuts.insert(child).second:!g->second.shortcuts.erase(child))return;
        SystemMessage m;m.type=add?sys::add_group_to_group:sys::delete_group_from_group;m.group=parent;m.player=child;sys_message(std::move(m));
        return;
    }
    case command::player_data_changed:
    case command::group_data_changed:{
        if(!open || body.size()<24)return;
        const auto id=u32(body,12),size=u32(body,16),at=u32(body,20);
        if(at>body.size() || size>body.size()-at)return;
        const bool group=f.command==command::group_data_changed;
        const auto it=players.find(id);if(it==players.end() || it->second.group!=group || (!group && it->second.local))return;
        it->second.remote_data.assign(body.begin()+at,body.begin()+at+size);
        SystemMessage m;m.type=sys::set_data;m.player_type=group?0U:1U;m.id=id;m.data=it->second.remote_data;sys_message(std::move(m));
        return;
    }
    case command::player_name_changed:
    case command::group_name_changed:{
        if(!open || body.size()<24)return;
        const auto id=u32(body,12);
        const auto name=read_name(u32(body,16),u32(body,20));if(!name)return;
        const bool group=f.command==command::group_name_changed;
        const auto it=players.find(id);if(it==players.end() || it->second.group!=group || (!group && it->second.local))return;
        it->second.name=*name;
        SystemMessage m;m.type=sys::set_name;m.player_type=group?0U:1U;m.id=id;m.name=*name;sys_message(std::move(m));
        return;
    }
    case command::session_desc_changed:{
        if(!open || host || body.size()<20+session_desc_size)return;
        auto d=get_session_desc(body.subspan(20));if(!d)return;
        const auto name=text_at(body,u32(body,12));const auto password=text_at(body,u32(body,16));
        if(!name || !password)return;
        d->name=*name;d->password=*password;
        const auto instance=session.instance;session=*d;session.instance=instance;session.current_players=player_count();
        SystemMessage m;m.type=sys::set_session_desc;m.desc=session;sys_message(std::move(m));
        return;
    }
    case command::ping:{
        if(!open || body.size()<16)return;
        Builder b(command::ping_reply,reply_address());b.u32(system_id).u32(u32(body,12));
        const auto from=u32(body,8);
        if(const auto it=players.find(from);it!=players.end() && it->second.system){it->second.last_seen=now;send_tcp(it->second.stream,b.finish());}
        else if(host){Builder dead(command::you_are_dead,reply_address());send_tcp(reply,dead.finish());}
        return;
    }
    case command::ping_reply:{
        if(!open || body.size()<16)return;
        const auto from=u32(body,8);
        if(const auto it=players.find(from);it!=players.end()){it->second.missed_pings=0;it->second.last_seen=now;}
        else if(host){Builder dead(command::you_are_dead,reply_address());send_tcp(reply,dead.finish());}
        return;
    }
    case command::you_are_dead:{
        if(!open || lost)return;
        lost=true;
        SystemMessage m;m.type=sys::session_lost;sys_message(std::move(m));
        return;
    }
    case command::i_am_name_server:{
        if(!open || body.size()<24)return;
        const auto id=u32(body,12),size=u32(body,20);
        const auto it=players.find(id);if(it==players.end() || !it->second.system)return;
        if(size>=32 && body.size()>=24+std::size_t{size})
            if(const auto a=sp_addresses(body.subspan(24,size))){it->second.stream=fix(a->first,source);it->second.datagram=fix(a->second,source);}
        name_server=id;
        if(id!=system_id)host=false;
        return;
    }
    case command::chat:{
        if(!open || lost || body.size()<24)return;
        const auto from=u32(body,8),to=u32(body,12),flags=u32(body,16);
        const auto text=text_at(body,u32(body,20));if(!text)return;
        const bool to_group=to!=id_all && players.contains(to) && players.at(to).group;
        const auto targets=recipients(to);
        const bool local=std::any_of(targets.begin(),targets.end(),[&](std::uint32_t t){const auto it=players.find(t);return it!=players.end() && it->second.local;});
        if(!local)return;
        SystemMessage m;m.type=sys::chat;m.player=from;m.id=to_group||to==id_all?0U:to;m.to_group=to_group?to:0U;m.text=text_or_empty(*text);m.chat_flags=flags&1U;
        sys_message(std::move(m));
        return;
    }
    case command::player_wrapper:{
        if(body.size()<8+prefix_size)return;
        const auto inner=body.subspan(8);
        const std::size_t size=u32(inner,0)&0xFFFFFU;
        if(size<prefix_size || size>inner.size())return;
        handle_app(inner.subspan(prefix_size,size-prefix_size),true);
        return;
    }
    case command::packet:
    case command::packet2_data:{
        if(!open || body.size()<48)return;
        const auto id=*guid_at(body,8);
        const auto index=u32(body,24),size=u32(body,28),offset=u32(body,32),total=u32(body,36),message_size=u32(body,40),data_at=u32(body,44);
        if(!total || total>65536U || index>=total || !message_size || message_size>max_fragment_message)return;
        if(data_at>body.size() || size>body.size()-data_at || offset>message_size || size>message_size-offset)return;
        if(f.command==command::packet2_data){
            Builder ack(command::packet2_ack,reply_address());ack.guid(id).u32(index);send_tcp(reply,ack.finish());
        }
        auto& r=fragments_[id];
        if(r.data.empty()){
            if(fragments_.size()>64){fragments_.erase(id);return;}
            r.total=total;r.data.assign(message_size,0);r.got.assign(total,false);r.started=now;
        }
        if(r.total!=total || r.data.size()!=message_size || r.got[index])return;
        std::copy_n(body.begin()+data_at,size,r.data.begin()+offset);r.got[index]=true;++r.received;
        if(r.received<r.total)return;
        const Bytes whole=std::move(r.data);fragments_.erase(id);
        // 重組後是一則完整的 DirectPlay 訊息（不含服務提供者的 size／位址前置）：以 'play' 開頭是系統訊息，否則是玩家訊息
        if(whole.size()>=8 && u32(whole,0)==signature){
            Frame inner;inner.token=f.token;inner.reply=reply;inner.system=true;
            inner.command=static_cast<std::uint16_t>(whole[4]|(whole[5]<<8));inner.version=static_cast<std::uint16_t>(whole[6]|(whole[7]<<8));
            inner.body=whole;
            if(inner.command!=command::packet && inner.command!=command::packet2_data)handle_system(inner,source,reply);
        }else handle_app(whole,true);
        return;
    }
    case command::ask4multicast:
    case command::ask4multicast_guaranteed:
    case command::multicast_delivery:{
        if(!open || lost || body.size()<20)return;
        const auto group=u32(body,8),from=u32(body,12),at=u32(body,16);
        if(at<20 || at>=body.size())return;
        const auto inner=body.subspan(at);
        if(f.command!=command::multicast_delivery && host){
            // 主機代轉給群組成員所在的機器
            std::set<std::uint32_t> systems;
            for(const auto t:recipients(group))if(const auto it=players.find(t);it!=players.end() && !it->second.local)systems.insert(it->second.system_player);
            const auto sender=players.find(from);
            if(sender!=players.end())systems.erase(sender->second.system_player);
            Builder b(command::multicast_delivery,reply_address());b.u32(group).u32(from).u32(20).bytes(inner);
            const auto message=b.finish();
            for(const auto system:systems)send_system(system,message);
        }
        if(inner.size()>=8 && u32(inner,0)==signature){
            Frame wrapped;wrapped.system=true;wrapped.reply=reply;wrapped.command=static_cast<std::uint16_t>(inner[4]|(inner[5]<<8));
            wrapped.version=static_cast<std::uint16_t>(inner[6]|(inner[7]<<8));wrapped.body=inner;
            if(wrapped.command!=command::ask4multicast && wrapped.command!=command::ask4multicast_guaranteed && wrapped.command!=command::multicast_delivery)
                handle_system(wrapped,source,reply);
        }else handle_app(inner,true);
        return;
    }
    default:
        return; // 安全性、語音與未知命令：忽略
    }
}

void Engine::timers(Clock::time_point now){
    for(auto it=joins_.begin();it!=joins_.end();){
        if(now<it->deadline){++it;continue;}
        const auto target=it->reply;const auto joiner=it->joiner;it=joins_.erase(it);
        if(players.contains(joiner))send_tcp(target,name_table(command::super_enum_players_reply,true,true));
    }
    for(auto it=fragments_.begin();it!=fragments_.end();)it=now-it->second.started>fragment_timeout?fragments_.erase(it):std::next(it);
    // 等不到回覆的請求：以逾時完成；加入中的工作階段一併放棄
    for(auto& [id,r]:requests){
        if(r.done || now<r.deadline)continue;
        r.done=true;r.result=hr::timeout;
        if(join_request==id){join_request.reset();join_stage_=0;open=false;players.clear();system_id=name_server=0;}
        if(id_request==id)id_request.reset();
        if(enum_players_request==id)enum_players_request.reset();
    }
    if(open && !lost && host && (session.flags&session_keep_alive) && now-last_ping_>=ping_interval){
        last_ping_=now;
        std::vector<std::uint32_t> dead;
        for(auto& [id,p]:players){
            if(!p.system || p.local)continue;
            if(p.missed_pings>=max_missed_pings){dead.push_back(id);continue;}
            ++p.missed_pings;
            Builder b(command::ping,reply_address());b.u32(system_id).u32(tick());
            send_tcp(p.stream,b.finish());
        }
        for(const auto id:dead)drop_system(id);
    }
}

bool Engine::pump(){
    notify_players.clear();notify_all=false;
    if(!active())return false;
    struct Incoming {Bytes data;SockAddr source;bool tcp{};};
    std::vector<Incoming> inbox;
    std::vector<SockAddr> failed;
    // 連入的連線
    if(listen_)for(std::size_t n=0;n<32 && streams_.size()<max_streams;++n){
        sockaddr_in a{};socklen_t size=sizeof a;
        const int fd=::accept(listen_->fd,reinterpret_cast<sockaddr*>(&a),&size);
        if(fd<0)break;
        auto socket=std::make_shared<Socket>(fd);
        if(!configure(fd))continue;
        Stream s;s.socket=std::move(socket);s.peer=from_host(a);s.connected=true;s.started=Clock::now();
        streams_.push_back(std::move(s));
    }
    // 資料包
    std::array<std::uint8_t,65536> buffer{};
    for(const auto& socket:{udp_,enum_udp_}){
        if(!socket)continue;
        for(std::size_t n=0;n<256;++n){
            sockaddr_in a{};socklen_t size=sizeof a;
            const auto got=::recvfrom(socket->fd,buffer.data(),buffer.size(),0,reinterpret_cast<sockaddr*>(&a),&size);
            if(got<=0)break;
            inbox.push_back({Bytes(buffer.begin(),buffer.begin()+got),from_host(a),false});
        }
    }
    // 串流
    const auto now=Clock::now();
    for(auto& s:streams_){
        if(s.failed)continue;
        if(s.outgoing && !s.connected){
            pollfd p{s.socket->fd,POLLOUT,0};
            if(::poll(&p,1,0)>0){
                int error=0;socklen_t size=sizeof error;
                if(::getsockopt(s.socket->fd,SOL_SOCKET,SO_ERROR,&error,&size)!=0 || error){s.failed=true;continue;}
                s.connected=true;
            }else if(now-s.started>connect_timeout){s.failed=true;continue;}
            else continue;
        }
        while(!s.out.empty()){
            const auto n=::send(s.socket->fd,s.out.data(),s.out.size(),0);
            if(n>0){s.out.erase(s.out.begin(),s.out.begin()+n);continue;}
            if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR))break;
            s.failed=true;break;
        }
        if(s.failed)continue;
        for(std::size_t n=0;n<64;++n){
            const auto got=::recv(s.socket->fd,buffer.data(),buffer.size(),0);
            if(got>0){s.in.insert(s.in.end(),buffer.begin(),buffer.begin()+got);if(s.in.size()>stream_buffer_limit){s.failed=true;break;}continue;}
            if(got==0){s.failed=true;s.connected=false;break;} // 對方關閉
            if(errno!=EAGAIN && errno!=EWOULDBLOCK && errno!=EINTR)s.failed=true;
            break;
        }
        // 依 size 欄位切出完整訊息（對方關閉前已收到的也照常處理）
        std::size_t consumed=0;
        for(;;){
            const auto size=stream_size(std::span<const std::uint8_t>(s.in).subspan(consumed));
            if(!size){s.failed=true;break;}
            if(!*size || s.in.size()-consumed<*size)break;
            inbox.push_back({Bytes(s.in.begin()+static_cast<std::ptrdiff_t>(consumed),s.in.begin()+static_cast<std::ptrdiff_t>(consumed+*size)),s.peer,true});
            consumed+=*size;
        }
        if(consumed)s.in.erase(s.in.begin(),s.in.begin()+static_cast<std::ptrdiff_t>(consumed));
    }
    for(auto it=streams_.begin();it!=streams_.end();){
        if(!it->failed){++it;continue;}
        if(it->outgoing)failed.push_back(it->peer);
        it=streams_.erase(it);
    }
    for(auto& m:inbox)handle(m.data,m.source,m.tcp);
    // 連不上的對象：加入中的主機、名稱伺服器或其他系統玩家
    for(const auto& target:failed){
        if(join_request && target==host_address_){
            if(auto it=requests.find(*join_request);it!=requests.end() && !it->second.done){it->second.done=true;it->second.result=hr::no_connection;}
            join_request.reset();join_stage_=0;open=false;players.clear();
            continue;
        }
        if(!open || lost)continue;
        std::uint32_t system=0;
        for(const auto& [id,p]:players)if(p.system && !p.local && p.stream==target){system=id;break;}
        if(!system)continue;
        if(id_request && system==name_server){
            if(auto it=requests.find(*id_request);it!=requests.end()){it->second.done=true;it->second.result=hr::connection_lost;}
            id_request.reset();
        }
        if(host)drop_system(system);
        else if(system==name_server)lose_system_player(system);
    }
    timers(now);
    return notify_all || !notify_players.empty();
}
}
