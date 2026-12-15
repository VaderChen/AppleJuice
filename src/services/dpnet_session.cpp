// DirectPlay 8 核心協定：名稱表、連線交握、傳送、群組、資訊、主機移轉與列舉（說明見 dpnet_session.hpp）。
#include "dpnet_session.hpp"
#include <algorithm>
#include <cstring>
#include <random>
#include <utility>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace x64arm::dpnet {
namespace {
using namespace std::chrono_literals;
constexpr auto join_timeout=60s;        // CONNECT_INFO 到加入完成
constexpr auto stray_timeout=30s;       // 連入後未表明身分
constexpr auto discover_interval=500ms;
constexpr unsigned discover_tries=6;
constexpr auto migration_timeout=10s;
constexpr std::size_t query_limit=1024;
constexpr std::size_t held_limit=4096;

Guid random_guid(){
    std::random_device rd;Guid g{};
    for(auto& b:g)b=static_cast<std::uint8_t>(rd());
    g[7]=static_cast<std::uint8_t>((g[7]&0x0F)|0x40);g[8]=static_cast<std::uint8_t>((g[8]&0x3F)|0x80);
    return g;
}
std::uint32_t data1(const Guid& g){return static_cast<std::uint32_t>(g[0])|(static_cast<std::uint32_t>(g[1])<<8)|(static_cast<std::uint32_t>(g[2])<<16)|(static_cast<std::uint32_t>(g[3])<<24);}
bool zero(const Guid& g){return std::all_of(g.begin(),g.end(),[](std::uint8_t b){return b==0;});}
std::uint32_t tick(){return static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());}
std::optional<std::array<std::uint8_t,4>> resolve_host(const std::string& name){
    if(const auto ip=parse_ipv4(name))return ip;
    addrinfo hints{};hints.ai_family=AF_INET;addrinfo* list=nullptr;
    if(::getaddrinfo(name.c_str(),nullptr,&hints,&list)!=0 || !list)return std::nullopt;
    sockaddr_in in{};std::memcpy(&in,list->ai_addr,std::min<std::size_t>(sizeof in,list->ai_addrlen));
    ::freeaddrinfo(list);
    std::array<std::uint8_t,4> ip{};std::memcpy(ip.data(),&in.sin_addr,4);
    return ip;
}
// 送往 target 時使用的本機位址（UDP connect＋getsockname）；取不到時用第一個介面卡
std::array<std::uint8_t,4> local_ip_toward(const Addr& target){
    std::array<std::uint8_t,4> ip{};
    const int fd=::socket(AF_INET,SOCK_DGRAM,0);
    if(fd>=0){
        sockaddr_in to{};to.sin_len=sizeof to;to.sin_family=AF_INET;to.sin_port=htons(target.port?target.port:enum_port);
        std::memcpy(&to.sin_addr,target.ip.data(),4);
        sockaddr_in me{};socklen_t length=sizeof me;
        if(::connect(fd,reinterpret_cast<const sockaddr*>(&to),sizeof to)==0 && ::getsockname(fd,reinterpret_cast<sockaddr*>(&me),&length)==0)
            std::memcpy(ip.data(),&me.sin_addr,4);
        ::close(fd);
    }
    if(ip==std::array<std::uint8_t,4>{})ip=adapters().front().ip;
    return ip;
}
Bytes with_type(std::uint32_t type,std::span<const std::uint8_t> op){Bytes b;put32(b,type);b.insert(b.end(),op.begin(),op.end());return b;}
}

// ── 共用 ──
void Engine::post(Event e){events.push_back(std::move(e));}
std::uint32_t Engine::player_count() const {
    return static_cast<std::uint32_t>(std::count_if(table.begin(),table.end(),[](const auto& e){return !e.second.group();}));
}
const Player* Engine::player(std::uint32_t id) const {const auto it=table.find(id);return it==table.end()?nullptr:&it->second;}
std::string Engine::url_for(const Addr& a) const {return tcpip_url(a);}
std::optional<std::string> Engine::address_of(std::uint32_t id) const {
    const auto* p=player(id);
    if(!p || p->group() || p->local())return std::nullopt;
    if(p->link)if(const auto* l=link(p->link))return url_for(l->peer);
    if(!p->url.empty())return p->url;
    return std::nullopt;
}
std::uint32_t Engine::make_dpnid(){
    const auto mask=data1(desc.instance);
    for(std::uint32_t tries=0;tries<0x100000;++tries){
        const auto index=next_index_++&0xFFFFFU;if(!index)continue;
        const auto id=(index|(((nametable_version+1)&0xFFFU)<<20))^mask;
        if(id && !table.contains(id))return id;
    }
    return 0;
}
std::uint32_t Engine::bump_version(){return ++nametable_version;}
Entry Engine::entry_of(const Player& p) const {
    Entry e;e.dpnid=p.id;e.owner=p.owner;e.flags=p.flags&~entry_flag::local;e.version=p.version;e.dnet_version=p.dnet_version;
    e.name=p.name;e.data=p.data;e.url=p.url;
    return e;
}
Player Engine::player_of(const Entry& e) const {
    Player p;p.id=e.dpnid;p.owner=e.owner;p.flags=e.flags&~entry_flag::local;p.version=e.version;p.dnet_version=e.dnet_version;
    p.name=e.name;p.data=e.data;p.url=e.url;
    return p;
}
void Engine::send_core(std::uint32_t l,Bytes packet){if(l)(void)link_send(l,std::move(packet),true,true,true,1);}
void Engine::send_core_to(std::uint32_t id,Bytes packet){if(const auto* p=player(id);p && p->link)send_core(p->link,std::move(packet));}
void Engine::broadcast_core(const Bytes& packet,std::uint32_t except){
    for(const auto& [id,p]:table)if(!p.group() && !p.local() && p.link && id!=except)send_core(p.link,packet);
}
void Engine::log_op(std::uint32_t version,const Bytes& packet){
    if(mode!=Mode::peer)return;
    nametable_version=std::max(nametable_version,version);
    ops_log_[version]=packet;
    while(ops_log_.size()>65536)ops_log_.erase(ops_log_.begin());
}
std::vector<std::uint32_t> Engine::expand(std::uint32_t to) const {
    std::vector<std::uint32_t> out;
    if(mode==Mode::client){if(host_id)out.push_back(host_id);return out;}
    if(!to){for(const auto& [id,p]:table)if(!p.group())out.push_back(id);return out;}
    const auto* p=player(to);if(!p)return out;
    if(p->group()){out.assign(p->members.begin(),p->members.end());return out;}
    out.push_back(to);
    return out;
}

// ── 操作 ──
// DPNHANDLE 是 32 位元：在 1～0xFFFFFFFF 循環，略過使用中的值
std::uint64_t Engine::new_op(Op op){
    std::uint64_t h=0;
    for(;;){h=next_handle_++&0xFFFFFFFFU;if(h && !ops_.contains(h))break;}
    ops_.emplace(h,std::move(op));
    return h;
}
std::uint32_t Engine::local_op(Op op,std::uint64_t& handle){
    handle=new_op(std::move(op));
    complete_op(handle,hr::ok);
    return hr::pending;
}
void Engine::complete_op(std::uint64_t handle,std::uint32_t result){
    const auto it=ops_.find(handle);
    if(it==ops_.end() || it->second.done)return;
    auto& op=it->second;op.done=true;op.result=result;
    Event e;e.handle=op.sync?0:handle;e.context=op.context;e.result=result;
    switch(op.kind){
    case Op::Kind::send:
        if(!op.no_complete && !op.sync){e.type=mid::send_complete;e.send_time=tick()-op.send_start;post(std::move(e));}
        break;
    case Op::Kind::connect:
        e.type=mid::connect_complete;e.data=op.reply;e.player=op.local;post(std::move(e));
        break;
    default:
        if(!op.sync){e.type=mid::async_op_complete;post(std::move(e));}
        break;
    }
    if(!op.sync)ops_.erase(it);
}
std::optional<Engine::OpState> Engine::op_result(std::uint64_t handle) const {
    const auto it=ops_.find(handle);if(it==ops_.end())return std::nullopt;
    return OpState{it->second.done,it->second.result,it->second.reply,it->second.local};
}
void Engine::forget_op(std::uint64_t handle){ops_.erase(handle);}

bool Engine::unqueue(std::uint64_t message){
    for(auto& [id,l]:links_)
        for(auto& q:l.queue)
            for(auto it=q.begin();it!=q.end();++it)if(it->id==message){q.erase(it);return true;}
    return false;
}
void Engine::finish_send(std::uint64_t handle,std::uint32_t result){
    const auto it=ops_.find(handle);if(it==ops_.end() || it->second.done)return;
    auto& op=it->second;
    if(result!=hr::ok){complete_op(handle,result);return;}
    if(op.pending)--op.pending;
    if(!op.pending)complete_op(handle,hr::ok);
}
void Engine::message_done(std::uint64_t message,std::uint32_t result){
    const auto it=message_op_.find(message);if(it==message_op_.end())return;
    const auto handle=it->second;message_op_.erase(it);
    const auto op=ops_.find(handle);if(op==ops_.end())return;
    if(result==hr::ok && op->second.complete_on_process)return; // 等 PROCESS_COMPLETION
    finish_send(handle,result);
}

