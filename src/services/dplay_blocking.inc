// windows_dplay.cpp 的阻塞方法：會呼叫客體回呼（列舉）、等待網路回覆（加入工作階段、向主機要求 ID）或啟動程式者。
// 在 namespace x64arm 內 include。每次 co_await 之後都以物件 ID 重新查詢（回呼內可能 Release 物件或改變名稱表），
// 不跨 co_await 保留共用容器的元素參考；回呼用的客體暫存區每次回呼各自配置、回呼後釋放。

std::optional<std::uint32_t> WindowsServices::dplay_blocking(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall arg(s,m,service);
        const std::string_view family=service.family,name=service.symbol;
        const unsigned unit=x86_?4U:8U;
        const Guest g{m,unit};
        const auto dword=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
        const auto sleep=resolve("kernel32.dll","Sleep").value;
        auto& ds=*dplay_;
        std::uint32_t result=hr::ok;
        const auto place=[&](GuestScratch& scratch,std::span<const std::uint8_t> bytes)->std::uint64_t{
            const auto at=scratch.allocate(bytes.size());need(at!=0,hr::out_of_memory);g.write(at,bytes);return at;
        };
        const auto place_built=[&](GuestScratch& scratch,const std::function<Bytes(std::uint64_t)>& build)->std::uint64_t{
            const auto size=build(0).size();
            const auto at=scratch.allocate(size);need(at!=0,hr::out_of_memory);g.write(at,build(at));return at;
        };
        const auto dword_bytes=[](std::uint32_t v){Bytes b(4,0);le32(b,0,v);return b;};
        const auto play_of=[&](std::uint64_t object)->PlayObject&{
            const auto it=ds.plays.find(object);if(it==ds.plays.end())fail(hr::invalid_object);return it->second;
        };
        const auto lobby_of=[&](std::uint64_t object)->LobbyObject&{
            const auto it=ds.lobbies.find(object);if(it==ds.lobbies.end())fail(hr::invalid_object);return it->second;
        };
        const auto pumped=[&](std::uint64_t object)->dplay::Engine&{
            auto& e=*play_of(object).engine;
            if(e.active()){(void)e.pump();signal_players(runtime_.wait_objects,e);}
            return e;
        };
        // 引擎請求完成時取回並移除；仍在等待時回傳 nullopt
        const auto take_request=[&](std::uint64_t object,std::uint32_t request)->std::optional<dplay::Engine::Request>{
            auto& e=pumped(object);
            const auto it=e.requests.find(request);
            if(it==e.requests.end()){dplay::Engine::Request gone;gone.done=true;gone.result=hr::session_lost;return gone;} // Close 清掉了
            if(!it->second.done)return std::nullopt;
            auto done_request=std::move(it->second);e.requests.erase(it);return done_request;
        };
        const auto store_of=[&]{return ds.lobby_store([this]{return mapping_session();});};
        try{
            if(family=="dplayx.dll" || family=="dplay.dll"){
                // DirectPlayEnumerate(A/W)(lpEnumCallback, lpContext)：只有 TCP/IP 服務提供者
                const bool wide=name=="DirectPlayEnumerateW";
                need(arg(0)!=0,hr::invalid_params);
                GuestScratch scratch(*this,m,s);
                const auto guid=place(scratch,sp_tcpip);
                const auto text=place(scratch,encode_text(std::u16string(tcpip_name),wide));
                (void)co_await service_callback::call(arg(0),{guid,text,sp_version_major,sp_version_minor,arg(1)});
            }else{
                const auto self=ds.interfaces.find(arg(0));
                if(self==ds.interfaces.end())fail(hr::invalid_object);
                const auto object=self->second.object;const auto face=self->second.face;
                const bool wide=face==face_w || face==face_lobby_w,v1=face==face_v1;

                if(face<=face_a && name=="EnumConnections"){
                    // (lpguidApplication, lpEnumCallback, lpContext, dwFlags)
                    auto flags=dword(4);
                    if(flags&~(connection_directplay|connection_lobby))fail(hr::invalid_flags);
                    if(!flags)flags=connection_directplay;
                    need(arg(2)!=0,hr::invalid_params);
                    (void)play_of(object);
                    if(flags&connection_directplay){
                        GuestScratch scratch(*this,m,s);
                        const auto guid=place(scratch,sp_tcpip);
                        const auto address=build_address(std::vector<AddressPart>{{aid_service_provider,guid_bytes(sp_tcpip)}});
                        const auto at=place(scratch,address);
                        Name connection_name;connection_name.short_name=std::u16string(tcpip_name);
                        const auto np=place_built(scratch,[&](std::uint64_t base){Packer pk(base,unit,name_size(unit));put_name(pk,0,connection_name,wide);return pk.bytes();});
                        (void)co_await service_callback::call(arg(2),{guid,at,address.size(),np,connection_directplay,arg(3)});
                    }
                }else if(face<=face_a && name=="EnumSessions"){
                    // W/A：(lpsd, dwTimeout, lpEnumSessionsCallback2, lpContext, dwFlags)
                    // IDirectPlay：(lpSDesc, dwTimeout, lpEnumSessionsCallback, lpContext, dwFlags)，DPENUMSESSIONS_PREVIOUS(4) 只列快取
                    constexpr std::uint32_t enum_previous=4;
                    auto flags=dword(5);const auto callback=arg(3),context=arg(4);
                    const auto allowed=v1?(enum_available|enum_all|enum_previous):
                        (enum_available|enum_all|enum_async|enum_stop_async|enum_password_required|enum_return_status);
                    if(flags&~allowed)fail(hr::invalid_flags);
                    if(!play_of(object).engine->sp_initialized)fail(hr::uninitialized);
                    if(!v1 && (flags&enum_stop_async)){play_of(object).engine->stop_enum();}
                    else{
                        need(callback!=0,hr::invalid_params);
                        std::optional<SessionDesc> filter;
                        if(v1){std::uint32_t ignored=0;filter=read_session1(g,arg(1),ignored);flags|=enum_password_required;}
                        else filter=read_session(g,arg(1),wide);
                        need(filter.has_value(),hr::invalid_params);
                        if(play_of(object).engine->open)fail(hr::generic);
                        if(!(flags&(enum_available|enum_all)))flags|=enum_available;
                        const auto wire_flags=flags&(enum_available|enum_all|enum_password_required);
                        // 快取中符合篩選的工作階段（v1 另配 dwSession 編號）
                        const auto listing=[&]{
                            std::vector<std::pair<SessionDesc,std::uint32_t>> out;
                            auto& o=play_of(object);
                            for(const auto& [instance,found]:o.engine->found){
                                const auto& d=found.desc;
                                if(filter->application!=Guid{} && d.application!=filter->application)continue;
                                if((flags&enum_available) && ((d.flags&(dplay::session_new_players_disabled|dplay::session_join_disabled)) ||
                                                              (d.max_players && d.current_players>=d.max_players)))continue;
                                if(!(flags&enum_password_required) && (d.flags&dplay::session_password_required))continue;
                                std::uint32_t v1_id=0;
                                if(v1){
                                    for(const auto& [id,known]:o.v1_sessions)if(known==instance){v1_id=id;break;}
                                    if(!v1_id){
                                        if(o.v1_sessions.size()>=4096)o.v1_sessions.erase(o.v1_sessions.begin());
                                        v1_id=o.next_v1_session++;if(!o.next_v1_session)o.next_v1_session=1;
                                        o.v1_sessions[v1_id]=instance;
                                    }
                                }
                                out.emplace_back(d,v1_id);
                            }
                            return out;
                        };
                        const auto describe=[&](GuestScratch& scratch,const SessionDesc& d,std::uint32_t v1_id){
                            if(v1)return place(scratch,session1_bytes(d,v1_id));
                            return place_built(scratch,[&](std::uint64_t base){Packer pk(base,unit,session_size(unit));put_session(pk,0,d,wide);return pk.bytes();});
                        };
                        if(!v1 && (flags&enum_async)){
                            // 先列出快取（淘汰不再回應的工作階段），再（若尚未進行）開始背景列舉；之後由排程器輪詢重送
                            play_of(object).engine->prune_found(Clock::now(),async_session_lifetime);
                            const auto sessions=listing();
                            {
                                auto& o=play_of(object);auto& e=*o.engine;
                                if(!e.enumerating || e.enum_app!=filter->application || e.enum_flags!=wire_flags || e.enum_password!=filter->password){
                                    const auto r=e.start_enum(filter->application,wire_flags,filter->password);if(r!=hr::ok)fail(r);
                                    o.last_enum_send=Clock::now();
                                }
                            }
                            std::uint32_t timeout=dword(2)?dword(2):static_cast<std::uint32_t>(default_enum_timeout.count());
                            bool stopped=false;
                            for(const auto& [d,v1_id]:sessions){
                                GuestScratch scratch(*this,m,s);
                                const auto desc=describe(scratch,d,v1_id);const auto tp=place(scratch,dword_bytes(timeout));
                                if(!(co_await service_callback::call(callback,{desc,tp,0,context}))){stopped=true;break;}
                            }
                            if(!stopped){
                                GuestScratch scratch(*this,m,s);
                                const auto tp=place(scratch,dword_bytes(timeout));
                                (void)co_await service_callback::call(callback,{0,tp,esc_timed_out,context});
                            }
                        }else{
                            // 同步列舉：會改寫引擎的列舉參數，結束後恢復進行中的非同步列舉
                            std::optional<std::tuple<Guid,std::uint32_t,std::optional<std::u16string>>> resume;
                            if(const auto& e=*play_of(object).engine;!v1 && e.enumerating)resume.emplace(e.enum_app,e.enum_flags,e.enum_password);
                            std::uint32_t timeout=dword(2);
                            bool again=true;
                            while(again){
                                const auto wait=timeout?std::chrono::milliseconds(timeout):default_enum_timeout;
                                if(!(v1 && (flags&enum_previous))){
                                    {
                                        auto& e=*play_of(object).engine;
                                        e.found.clear();
                                        const auto r=e.start_enum(filter->application,wire_flags,filter->password);if(r!=hr::ok)fail(r);
                                    }
                                    const auto deadline=Clock::now()+wait;auto last=Clock::now();
                                    while(Clock::now()<deadline){
                                        (void)co_await service_callback::call(sleep,{10});
                                        auto& e=pumped(object);
                                        if(Clock::now()-last>=1s){last=Clock::now();(void)e.start_enum(filter->application,wire_flags,filter->password);}
                                    }
                                }
                                const auto sessions=listing();
                                bool stop=false;
                                for(const auto& [d,v1_id]:sessions){
                                    GuestScratch scratch(*this,m,s);
                                    const auto desc=describe(scratch,d,v1_id);
                                    const auto tp=place(scratch,dword_bytes(static_cast<std::uint32_t>(wait.count())));
                                    const auto keep=v1?co_await service_callback::call(callback,{desc,context,tp,0}):
                                                       co_await service_callback::call(callback,{desc,tp,0,context});
                                    if(!keep){stop=true;break;}
                                }
                                if(stop || (v1 && (flags&enum_previous)))break;
                                GuestScratch scratch(*this,m,s);
                                const auto tp=place(scratch,dword_bytes(static_cast<std::uint32_t>(wait.count())));
                                again=(v1?co_await service_callback::call(callback,{0,context,tp,esc_timed_out}):
                                          co_await service_callback::call(callback,{0,tp,esc_timed_out,context}))!=0;
                                if(again)timeout=g.u32(tp);
                            }
                            auto& o=play_of(object);auto& e=*o.engine;
                            if(resume){
                                const auto& [app,resume_flags,password]=*resume;
                                (void)e.start_enum(app,resume_flags,password);o.last_enum_send=Clock::now();
                            }else e.stop_enum();
                        }
                    }
                }else if(face<=face_a && (name=="Open" || name=="SecureOpen")){
                    std::optional<SessionDesc> desc;std::uint32_t flags=0;bool join=false;
                    if(v1){
                        // IDirectPlay::Open(lpSDesc)：dwFlags 的 DPOPEN_OPENSESSION(1)／DPOPEN_CREATESESSION(2)，加入時以 dwSession 指定
                        std::uint32_t session_id=0;desc=read_session1(g,arg(1),session_id);need(desc.has_value(),hr::invalid_params);
                        const auto mode=desc->flags&(open_join|open_create);
                        if(mode!=open_join && mode!=open_create)fail(hr::invalid_flags);
                        join=mode==open_join;desc->flags=0;
                        if(join){
                            const auto& sessions=play_of(object).v1_sessions;
                            const auto it=sessions.find(session_id);if(it==sessions.end())fail(hr::no_sessions);
                            desc->instance=it->second;
                        }
                    }else{
                        // Open(lpsd, dwFlags)／SecureOpen(lpsd, dwFlags, lpSecurity, lpCredentials)
                        flags=dword(2);
                        if(flags&~(open_join|open_create|open_return_status))fail(hr::invalid_flags);
                        const auto mode=flags&(open_join|open_create);
                        if(mode!=open_join && mode!=open_create)fail(hr::invalid_flags);
                        join=mode==open_join;
                        desc=read_session(g,arg(1),wide);need(desc.has_value(),hr::invalid_params);
                        if(name=="SecureOpen" && (arg(3) || arg(4)))fail(hr::cant_load_security_package);
                    }
                    {
                        auto& o=play_of(object);auto& e=*o.engine;
                        if(!e.sp_initialized)fail(hr::uninitialized);
                        if(!join){
                            if(e.open || o.open_request)fail(hr::already_initialized);
                            if(desc->flags&dplay::session_secure_server)fail(hr::cant_load_security_package);
                            result=e.create_session(*desc);
                            if(result==hr::ok)e.stop_enum();
                        }else if(!o.open_request){
                            if(e.open)fail(hr::already_initialized);
                            std::uint32_t request=0;
                            const auto r=e.begin_join(desc->instance,desc->password,request);
                            if(r!=hr::pending)fail(r);
                            o.open_request=request;e.stop_enum();
                        }
                    }
                    if(join)
                        for(;;){
                            const auto request=play_of(object).open_request;
                            if(!request){result=hr::session_lost;break;}
                            if(const auto got=take_request(object,*request)){play_of(object).open_request.reset();result=got->result;break;}
                            if(flags&open_return_status){result=hr::connecting;break;}
                            (void)co_await service_callback::call(sleep,{5});
                        }
                }else if(face<=face_a && (name=="CreatePlayer" || name=="CreateGroup" || name=="CreateGroupInGroup")){
                    const bool group=name!="CreatePlayer";
                    std::uint64_t out=0,event=0;Name entry_name;Bytes data;std::uint32_t flags=0,parent=0;
                    if(v1){
                        // CreatePlayer(lpidPlayer, lpNickName, lpFullName, lpReceiveEvent)／CreateGroup(lpidGroup, lpFriendlyName, lpFormalName)
                        out=arg(1);entry_name.short_name=g.text(arg(2),false);entry_name.long_name=g.text(arg(3),false);
                        if(!group && arg(4))event=g.ptr(arg(4));
                    }else if(!group){
                        // (lpidPlayer, lpPlayerName, hEvent, lpData, dwDataSize, dwFlags)
                        out=arg(1);entry_name=read_name(g,arg(2),wide);event=arg(3);
                        const auto size=dword(5);need(size<=max_data && (size==0 || arg(4)!=0),hr::invalid_params);data=g.bytes(arg(4),size);
                        flags=dword(6);if(flags&~(dplay::flag_server_player|dplay::flag_spectator))fail(hr::invalid_flags);
                    }else{
                        // CreateGroup(lpidGroup, lpGroupName, lpData, dwDataSize, dwFlags)
                        // CreateGroupInGroup(idParentGroup, lpidGroup, lpGroupName, lpData, dwDataSize, dwFlags)
                        const unsigned at=name=="CreateGroupInGroup"?2U:1U;
                        if(at==2){parent=dword(1);if(!parent)fail(hr::invalid_group);}
                        out=arg(at);entry_name=read_name(g,arg(at+1),wide);
                        const auto size=dword(at+3);need(size<=max_data && (size==0 || arg(at+2)!=0),hr::invalid_params);data=g.bytes(arg(at+2),size);
                        flags=dword(at+4);if(flags&~(dplay::flag_staging_area|dplay::flag_hidden))fail(hr::invalid_flags);
                    }
                    need(out!=0,hr::invalid_params);
                    m.check(GuestAddress{out},4,Access::Write);
                    {
                        auto& e=*play_of(object).engine;
                        if(!e.sp_initialized)fail(hr::uninitialized);
                        if(!e.open)fail(hr::invalid_params);
                        if(e.lost)fail(hr::session_lost);
                        if(parent){const auto it=e.players.find(parent);if(it==e.players.end() || !it->second.group || it->second.system)fail(hr::invalid_group);}
                        if(!group && (flags&dplay::flag_server_player) && !(e.session.flags&dplay::session_client_server))fail(hr::invalid_flags);
                    }
                    // ID：主機自行配置，其他機器向名稱伺服器要求（同一時間只有一個請求，忙碌時稍候重試）
                    std::uint32_t id=0;
                    const auto busy_deadline=Clock::now()+10s;
                    for(;;){
                        std::uint32_t request=0,r=hr::ok;
                        {
                            auto& e=*play_of(object).engine;
                            r=(e.host || (flags&dplay::flag_server_player))?e.allocate_id(group,flags,id):e.begin_request_id(group,request);
                        }
                        if(r==hr::ok)break;
                        if(r==hr::busy){
                            if(Clock::now()>=busy_deadline)fail(hr::busy);
                            (void)co_await service_callback::call(sleep,{5});
                            (void)pumped(object);
                            continue;
                        }
                        if(r!=hr::pending)fail(r);
                        std::optional<dplay::Engine::Request> got;
                        while(!(got=take_request(object,request)))(void)co_await service_callback::call(sleep,{5});
                        if(got->result!=hr::ok)fail(got->result);
                        id=got->id;break;
                    }
                    auto& e=*play_of(object).engine;
                    result=group?e.add_local_group(id,parent,entry_name,data,flags):e.add_local_player(id,entry_name,data,flags,event);
                    if(result==hr::ok)g.put32(out,id);
                    signal_players(runtime_.wait_objects,e);
                }else if(face<=face_a && (name=="EnumPlayers" || name=="EnumGroups" || name=="EnumGroupPlayers" || name=="EnumGroupsInGroup")){
                    // W/A：EnumPlayers／EnumGroups(lpguidInstance, cb, ctx, dwFlags)；EnumGroupPlayers／EnumGroupsInGroup(idGroup, lpguidInstance, cb, ctx, dwFlags)
                    // IDirectPlay：EnumPlayers／EnumGroups(dwSessionId, cb, ctx, dwFlags)；EnumGroupPlayers(idGroup, cb, ctx, dwFlags)
                    constexpr std::uint32_t enum_previous=4;
                    const unsigned kind=name=="EnumPlayers"?0U:name=="EnumGroups"?1U:name=="EnumGroupPlayers"?2U:3U;
                    std::uint32_t group=0,flags=0,v1_session=0;std::uint64_t instance_ptr=0,callback=0,context=0;
                    if(v1){
                        if(kind==2)group=dword(1);else v1_session=dword(1);
                        callback=arg(2);context=arg(3);flags=dword(4);
                    }else{
                        unsigned at=1;
                        if(kind>=2){group=dword(1);at=2;}
                        instance_ptr=arg(at);callback=arg(at+1);context=arg(at+2);flags=dword(at+3);
                    }
                    const std::uint32_t allowed=(kind==1 || kind==3)?
                        (enum_local|enum_remote|enum_session|enum_shortcut|enum_staging|enum_hidden):
                        (enum_local|enum_remote|enum_group|enum_session|enum_server_player|enum_spectator|(kind==2?enum_owner:0U));
                    if(flags&~(allowed|(v1?enum_previous:0U)))fail(hr::invalid_flags);
                    if((flags&enum_local) && (flags&enum_remote))fail(hr::invalid_flags);
                    need(callback!=0,hr::invalid_params);
                    const bool remote=(flags&enum_session) || (v1 && (flags&enum_previous));
                    std::vector<Listed> list;
                    if(remote){
                        // 尚未加入的工作階段：向其主機要求名稱表（DPSP_MSG_ENUMPLAYER）
                        Guid instance{};
                        if(v1){
                            if(kind==2)fail(hr::invalid_flags);
                            const auto& sessions=play_of(object).v1_sessions;
                            const auto it=sessions.find(v1_session);if(it==sessions.end())fail(hr::invalid_params);
                            instance=it->second;
                        }else{need(instance_ptr!=0,hr::invalid_params);instance=g.guid(instance_ptr);}
                        std::uint32_t request=0;
                        {
                            auto& e=*play_of(object).engine;
                            if(e.open)fail(hr::invalid_params);
                            const auto r=e.begin_enum_players(instance,request);if(r!=hr::pending)fail(r);
                        }
                        std::optional<dplay::Engine::Request> got;
                        while(!(got=take_request(object,request)))(void)co_await service_callback::call(sleep,{5});
                        if(got->result!=hr::ok)fail(got->result);
                        std::map<std::uint32_t,dplay::Player> remote_players;
                        for(auto& p:got->listed){p.local=false;remote_players[p.id]=std::move(p);}
                        if(kind>=2){const auto it=remote_players.find(group);if(it==remote_players.end() || !it->second.group || it->second.system)fail(hr::invalid_group);}
                        list=list_players(remote_players,kind,group,flags&~(enum_session|enum_previous));
                    }else{
                        auto& e=*play_of(object).engine;
                        if(!e.open)fail(hr::no_sessions);
                        if(kind>=2){const auto it=e.players.find(group);if(it==e.players.end() || !it->second.group || it->second.system)fail(hr::invalid_group);}
                        list=list_players(e.players,kind,group,flags);
                    }
                    for(const auto& item:list){
                        GuestScratch scratch(*this,m,s);
                        std::uint32_t keep=0;
                        if(v1){
                            const auto friendly=place(scratch,encode_text(item.name.short_name.value_or(u""),false));
                            const auto formal=place(scratch,encode_text(item.name.long_name.value_or(u""),false));
                            keep=co_await service_callback::call(callback,{item.id,friendly,formal,item.flags,context});
                        }else{
                            const auto np=place_built(scratch,[&](std::uint64_t base){Packer pk(base,unit,name_size(unit));put_name(pk,0,item.name,wide);return pk.bytes();});
                            keep=co_await service_callback::call(callback,{item.id,item.type,np,item.flags,context});
                        }
                        if(!keep)break;
                    }
                }else if(face>=face_lobby_w && (name=="Connect" || name=="ConnectEx")){
                    // Connect(dwFlags, lplpDP, pUnk)／ConnectEx(dwFlags, riid, lplpDP, pUnk)：依大廳給的連線設定建立或加入工作階段
                    const bool ex=name=="ConnectEx";
                    if(dword(1)&~enum_return_status)fail(hr::invalid_flags);
                    const auto out=ex?arg(3):arg(2),outer=ex?arg(4):arg(3);
                    need(out!=0,hr::invalid_params);g.put_ptr(out,0);
                    if(outer)fail(class_e_noaggregation);
                    unsigned target_face=wide?face_w:face_a;
                    if(ex){
                        need(arg(2)!=0,hr::invalid_params);
                        const auto f=play_face(g.guid(arg(2)));if(!f)fail(hr::invalid_interface);
                        target_face=*f;
                    }
                    const auto* store=store_of();const auto me=process_id();
                    std::optional<LobbyConnection> c;
                    if(store)(void)store->update(me,false,[&](LobbyRecord& rec){c=rec.connection;return false;});
                    if(!c)c=lobby_of(object).own;
                    if(!c)fail(hr::not_lobbied);
                    const auto parts=c->address.empty()?std::optional<std::vector<AddressPart>>(std::vector<AddressPart>{}):parse_address(c->address);
                    need(parts.has_value(),hr::invalid_params);
                    const auto target=inet_target(*parts);
                    if(target.sp.value_or(c->sp)!=sp_tcpip)fail(hr::unavailable);
                    need(ds.plays.size()<4096,hr::out_of_memory);
                    const auto play=ds.next_object++;
                    {
                        PlayObject o;o.engine=std::make_unique<dplay::Engine>(runtime_.network.external_io);
                        o.engine->sp_initialized=true;o.engine->target_host=target.host;o.engine->target_port=target.port;
                        ds.plays.emplace(play,std::move(o));
                    }
                    // 回報大廳程式（DPLSYS_DPLAYCONNECTSUCCEEDED／FAILED）
                    const auto report=[&](std::uint32_t type){
                        if(!store)return;
                        (void)store->update(me,false,[&](LobbyRecord& rec){
                            if(rec.to_lobby.size()>=lobby_queue_limit)return false;
                            LobbyMessage message;message.flags=lmsg_system;message.data.assign(20,0);le32(message.data,0,type);
                            std::copy(c->session.instance.begin(),c->session.instance.end(),message.data.begin()+4);
                            rec.to_lobby.push_back(std::move(message));++rec.sent_to_lobby;return true;
                        });
                    };
                    std::uint32_t r=hr::ok;
                    if(c->flags&open_create)r=play_of(play).engine->create_session(c->session,true);
                    else if(c->flags&open_join){
                        // 先列舉到該工作階段（最多 5 秒，每秒重送），再加入
                        r=play_of(play).engine->start_enum(c->session.application,enum_all|enum_password_required,c->session.password);
                        if(r==hr::ok){
                            const auto deadline=Clock::now()+5s;auto last=Clock::now();
                            while(!play_of(play).engine->found.contains(c->session.instance) && Clock::now()<deadline){
                                (void)co_await service_callback::call(sleep,{10});
                                auto& e=pumped(play);
                                if(Clock::now()-last>=1s){last=Clock::now();(void)e.start_enum(c->session.application,enum_all|enum_password_required,c->session.password);}
                            }
                            auto& e=*play_of(play).engine;e.stop_enum();
                            std::uint32_t request=0;
                            r=e.found.contains(c->session.instance)?e.begin_join(c->session.instance,c->session.password,request):hr::no_sessions;
                            if(r==hr::pending){
                                std::optional<dplay::Engine::Request> got;
                                while(!(got=take_request(play,request)))(void)co_await service_callback::call(sleep,{5});
                                r=got->result;
                            }
                        }
                    }else r=hr::invalid_params;
                    if(r!=hr::ok){
                        if(const auto it=ds.plays.find(play);it!=ds.plays.end()){it->second.engine->close();ds.plays.erase(it);}
                        report(lsys_connect_failed);
                        fail(r);
                    }
                    report(lsys_connect_succeeded);
                    g.put_ptr(out,dplay_interface(m,play,target_face));
                }else if(face>=face_lobby_w && name=="EnumAddress"){
                    // (lpEnumAddressCallback, lpAddress, dwAddressSize, lpContext)：元素的 GUID 與資料指標直接指向呼叫者的緩衝區
                    const auto callback=arg(1),address=arg(2);const auto size=dword(3);
                    need(callback!=0 && size<=65536 && (size==0 || address!=0),hr::invalid_params);
                    const auto parts=parse_address(g.bytes(address,size));need(parts.has_value(),hr::invalid_params);
                    std::uint64_t at=0;
                    for(const auto& part:*parts){
                        const auto data_size=static_cast<std::uint32_t>(part.data.size());
                        const auto keep=co_await service_callback::call(callback,{address+at,data_size,address+at+20,arg(4)});
                        at+=20+data_size;
                        if(!keep)break;
                    }
                }else if(face>=face_lobby_w && name=="EnumAddressTypes"){
                    // (lpEnumAddressTypeCallback, guidSP, lpContext, dwFlags)
                    if(dword(4))fail(hr::invalid_flags);
                    need(arg(1)!=0 && arg(2)!=0,hr::invalid_params);
                    if(g.guid(arg(2))!=sp_tcpip)fail(hr::unavailable);
                    const std::array<Guid,2> types{aid_inet,aid_inet_port};
                    for(const auto& type:types){
                        GuestScratch scratch(*this,m,s);
                        const auto gp=place(scratch,type);
                        if(!(co_await service_callback::call(arg(1),{gp,arg(3),0})))break;
                    }
                }else if(face>=face_lobby_w && name=="EnumLocalApplications"){
                    // (lpEnumLocalAppCallback, lpContext, dwFlags)：DPLAPPINFO {dwSize, guidApplication, lpszAppName}
                    if(dword(3))fail(hr::invalid_flags);
                    need(arg(1)!=0,hr::invalid_params);
                    std::vector<RegisteredApp> apps;
                    {
                        RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
                        if(transaction.error)fail(hr::generic);
                        apps=registered_apps(runtime_.registry,applications_key(registry_view(0,x86_)));
                    }
                    const std::uint32_t info_size=unit==4?24U:32U;
                    for(const auto& app:apps){
                        GuestScratch scratch(*this,m,s);
                        const auto info=place_built(scratch,[&](std::uint64_t base){
                            Packer pk(base,unit,info_size);pk.u32(0,info_size);pk.guid(4,app.guid);pk.ptr(unit==4?20:24,pk.text(app.name,wide));return pk.bytes();
                        });
                        if(!(co_await service_callback::call(arg(1),{info,arg(2),0})))break;
                    }
                }else if(face>=face_lobby_w && name=="RunApplication"){
                    // (dwFlags, lpdwAppID, lpConn, hReceiveEvent)：appID 為被啟動程式的 PID
                    if(dword(1))fail(hr::invalid_flags);
                    need(arg(2)!=0,hr::invalid_params);
                    m.check(GuestAddress{arg(2)},4,Access::Write);
                    // 連線設定（DPLCONNECTION）
                    LobbyConnection c;
                    {
                        const auto p=arg(3);
                        need(p!=0 && g.u32(p)==connection_size(unit),hr::invalid_params);
                        c.flags=g.u32(p+4);
                        const auto desc=read_session(g,g.ptr(p+8),wide);need(desc.has_value(),hr::invalid_params);c.session=*desc;
                        if(const auto n=g.ptr(p+8+unit))c.player=read_name(g,n,wide);
                        c.sp=g.guid(p+8+2*unit);
                        const auto address=g.ptr(p+24+2*unit);const auto size=g.u32(p+24+3*unit);
                        need(size<=65536 && (size==0 || address!=0),hr::invalid_params);
                        c.address=g.bytes(address,size);
                        if(!c.address.empty() && !parse_address(c.address))fail(hr::invalid_params);
                    }
                    if(!(c.flags&(open_join|open_create)))fail(hr::invalid_params);
                    const auto* store=store_of();if(!store)fail(hr::generic);
                    std::optional<RegisteredApp> app;
                    {
                        RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
                        if(transaction.error)fail(hr::generic);
                        for(auto& candidate:registered_apps(runtime_.registry,applications_key(registry_view(0,x86_))))
                            if(candidate.guid==c.session.application){app=std::move(candidate);break;}
                    }
                    if(!app || !app->file || !app->path)fail(hr::unknown_application);
                    const auto self_identity=process_identity::query(static_cast<std::uint32_t>(::getpid()));
                    const ProcessIdentity lobby_identity=self_identity.error?ProcessIdentity{}:self_identity.identity;
                    // 已在 WaitForConnectionSettings 等待同一應用程式的程式：直接交付新設定
                    std::uint32_t app_id=0;
                    for(const auto pid:store->waiting()){
                        bool taken=false;
                        (void)store->update(pid,false,[&](LobbyRecord& rec){
                            if(!(rec.state&lobby_waiting) || rec.application!=c.session.application)return false;
                            if(!rec.app || !process_identity::query(rec.app.pid).live(rec.app))return false;
                            rec.state&=~(lobby_waiting|lobby_settings_read);rec.connection=c;rec.lobby=lobby_identity;
                            if(rec.to_app.size()<lobby_queue_limit){
                                LobbyMessage message;message.flags=lmsg_system;message.data.assign(20,0);le32(message.data,0,lsys_new_settings);
                                std::copy(c.session.instance.begin(),c.session.instance.end(),message.data.begin()+4);
                                rec.to_app.push_back(std::move(message));++rec.sent_to_app;
                            }
                            taken=true;return true;
                        });
                        if(taken){app_id=pid;break;}
                    }
                    if(!app_id){
                        // 以 CreateProcessW 暫停建立，寫入大廳紀錄後再恢復執行
                        auto directory=*app->path;
                        while(!directory.empty() && (directory.back()==u'\\' || directory.back()==u'/'))directory.pop_back();
                        const auto image=directory+u"\\"+*app->file;
                        auto command=u"\""+image+u"\"";
                        if(app->command && !app->command->empty())command+=u" "+*app->command;
                        const auto current=app->directory && !app->directory->empty()?*app->directory:directory;
                        GuestScratch scratch(*this,m,s);
                        const auto image_ptr=scratch.text(image),command_ptr=scratch.text(command),current_ptr=scratch.text(current);
                        const std::uint32_t startup_size=unit==4?68U:104U,info_size=unit==4?16U:24U;
                        const auto startup=scratch.allocate(startup_size),info=scratch.allocate(info_size);
                        need(image_ptr && command_ptr && current_ptr && startup && info,hr::out_of_memory);
                        g.put32(startup,startup_size);
                        constexpr std::uint32_t create_suspended=4;
                        const auto created=co_await service_callback::call(resolve("kernel32.dll","CreateProcessW").value,
                            {image_ptr,command_ptr,0,0,0,create_suspended,0,current_ptr,startup,info});
                        if(!created)fail(hr::cant_create_process);
                        const auto process=g.ptr(info),thread=g.ptr(info+unit);const auto pid=g.u32(info+2*unit);
                        const bool recorded=pid && store->update(pid,true,[&](LobbyRecord& rec){
                            rec=LobbyRecord{};rec.connection=c;rec.lobby=lobby_identity;rec.application=c.session.application;return true;
                        });
                        if(!recorded){
                            (void)co_await service_callback::call(resolve("kernel32.dll","TerminateProcess").value,{process,1});
                            (void)co_await service_callback::call(resolve("kernel32.dll","CloseHandle").value,{thread});
                            (void)co_await service_callback::call(resolve("kernel32.dll","CloseHandle").value,{process});
                            fail(hr::cant_create_process);
                        }
                        (void)co_await service_callback::call(resolve("kernel32.dll","ResumeThread").value,{thread});
                        (void)co_await service_callback::call(resolve("kernel32.dll","CloseHandle").value,{thread});
                        (void)co_await service_callback::call(resolve("kernel32.dll","CloseHandle").value,{process});
                        app_id=pid;
                    }
                    auto& l=lobby_of(object);
                    if(l.launched.size()>=4096 && !l.launched.contains(app_id))l.launched.erase(l.launched.begin());
                    l.launched[app_id]=LobbyLaunch{arg(4),0};
                    g.put32(arg(2),app_id);
                }else result=hr::unsupported;
            }
        }
        catch(const Failure& f){result=f.code;}
        catch(const MemoryFault&){result=hr::invalid_params;}
        catch(const HostCallFault&){result=hr::invalid_params;}
        catch(const std::invalid_argument&){result=hr::invalid_params;}
        catch(const std::length_error&){result=hr::invalid_params;}
        catch(const std::bad_alloc&){result=hr::out_of_memory;}
        catch(const std::exception&){result=hr::generic;}
        arg.return_to(s,result);
        co_return std::optional<std::uint32_t>{};
    });
}
