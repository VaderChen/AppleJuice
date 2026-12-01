/* 用戶資料只含客體指標。讀取、替換、關閉與解構回呼都由同一把連線鎖保護。 */
struct SqlClientData {
    struct SqlClientData *next;
    void *data;
    SqlRelease release;
    char name[];
};
static struct SqlClientData **sql_client_slot(SqlConnection *db,const char *name){
    struct SqlClientData **slot=&db->clients;
    while(*slot){
        const char *left=(*slot)->name,*right=name;
        while(*left && *left==*right){++left;++right;}
        if(*left==*right)break;
        slot=&(*slot)->next;
    }
    return slot;
}
void *SQLCALL sqlite3_get_clientdata(SqlConnection *db,const char *name){
    if(!db || !name)return NULL;
    sqlite3_mutex_enter(db->mutex);
    struct SqlClientData *entry=*sql_client_slot(db,name);
    void *data=entry?entry->data:NULL;
    sqlite3_mutex_leave(db->mutex);
    return data;
}
int SQLCALL sqlite3_set_clientdata(SqlConnection *db,const char *name,void *data,SqlRelease release){
    if(!db || !name)return 21;
    sqlite3_mutex_enter(db->mutex);
    struct SqlClientData **slot=sql_client_slot(db,name),*entry=*slot;
    if(!entry && data){
        entry=sqlite3_malloc64(sizeof(*entry)+(uint64_t)sql_string_bytes(name));
        if(!entry){
            if(release)release(data);
            sqlite3_mutex_leave(db->mutex);
            return 7;
        }
        sql_copy_string(entry->name,name);
        entry->next=db->clients;db->clients=entry;
        entry->data=data;entry->release=release;
    }else if(entry){
        void *old=entry->data;
        SqlRelease drop=entry->release;
        if(data){entry->data=data;entry->release=release;}
        else{*slot=entry->next;sqlite3_free(entry);}
        if(drop)drop(old);
    }
    sqlite3_mutex_leave(db->mutex);
    return 0;
}
static void sql_clear_clients(SqlConnection *db){
    while(db->clients){
        struct SqlClientData *entry=db->clients;
        db->clients=entry->next;
        if(entry->release)entry->release(entry->data);
        sqlite3_free(entry);
    }
}

int SQLCALL sqlite3_db_status64(SqlConnection *db,int kind,int64_t *current,int64_t *peak,int reset){
    if(!db || !current || !peak)return 21;
    SqlDbRequest q={.op=SqlDbStatus,.db=(uintptr_t)db,.index=kind,.flags=reset!=0};
    sqlite3_mutex_enter(db->mutex);
    int rc=sql_db_call(&q);
    sqlite3_mutex_leave(db->mutex);
    if(!rc){*current=(int64_t)q.value;*peak=(int64_t)q.extra;}
    return rc;
}
int SQLCALL sqlite3_db_status(SqlConnection *db,int kind,int *current,int *peak,int reset){
    if(!current || !peak)return 21;
    int64_t now,high;
    int rc=sqlite3_db_status64(db,kind,&now,&high,reset);
    if(!rc){*current=(int)(now&INT32_MAX);*peak=(int)(high&INT32_MAX);}
    return rc;
}
int SQLCALL sqlite3_db_cacheflush(SqlConnection *db){
    if(!db)return 21;
    SqlDbRequest q={.op=SqlFlushCache,.db=(uintptr_t)db};
    sqlite3_mutex_enter(db->mutex);
    int rc=sql_db_call(&q);
    sqlite3_mutex_leave(db->mutex);
    return rc;
}
int SQLCALL sqlite3_expired(SqlStatement *s){
    return (int)sql_stmt_number(s,SqlStmtExpired,0,0,NULL,1);
}
int SQLCALL sqlite3_table_column_metadata(SqlConnection *db,const char *schema,const char *table,const char *column,
        const char **type,const char **collation,int *not_null,int *primary,int *increment){
    if(type)*type=NULL;
    if(collation)*collation=NULL;
    if(not_null)*not_null=0;
    if(primary)*primary=0;
    if(increment)*increment=0;
    if(!db || !table)return 21;
    sqlite3_mutex_enter(db->mutex);
    char small[192];
    char *buffer=db->metadata?db->metadata:small;
    SqlDbRequest q={.op=SqlTableMetadata,.db=(uintptr_t)db,.input=(uintptr_t)schema,.extra=(uintptr_t)table,
                    .stmt=(uintptr_t)column,.flags=(type?1U:0U)|(collation?2U:0U),.output=(uintptr_t)buffer,
                    .capacity=db->metadata?db->metadata_size:(unsigned)sizeof small};
    int rc=sql_db_call(&q);
    const uint32_t first=(uint32_t)q.value,second=(uint32_t)(q.value>>32);
    const uint64_t total=(uint64_t)first+second;
    if(!rc && total && (!db->metadata || total>q.capacity)){
        char *copy=sqlite3_malloc64(total);
        if(!copy)rc=7;
        else{
            if(total<=q.capacity){
                for(size_t i=0;i<(size_t)total;++i)copy[i]=buffer[i];
            }else{
                q.output=(uintptr_t)copy;q.capacity=(unsigned)total;
                const uint64_t expected=q.value;
                rc=sql_db_call(&q);
                if(!rc && q.value!=expected)rc=17;
            }
            if(rc)sqlite3_free(copy);
            else{sqlite3_free(db->metadata);db->metadata=copy;db->metadata_size=(unsigned)total;}
        }
    }
    if(!rc){
        if(type && first)*type=db->metadata;
        if(collation && second)*collation=db->metadata+first;
        if(not_null)*not_null=(q.index&1)!=0;
        if(primary)*primary=(q.index&2)!=0;
        if(increment)*increment=(q.index&4)!=0;
    }else if(rc==7)sqlite3_set_errmsg(db,7,NULL);
    sqlite3_mutex_leave(db->mutex);
    return rc;
}