std::uint32_t Engine::cancel(std::uint64_t handle){
    const auto it=ops_.find(handle);
    if(it==ops_.end() || it->second.done)return hr::invalid_handle;
    switch(it->second.kind){
    case Op::Kind::enumerate:
        enums_.erase(std::remove_if(enums_.begin(),enums_.end(),[&](const Enumeration& e){return e.handle==handle;}),enums_.end());
        complete_op(handle,hr::user_cancel);
        return hr::ok;
    case Op::Kind::connect:
        if(joining_ && joining_->handle==handle){finish_join(hr::user_cancel);return hr::ok;}
        return hr::cannot_cancel;
    case Op::Kind::send:{
        std::vector<std::uint64_t> messages;
        for(const auto& [m,h]:message_op_)if(h==handle)messages.push_back(m);
        // 已開始送出的訊息不能取消
        for(const auto m:messages){
            bool queued=false;
            for(const auto& [id,l]:links_)for(const auto& q:l.queue)for(const auto& x:q)if(x.id==m)queued=true;
            if(!queued)return hr::cannot_cancel;
        }
        if(it->second.complete_on_process && messages.size()!=it->second.pending)return hr::cannot_cancel;
        for(const auto m:messages){(void)unqueue(m);message_op_.erase(m);}
        complete_op(handle,hr::user_cancel);
        return hr::ok;
    }
    default:return hr::cannot_cancel;
    }
}
std::uint32_t Engine::cancel_all(std::uint32_t flags,std::uint32_t target){
    constexpr std::uint32_t cancel_connect=1,cancel_enum=2,cancel_send=4,cancel_all_ops=0x8000,player_sends=0x80000000U;
    if(flags&player_sends){
        const auto* p=player(target);
        if(!p || p->group())return hr::invalid_player;
        const auto priorities=flags&0x70000U; // HIGH 0x10000、NORMAL 0x20000、LOW 0x40000
        std::vector<std::uint64_t> handles;
        if(auto* l=link(p->link))
            for(unsigned q=0;q<3;++q){
                const std::uint32_t bit=q==0?0x10000U:q==1?0x20000U:0x40000U;
                if(priorities && !(priorities&bit))continue;
                for(const auto& m:l->queue[q])if(const auto f=message_op_.find(m.id);f!=message_op_.end())handles.push_back(f->second);
            }
        for(const auto h:handles)(void)cancel(h);
        return hr::ok;
    }
    std::vector<std::uint64_t> handles;
    for(const auto& [h,op]:ops_){
        if(op.done)continue;
        const bool all=flags&cancel_all_ops;
        if((op.kind==Op::Kind::connect && (all || (flags&cancel_connect))) || (op.kind==Op::Kind::enumerate && (all || (flags&cancel_enum))) ||
           (op.kind==Op::Kind::send && (all || (flags&cancel_send))))handles.push_back(h);
    }
    for(const auto h:handles)(void)cancel(h);
    return hr::ok;
}

// ── 列舉 ──
std::uint32_t Engine::enum_hosts(const std::optional<Guid>& application,const std::optional<std::string>& host,std::uint16_t port,
                                 std::uint16_t local_port,Bytes data,std::uint32_t count,std::uint32_t retry,std::uint32_t timeout,
                                 std::uint64_t context,bool sync,std::uint64_t& handle){
    if(data.size()>max_enum_payload)return hr::enum_query_too_large;
    if(const auto r=bind_game(local_port))return r;
    Addr target;target.port=port?port:enum_port;
    if(!host || host->empty())target.ip={255,255,255,255};
    else{const auto ip=resolve_host(*host);if(!ip)return hr::invalid_host_address;target.ip=*ip;}
    Op op;op.kind=Op::Kind::enumerate;op.context=context;op.sync=sync;
    handle=new_op(std::move(op));
    Enumeration e;e.handle=handle;e.application=application;e.target=target;e.data=std::move(data);
    e.infinite=count==0xFFFFFFFFU;e.remaining=count?count:sp.enum_count;e.retry=retry?retry:sp.enum_retry;e.timeout=timeout?timeout:sp.enum_timeout;
    e.next_send=Clock::now();e.next_id=static_cast<std::uint16_t>(std::random_device{}());
    enums_.push_back(std::move(e));
    enum_timers(Clock::now());
    return hr::pending;
}
void Engine::enum_timers(Clock::time_point now){
    for(std::size_t i=0;i<enums_.size();){
        auto& e=enums_[i];
        if((e.infinite || e.remaining) && now>=e.next_send){
            const auto id=e.next_id++;
            e.sent[id]=now;
            while(e.sent.size()>256)e.sent.erase(e.sent.begin());
            send_raw(e.target,enum_query(id,e.application,e.data));
            if(!e.infinite)--e.remaining;
            e.next_send=now+std::chrono::milliseconds(e.retry);
            if(!e.infinite && !e.remaining)e.deadline=now+std::chrono::milliseconds(e.timeout==0xFFFFFFFFU?0U:e.timeout);
        }
        if(!e.infinite && !e.remaining && e.timeout!=0xFFFFFFFFU && now>=e.deadline){
            const auto h=e.handle;enums_.erase(enums_.begin()+static_cast<std::ptrdiff_t>(i));
            complete_op(h,hr::ok);
            continue;
        }
        ++i;
    }
}
void Engine::on_enum_response(const Addr& from,const EnumResponse& r){
    const auto now=Clock::now();
    if(joining_ && joining_->stage==Joining::Stage::discover && r.id==joining_->discover_id && joining_->host.ip==from.ip &&
       (zero(joining_->wanted.instance) || joining_->wanted.instance==r.desc.instance) &&
       (zero(joining_->wanted.application) || joining_->wanted.application==r.desc.application)){
        joining_->host=from;joining_->stage=Joining::Stage::linking;joining_->link=open_link(from);
        return;
    }
    for(const auto& e:enums_){
        const auto s=e.sent.find(r.id);if(s==e.sent.end())continue;
        if(e.application && !zero(*e.application) && *e.application!=r.desc.application)continue;
        const auto op=ops_.find(e.handle);if(op==ops_.end())continue;
        Event ev;ev.type=mid::enum_hosts_response;ev.handle=e.handle;ev.context=op->second.context;
        ev.sender=from;ev.device=Addr{local_ip_toward(from),port_};ev.desc=r.desc;ev.data=r.data;
        ev.rtt=static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now-s->second).count());
        post(std::move(ev));
    }
}
void Engine::on_enum_query(const Addr& from,const EnumQuery& q){
    if(state!=State::hosting || terminated_ || (desc.flags&session_flag::no_enums))return;
    if(q.application && !zero(*q.application) && *q.application!=desc.application)return;
    if(queries_.size()>=query_limit)queries_.erase(queries_.begin());
    const auto token=next_token_++;
    queries_[token]=Query{from,q.id};
    Event ev;ev.type=mid::enum_hosts_query;ev.token=token;ev.sender=from;ev.device=Addr{local_ip_toward(from),port_};
    ev.data=q.data;ev.max_response=max_enum_payload;
    post(std::move(ev));
}
void Engine::answer_enum(std::uint64_t token,bool respond,Bytes response){
    const auto it=queries_.find(token);if(it==queries_.end())return;
    const auto q=it->second;queries_.erase(it);
    if(!respond || state!=State::hosting || response.size()>max_enum_payload)return;
    AppDesc shown=desc;shown.current_players=player_count();
    if(desc.password && !desc.password->empty())shown.flags|=session_flag::require_password;
    send_raw(q.from,enum_response(q.id,shown,response));
}

// ── 主持 ──
std::uint32_t Engine::host(const AppDesc& wanted,std::uint16_t port,std::uint64_t player_context){
    if(state==State::hosting)return hr::hosting;
    if(state==State::connected)return hr::already_connected;
    if(state==State::connecting)return hr::connecting;
    if(state!=State::idle)return hr::already_closing;
    if(const auto r=bind_game(port))return r;
    if(!(wanted.flags&session_flag::no_dpnsvr) && !(wanted.flags&session_flag::no_enums))(void)bind_enum();
    desc=wanted;desc.instance=random_guid();
    desc.flags&=~(session_flag::fast_signed|session_flag::full_signed); // 不支援簽章
    if(desc.password && desc.password->empty())desc.password.reset();
    accepting_=true;state=State::hosting;terminated_=false;
    nametable_version=0;next_index_=1;table.clear();ops_log_.clear();peer_versions_.clear();resync_=0;
    Player me;me.id=make_dpnid();me.version=bump_version();
    me.flags=(mode==Mode::server?entry_flag::server:entry_flag::peer)|entry_flag::host|entry_flag::local|entry_flag::available;
    me.name=my_name;me.data=my_data;me.url=url_for(Addr{adapters().front().ip,port_});
    local_id=host_id=me.id;
    host_player_context_=player_context;
    table[me.id]=me;
    desc.current_players=1;
    indicate_player(table[me.id],player_context);
    return hr::ok;
}

// ── 加入 ──
std::uint32_t Engine::connect(const AppDesc& wanted,const std::string& host_name,std::uint16_t port,std::uint16_t local_port,Bytes connect_data,
                              std::uint64_t player_context,std::uint64_t context,bool sync,std::uint64_t& handle){
    if(state==State::connecting)return hr::connecting;
    if(state==State::connected)return hr::already_connected;
    if(state==State::hosting)return hr::hosting;
    if(state!=State::idle)return hr::already_closing;
    if(const auto r=bind_game(local_port))return r;
    if(host_name.empty())return hr::invalid_host_address;
    const auto resolved=resolve_host(host_name);if(!resolved)return hr::invalid_host_address;
    const auto ip=*resolved;
    Op op;op.kind=Op::Kind::connect;op.context=context;op.sync=sync;
    handle=new_op(std::move(op));
    Joining j;j.handle=handle;j.wanted=wanted;j.connect_data=std::move(connect_data);j.player_context=player_context;
    j.host=Addr{ip,port};j.deadline=Clock::now()+join_timeout;
    if(!port){j.stage=Joining::Stage::discover;j.discover_id=static_cast<std::uint16_t>(std::random_device{}());j.next_try=Clock::now();}
    else{j.stage=Joining::Stage::linking;j.link=open_link(j.host);}
    joining_=std::move(j);
    state=State::connecting;terminated_=false;
    accepting_=mode==Mode::peer;
    session_timers(Clock::now());
    return hr::pending;
}

void Engine::finish_join(std::uint32_t result,Bytes reply){
    if(!joining_)return;
    auto j=std::move(*joining_);joining_.reset();
    if(const auto it=ops_.find(j.handle);it!=ops_.end()){it->second.reply=reply;it->second.local=result==hr::ok?local_id:0;}
    if(result!=hr::ok){
        // 先清狀態再關連線：連線結束的通知不可再當成工作階段中斷處理
        table.clear();link_player_.clear();stray_.clear();instructed_.clear();held_.clear();
        local_id=host_id=0;accepting_=false;state=State::idle;
        std::vector<std::uint32_t> close;
        for(const auto& [id,l]:links_)if(l.state!=LinkState::down)close.push_back(id);
        for(const auto id:close)link_close(id,false);
    }else state=State::connected;
    complete_op(j.handle,result);
}

