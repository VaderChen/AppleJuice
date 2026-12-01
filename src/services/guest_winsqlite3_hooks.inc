typedef int (SQLCALL *SqlBusyFn)(void *,int);
typedef int (SQLCALL *SqlCheckFn)(void *);
typedef void (SQLCALL *SqlNotifyFn)(void *);
typedef void (SQLCALL *SqlUpdateFn)(void *,int,const char *,const char *,int64_t);
typedef int (SQLCALL *SqlWalFn)(void *,SqlConnection *,const char *,int);
typedef void (SQLCALL *SqlTraceLegacyFn)(void *,const char *);
typedef void (SQLCALL *SqlProfileFn)(void *,const char *,uint64_t);
typedef int (SQLCALL *SqlTraceFn)(unsigned,void *,void *,void *);

static uintptr_t SQLCALL sql_hook_entry(const SqlHookFrame *frame){
    uintptr_t target=(uintptr_t)frame->function;
    void *ctx=(void *)(uintptr_t)frame->context;
    const char *first=frame->first?(const char *)frame+frame->first:NULL;
    const char *second=frame->second?(const char *)frame+frame->second:NULL;
    switch(frame->kind){
    case SqlImageResize:return (uintptr_t)sqlite3_realloc64(ctx,(uint64_t)frame->value);
    case SqlHookBusy:return ((SqlBusyFn)target)(ctx,frame->event);
    case SqlHookCommit:case SqlHookProgress:return ((SqlCheckFn)target)(ctx);
    case SqlHookRollback:((SqlNotifyFn)target)(ctx);break;
    case SqlHookUpdate:((SqlUpdateFn)target)(ctx,frame->event,first,second,frame->value);break;
    case SqlHookWal:return ((SqlWalFn)target)(ctx,(SqlConnection *)(uintptr_t)frame->database,first,frame->event);
    case SqlTraceLegacyEvent:((SqlTraceLegacyFn)target)(ctx,first);break;
    case SqlProfileEvent:((SqlProfileFn)target)(ctx,first,(uint64_t)frame->value);break;
    case SqlTraceEvent:{
        int64_t elapsed=frame->value;
        void *detail=frame->event==2?(void *)&elapsed:(void *)(uintptr_t)first;
        return ((SqlTraceFn)target)((unsigned)frame->event,ctx,(void *)(uintptr_t)frame->database,detail);
    }
    case SqlTraceBorrow:{
        SqlConnection *db=(SqlConnection *)(uintptr_t)frame->database;
        SqlStatement *s=sqlite3_malloc(sizeof(*s));
        if(s){
            *s=(SqlStatement){.db=db,.count=frame->event,.borrowed=TRUE,.next=db->first};
            db->first=s;
        }
        return (uintptr_t)s;
    }
    case SqlTraceRelease:sql_free_statement((SqlStatement *)(uintptr_t)frame->database);break;
    case SqlUdfScalar:case SqlUdfStep:case SqlUdfFinal:case SqlUdfValue:case SqlUdfInverse:
        return sql_invoke_function(frame);
    case SqlGuestDestructor:((SqlRelease)target)(ctx);break;
    case SqlRtreeGeometryEvent:case SqlRtreeQueryEvent:return sql_invoke_rtree(frame);
    case SqlCompareEvent:case SqlNeed8Event:case SqlNeed16Event:case SqlAuthorizeEvent:case SqlVacuumEvent:
        return sql_invoke_database_callback(frame);
    case SqlExecRow:{
        char **values=(char **)(uintptr_t)first,**names=(char **)(uintptr_t)second;
        for(int i=0;i<frame->event;++i){
            if(values && values[i])values[i]=(char *)frame+(uintptr_t)values[i];
            if(names && names[i])names[i]=(char *)frame+(uintptr_t)names[i];
        }
        return ((SqlRowCallback)target)(ctx,frame->event,values,names);
    }
    }
    return 0;
}
static int sql_set_hook(SqlConnection *db,unsigned kind,uintptr_t function,void *context,int interval,void **previous){
    if(!db)return 21;
    SqlDbRequest q={.op=SqlSetHook,.flags=kind,.db=(uintptr_t)db,.input=function,.extra=(uintptr_t)context,.index=interval};
    sqlite3_mutex_enter(db->mutex);
    int rc=sql_db_call(&q);
    sqlite3_mutex_leave(db->mutex);
    if(previous)*previous=(void *)(uintptr_t)q.value;
    return rc;
}
int SQLCALL sqlite3_busy_handler(SqlConnection *db,SqlBusyFn function,void *context){
    return sql_set_hook(db,SqlHookBusy,(uintptr_t)function,context,0,NULL);
}
void *SQLCALL sqlite3_trace(SqlConnection *db,SqlTraceLegacyFn callback,void *context){
    void *previous=NULL;
    sql_set_hook(db,SqlTraceLegacyEvent,(uintptr_t)callback,context,0,&previous);
    return previous;
}
void *SQLCALL sqlite3_profile(SqlConnection *db,SqlProfileFn callback,void *context){
    void *previous=NULL;
    sql_set_hook(db,SqlProfileEvent,(uintptr_t)callback,context,0,&previous);
    return previous;
}
int SQLCALL sqlite3_trace_v2(SqlConnection *db,unsigned events,SqlTraceFn callback,void *context){
    return sql_set_hook(db,SqlTraceEvent,(uintptr_t)callback,context,(int)events,NULL);
}
void SQLCALL sqlite3_progress_handler(SqlConnection *db,int operations,SqlCheckFn function,void *context){
    sql_set_hook(db,SqlHookProgress,(uintptr_t)function,context,operations,NULL);
}
void *SQLCALL sqlite3_commit_hook(SqlConnection *db,SqlCheckFn function,void *context){
    void *previous=NULL;sql_set_hook(db,SqlHookCommit,(uintptr_t)function,context,0,&previous);return previous;
}
void *SQLCALL sqlite3_rollback_hook(SqlConnection *db,SqlNotifyFn function,void *context){
    void *previous=NULL;sql_set_hook(db,SqlHookRollback,(uintptr_t)function,context,0,&previous);return previous;
}
void *SQLCALL sqlite3_update_hook(SqlConnection *db,SqlUpdateFn function,void *context){
    void *previous=NULL;sql_set_hook(db,SqlHookUpdate,(uintptr_t)function,context,0,&previous);return previous;
}
void *SQLCALL sqlite3_wal_hook(SqlConnection *db,SqlWalFn function,void *context){
    void *previous=NULL;sql_set_hook(db,SqlHookWal,(uintptr_t)function,context,0,&previous);return previous;
}
int SQLCALL sqlite3_wal_autocheckpoint(SqlConnection *db,int pages){
    return (int)sql_db_number(db,SqlWalAutocheckpoint,pages,0,NULL,21);
}
int SQLCALL sqlite3_wal_checkpoint_v2(SqlConnection *db,const char *schema,int mode,int *frames,int *completed){
    if(!db)return 21;
    SqlDbRequest q={.op=SqlWalCheckpoint,.db=(uintptr_t)db,.input=(uintptr_t)schema,.index=mode,.value=UINT64_MAX,
                    .flags=(frames?1U:0U)|(completed?2U:0U)};
    sqlite3_mutex_enter(db->mutex);
    int rc=sql_db_call(&q);
    sqlite3_mutex_leave(db->mutex);
    if(frames)*frames=(int)(uint32_t)q.value;
    if(completed)*completed=(int)(uint32_t)(q.value>>32);
    return rc;
}
int SQLCALL sqlite3_wal_checkpoint(SqlConnection *db,const char *schema){
    return sqlite3_wal_checkpoint_v2(db,schema,0,NULL,NULL);
}
