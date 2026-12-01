typedef int (SQLCALL *SqlCompare)(void *,int,const void *,int,const void *);
typedef void (SQLCALL *SqlNeed8)(void *,SqlConnection *,int,const char *);
typedef void (SQLCALL *SqlNeed16)(void *,SqlConnection *,int,const void *);
typedef int (SQLCALL *SqlAuthorizer)(void *,int,const char *,const char *,const char *,const char *);
typedef unsigned (SQLCALL *SqlVacuum)(void *,const char *,unsigned,unsigned,unsigned);

static int sql_install_callback(SqlConnection *db,SqlDbRequest *q){
    if(!db)return 21;
    q->op=SqlRegisterCallback;q->db=(uintptr_t)db;
    sqlite3_mutex_enter(db->mutex);
    int rc=sql_db_call(q);
    sqlite3_mutex_leave(db->mutex);
    return rc;
}
static int sql_collation(SqlConnection *db,const void *name,int encoding,void *user,SqlCompare compare,
                         SqlRelease destroy,unsigned kind){
    SqlDbRequest q={.flags=kind,.input=(uintptr_t)name,.index=encoding,.value=(uintptr_t)user,
                    .extra=(uintptr_t)compare,.output=(uintptr_t)destroy};
    return sql_install_callback(db,&q);
}
int SQLCALL sqlite3_create_collation(SqlConnection *db,const char *name,int encoding,void *user,SqlCompare compare){
    return sql_collation(db,name,encoding,user,compare,NULL,SqlRegisterCompare8);
}
int SQLCALL sqlite3_create_collation16(SqlConnection *db,const void *name,int encoding,void *user,SqlCompare compare){
    return sql_collation(db,name,encoding,user,compare,NULL,SqlRegisterCompare16);
}
int SQLCALL sqlite3_create_collation_v2(SqlConnection *db,const char *name,int encoding,void *user,
                                       SqlCompare compare,SqlRelease destroy){
    // 定序與函式註冊的契約不同，定序安裝失敗時 pArg 仍歸呼叫者。
    return sql_collation(db,name,encoding,user,compare,destroy,SqlRegisterCompare8);
}
int SQLCALL sqlite3_collation_needed(SqlConnection *db,void *user,SqlNeed8 callback){
    SqlDbRequest q={.flags=SqlRegisterNeed8,.value=(uintptr_t)user,.extra=(uintptr_t)callback};
    return sql_install_callback(db,&q);
}
int SQLCALL sqlite3_collation_needed16(SqlConnection *db,void *user,SqlNeed16 callback){
    SqlDbRequest q={.flags=SqlRegisterNeed16,.value=(uintptr_t)user,.extra=(uintptr_t)callback};
    return sql_install_callback(db,&q);
}
int SQLCALL sqlite3_set_authorizer(SqlConnection *db,SqlAuthorizer callback,void *user){
    SqlDbRequest q={.flags=SqlRegisterAuthorize,.value=(uintptr_t)user,.extra=(uintptr_t)callback};
    return sql_install_callback(db,&q);
}
int SQLCALL sqlite3_autovacuum_pages(SqlConnection *db,SqlVacuum callback,void *user,SqlRelease destroy){
    SqlDbRequest q={.flags=SqlRegisterVacuum,.value=(uintptr_t)user,.extra=(uintptr_t)callback,.output=(uintptr_t)destroy};
    int rc=sql_install_callback(db,&q);
    if(!q.present && destroy)destroy(user);
    return rc;
}
static int sql_invoke_database_callback(const SqlHookFrame *frame){
    const char *packet=(const char *)frame;
    const char *first=frame->first?packet+frame->first:NULL;
    const char *second=frame->second?packet+frame->second:NULL;
    void *user=(void *)(uintptr_t)frame->context;
    SqlConnection *db=(SqlConnection *)(uintptr_t)frame->database;
    uintptr_t fn=(uintptr_t)frame->function;
    switch(frame->kind){
    case SqlCompareEvent:return ((SqlCompare)fn)(user,frame->event,first,(int)frame->value,second);
    case SqlNeed8Event:((SqlNeed8)fn)(user,db,frame->event,first);break;
    case SqlNeed16Event:((SqlNeed16)fn)(user,db,frame->event,first);break;
    case SqlAuthorizeEvent:{
        const uint32_t *offsets=(const uint32_t *)first;
        const char *args[4];
        for(int i=0;i<4;++i)args[i]=offsets[i]?packet+offsets[i]:NULL;
        return ((SqlAuthorizer)fn)(user,frame->event,args[0],args[1],args[2],args[3]);
    }
    case SqlVacuumEvent:
        return (int)((SqlVacuum)fn)(user,first,(unsigned)frame->value,
                                   (unsigned)((uint64_t)frame->value>>32),(unsigned)frame->event);
    }
    return 0;
}