void Engine::on_link_up(std::uint32_t l){
    const auto* lk=link(l);if(!lk)return;
    if(joining_ && joining_->link==l && joining_->stage==Joining::Stage::linking){
        ConnectInfo ci;ci.flags=mode==Mode::client?object_client:object_peer;ci.version=dnet_version;
        ci.name=my_name;ci.data=my_data;ci.password=joining_->wanted.password;ci.connect_data=joining_->connect_data;
        ci.url=url_for(Addr{local_ip_toward(lk->peer),port_});ci.instance=joining_->wanted.instance;ci.application=joining_->wanted.application;
        send_core(l,connect_info(ci));
        joining_->stage=Joining::Stage::wait_info;
        return;
    }
    if(const auto it=instructed_.find(l);it!=instructed_.end()){
        const auto target=it->second;instructed_.erase(it);
        auto p=table.find(target);
        if(p==table.end()){link_close(l,false);return;}
        p->second.link=l;link_player_[l]=target;
        Packet pk(msg::send_player_dpnid);pk.u32(local_id);send_core(l,pk.finish());
        if(!p->second.indicated && state==State::connected)indicate_player(p->second,0);
        return;
    }
    if(state==State::hosting){
        Joiner j;j.link=l;j.deadline=Clock::now()+join_timeout;
        joiners_.emplace(l,std::move(j));
        return;
    }
    stray_[l]=Clock::now()+stray_timeout;
}

void Engine::reject(std::uint32_t l,std::uint32_t result,const Bytes& reply){
    Packet pk(msg::connect_failed);pk.u32(result).field(reply);
    send_core(l,pk.finish());
    link_close(l,false);
}

void Engine::handle_connect_info(std::uint32_t l,std::span<const std::uint8_t> packet){
    const auto jt=joiners_.find(l);
    if(jt==joiners_.end() || jt->second.stage!=Joiner::Stage::wait_info)return;
    const auto ci=parse_connect_info(packet);
    std::uint32_t error=hr::ok;
    if(!ci)error=hr::generic;
    else if(state!=State::hosting || terminated_)error=hr::already_closing;
    else if(mode==Mode::peer?!(ci->flags&object_peer):!(ci->flags&object_client))error=hr::invalid_interface;
    else if(ci->version<1)error=hr::invalid_version;
    else if(!zero(ci->instance) && ci->instance!=desc.instance)error=hr::invalid_instance;
    else if(!zero(ci->application) && ci->application!=desc.application)error=hr::invalid_application;
    else if(desc.password && (!ci->password || *ci->password!=*desc.password))error=hr::invalid_password;
    else if(desc.max_players && player_count()>=desc.max_players)error=hr::session_full;
    if(error){joiners_.erase(jt);reject(l,error,{});return;}
    auto& j=jt->second;
    j.info=std::move(*ci);j.stage=Joiner::Stage::indicating;j.token=next_token_++;
    Event ev;ev.type=mid::indicate_connect;ev.token=j.token;ev.data=j.info.connect_data;
    if(const auto* lk=link(l)){ev.sender=lk->peer;ev.device=Addr{local_ip_toward(lk->peer),port_};}
    post(std::move(ev));
}

void Engine::answer_connect(std::uint64_t token,bool accept,Bytes reply,std::uint64_t player_context){
    auto jt=std::find_if(joiners_.begin(),joiners_.end(),[&](const auto& e){return e.second.token==token && e.second.stage==Joiner::Stage::indicating;});
    if(jt==joiners_.end()){
        if(abandoned_.erase(token) && accept){Event ev;ev.type=mid::indicated_connect_aborted;ev.context=player_context;post(std::move(ev));}
        return;
    }
    if(!accept){const auto l=jt->first;joiners_.erase(jt);reject(l,hr::host_rejected_connection,reply);return;}
    auto& j=jt->second;j.context=player_context;
    if(state!=State::hosting || terminated_){const auto l=jt->first;joiners_.erase(jt);reject(l,hr::already_closing,{});
        Event ev;ev.type=mid::indicated_connect_aborted;ev.context=player_context;post(std::move(ev));return;}
    if(desc.max_players && player_count()>=desc.max_players){const auto l=jt->first;joiners_.erase(jt);reject(l,hr::session_full,{});
        Event ev;ev.type=mid::indicated_connect_aborted;ev.context=player_context;post(std::move(ev));return;}
    const auto* lk=link(j.link);
    Player np;np.id=make_dpnid();
    if(!np.id || !lk){const auto l=jt->first;joiners_.erase(jt);reject(l,hr::generic,{});
        Event ev;ev.type=mid::indicated_connect_aborted;ev.context=player_context;post(std::move(ev));return;}
    np.version=bump_version();
    np.flags=(mode==Mode::peer?entry_flag::peer:entry_flag::client)|entry_flag::connecting;
    np.name=j.info.name;np.data=j.info.data;np.url=url_for(lk->peer);np.link=j.link;np.dnet_version=j.info.version;
    j.dpnid=np.id;j.stage=Joiner::Stage::wait_ack;j.deadline=Clock::now()+join_timeout;
    table[np.id]=np;link_player_[j.link]=np.id;
    ConnectReply r;r.reply=std::move(reply);r.desc=desc;r.desc.current_players=player_count();r.dpnid=np.id;r.version=nametable_version;
    if(mode==Mode::peer){
        for(const auto& [id,p]:table)r.entries.push_back(entry_of(p));
        for(const auto& [id,g]:table)if(g.group())for(const auto m:g.members)r.memberships.push_back({m,id,g.version});
    }else{
        r.entries.push_back(entry_of(table[local_id]));r.entries.push_back(entry_of(np));
    }
    send_core(j.link,send_connect_info(r));
    if(mode==Mode::peer){
        Packet ap(msg::add_player);put_entry(ap,entry_of(np));
        auto pk=ap.finish();log_op(np.version,pk);broadcast_core(pk,np.id);
    }
}

void Engine::joiner_acked(std::uint32_t l){
    const auto jt=joiners_.find(l);
    if(jt==joiners_.end() || jt->second.stage!=Joiner::Stage::wait_ack)return;
    const auto j=std::move(jt->second);joiners_.erase(jt);
    const auto p=table.find(j.dpnid);if(p==table.end())return;
    p->second.flags=(p->second.flags&~entry_flag::connecting)|entry_flag::available;
    desc.current_players=player_count();
    if(mode==Mode::peer){
        const auto v=bump_version();
        Packet ic(msg::instruct_connect);ic.u32(j.dpnid).u32(v).u32(0);
        auto pk=ic.finish();log_op(v,pk);broadcast_core(pk);
    }
    indicate_player(p->second,j.context);
}

void Engine::handle_send_connect_info(std::uint32_t l,std::span<const std::uint8_t> packet){
    if(!joining_ || joining_->link!=l || joining_->stage!=Joining::Stage::wait_info)return;
    auto r=parse_send_connect_info(packet);
    if(!r){finish_join(hr::generic);return;}
    desc=r->desc;local_id=r->dpnid;nametable_version=r->version;host_id=0;
    table.clear();
    for(const auto& e:r->entries){
        if(e.flags&entry_flag::all_players)continue;
        auto p=player_of(e);
        if(p.id==local_id)p.flags|=entry_flag::local;
        if(p.flags&entry_flag::host)host_id=p.id;
        table[p.id]=std::move(p);
    }
    for(const auto& m:r->memberships)if(const auto g=table.find(m.group);g!=table.end() && g->second.group() && table.contains(m.player))g->second.members.insert(m.player);
    if(!local_id || !table.contains(local_id) || !host_id || host_id==local_id){finish_join(hr::generic);return;}
    table[host_id].link=l;link_player_[l]=host_id;
    send_core(l,Packet(msg::ack_connect_info).finish());
    joining_->reply=std::move(r->reply);
    if(mode==Mode::client){auto reply=joining_->reply;finish_join(hr::ok,std::move(reply));return;}
    joining_->stage=Joining::Stage::wait_peers;joining_->deadline=Clock::now()+join_timeout;
    for(const auto& [id,p]:table)
        if(!p.group() && id!=local_id && id!=host_id && (p.flags&entry_flag::peer) && !(p.flags&entry_flag::connecting))joining_->waiting.insert(id);
    // 先到的 SEND_PLAYER_DPNID（理論上不會）已記在 link_player_
    for(const auto& [lk,id]:link_player_)joining_->waiting.erase(id);
    if(joining_->waiting.empty())complete_peer_join();
}

void Engine::complete_peer_join(){
    if(!joining_)return;
    state=State::connected;
    auto& me=table[local_id];
    indicate_player(me,joining_->player_context);
    std::vector<std::pair<std::uint32_t,std::uint32_t>> order;
    for(const auto& [id,p]:table)if(!p.group() && id!=local_id)order.emplace_back(p.version,id);
    std::sort(order.begin(),order.end());
    for(const auto& [v,id]:order)indicate_player(table[id],0);
    order.clear();
    for(const auto& [id,g]:table)if(g.group())order.emplace_back(g.version,id);
    std::sort(order.begin(),order.end());
    for(const auto& [v,id]:order)indicate_group(table[id],0);
    auto reply=joining_->reply;
    finish_join(hr::ok,std::move(reply));
}

