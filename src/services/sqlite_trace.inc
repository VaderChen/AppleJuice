namespace {
using TraceConnection=SqliteServices::Connection;

// sqlite3_exec 與 SQLite 內部查詢也會產生 trace。這些陳述式由 SQLite 管理，
// 客體可在回呼中讀取 SQL、欄位與繫結資訊，原生指標只留在本表。
std::uint64_t trace_statement(TraceConnection& db,sqlite3_stmt* native){
    for(const auto& [guest,stmt]:db.statements)if(stmt==native)return guest;
    auto [it,created]=db.borrowed_statements.try_emplace(native,0);
    if(created){
        const SqlHookFrame open{db.hook_entry,0,db.guest_key,0,SqlTraceBorrow,sqlite3_bind_parameter_count(native),0,0};
        it->second=invoke_sql_guest(db.hook_entry,open,{},0);
        if(!it->second){db.borrowed_statements.erase(it);return 0;}
    }
    return it->second;
}

struct SqlTraceScope {
    TraceConnection& db;
    bool nested;
    explicit SqlTraceScope(TraceConnection& value):db(value),nested(std::exchange(value.trace_call_active,true)){}
    ~SqlTraceScope(){
        if(nested)return;
        // 在最外層操作結束後才核對存活狀態，保留巢狀查詢與多次事件的客體身分。
        for(auto it=db.borrowed_statements.begin();it!=db.borrowed_statements.end();){
            auto* cursor=db.handle?sqlite3_next_stmt(db.handle,nullptr):nullptr;
            while(cursor && cursor!=it->first)cursor=sqlite3_next_stmt(db.handle,cursor);
            if(cursor){++it;continue;}
            const auto guest=it->second;
            it=db.borrowed_statements.erase(it);
            (void)invoke_sql_guest(db.hook_entry,{db.hook_entry,0,guest,0,SqlTraceRelease,0,0,0},{},0);
        }
        db.trace_call_active=false;
    }
};

void trace_legacy(void* context,const char* sql){
    const auto& db=*static_cast<TraceConnection*>(context);
    (void)invoke_sql_callback(db.hook_entry,{db.trace.function,db.trace.context,db.guest_key,0,
                              SqlTraceLegacyEvent,0,0,0},{sql},0);
}
void profile_legacy(void* context,const char* sql,sqlite3_uint64 elapsed){
    const auto& db=*static_cast<TraceConnection*>(context);
    (void)invoke_sql_callback(db.hook_entry,{db.profile.function,db.profile.context,db.guest_key,
                              std::bit_cast<std::int64_t>(elapsed),SqlProfileEvent,0,0,0},{sql},0);
}
int trace_sql_event(unsigned event,void* context,void* object,void* detail) noexcept {
    auto& db=*static_cast<TraceConnection*>(context);
    if(!active_sql_hooks || active_sql_hooks->error)return 0;
    try{
        const auto guest=event==SQLITE_TRACE_CLOSE?db.guest_key:trace_statement(db,static_cast<sqlite3_stmt*>(object));
        if(!guest)return 0;
        const auto elapsed=event==SQLITE_TRACE_PROFILE?*static_cast<const sqlite3_int64*>(detail):0;
        const char* sql=event==SQLITE_TRACE_STMT?static_cast<const char*>(detail):nullptr;
        return invoke_sql_callback(db.hook_entry,{db.trace.function,db.trace.context,guest,elapsed,
                                   SqlTraceEvent,static_cast<int>(event),0,0},{sql},0);
    }catch(...){
        active_sql_hooks->error=std::current_exception();
        return 0;
    }
}
int set_sql_trace(TraceConnection& db,SqlDbRequest& q){
    if(!db.hook_entry)return SQLITE_MISUSE;
    const TraceConnection::Hook next{q.input,q.extra};
    if(q.flags==SqlTraceLegacyEvent){
        const auto* old=sqlite3_trace(db.handle,q.input?trace_legacy:nullptr,&db);
        q.value=old==&db?db.trace.context:0;
        db.trace=next;
        db.trace_mask=0;
    }else if(q.flags==SqlProfileEvent){
        const auto* old=sqlite3_profile(db.handle,q.input?profile_legacy:nullptr,&db);
        q.value=old==&db?db.profile.context:0;
        db.profile=next;
    }else if(q.flags==SqlTraceEvent){
        const unsigned mask=q.input?static_cast<unsigned>(q.index):0;
        // close_v2 可延後原生銷毀。CLOSE 由公開 close 要求同步送出，包含回傳 BUSY 的嘗試。
        const int rc=sqlite3_trace_v2(db.handle,mask&~static_cast<unsigned>(SQLITE_TRACE_CLOSE),
                                     q.input?trace_sql_event:nullptr,&db);
        if(rc!=SQLITE_OK)return rc;
        db.trace=next;
        db.trace_mask=mask;
    }else return SQLITE_MISUSE;
    return SQLITE_OK;
}
}
