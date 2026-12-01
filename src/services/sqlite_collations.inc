namespace {
struct SqlOwnedCallback {
    SqliteServices::Connection* db;
    SqlGuestRelease release;
    std::uint64_t function;

    int invoke(unsigned kind,int event,std::int64_t value,const SqlCallbackArgs& args,int fallback) const noexcept {
        return invoke_sql_callback(release.entry,{function,release.argument,db->guest_key,value,kind,event,0,0},args,fallback);
    }
};
void sql_release_callback(void* p){
    std::unique_ptr<SqlOwnedCallback> item(static_cast<SqlOwnedCallback*>(p));
    item->release.run();
}
int sql_compare(void* p,int na,const void* a,int nb,const void* b){
    auto& item=*static_cast<SqlOwnedCallback*>(p);
    const int rc=item.invoke(SqlCompareEvent,na,nb,{static_cast<const char*>(a),static_cast<const char*>(b)},0);
    if(active_sql_hooks && active_sql_hooks->error)sqlite3_interrupt(item.db->handle);
    return rc;
}
unsigned sql_vacuum(void* p,const char* schema,unsigned pages,unsigned free_pages,unsigned size){
    const auto& item=*static_cast<SqlOwnedCallback*>(p);
    const std::uint64_t packed=pages|(static_cast<std::uint64_t>(free_pages)<<32);
    return static_cast<unsigned>(item.invoke(SqlVacuumEvent,static_cast<int>(size),std::bit_cast<std::int64_t>(packed),{schema},0));
}
void sql_need_collation(SqliteServices::Connection& db,unsigned kind,int encoding,const void* name){
    const auto fn=db.collation_needed;
    (void)invoke_sql_callback(db.hook_entry,{fn.function,fn.context,db.guest_key,0,kind,encoding,0,0},
                              {static_cast<const char*>(name)},0);
}
void sql_need8(void* p,sqlite3*,int encoding,const char* name){
    sql_need_collation(*static_cast<SqliteServices::Connection*>(p),SqlNeed8Event,encoding,name);
}
void sql_need16(void* p,sqlite3*,int encoding,const void* name){
    sql_need_collation(*static_cast<SqliteServices::Connection*>(p),SqlNeed16Event,encoding,name);
}
int sql_authorize(void* p,int action,const char* a,const char* b,const char* schema,const char* source){
    const auto& db=*static_cast<SqliteServices::Connection*>(p);
    const auto fn=db.authorizer;
    return invoke_sql_callback(db.hook_entry,{fn.function,fn.context,db.guest_key,0,SqlAuthorizeEvent,action,0,0},
                               {a,b,nullptr,nullptr,schema,source},SQLITE_DENY);
}
int register_sql_callback(SqliteServices* owner,SqliteServices::Connection& db,GuestMemory& memory,SqlDbRequest& q){
    if(db.zombie || !db.hook_entry)return SQLITE_MISUSE;
    if(q.flags==SqlRegisterNeed8 || q.flags==SqlRegisterNeed16){
        const auto rc=q.flags==SqlRegisterNeed8?sqlite3_collation_needed(db.handle,&db,q.extra?sql_need8:nullptr):
                                               sqlite3_collation_needed16(db.handle,&db,q.extra?sql_need16:nullptr);
        if(rc==SQLITE_OK)db.collation_needed={q.extra,q.value};
        return rc;
    }
    if(q.flags==SqlRegisterAuthorize){
        const auto rc=sqlite3_set_authorizer(db.handle,q.extra?sql_authorize:nullptr,&db);
        if(rc==SQLITE_OK)db.authorizer={q.extra,q.value};
        return rc;
    }
    const bool vacuum=q.flags==SqlRegisterVacuum;
    if(!vacuum && ((!q.input) || (q.flags!=SqlRegisterCompare8 && q.flags!=SqlRegisterCompare16)))return SQLITE_MISUSE;
    const auto name=vacuum?std::string{}:guest_sql_name(memory,q.input,q.flags==SqlRegisterCompare16);
    std::unique_ptr<SqlOwnedCallback> record;
    if(q.extra || q.output)record=std::make_unique<SqlOwnedCallback>(SqlOwnedCallback{
        &db,{owner,db.hook_entry,q.output,q.value},q.extra});
    if(vacuum){
        auto destroy=record?sql_release_callback:nullptr;
        q.present=1;
        return sqlite3_autovacuum_pages(db.handle,q.extra?sql_vacuum:nullptr,record.release(),destroy);
    }
    const int rc=sqlite3_create_collation_v2(db.handle,name.c_str(),q.index,record.get(),q.extra?sql_compare:nullptr,
                                             record?sql_release_callback:nullptr);
    if(rc==SQLITE_OK)(void)record.release();
    return rc;
}
}