// ── 名稱表 ──
void Engine::indicate_player(Player& p,std::uint64_t context){
    if(p.indicated)return;
    p.indicated=true;
    if(mode==Mode::client)return; // 用戶端沒有玩家訊息
    Event e;e.type=mid::create_player;e.player=p.id;e.context=context;post(std::move(e));
    for(const auto& [id,g]:table)
        if(g.group() && g.indicated && g.members.contains(p.id)){Event m;m.type=mid::add_player_to_group;m.group=id;m.player=p.id;post(std::move(m));}
    if(const auto h=held_.find(p.id);h!=held_.end()){for(auto& x:h->second)post(std::move(x));held_.erase(h);}
}
void Engine::indicate_group(Player& g,std::uint64_t context){
    if(g.indicated)return;
    g.indicated=true;
    Event e;e.type=mid::create_group;e.group=g.id;e.player=g.owner;e.context=context;post(std::move(e));
    for(const auto m:g.members)if(const auto* p=player(m);p && p->indicated){Event a;a.type=mid::add_player_to_group;a.group=g.id;a.player=m;post(std::move(a));}
}
void Engine::add_entry(Player p,bool indicate){
    const auto id=p.id;
    table[id]=std::move(p);
    if(indicate){if(table[id].group())indicate_group(table[id],0);else indicate_player(table[id],0);}
    desc.current_players=player_count();
}
void Engine::remove_group(std::uint32_t id,std::uint32_t why){
    const auto it=table.find(id);if(it==table.end() || !it->second.group())return;
    auto g=std::move(it->second);table.erase(it);
    if(g.indicated){
        for(const auto m:g.members)if(const auto* p=player(m);p && p->indicated){Event r;r.type=mid::remove_player_from_group;r.group=id;r.player=m;post(std::move(r));}
        Event e;e.type=mid::destroy_group;e.group=id;e.reason=why;post(std::move(e));
    }
}
void Engine::remove_player(std::uint32_t id,std::uint32_t why,bool notify){
    const auto it=table.find(id);if(it==table.end() || it->second.group())return;
    auto p=std::move(it->second);table.erase(it);
    for(auto& [gid,g]:table){
        if(!g.group() || !g.members.erase(id))continue;
        if(notify && g.indicated && p.indicated){Event r;r.type=mid::remove_player_from_group;r.group=gid;r.player=id;post(std::move(r));}
    }
    held_.erase(id);
    if(notify && p.indicated && mode!=Mode::client){Event e;e.type=mid::destroy_player;e.player=id;e.reason=why;post(std::move(e));}
    if(p.link){link_player_.erase(p.link);link_close(p.link,false);}
    desc.current_players=player_count();
}
// 主機移除玩家：移轉中（各同儕版本尚未收斂）只登錄，finish_migration 補送操作後才移除並廣播
void Engine::retire_player(std::uint32_t id,std::uint32_t why){
    if(!migration_){host_remove_player(id,why);return;}
    auto& r=migration_->removals;
    if(std::none_of(r.begin(),r.end(),[&](const auto& e){return e.first==id;}))r.emplace_back(id,why);
    // 正常結束連線，讓先送出的 TERMINATE_SESSION 能送達（斷線後 on_link_down 只會重複登錄）
    if(const auto* p=player(id);p && p->link)link_close(p->link,false);
}
void Engine::host_remove_player(std::uint32_t id,std::uint32_t why){
    const auto* p=player(id);if(!p || p->group())return;
    // 自動銷毀的群組
    std::vector<std::uint32_t> owned;
    for(const auto& [gid,g]:table)if(g.group() && g.owner==id && (g.flags&entry_flag::autodestruct))owned.push_back(gid);
    remove_player(id,why,true);
    if(mode==Mode::peer){
        const auto v=bump_version();
        Packet pk(msg::destroy_player);pk.u32(id).u32(v).u32(0).u32(why);
        auto b=pk.finish();log_op(v,b);broadcast_core(b);
    }
    for(const auto g:owned)(void)host_destroy_group(g,0,0,reason::auto_destructed);
    peer_versions_.erase(id);
}

std::uint32_t Engine::host_create_group(const std::optional<std::u16string>& name,const Bytes& data,std::uint32_t flags,std::uint32_t requester,
                                        std::uint32_t ctx,std::uint64_t group_context){
    Player g;g.id=make_dpnid();if(!g.id)return hr::cant_create_group;
    g.version=bump_version();g.flags=entry_flag::group|entry_flag::available|((flags&group_autodestruct)?entry_flag::autodestruct:0);
    g.owner=requester?requester:local_id;g.name=name;g.data=data;
    const auto id=g.id;
    table[id]=g;
    if(mode==Mode::peer){
        Packet pk(msg::create_group);pk.u32(requester).u32(ctx);put_entry(pk,entry_of(g));
        auto b=pk.finish();log_op(g.version,b);broadcast_core(b);
    }
    indicate_group(table[id],requester==local_id?group_context:0);
    return hr::ok;
}
std::uint32_t Engine::host_destroy_group(std::uint32_t group,std::uint32_t requester,std::uint32_t ctx,std::uint32_t why){
    const auto* g=player(group);if(!g || !g->group())return hr::invalid_group;
    remove_group(group,why);
    if(mode==Mode::peer){
        const auto v=bump_version();
        Packet pk(msg::destroy_group);pk.u32(group).u32(v).u32(0).u32(requester).u32(ctx);
        auto b=pk.finish();log_op(v,b);broadcast_core(b);
    }
    return hr::ok;
}
std::uint32_t Engine::host_membership(std::uint32_t group,std::uint32_t id,bool add,std::uint32_t requester,std::uint32_t ctx){
    auto g=table.find(group);if(g==table.end() || !g->second.group())return hr::invalid_group;
    const auto* p=player(id);if(!p || p->group())return hr::invalid_player;
    if(add && g->second.members.contains(id))return hr::player_already_in_group;
    if(!add && !g->second.members.contains(id))return hr::player_not_in_group;
    if(add)g->second.members.insert(id);else g->second.members.erase(id);
    if(g->second.indicated && p->indicated){Event e;e.type=add?mid::add_player_to_group:mid::remove_player_from_group;e.group=group;e.player=id;post(std::move(e));}
    if(mode==Mode::peer){
        const auto v=bump_version();
        Packet pk(add?msg::add_player_to_group:msg::delete_player_from_group);pk.u32(group).u32(id).u32(v).u32(0).u32(requester).u32(ctx);
        auto b=pk.finish();log_op(v,b);broadcast_core(b);
    }
    return hr::ok;
}
std::uint32_t Engine::host_update_info(std::uint32_t id,std::uint32_t flags,const std::optional<std::u16string>& name,const Bytes& data,
                                       std::uint32_t requester,std::uint32_t ctx){
    auto it=table.find(id);if(it==table.end())return hr::invalid_player;
    auto& p=it->second;
    if(flags&info_name)p.name=name;
    if(flags&info_data)p.data=data;
    const auto v=bump_version();
    Packet pk(msg::update_info);
    pk.u32(ctx).u32(id).u32(v).u32(0).u32(flags).text((flags&info_name)?p.name:std::nullopt).field((flags&info_data)?View(p.data):View{}).u32(requester);
    auto b=pk.finish();
    if(mode==Mode::peer){
        log_op(v,b);broadcast_core(b);
        if(p.indicated){Event e;e.type=p.group()?mid::group_info:mid::peer_info;(p.group()?e.group:e.player)=id;post(std::move(e));}
    }else if(mode==Mode::server){
        if(p.group()){if(p.indicated){Event e;e.type=mid::group_info;e.group=id;post(std::move(e));}}
        else if(id==local_id)broadcast_core(b);
        else{
            if(p.indicated){Event e;e.type=mid::client_info;e.player=id;post(std::move(e));}
            send_core_to(id,b);
        }
    }
    return hr::ok;
}
void Engine::complete_request(std::uint32_t requester,std::uint32_t ctx,std::uint64_t){
    if(requester!=local_id || !ctx)return;
    const auto it=requests_.find(ctx);if(it==requests_.end())return;
    const auto handle=it->second;requests_.erase(it);request_packets_.erase(ctx);
    complete_op(handle,hr::ok);
}
void Engine::request(Bytes packet,std::uint32_t ctx){
    const auto* h=player(host_id);
    const bool sent=host_id!=local_id && h && h->link;
    request_packets_[ctx]=PendingRequest{packet,sent?host_id:0U};
    if(sent)send_core_to(host_id,std::move(packet));
}
// 主機移轉完成後處理仍未完成的請求（舊主機已處理的請求，在新主機補送名稱表操作時已由 complete_request 完成）：
// 本機是新主機時直接以主機身分執行；否則重送給新主機；無法連絡時以 CONNECTIONLOST 結束
void Engine::redirect_requests(){
    std::vector<std::pair<std::uint64_t,std::uint32_t>> done;
    std::vector<std::pair<std::uint32_t,std::uint64_t>> pending(requests_.begin(),requests_.end());
    const auto* h=player(host_id);
    for(const auto& [ctx,handle]:pending){
        const auto pk=request_packets_.find(ctx);
        if(pk==request_packets_.end()){done.emplace_back(handle,hr::connection_lost);requests_.erase(ctx);continue;}
        if(host_id==local_id && state==State::hosting){
            const auto packet=pk->second.packet;
            std::uint64_t group_context=0;
            if(const auto op=ops_.find(handle);op!=ops_.end())group_context=op->second.group_context;
            requests_.erase(ctx);request_packets_.erase(ctx);
            done.emplace_back(handle,host_request(local_id,packet,group_context));
            continue;
        }
        // 已送給目前主機的請求（收到 HOST_MIGRATE 之後才發出）不重送，避免執行兩次
        if(pk->second.sent_to==host_id)continue;
        if(h && h->link){pk->second.sent_to=host_id;send_core_to(host_id,pk->second.packet);continue;}
        requests_.erase(ctx);request_packets_.erase(ctx);done.emplace_back(handle,hr::connection_lost);
    }
    for(const auto& [handle,rc]:done)complete_op(handle,rc);
}
// 主機執行群組／資訊請求（遠端請求者或移轉後的本機）；回傳 HRESULT
std::uint32_t Engine::host_request(std::uint32_t from,std::span<const std::uint8_t> packet,std::uint64_t group_context){
    if(packet.size()<4 || state!=State::hosting || !from)return hr::generic;
    const auto type=get32(packet,0);
    Reader r(packet,4);
    switch(type){
    case msg::req_create_group:{
        const auto ctx=r.u32(),flags=r.u32(),info=r.u32(),name_off=r.u32(),name_size=r.u32(),data_off=r.u32(),data_size=r.u32();
        if(!r.ok() || mode!=Mode::peer)return hr::generic;
        const auto name=wide(packet,name_off,name_size);const auto data=blob(packet,data_off,data_size);if(!name || !data)return hr::generic;
        return host_create_group((info&info_name)?*name:std::nullopt,(info&info_data)?*data:Bytes{},flags,from,ctx,group_context);
    }
    case msg::req_destroy_group:{
        const auto ctx=r.u32(),group=r.u32();
        if(!r.ok() || mode!=Mode::peer)return hr::generic;
        return host_destroy_group(group,from,ctx,reason::normal);
    }
    case msg::req_add_player_to_group:case msg::req_delete_player_from_group:{
        const auto ctx=r.u32(),group=r.u32(),id=r.u32();
        if(!r.ok() || mode!=Mode::peer)return hr::generic;
        return host_membership(group,id,type==msg::req_add_player_to_group,from,ctx);
    }
    case msg::req_update_info:{
        const auto ctx=r.u32(),id=r.u32(),flags=r.u32(),name_off=r.u32(),name_size=r.u32(),data_off=r.u32(),data_size=r.u32();
        if(!r.ok())return hr::generic;
        const auto name=wide(packet,name_off,name_size);const auto data=blob(packet,data_off,data_size);if(!name || !data)return hr::generic;
        const auto* p=player(id);
        if(!p || (mode==Mode::server && id!=from) || (mode==Mode::peer && !p->group() && id!=from))return hr::invalid_player;
        return host_update_info(id,flags&(info_name|info_data),*name,*data,from,ctx);
    }
    default:return hr::generic;
    }
}

