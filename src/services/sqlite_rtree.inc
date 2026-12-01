namespace {
struct SqlRtreeRegistration {
    SqliteServices::Connection& db;
    SqlGuestRelease release;
    std::uint64_t function;
    bool geometry;
};

void destroy_rtree_registration(void* pointer){
    std::unique_ptr<SqlRtreeRegistration> entry(static_cast<SqlRtreeRegistration*>(pointer));
    entry->release.run();
}
void destroy_rtree_user(void* pointer){
    std::unique_ptr<SqlGuestRelease> user(static_cast<SqlGuestRelease*>(pointer));
    user->run();
}

int evaluate_rtree(sqlite3_rtree_query_info* info) noexcept {
    auto& reg=*static_cast<SqlRtreeRegistration*>(info->pContext);
    try{
        if(!active_sql_hooks || active_sql_hooks->service!=reg.release.owner)return SQLITE_MISUSE;
        if(info->nParam<0 || info->nParam>32767 || info->nCoord<0 || info->mxLevel<0)return SQLITE_CORRUPT;
        if(!info->pUser){
            info->pUser=new SqlGuestRelease{reg.release.owner,reg.release.entry,0,0};
            info->xDelUser=destroy_rtree_user;
        }
        auto& user=*static_cast<SqlGuestRelease*>(info->pUser);
        SqlFunctionEvent event(reg.release.owner,reg.db.guest_key,nullptr,
                               info->apSqlParam?info->nParam:0,info->apSqlParam);
        SqlRtreeInput in{info->iRowid,info->rParentScore,info->nParam,info->nCoord,info->iLevel,
                         info->mxLevel,info->eParentWithin,info->apSqlParam!=nullptr};
        SqlRtreeOutput out{user.argument,user.function,info->rScore,info->eWithin,0};
        static_assert(sizeof(in)==40 && sizeof(out)==32 && sizeof(SqlHookFrame)%8==0);
        std::vector<std::uint8_t> payload;
        const auto append=[&](const void* data,std::size_t size){
            if(!size)return;
            const auto* first=static_cast<const std::uint8_t*>(data);
            payload.insert(payload.end(),first,first+size);
        };
        append(&in,sizeof(in));
        append(info->aParam,std::size_t(info->nParam)*sizeof(double));
        append(info->aCoord,std::size_t(info->nCoord)*sizeof(double));
        append(info->anQueue,(std::size_t(info->mxLevel)+1)*sizeof(unsigned));
        SqlCallbackArgs args;
        args.payload=payload;
        args.reply={reinterpret_cast<std::uint8_t*>(&out),sizeof(out)};
        const unsigned kind=reg.geometry?SqlRtreeGeometryEvent:SqlRtreeQueryEvent;
        const auto rc=invoke_sql_callback(reg.release.entry,{reg.function,reg.release.argument,reg.db.guest_key,
                                          std::bit_cast<std::int64_t>(event.token),kind,0,0,0},args,SQLITE_ERROR);
        user.argument=out.user;user.function=out.destroy;
        // 第一代只決定是否保留節點。匹配不縮小既有可見度，優先序固定為零。
        info->eWithin=reg.geometry?(out.matched?FULLY_WITHIN:NOT_WITHIN):out.within;
        info->rScore=reg.geometry?0:out.score;
        return rc;
    }catch(const std::bad_alloc&){return SQLITE_NOMEM;}
     catch(...){return SQLITE_ERROR;}
}

int register_sql_rtree(SqliteServices* owner,SqliteServices::Connection& db,GuestMemory& memory,SqlDbRequest& q){
    if(db.zombie || !db.hook_entry || !q.input || !q.extra)return SQLITE_MISUSE;
    const auto name=guest_sql_name(memory,q.input,false);
    auto record=std::make_unique<SqlRtreeRegistration>(SqlRtreeRegistration{
        db,{owner,db.hook_entry,q.output,q.value},q.extra,q.flags==SqlRegisterRtreeGeometry});
    q.present=1;
    return sqlite3_rtree_query_callback(db.handle,name.c_str(),evaluate_rtree,record.release(),destroy_rtree_registration);
}
}
