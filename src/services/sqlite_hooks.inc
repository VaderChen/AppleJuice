namespace {
/* SQLite 在呼叫它的執行緒同步發出回呼。巢狀 SQL 呼叫保存自己的客體執行框架，
   從客體退出的例外先讓原生 SQLite 正常返回，再交回引擎。 */
struct SqlCallbackArgs {
    const char* first{};const char* second{};
    char** values{};char** names{};
    const char* third{};const char* fourth{};
    std::span<const std::uint8_t> payload{};
    std::span<std::uint8_t> reply{};
};
std::vector<std::uint8_t> sql_callback_packet(SqlHookFrame frame,const SqlCallbackArgs& args,bool win32){
    static_assert(sizeof(frame)==48);
    const unsigned width=win32?4U:8U;
    std::vector<std::uint8_t> bytes(sizeof(frame));
    const auto extend=[&](std::size_t count){
        const auto start=bytes.size();
        if(count>INT32_MAX-start)throw std::length_error("SQLite 回呼內容過長");
        bytes.resize(start+count);
        return static_cast<std::uint32_t>(start);
    };
    const auto raw=[&](const void* data,std::size_t count,std::size_t align=1)->std::uint32_t{
        if(!data)return 0;
        if(const auto remainder=bytes.size()%align)extend(align-remainder);
        const auto at=extend(std::max<std::size_t>(count,1));
        if(count)std::memcpy(bytes.data()+at,data,count);
        return at;
    };
    const auto text=[&](const char* s){return raw(s,s?std::strlen(s)+1:0);};
    if(!args.reply.empty()){
        frame.second=raw(args.reply.data(),args.reply.size(),8);
        frame.first=raw(args.payload.data(),args.payload.size(),8);
    }else if(frame.kind==SqlExecRow){
        const auto columns=static_cast<unsigned>(frame.event);
        const std::size_t slots=static_cast<std::size_t>(columns)*width;
        frame.first=args.values?extend(slots+width):0;
        frame.second=args.names?extend(slots+width):0;
        const auto fill=[&](std::uint32_t base,char* const* strings){
            if(!base)return;
            for(unsigned i=0;i<columns;++i){
                const std::uint64_t offset=text(strings[i]);
                std::memcpy(bytes.data()+base+static_cast<std::size_t>(i)*width,&offset,width);
            }
        };
        fill(frame.first,args.values);fill(frame.second,args.names);
    }else if(frame.kind==SqlCompareEvent){
        frame.first=raw(args.first,static_cast<unsigned>(frame.event),alignof(char16_t));
        frame.second=raw(args.second,static_cast<unsigned>(frame.value),alignof(char16_t));
    }else if(frame.kind==SqlNeed16Event){
        frame.first=raw(args.first,wide_bytes(args.first),alignof(char16_t));
    }else if(frame.kind==SqlAuthorizeEvent){
        frame.first=extend(4*sizeof(std::uint32_t));
        const std::array<std::uint32_t,4> offsets{text(args.first),text(args.second),text(args.third),text(args.fourth)};
        std::memcpy(bytes.data()+frame.first,offsets.data(),sizeof(offsets));
    }else{
        frame.first=text(args.first);frame.second=text(args.second);
    }
    std::memcpy(bytes.data(),&frame,sizeof(frame));
    return bytes;
}
struct SqlHookHost {
    void* context;
    std::uint64_t (*run)(void*,std::uint64_t,SqlHookFrame,const SqlCallbackArgs&);
    std::exception_ptr error;
    SqliteServices* service;
    GuestMemory* memory;
};
thread_local SqlHookHost* active_sql_hooks;
struct SqlHookScope {
    SqlHookHost* old;
    explicit SqlHookScope(SqlHookHost& host):old(active_sql_hooks){active_sql_hooks=&host;}
    ~SqlHookScope(){active_sql_hooks=old;}
};
std::uint64_t invoke_sql_guest(std::uint64_t target,const SqlHookFrame& frame,const SqlCallbackArgs& args,
                               std::uint64_t fallback) noexcept {
    if(!frame.function || !target || !active_sql_hooks || active_sql_hooks->error)return fallback;
    try{
        return active_sql_hooks->run(active_sql_hooks->context,target,frame,args);
    }catch(...){active_sql_hooks->error=std::current_exception();return fallback;}
}
int invoke_sql_callback(std::uint64_t target,const SqlHookFrame& frame,const SqlCallbackArgs& args,int fallback) noexcept {
    return static_cast<int>(invoke_sql_guest(target,frame,args,static_cast<std::uint64_t>(fallback)));
}
int invoke_hook(void* cookie,unsigned kind,int event=0,std::int64_t value=0,
                const char* first=nullptr,const char* second=nullptr) noexcept {
    auto& db=*static_cast<SqliteServices::Connection*>(cookie);
    const auto registration=db.hooks[kind];
    const int fallback=kind==SqlHookWal?SQLITE_ABORT:kind==SqlHookProgress || kind==SqlHookCommit?1:0;
    return invoke_sql_callback(db.hook_entry,{registration.function,registration.context,db.guest_key,value,kind,event,0,0},
                               {first,second},fallback);
}
int exec_sql(SqliteServices::Connection& db,const GuestMemory& memory,const SqlDbRequest& q){
    const auto sql=guest_string(memory,q.input);
    struct Row {std::uint64_t target;SqlHookFrame frame;} row{db.hook_entry,{q.extra,q.value,q.db,0,SqlExecRow,0,0,0}};
    const auto callback=+[](void* cookie,int count,char** values,char** names){
        auto& r=*static_cast<Row*>(cookie);
        r.frame.event=count;
        return invoke_sql_callback(r.target,r.frame,{nullptr,nullptr,values,names},1);
    };
    return sqlite3_exec(db.handle,q.input?sql.c_str():nullptr,q.extra?callback:nullptr,&row,nullptr);
}
int hook_busy(void* cookie,int previous){return invoke_hook(cookie,SqlHookBusy,previous);}
int hook_progress(void* cookie){return invoke_hook(cookie,SqlHookProgress);}
int hook_commit(void* cookie){return invoke_hook(cookie,SqlHookCommit);}
void hook_rollback(void* cookie){(void)invoke_hook(cookie,SqlHookRollback);}
void hook_update(void* cookie,int event,const char* schema,const char* table,sqlite3_int64 row){
    (void)invoke_hook(cookie,SqlHookUpdate,event,row,schema,table);
}
int hook_wal(void* cookie,sqlite3*,const char* schema,int pages){
    return invoke_hook(cookie,SqlHookWal,pages,0,schema);
}
int set_sql_hook(SqliteServices::Connection& db,SqlDbRequest& q){
    if(q.flags>=SqlHookCount || (q.input && !db.hook_entry))return SQLITE_MISUSE;
    void* old=nullptr;int rc=SQLITE_OK;
    switch(q.flags){
    case SqlHookBusy:rc=sqlite3_busy_handler(db.handle,q.input?hook_busy:nullptr,&db);break;
    case SqlHookProgress:sqlite3_progress_handler(db.handle,q.index,q.input?hook_progress:nullptr,&db);break;
    case SqlHookCommit:old=sqlite3_commit_hook(db.handle,q.input?hook_commit:nullptr,&db);break;
    case SqlHookRollback:old=sqlite3_rollback_hook(db.handle,q.input?hook_rollback:nullptr,&db);break;
    case SqlHookUpdate:old=sqlite3_update_hook(db.handle,q.input?hook_update:nullptr,&db);break;
    case SqlHookWal:old=sqlite3_wal_hook(db.handle,q.input?hook_wal:nullptr,&db);break;
    }
    if(rc==SQLITE_OK){
        q.value=old==&db?db.hooks[q.flags].context:0;
        // 原生自動 checkpoint 把頁數存成 pArg；PRAGMA 也能更換它。
        if(q.flags==SqlHookWal && old!=&db && reinterpret_cast<std::uintptr_t>(old)<=INT32_MAX)
            q.value=reinterpret_cast<std::uintptr_t>(old);
        db.hooks[q.flags]={q.input,q.extra};
    }
    return rc;
}
int sql_checkpoint(sqlite3* db,const GuestMemory& memory,SqlDbRequest& q){
    const auto schema=guest_string(memory,q.input);
    int pages=-1,completed=-1;
    const int rc=sqlite3_wal_checkpoint_v2(db,q.input?schema.c_str():nullptr,q.index,
        (q.flags&1U)?&pages:nullptr,(q.flags&2U)?&completed:nullptr);
    q.value=static_cast<std::uint32_t>(pages) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(completed))<<32U);
    return rc;
}
}