// 主機送來的名稱表操作（同儕；用戶端只處理 UPDATE_INFO）
void Engine::apply_op(std::span<const std::uint8_t> packet,std::uint32_t){
    if(packet.size()<4)return;
    const auto type=get32(packet,0);
    Reader r(packet,4);
    const auto note_version=[&](std::uint32_t v){
        if(!v)return;
        const Bytes copy(packet.begin(),packet.end());
        log_op(v,copy);
        if(mode==Mode::peer && host_id!=local_id && v && v%4==0){Packet pk(msg::nametable_version);pk.u32(v).u32(0);send_core_to(host_id,pk.finish());}
    };
    switch(type){
    case msg::add_player:{
        const auto e=get_entry(packet,4);if(!e || e->dpnid==local_id || (e->flags&entry_flag::all_players))return;
        note_version(e->version);
        if(!table.contains(e->dpnid))add_entry(player_of(*e),false);
        return;
    }
    case msg::destroy_player:{
        const auto id=r.u32(),v=r.u32();(void)r.u32();const auto why=r.u32();if(!r.ok())return;
        note_version(v);
        if(id==local_id)return;
        integrity_.erase(id);
        remove_player(id,why?why:reason::normal,true);
        return;
    }
    case msg::create_group:{
        const auto requester=r.u32(),ctx=r.u32();if(!r.ok())return;
        const auto e=get_entry(packet,r.at());if(!e)return;
        note_version(e->version);
        auto g=player_of(*e);g.flags|=entry_flag::group;
        std::uint64_t context=0;
        if(requester==local_id)if(const auto it=requests_.find(ctx);it!=requests_.end())
            if(const auto op=ops_.find(it->second);op!=ops_.end())context=op->second.group_context;
        if(!table.contains(g.id)){const auto id=g.id;table[id]=std::move(g);if(state==State::connected)indicate_group(table[id],context);}
        complete_request(requester,ctx);
        return;
    }
    case msg::destroy_group:{
        const auto group=r.u32(),v=r.u32();(void)r.u32();const auto requester=r.u32(),ctx=r.u32();if(!r.ok())return;
        note_version(v);
        remove_group(group,reason::normal);
        complete_request(requester,ctx);
        return;
    }
    case msg::add_player_to_group:case msg::delete_player_from_group:{
        const auto group=r.u32(),id=r.u32(),v=r.u32();(void)r.u32();const auto requester=r.u32(),ctx=r.u32();if(!r.ok())return;
        note_version(v);
        const bool add=type==msg::add_player_to_group;
        auto g=table.find(group);const auto* p=player(id);
        if(g!=table.end() && g->second.group() && p && !p->group()){
            const bool changed=add?g->second.members.insert(id).second:g->second.members.erase(id)>0;
            if(changed && g->second.indicated && p->indicated){Event e;e.type=add?mid::add_player_to_group:mid::remove_player_from_group;e.group=group;e.player=id;post(std::move(e));}
        }
        complete_request(requester,ctx);
        return;
    }
    case msg::update_info:{
        const auto ctx=r.u32(),id=r.u32(),v=r.u32();(void)r.u32();
        const auto flags=r.u32(),name_off=r.u32(),name_size=r.u32(),data_off=r.u32(),data_size=r.u32(),requester=r.u32();
        if(!r.ok())return;
        const auto name=wide(packet,name_off,name_size);const auto data=blob(packet,data_off,data_size);
        if(!name || !data)return;
        note_version(v);
        if(const auto it=table.find(id);it!=table.end()){
            auto& p=it->second;
            if(flags&info_name)p.name=*name;
            if(flags&info_data)p.data=*data;
            if(mode==Mode::client){
                if(id==host_id){Event e;e.type=mid::server_info;e.player=id;post(std::move(e));}
            }else if(p.indicated){Event e;e.type=p.group()?mid::group_info:mid::peer_info;(p.group()?e.group:e.player)=id;post(std::move(e));}
        }
        complete_request(requester,ctx);
        return;
    }
    case msg::instruct_connect:{
        const auto id=r.u32(),v=r.u32();if(!r.ok())return;
        note_version(v);
        // 主機在加入者確認後才送 INSTRUCT_CONNECT：該玩家（含本機）已完成加入，可當主機移轉的候選者
        if(auto it=table.find(id);it!=table.end() && !it->second.group())
            it->second.flags=(it->second.flags&~entry_flag::connecting)|entry_flag::available;
        if(id==local_id || mode!=Mode::peer)return;
        const auto* p=player(id);if(!p || p->link)return;
        // 兩個同儕重疊加入時雙方都會收到對方的 INSTRUCT_CONNECT：只由較早加入（名稱表版本較小）的一方主動連線，
        // 較晚的一方等對方連入（否則雙方互送 CONNECT，傳輸層兩條都不接受）
        if(const auto* me=player(local_id);me && me->version>p->version)return;
        const auto parts=parse_url(p->url);
        std::optional<std::array<std::uint8_t,4>> ip;
        if(parts && parts->hostname)ip=parse_ipv4(*parts->hostname);
        if(!ip || !parts->port){Packet f(msg::instructed_connect_failed);f.u32(id);send_core_to(host_id,f.finish());return;}
        const auto l=open_link(Addr{*ip,*parts->port});
        instructed_[l]=id;
        return;
    }
    default:return;
    }
}

// ── 收到的核心訊息 ──
void Engine::core_message(std::uint32_t l,std::span<const std::uint8_t> packet){
    if(packet.size()<4)return;
    const auto type=get32(packet,0);
    Reader r(packet,4);
    const auto from=[&]()->std::uint32_t{const auto it=link_player_.find(l);return it==link_player_.end()?0:it->second;}();
    const bool from_host=from && from==host_id;
    switch(type){
    case msg::connect_info:handle_connect_info(l,packet);return;
    case msg::send_connect_info:handle_send_connect_info(l,packet);return;
    case msg::ack_connect_info:joiner_acked(l);return;
    case msg::connect_failed:{
        if(!joining_ || joining_->link!=l || joining_->stage!=Joining::Stage::wait_info)return;
        const auto result=r.u32(),off=r.u32(),size=r.u32();
        auto reply=r.ok()?blob(packet,off,size):std::nullopt;
        finish_join(result && r.ok()?result:hr::generic,reply?std::move(*reply):Bytes{});
        return;
    }
    case msg::send_player_dpnid:{
        const auto id=r.u32();if(!r.ok() || mode!=Mode::peer || !stray_.contains(l))return;
        const auto p=table.find(id);if(p==table.end() || p->second.group() || p->second.local() || p->second.link)return;
        stray_.erase(l);p->second.link=l;link_player_[l]=id;
        if(joining_ && joining_->stage==Joining::Stage::wait_peers){
            joining_->waiting.erase(id);
            if(joining_->waiting.empty())complete_peer_join();
        }else if(state==State::connected)indicate_player(p->second,0);
        return;
    }
    case msg::connect_attempt_failed:
        if(joining_ && joining_->link==l && joining_->stage==Joining::Stage::wait_peers)finish_join(hr::player_not_reachable);
        return;
    case msg::instructed_connect_failed:{
        const auto target=r.u32();if(!r.ok() || state!=State::hosting || mode!=Mode::peer || !from)return;
        if(const auto* p=player(target);p && !p->group() && !p->local()){
            Packet f(msg::connect_attempt_failed);f.u32(from);send_core_to(target,f.finish());
            retire_player(target,reason::connection_lost);
        }
        return;
    }
    case msg::add_player:case msg::destroy_player:case msg::create_group:case msg::destroy_group:case msg::add_player_to_group:
    case msg::delete_player_from_group:case msg::instruct_connect:
        if(mode!=Mode::peer || !from_host || state==State::hosting)return;
        apply_op(packet,l);
        return;
    case msg::update_info:
        if(!from_host || state==State::hosting)return;
        apply_op(packet,l);
        return;
    case update_application_desc:{
        if(!from_host || state==State::hosting)return;
        const auto d=get_app_desc(packet,4,false);if(!d)return;
        const auto keep_password=desc.password;desc=*d;desc.password=keep_password;
        post(Event{.type=mid::application_desc});
        return;
    }
    case msg::terminate_session:{
        if(!from_host || state==State::hosting)return;
        const auto off=r.u32(),size=r.u32();
        auto data=r.ok()?blob(packet,off,size):std::nullopt;
        lose_session(hr::host_terminated_session,data?*data:Bytes{});
        return;
    }
    // 主機收到的請求（移轉完成前先保存，finish_migration 後再執行；失敗時以 REQUEST_FAILED 告知請求者）
    case msg::req_create_group:case msg::req_destroy_group:case msg::req_add_player_to_group:
    case msg::req_delete_player_from_group:case msg::req_update_info:{
        const auto ctx=r.u32();
        if(!r.ok() || state!=State::hosting || !from)return;
        if(migration_){
            if(deferred_requests_.size()<4096)deferred_requests_.emplace_back(from,Bytes(packet.begin(),packet.end()));
            else if(ctx){Packet f(msg::request_failed);f.u32(ctx).u32(hr::generic);send_core(l,f.finish());}
            return;
        }
        const auto rc=host_request(from,packet,0);
        if(rc!=hr::ok && ctx){Packet f(msg::request_failed);f.u32(ctx).u32(rc);send_core(l,f.finish());}
        return;
    }
    case msg::request_failed:{
        const auto ctx=r.u32(),result=r.u32();
        if(!r.ok() || !from_host || !ctx)return;
        const auto it=requests_.find(ctx);if(it==requests_.end())return;
        const auto handle=it->second;requests_.erase(it);request_packets_.erase(ctx);
        complete_op(handle,result?result:hr::generic);
        return;
    }
    // 傳送
    case msg::req_process_completion:{
        const auto ctx=r.u32();if(!r.ok() || !from)return;
        const auto payload=packet.subspan(r.at());
        const auto token=next_token_++;completions_[token]={l,ctx};
        Event e;e.type=mid::receive;e.player=from;e.data.assign(payload.begin(),payload.end());e.flags=receive_guaranteed;e.token=token;
        const auto* p=player(from);
        if(p && !p->indicated && mode!=Mode::client){
            auto& h=held_[from];if(h.size()<held_limit)h.push_back(std::move(e));else{completions_.erase(token);}
        }else post(std::move(e));
        return;
    }
    case msg::process_completion:{
        const auto ctx=r.u32();if(!r.ok())return;
        const auto it=completion_op_.find(ctx);if(it==completion_op_.end() || it->second.second!=l)return;
        const auto handle=it->second.first;completion_op_.erase(it);
        finish_send(handle,hr::ok);
        return;
    }
    // 完整性檢查
    case msg::req_integrity_check:{
        (void)r.u32();const auto target=r.u32();
        if(!r.ok() || state!=State::hosting || mode!=Mode::peer || !from)return;
        const auto* p=player(target);
        if(!p){
            // 主機表中已沒有這個玩家（例如移轉時移除）：請求者的殘留項目以 DESTROY_PLAYER 收斂（版本 0 不記錄）
            Packet d(msg::destroy_player);d.u32(target).u32(0).u32(0).u32(reason::connection_lost);send_core(l,d.finish());
            return;
        }
        if(p->group() || p->local())return;
        if(!p->link){retire_player(target,reason::connection_lost);return;}
        integrity_[target]=from;
        Packet pk(msg::integrity_check);pk.u32(from);send_core_to(target,pk.finish());
        return;
    }
    case msg::integrity_check:{
        const auto requesting=r.u32();if(!r.ok() || !from_host)return;
        Packet pk(msg::integrity_check_response);pk.u32(requesting);send_core(l,pk.finish());
        return;
    }
    case msg::integrity_check_response:{
        const auto requesting=r.u32();if(!r.ok() || state!=State::hosting || !from)return;
        const auto it=integrity_.find(from);if(it==integrity_.end() || it->second!=requesting)return;
        integrity_.erase(it);
        if(const auto* p=player(requesting);p && !p->group() && !p->local()){
            Packet pk(msg::terminate_session);pk.field({});send_core_to(requesting,pk.finish());
            retire_player(requesting,reason::host_destroyed_player);
        }
        return;
    }
    // 主機移轉
    case msg::host_migrate:{
        const auto old_host=r.u32(),new_host=r.u32();
        if(!r.ok() || mode!=Mode::peer || new_host!=from || state==State::hosting)return;
        if(old_host && old_host!=new_host && table.contains(old_host))remove_player(old_host,reason::connection_lost,true);
        for(auto& [id,p]:table)p.flags&=~entry_flag::host;
        if(auto it=table.find(new_host);it!=table.end())it->second.flags|=entry_flag::host;
        awaiting_host_.reset();
        if(host_id!=new_host){host_id=new_host;post(Event{.type=mid::host_migrate,.player=new_host});}
        Packet pk(msg::nametable_version);pk.u32(nametable_version).u32(0);send_core(l,pk.finish());
        return;
    }
    case msg::nametable_version:{
        const auto v=r.u32();if(!r.ok() || state!=State::hosting || mode!=Mode::peer || !from)return;
        if(migration_ && migration_->waiting.contains(from)){
            migration_->versions[from]=v;migration_->waiting.erase(from);
            migration_step();
            return;
        }
        peer_versions_[from]=v;
        std::uint32_t oldest=nametable_version;
        for(const auto& [id,p]:table)if(!p.group() && !p.local() && p.link){
            const auto pv=peer_versions_.find(id);oldest=std::min(oldest,pv==peer_versions_.end()?0U:pv->second);
        }
        if(oldest>resync_){
            resync_=oldest;
            Packet pk(msg::resync_version);pk.u32(oldest).u32(0);broadcast_core(pk.finish());
            for(auto it=ops_log_.begin();it!=ops_log_.end() && it->first<oldest;)it=ops_log_.erase(it);
        }
        return;
    }
    case msg::resync_version:{
        const auto v=r.u32();if(!r.ok() || !from_host)return;
        for(auto it=ops_log_.begin();it!=ops_log_.end() && it->first<v;)it=ops_log_.erase(it);
        return;
    }
    case msg::req_nametable_op:{
        const auto v=r.u32();if(!r.ok() || !from_host)return;
        std::vector<std::pair<std::uint32_t,Bytes>> ops;
        for(auto it=ops_log_.upper_bound(v);it!=ops_log_.end();++it)if(it->second.size()>=4)ops.emplace_back(get32(it->second,0),it->second);
        Bytes pk;put32(pk,msg::ack_nametable_op);put32(pk,static_cast<std::uint32_t>(ops.size()));
        std::size_t at=pk.size()+ops.size()*12;
        const auto table_start=pk.size();
        pk.resize(at);
        for(std::size_t i=0;i<ops.size();++i){
            const auto& body=ops[i].second;
            patch32(pk,table_start+i*12,ops[i].first);
            patch32(pk,table_start+i*12+4,static_cast<std::uint32_t>(pk.size()-4));
            patch32(pk,table_start+i*12+8,static_cast<std::uint32_t>(body.size()-4));
            pk.insert(pk.end(),body.begin()+4,body.end());
        }
        send_core(l,std::move(pk));
        return;
    }
    case msg::ack_nametable_op:{
        if(!migration_ || migration_->asked!=from || state!=State::hosting)return;
        const auto count=r.u32();if(!r.ok() || count>65536)return;
        std::vector<Bytes> ops;
        for(std::uint32_t i=0;i<count;++i){
            const auto id=r.u32(),off=r.u32(),size=r.u32();if(!r.ok())return;
            const auto body=blob(packet,off,size);if(!body)return;
            ops.push_back(with_type(id,*body));
        }
        // 新主機以同儕身分套用缺少的操作，再以主機身分記錄（之後補給落後的同儕）
        const auto saved=state;state=State::connected;
        for(const auto& op:ops)apply_op(op,l);
        state=saved;
        if(!migration_)return;
        migration_->asked.reset();
        migration_step();
        return;
    }
    case msg::host_migrate_complete:
        // 新主機已補送名稱表操作：舊主機處理過的請求都已完成，其餘重送給新主機
        if(from_host && state!=State::hosting && mode==Mode::peer)redirect_requests();
        return;
    default:return;
    }
}

void Engine::app_message(std::uint32_t l,Bytes data,bool reliable,bool coalesced){
    const auto it=link_player_.find(l);if(it==link_player_.end())return;
    const auto from=it->second;
    Event e;e.type=mid::receive;e.player=from;e.data=std::move(data);
    e.flags=(reliable?receive_guaranteed:0)|(coalesced?receive_coalesced:0);
    const auto* p=player(from);
    if(p && !p->indicated && mode!=Mode::client){auto& h=held_[from];if(h.size()<held_limit)h.push_back(std::move(e));return;}
    post(std::move(e));
}

void Engine::processed(std::uint64_t token){
    const auto it=completions_.find(token);if(it==completions_.end())return;
    const auto [l,ctx]=it->second;completions_.erase(it);
    if(!l){
        const auto c=completion_op_.find(ctx);if(c==completion_op_.end())return;
        const auto handle=c->second.first;completion_op_.erase(c);
        finish_send(handle,hr::ok);
        return;
    }
    Packet pk(msg::process_completion);pk.u32(ctx);send_core(l,pk.finish());
    flush();
}

// ── 連線中斷 ──
void Engine::on_link_down(std::uint32_t l,bool graceful){
    stray_.erase(l);
    // 等待處理完成的傳送：連線中斷即失敗
    std::vector<std::uint64_t> failed;
    for(auto it=completion_op_.begin();it!=completion_op_.end();){
        if(it->second.second==l){failed.push_back(it->second.first);it=completion_op_.erase(it);}else ++it;
    }
    for(const auto h:failed)finish_send(h,hr::connection_lost);
    for(auto it=completions_.begin();it!=completions_.end();){if(it->second.first==l)it=completions_.erase(it);else ++it;}
    if(joining_ && joining_->link==l){
        finish_join(joining_->stage==Joining::Stage::linking?hr::no_response:hr::connection_lost);
        return;
    }
    if(const auto it=instructed_.find(l);it!=instructed_.end()){
        const auto target=it->second;instructed_.erase(it);
        if(state==State::connected){Packet f(msg::instructed_connect_failed);f.u32(target);send_core_to(host_id,f.finish());}
        return;
    }
    if(const auto jt=joiners_.find(l);jt!=joiners_.end()){
        auto j=std::move(jt->second);joiners_.erase(jt);
        if(j.stage==Joiner::Stage::indicating)abandoned_.insert(j.token);
        else if(j.stage==Joiner::Stage::wait_ack){
            Event ev;ev.type=mid::indicated_connect_aborted;ev.context=j.context;post(std::move(ev));
            link_player_.erase(l);
            if(table.contains(j.dpnid)){
                table.erase(j.dpnid);desc.current_players=player_count();
                if(mode==Mode::peer){
                    const auto v=bump_version();
                    Packet pk(msg::destroy_player);pk.u32(j.dpnid).u32(v).u32(0).u32(reason::connection_lost);
                    auto b=pk.finish();log_op(v,b);broadcast_core(b);
                }
            }
        }
        return;
    }
    const auto it=link_player_.find(l);if(it==link_player_.end())return;
    const auto id=it->second;link_player_.erase(it);
    if(auto p=table.find(id);p!=table.end())p->second.link=0;
    if(state==State::closing || state==State::closed || state==State::idle)return;
    const auto why=graceful?reason::normal:reason::connection_lost;
    if(mode==Mode::client){lose_session(hr::connection_lost,{});return;}
    if(state==State::hosting){
        integrity_.erase(id);
        for(auto i=integrity_.begin();i!=integrity_.end();){if(i->second==id)i=integrity_.erase(i);else ++i;}
        if(migration_){
            // 移轉中不產生新版本（各同儕版本尚未收斂）：完成時再移除並廣播
            migration_->waiting.erase(id);migration_->versions.erase(id);
            if(migration_->asked==id)migration_->asked.reset();
            if(std::none_of(migration_->removals.begin(),migration_->removals.end(),[&](const auto& e){return e.first==id;}))
                migration_->removals.emplace_back(id,why);
            migration_step();
            return;
        }
        host_remove_player(id,why);
        return;
    }
    if(id==host_id || (awaiting_host_ && awaiting_host_->candidate==id)){
        if(desc.flags&session_flag::migrate_host)begin_migration(id);
        else lose_session(hr::connection_lost,{});
        return;
    }
    // 非主機同儕失去對另一個同儕的連線：請主機確認
    if(table.contains(id) && !graceful){Packet pk(msg::req_integrity_check);pk.u32(0).u32(id);send_core_to(host_id,pk.finish());}
}

void Engine::lose_session(std::uint32_t result,const Bytes& data){
    if(terminated_ || state==State::idle || state==State::closed)return;
    terminated_=true;
    if(joining_){finish_join(result==hr::host_terminated_session?hr::host_rejected_connection:result);return;}
    post(Event{.type=mid::terminate_session,.result=result,.data=data});
    const auto why=reason::session_terminated;
    std::vector<std::uint32_t> groups,players;
    for(const auto& [id,p]:table)(p.group()?groups:players).push_back(id);
    for(const auto g:groups)remove_group(g,why);
    for(const auto p:players)if(p!=local_id)remove_player(p,why,true);
    if(local_id)remove_player(local_id,why,true);
    table.clear();held_.clear();
    link_player_.clear();stray_.clear();instructed_.clear();joiners_.clear();migration_.reset();
    accepting_=false;
    state=State::closing;
    std::vector<std::uint32_t> close;
    for(const auto& [id,lk]:links_)if(lk.state!=LinkState::down)close.push_back(id);
    for(const auto id:close)link_close(id,false);
    // 等待主機回覆的群組／資訊請求不會再完成
    std::vector<std::uint64_t> pending;
    for(const auto& [ctx,h]:requests_)pending.push_back(h);
    requests_.clear();request_packets_.clear();awaiting_host_.reset();deferred_requests_.clear();
    for(const auto h:pending)complete_op(h,hr::connection_lost);
}

void Engine::begin_migration(std::uint32_t lost){
    // lost：失去連線的主機，或沒有接手的候選者。HOST_MIGRATE 一律帶最初失去的主機；略過的候選者由新主機廣播 DESTROY_PLAYER
    std::uint32_t old_host=lost;std::vector<std::uint32_t> dropped;
    if(awaiting_host_){old_host=awaiting_host_->original;dropped=awaiting_host_->dropped;if(lost!=old_host)dropped.push_back(lost);}
    remove_player(lost,reason::connection_lost,true);
    std::uint32_t candidate=0;std::uint32_t best=0xFFFFFFFFU;
    for(const auto& [id,p]:table)
        if(!p.group() && (p.flags&entry_flag::peer) && !(p.flags&entry_flag::connecting) && (p.local() || p.link) && p.version<best){best=p.version;candidate=id;}
    awaiting_host_.reset();
    if(!candidate){lose_session(hr::connection_lost,{});return;}
    if(candidate!=local_id){ // 等候選者送 HOST_MIGRATE；期限涵蓋候選者以 KeepAlive 與完整重送偵測到主機斷線的時間
        const auto wait=std::chrono::milliseconds(std::uint64_t{caps.keepalive}+std::uint64_t{caps.send_retries}*caps.max_send_retry_interval)+migration_timeout;
        awaiting_host_=AwaitingHost{candidate,Clock::now()+wait,old_host,std::move(dropped)};
        return;
    }
    for(auto& [id,p]:table)p.flags&=~entry_flag::host;
    table[local_id].flags|=entry_flag::host;
    host_id=local_id;state=State::hosting;accepting_=true;
    if(!(desc.flags&session_flag::no_dpnsvr) && !(desc.flags&session_flag::no_enums))(void)bind_enum();
    // 新主機配置的 DPNID 索引不可與既有的重複
    next_index_=static_cast<std::uint32_t>(table.size())+1;
    post(Event{.type=mid::host_migrate,.player=local_id});
    Migration m;m.old_host=old_host;m.deadline=Clock::now()+migration_timeout;
    for(const auto& [id,p]:table)if(!p.group() && !p.local() && p.link)m.waiting.insert(id);
    for(const auto id:dropped)if(id!=old_host)m.dropped.push_back(id);
    migration_=std::move(m);
    Packet pk(msg::host_migrate);pk.u32(old_host).u32(local_id);broadcast_core(pk.finish());
    migration_step();
}
// 移轉進度：向回報版本最高（且高於本機）的同儕要缺少的操作；沒有更高版本且所有同儕都已回報時完成
void Engine::migration_step(){
    if(!migration_ || migration_->asked)return;
    std::uint32_t best=0,best_version=nametable_version;
    if(!migration_->forced)for(const auto& [id,v]:migration_->versions)
        if(v>best_version)if(const auto* p=player(id);p && p->link){best=id;best_version=v;}
    if(best){
        migration_->asked=best;
        Packet pk(msg::req_nametable_op);pk.u32(nametable_version).u32(0);send_core_to(best,pk.finish());
        return;
    }
    if(migration_->waiting.empty())finish_migration();
}
void Engine::finish_migration(){
    if(!migration_)return;
    const auto m=std::move(*migration_);migration_.reset();
    for(const auto& [id,v]:m.versions){
        if(v>=nametable_version || !player(id))continue;
        for(auto it=ops_log_.upper_bound(v);it!=ops_log_.end();++it)send_core_to(id,it->second);
    }
    // 版本收斂後才產生新操作：略過的候選者與移轉中斷線的玩家
    for(const auto id:m.dropped){
        const auto v=bump_version();
        Packet d(msg::destroy_player);d.u32(id).u32(v).u32(0).u32(reason::connection_lost);
        auto b=d.finish();log_op(v,b);broadcast_core(b);
    }
    for(const auto& [id,why]:m.removals)if(state==State::hosting && player(id))host_remove_player(id,why);
    if(state!=State::hosting)return;
    Packet rs(msg::resync_version);rs.u32(nametable_version).u32(0);broadcast_core(rs.finish());
    broadcast_core(Packet(msg::host_migrate_complete).finish());
    for(const auto& [id,v]:m.versions)peer_versions_[id]=nametable_version;
    // 本機未完成的請求以主機身分執行，再處理移轉期間收到的請求
    redirect_requests();
    auto deferred=std::move(deferred_requests_);deferred_requests_.clear();
    for(const auto& [from,packet]:deferred){
        if(state!=State::hosting)break;
        if(!player(from))continue;
        const auto ctx=packet.size()>=8?get32(packet,4):0U;
        const auto rc=host_request(from,packet,0);
        if(rc!=hr::ok && ctx){Packet f(msg::request_failed);f.u32(ctx).u32(rc);send_core_to(from,f.finish());}
    }
}

void Engine::session_timers(Clock::time_point now){
    if(joining_){
        if(joining_->stage==Joining::Stage::discover && now>=joining_->next_try){
            if(joining_->discover_tries>=discover_tries){finish_join(hr::no_response);return;}
            ++joining_->discover_tries;joining_->next_try=now+discover_interval;
            const auto app=zero(joining_->wanted.application)?std::nullopt:std::optional<Guid>(joining_->wanted.application);
            send_raw(Addr{joining_->host.ip,enum_port},enum_query(joining_->discover_id,app,{}));
        }
        if(joining_ && now>=joining_->deadline){finish_join(joining_->stage==Joining::Stage::wait_peers?hr::player_not_reachable:hr::timed_out);return;}
    }
    std::vector<std::uint32_t> expired;
    for(const auto& [l,j]:joiners_)if(now>=j.deadline && j.stage!=Joiner::Stage::indicating)expired.push_back(l);
    for(const auto& [l,t]:stray_)if(now>=t)expired.push_back(l);
    for(const auto l:expired)link_close(l,true);
    if(awaiting_host_ && now>=awaiting_host_->deadline && state==State::connected){
        begin_migration(awaiting_host_->candidate);   // 候選者沒有接手：移除它並重新選舉（begin_migration 讀取並清除 awaiting_host_）
        if(state!=State::connected && state!=State::hosting)return;
    }
    if(migration_ && now>=migration_->deadline){
        // 逾時：沒回報的同儕視為斷線（link_close 可能同步呼叫 on_link_down，先複製再清空）
        const auto waiting=migration_->waiting;
        migration_->waiting.clear();migration_->asked.reset();migration_->forced=true;
        for(const auto id:waiting){
            if(migration_)migration_->removals.emplace_back(id,reason::connection_lost);
            if(const auto* p=player(id);p && p->link)link_close(p->link,true);
        }
        if(migration_)finish_migration();
    }
    const bool links_down=std::all_of(links_.begin(),links_.end(),[](const auto& e){return e.second.state==LinkState::down;});
    if(state==State::closing && links_down){
        enum_udp_.reset();
        if(enums_.empty())close_sockets();
        state=State::closed;
    }else if(state==State::closed && links_down && enums_.empty() && udp_)close_sockets(); // 結束時仍在列舉：列舉完再關
}

// ── 傳送 ──
std::uint32_t Engine::send(std::uint32_t to,Bytes data,std::uint32_t timeout,std::uint64_t context,std::uint32_t flags,std::uint64_t& handle){
    if(state!=State::connected && state!=State::hosting)return hr::no_connection;
    if((flags&send_flag::priority_high) && (flags&send_flag::priority_low))return hr::invalid_flags;
    if((flags&send_flag::complete_on_process) && !(flags&send_flag::guaranteed))return hr::invalid_flags;
    if(mode!=Mode::client && to){const auto* p=player(to);if(!p)return hr::invalid_player;}
    const auto targets=expand(to);
    const unsigned priority=(flags&send_flag::priority_high)?0U:(flags&send_flag::priority_low)?2U:1U;
    const bool guaranteed=flags&send_flag::guaranteed,process=flags&send_flag::complete_on_process;
    Op op;op.kind=Op::Kind::send;op.context=context;op.sync=flags&send_flag::sync;op.no_complete=flags&send_flag::no_complete;
    op.complete_on_process=process;op.send_start=tick();op.target=to;op.priority=priority;
    handle=new_op(std::move(op));
    const auto deadline=timeout?std::optional<Clock::time_point>(Clock::now()+std::chrono::milliseconds(timeout)):std::nullopt;
    unsigned pending=0;
    for(const auto id:targets){
        if(id==local_id){
            if(flags&send_flag::no_loopback)continue;
            Event e;e.type=mid::receive;e.player=local_id;e.data=data;e.flags=guaranteed?receive_guaranteed:0;
            if(process){
                const auto ctx=next_context_++;completion_op_[ctx]={handle,0};
                e.token=next_token_++;completions_[e.token]={0,ctx};++pending;
            }
            post(std::move(e));
            continue;
        }
        const auto* p=player(id);if(!p || p->group() || !p->link)continue;
        Bytes payload;bool core=false;
        if(process){
            const auto ctx=next_context_++;completion_op_[ctx]={handle,p->link};
            Packet pk(msg::req_process_completion);pk.u32(ctx);payload=pk.finish();payload.insert(payload.end(),data.begin(),data.end());
            core=true;
        }else payload=data;
        const auto m=link_send(p->link,std::move(payload),core,guaranteed,!(flags&send_flag::non_sequential),priority,deadline);
        if(m){message_op_[m]=handle;++pending;}
    }
    if(const auto it=ops_.find(handle);it!=ops_.end()){
        it->second.pending=pending;
        if(!pending)complete_op(handle,hr::ok);
    }
    flush();
    return hr::pending;
}

// ── 群組與資訊 ──
std::uint32_t Engine::create_group(const std::optional<std::u16string>& name,const Bytes& data,std::uint32_t flags,std::uint64_t group_context,
                                   std::uint64_t context,bool sync,std::uint64_t& handle){
    if(state!=State::connected && state!=State::hosting)return hr::no_connection;
    Op op;op.kind=Op::Kind::group;op.context=context;op.sync=sync;op.group_context=group_context;
    if(state==State::hosting && !migration_){
        if(const auto r=host_create_group(name,data,flags,local_id,0,group_context))return r;
        return local_op(std::move(op),handle);
    }
    const auto ctx=next_context_++;op.request=ctx;
    handle=new_op(std::move(op));requests_[ctx]=handle;
    Packet pk(msg::req_create_group);
    pk.u32(ctx).u32(flags&group_autodestruct).u32(info_name|info_data).text(name).field(data);
    request(pk.finish(),ctx);flush();
    return hr::pending;
}
std::uint32_t Engine::destroy_group(std::uint32_t group,std::uint64_t context,bool sync,std::uint64_t& handle){
    if(state!=State::connected && state!=State::hosting)return hr::no_connection;
    const auto* g=player(group);if(!g || !g->group())return hr::invalid_group;
    Op op;op.kind=Op::Kind::group;op.context=context;op.sync=sync;
    if(state==State::hosting && !migration_){
        if(const auto r=host_destroy_group(group,local_id,0,reason::normal))return r;
        return local_op(std::move(op),handle);
    }
    const auto ctx=next_context_++;op.request=ctx;
    handle=new_op(std::move(op));requests_[ctx]=handle;
    Packet pk(msg::req_destroy_group);pk.u32(ctx).u32(group).u32(0);
    request(pk.finish(),ctx);flush();
    return hr::pending;
}
std::uint32_t Engine::add_to_group(std::uint32_t group,std::uint32_t id,std::uint64_t context,bool sync,std::uint64_t& handle){
    if(state!=State::connected && state!=State::hosting)return hr::no_connection;
    const auto* g=player(group);if(!g || !g->group())return hr::invalid_group;
    const auto* p=player(id);if(!p || p->group())return hr::invalid_player;
    if(g->members.contains(id))return hr::player_already_in_group;
    Op op;op.kind=Op::Kind::group;op.context=context;op.sync=sync;
    if(state==State::hosting && !migration_){
        if(const auto r=host_membership(group,id,true,local_id,0))return r;
        return local_op(std::move(op),handle);
    }
    const auto ctx=next_context_++;op.request=ctx;
    handle=new_op(std::move(op));requests_[ctx]=handle;
    Packet pk(msg::req_add_player_to_group);pk.u32(ctx).u32(group).u32(id);
    request(pk.finish(),ctx);flush();
    return hr::pending;
}
std::uint32_t Engine::remove_from_group(std::uint32_t group,std::uint32_t id,std::uint64_t context,bool sync,std::uint64_t& handle){
    if(state!=State::connected && state!=State::hosting)return hr::no_connection;
    const auto* g=player(group);if(!g || !g->group())return hr::invalid_group;
    const auto* p=player(id);if(!p || p->group())return hr::invalid_player;
    if(!g->members.contains(id))return hr::player_not_in_group;
    Op op;op.kind=Op::Kind::group;op.context=context;op.sync=sync;
    if(state==State::hosting && !migration_){
        if(const auto r=host_membership(group,id,false,local_id,0))return r;
        return local_op(std::move(op),handle);
    }
    const auto ctx=next_context_++;op.request=ctx;
    handle=new_op(std::move(op));requests_[ctx]=handle;
    Packet pk(msg::req_delete_player_from_group);pk.u32(ctx).u32(group).u32(id);
    request(pk.finish(),ctx);flush();
    return hr::pending;
}
std::uint32_t Engine::set_info(std::uint32_t target,const std::optional<std::u16string>& name,const Bytes& data,std::uint32_t flags,
                               std::uint64_t context,bool sync,std::uint64_t& handle){
    flags&=info_name|info_data;
    Op op;op.kind=Op::Kind::info;op.context=context;op.sync=sync;
    if(!target){
        if(flags&info_name)my_name=name;
        if(flags&info_data)my_data=data;
        if(state!=State::connected && state!=State::hosting){
            if(const auto it=table.find(local_id);local_id && it!=table.end()){if(flags&info_name)it->second.name=name;if(flags&info_data)it->second.data=data;}
            handle=0;
            return hr::ok;
        }
        target=local_id;
    }else{
        const auto* g=player(target);if(!g || !g->group())return hr::invalid_group;
        if(state!=State::connected && state!=State::hosting)return hr::no_connection;
    }
    if(state==State::hosting && !migration_){
        if(const auto r=host_update_info(target,flags,name,data,local_id,0))return r;
        return local_op(std::move(op),handle);
    }
    const auto ctx=next_context_++;op.request=ctx;
    handle=new_op(std::move(op));requests_[ctx]=handle;
    Packet pk(msg::req_update_info);
    pk.u32(ctx).u32(target).u32(flags).text((flags&info_name)?name:std::nullopt).field((flags&info_data)?View(data):View{});
    request(pk.finish(),ctx);flush();
    return hr::pending;
}
std::uint32_t Engine::set_app_desc(const AppDesc& wanted){
    if(state!=State::hosting)return hr::not_host;
    if(wanted.max_players && wanted.max_players<player_count())return hr::invalid_param;
    desc.max_players=wanted.max_players;desc.name=wanted.name;
    desc.password=wanted.password && !wanted.password->empty()?wanted.password:std::nullopt;
    desc.reserved=wanted.reserved;desc.app_reserved=wanted.app_reserved;
    desc.flags=(desc.flags&(session_flag::client_server|session_flag::migrate_host|session_flag::no_dpnsvr))|
               (wanted.flags&(session_flag::no_enums|session_flag::require_password));
    desc.current_players=player_count();
    Packet pk(update_application_desc);
    AppDesc shown=desc;shown.password.reset();
    put_app_desc(pk,shown);
    broadcast_core(pk.finish());flush();
    post(Event{.type=mid::application_desc});
    return hr::ok;
}
std::uint32_t Engine::destroy_player(std::uint32_t id,const Bytes& data){
    if(state!=State::hosting)return hr::not_host;
    const auto* p=player(id);if(!p || p->group() || p->local())return hr::invalid_player;
    if(p->link){Packet pk(msg::terminate_session);pk.field(data);send_core(p->link,pk.finish());}
    retire_player(id,reason::host_destroyed_player);
    flush();
    return hr::ok;
}
std::uint32_t Engine::terminate_session(const Bytes& data){
    if(state!=State::hosting)return hr::not_host;
    Packet pk(msg::terminate_session);pk.field(data);
    broadcast_core(pk.finish());
    flush();
    lose_session(hr::ok,data);
    return hr::ok;
}

void Engine::close(bool immediate){
    if(state==State::closed && links_.empty()){
        // 工作階段已結束（TERMINATE 或斷線）：仍取消進行中的操作與列舉並關閉 socket
        std::vector<std::uint64_t> handles;
        for(const auto& [h,op]:ops_)if(!op.done)handles.push_back(h);
        enums_.clear();
        for(const auto h:handles)complete_op(h,hr::user_cancel);
        close_sockets();
        return;
    }
    // 取消所有操作
    std::vector<std::uint64_t> handles;
    for(const auto& [h,op]:ops_)if(!op.done)handles.push_back(h);
    if(joining_)finish_join(hr::user_cancel);
    enums_.clear();
    for(const auto h:handles)complete_op(h,hr::user_cancel);
    message_op_.clear();completion_op_.clear();completions_.clear();requests_.clear();request_packets_.clear();awaiting_host_.reset();
    deferred_requests_.clear();
    // 本機的 DESTROY_* 事件
    std::vector<std::uint32_t> groups,players;
    for(const auto& [id,p]:table)(p.group()?groups:players).push_back(id);
    for(const auto g:groups)remove_group(g,reason::normal);
    for(const auto p:players)if(p!=local_id)remove_player(p,reason::normal,true);
    if(local_id)remove_player(local_id,reason::normal,true);
    table.clear();held_.clear();
    link_player_.clear();stray_.clear();instructed_.clear();joiners_.clear();queries_.clear();migration_.reset();
    accepting_=false;terminated_=true;
    state=State::closing;
    std::vector<std::uint32_t> all;
    for(const auto& [id,l]:links_)if(l.state!=LinkState::down)all.push_back(id);
    for(const auto id:all)link_close(id,immediate);
    session_timers(Clock::now());
}

// ── 查詢 ──
std::uint32_t Engine::send_queue(std::uint32_t id,std::uint32_t priorities,std::uint32_t& messages,std::uint32_t& bytes) const {
    messages=bytes=0;
    const auto who=mode==Mode::client?host_id:id;
    const auto* p=player(who);if(!p || p->group())return hr::invalid_player;
    const auto* l=link(p->link);if(!l)return hr::ok;
    for(unsigned q=0;q<3;++q){
        const std::uint32_t bit=q==0?2U:q==1?1U:4U; // DPNGETSENDQUEUEINFO_PRIORITY_HIGH 2／NORMAL 1／LOW 4
        if(priorities && !(priorities&bit))continue;
        for(const auto& m:l->queue[q]){++messages;bytes+=static_cast<std::uint32_t>(m.data.size());}
        if(l->current && l->current->priority==q){++messages;bytes+=static_cast<std::uint32_t>(l->current->data.size()-l->current->framed);}
    }
    return hr::ok;
}
std::optional<ConnectionInfo> Engine::connection_info(std::uint32_t id) const {
    const auto who=mode==Mode::client?host_id:id;
    const auto* p=player(who);if(!p || p->group() || !p->link)return std::nullopt;
    const auto* l=link(p->link);if(!l)return std::nullopt;
    auto info=l->stats;info.rtt=static_cast<std::uint32_t>(l->rtt);
    return info;
}
}
