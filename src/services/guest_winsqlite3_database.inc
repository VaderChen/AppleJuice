#include "sqlite_database_call.h"
#include "sqlite_value_call.h"
#include "sqlite_hook_call.h"
static uintptr_t SQLCALL sql_hook_entry(const SqlHookFrame *);
DECLSPEC_IMPORT int WINAPI DatabaseCall(SqlDbRequest *,const char *,const char *);
static void sql_detach_database(void){
    SqlDbRequest q={.op=SqlDetach};
    (void)DatabaseCall(&q,NULL,NULL);
}

typedef void (SQLCALL *SqlRelease)(void *);
typedef struct SqlCache {
    struct SqlCache *next;
    unsigned kind;
    int index;
    uint64_t size;
    const char *filename;
    char bytes[];
} SqlCache;
typedef struct SqlStatement SqlStatement;
typedef struct SqlValue SqlValue;
struct SqlConnection {
    struct SqlMutex *mutex;
    SqlStatement *first;
    SqlCache *strings;
    struct SqlClientData *clients;
    char *metadata;
    unsigned metadata_size;
    BOOL no_mutex,clearing_clients,free_after_close;
};
typedef struct {SqlRelease release;void *data;} SqlBinding;
struct SqlStatement {
    SqlConnection *db;
    SqlStatement *next;
    SqlCache *row,*metadata;
    SqlValue *values;
    SqlBinding *bindings;
    int count;
    BOOL borrowed;
};
static void sql_drop_row_values(SqlStatement *);
static void sql_clear_clients(SqlConnection *);
static char *sql_dir_snapshot(const char *s){
    if(!s)return NULL;
    uint64_t bytes=sql_string_bytes(s);
    char *copy=HeapAlloc(GetProcessHeap(),0,(SIZE_T)bytes);
    if(copy)sql_copy_string(copy,s);
    return copy;
}
static int sql_db_call(SqlDbRequest *q){
    if(!sql_file_operation(q->op))return DatabaseCall(q,NULL,NULL);
    CRITICAL_SECTION *lock=&sql_static_mutex(SqlMutexTempDir)->gate;
    EnterCriticalSection(lock);
    char *data=sql_dir_snapshot(sqlite3_data_directory),*temp=sql_dir_snapshot(sqlite3_temp_directory);
    BOOL failed=(sqlite3_data_directory && !data) || (sqlite3_temp_directory && !temp);
    LeaveCriticalSection(lock);
    int rc=7;
    if(!failed || q->op==SqlFinalize || q->op==SqlClose || q->op==SqlBlobClose || q->op==SqlBackupFinish)
        rc=DatabaseCall(q,data,temp);
    if(data)HeapFree(GetProcessHeap(),0,data);
    if(temp)HeapFree(GetProcessHeap(),0,temp);
    return rc;
}
static void sql_cache_free(SqlCache *list){
    while(list){
        SqlCache *next=list->next;
        if(list->filename)sqlite3_free_filename(list->filename);
        sqlite3_free(list);
        list=next;
    }
}
static void sql_db_free(SqlConnection *db){
    if(db->clearing_clients){db->free_after_close=TRUE;return;}
    sql_cache_free(db->strings);
    sqlite3_free(db->metadata);
    sqlite3_mutex_free(db->mutex);
    sqlite3_free(db);
}
int SQLCALL sqlite3_set_errmsg(SqlConnection *db,int code,const char *msg){
    if(!db)return 21;
    SqlDbRequest q={.op=SqlSetError,.db=(uintptr_t)db,.index=code,.input=(uintptr_t)msg};
    return sql_db_call(&q);
}
static int sql_open(const void *name,SqlConnection **out,int kind,int flags,const char *vfs){
    if(!out)return 21;
    *out=NULL;
    SqlConnection *db=sqlite3_malloc(sizeof(*db));
    if(!db)return 7;
    *db=(SqlConnection){.no_mutex=(flags&0x8000)!=0};
    db->mutex=sqlite3_mutex_alloc(1);
    if(!db->mutex){sqlite3_free(db);return 7;}
    SqlDbRequest q={.op=SqlOpen,.db=(uintptr_t)db,.flags=(unsigned)flags,.input=(uintptr_t)name,
                    .extra=(uintptr_t)vfs,.index=kind,.value=(uintptr_t)sql_hook_entry};
    int rc=sql_db_call(&q);
    if(q.present)*out=db;
    else sql_db_free(db);
    return rc;
}
int SQLCALL sqlite3_open(const char *name,SqlConnection **db){return sql_open(name,db,1,0,NULL);}
int SQLCALL sqlite3_open16(const void *name,SqlConnection **db){return sql_open(name,db,16,0,NULL);}
int SQLCALL sqlite3_open_v2(const char *name,SqlConnection **db,int flags,const char *vfs){
    return sql_open(name,db,2,flags,vfs);
}
static int sql_close(SqlConnection *db,BOOL deferred){
    if(!db)return 0;
    sqlite3_mutex_enter(db->mutex);
    SqlDbRequest q={.op=SqlClose,.flags=(unsigned)deferred,.db=(uintptr_t)db,.present=1};
    int rc=sql_db_call(&q);
    BOOL free_now=FALSE;
    if(!rc){
        db->clearing_clients=TRUE;
        sql_clear_clients(db);
        db->clearing_clients=FALSE;
        free_now=!q.present || db->free_after_close;
    }
    sqlite3_mutex_leave(db->mutex);
    if(free_now)sql_db_free(db);
    return rc;
}
int SQLCALL sqlite3_close(SqlConnection *db){return sql_close(db,FALSE);}
int SQLCALL sqlite3_close_v2(SqlConnection *db){return sql_close(db,TRUE);}
struct SqlMutex *SQLCALL sqlite3_db_mutex(SqlConnection *db){return db && !db->no_mutex?db->mutex:NULL;}
void SQLCALL sqlite3_interrupt(SqlConnection *db){
    if(db){SqlDbRequest q={.op=SqlInterrupt,.db=(uintptr_t)db};(void)sql_db_call(&q);}
}
int SQLCALL sqlite3_is_interrupted(SqlConnection *db){
    SqlDbRequest q={.op=SqlIsInterrupted,.db=(uintptr_t)db};
    return db && !sql_db_call(&q)?(int)q.value:0;
}
static int64_t sql_db_number(SqlConnection *db,unsigned kind,int index,int64_t val,const char *text,int fallback){
    if(!db)return fallback;
    SqlDbRequest q={.op=SqlDbNumber,.flags=kind,.db=(uintptr_t)db,.index=index,
                    .value=(uint64_t)val,.input=(uintptr_t)text};
    sqlite3_mutex_enter(db->mutex);
    int rc=sql_db_call(&q);
    sqlite3_mutex_leave(db->mutex);
    return rc?fallback:(int64_t)q.value;
}
int SQLCALL sqlite3_errcode(SqlConnection *db){return (int)sql_db_number(db,SqlErrCode,0,0,NULL,7);}
int SQLCALL sqlite3_extended_errcode(SqlConnection *db){return (int)sql_db_number(db,SqlExtendedErrCode,0,0,NULL,7);}
int SQLCALL sqlite3_error_offset(SqlConnection *db){return (int)sql_db_number(db,SqlErrorOffset,0,0,NULL,-1);}
int SQLCALL sqlite3_extended_result_codes(SqlConnection *db,int enabled){return (int)sql_db_number(db,SqlExtendedResults,enabled,0,NULL,21);}
int SQLCALL sqlite3_changes(SqlConnection *db){return (int)sql_db_number(db,SqlChanges,0,0,NULL,0);}
int64_t SQLCALL sqlite3_changes64(SqlConnection *db){return sql_db_number(db,SqlChanges64,0,0,NULL,0);}
int SQLCALL sqlite3_total_changes(SqlConnection *db){return (int)sql_db_number(db,SqlTotalChanges,0,0,NULL,0);}
int64_t SQLCALL sqlite3_total_changes64(SqlConnection *db){return sql_db_number(db,SqlTotalChanges64,0,0,NULL,0);}
int64_t SQLCALL sqlite3_last_insert_rowid(SqlConnection *db){return sql_db_number(db,SqlLastRow,0,0,NULL,0);}
void SQLCALL sqlite3_set_last_insert_rowid(SqlConnection *db,int64_t id){(void)sql_db_number(db,SqlSetLastRow,0,id,NULL,0);}
int SQLCALL sqlite3_get_autocommit(SqlConnection *db){return (int)sql_db_number(db,SqlAutoCommit,0,0,NULL,0);}
int SQLCALL sqlite3_limit(SqlConnection *db,int id,int limit){return (int)sql_db_number(db,SqlLimit,id,limit,NULL,-1);}
int SQLCALL sqlite3_db_release_memory(SqlConnection *db){return (int)sql_db_number(db,SqlReleaseDbMemory,0,0,NULL,21);}
int SQLCALL sqlite3_busy_timeout(SqlConnection *db,int ms){return (int)sql_db_number(db,SqlBusyTimeout,ms,0,NULL,21);}
int SQLCALL sqlite3_db_readonly(SqlConnection *db,const char *schema){return (int)sql_db_number(db,SqlDbReadOnly,0,0,schema,-1);}
int SQLCALL sqlite3_txn_state(SqlConnection *db,const char *schema){return (int)sql_db_number(db,SqlTxnState,0,0,schema,-1);}

// 回傳的欄位／名稱位址屬於陳述式或連線。列值在 step/reset 時釋放，欄位資訊保留到 finalize。
static SqlCache *sql_fetch_string(SqlDbRequest *q){
    if(sql_db_call(q) || !q->present)return NULL;
    if(q->value>INT32_MAX-sizeof(SqlCache))return NULL;
    SqlCache *item=sqlite3_malloc64(sizeof(*item)+q->value);
    if(!item){sqlite3_set_errmsg((SqlConnection *)(uintptr_t)q->db,7,NULL);return NULL;}
    *item=(SqlCache){.kind=q->flags,.index=q->index,.size=q->value};
    q->output=(uintptr_t)item->bytes;q->capacity=(unsigned)q->value;
    if(sql_db_call(q) || !q->present || q->value!=item->size){sqlite3_free(item);return NULL;}
    return item;
}
static BOOL sql_bytes_equal(const char *a,const char *b,uint64_t n){
    for(uint64_t i=0;i<n;++i)if(a[i]!=b[i])return FALSE;
    return TRUE;
}
static const char *sql_cached(SqlCache **list,SqlDbRequest *q,BOOL filename){
    /* 已轉換的資料可直接用原配置接收。即使到達記憶體上限，重讀同一欄位或值
       仍可取得先前的位址。宿主會核對容量，也會更新同長度但內容改變的值。 */
    if(!filename){
        for(SqlCache *previous=*list;previous;previous=previous->next){
            if(previous->kind!=q->flags || previous->index!=q->index)continue;
            q->output=(uintptr_t)previous->bytes;q->capacity=(unsigned)previous->size;
            if(sql_db_call(q) || !q->present)return NULL;
            if(q->value<=previous->size){previous->size=q->value;return previous->bytes;}
            q->output=0;q->capacity=0;
            break;
        }
    }
    SqlCache *item=sql_fetch_string(q);
    if(!item)return NULL;
    SqlCache **slot=list;
    while(*slot){
        SqlCache *previous=*slot;
        if(previous->kind==item->kind && previous->index==item->index){
            if(previous->size==item->size && sql_bytes_equal(previous->bytes,item->bytes,item->size)){
                sqlite3_free(item);return filename?previous->filename:previous->bytes;
            }
            if(!filename){
                *slot=previous->next;sqlite3_free(previous);break;
            }
        }
        slot=&previous->next;
    }
    if(filename){
        const char *db=item->bytes,*journal=db+sql_string_bytes(db),*wal=journal+sql_string_bytes(journal);
        const char *params=wal+sql_string_bytes(wal),*p=params;
        int count=0;
        while(*p){p+=sql_string_bytes(p);p+=sql_string_bytes(p);++count;}
        const char **args=count?sqlite3_malloc64(sizeof(*args)*(uint64_t)count*2):NULL;
        if(!count || args){
            for(int i=0;i<count*2;++i){args[i]=params;params+=sql_string_bytes(params);}
            item->filename=sqlite3_create_filename(db,journal,wal,count,args);
        }
        sqlite3_free(args);
        if(!item->filename){sqlite3_free(item);return NULL;}
    }
    item->next=*slot;*slot=item;
    return filename?item->filename:item->bytes;
}
static const char *sql_db_string(SqlConnection *db,unsigned kind,int index,const char *name){
    if(!db)return NULL;
    SqlDbRequest q={.op=SqlDbString,.flags=kind,.db=(uintptr_t)db,.index=index,.input=(uintptr_t)name};
    sqlite3_mutex_enter(db->mutex);
    const char *s=sql_cached(&db->strings,&q,kind==SqlDbFile);
    sqlite3_mutex_leave(db->mutex);
    return s;
}
const char *SQLCALL sqlite3_errmsg(SqlConnection *db){return db?sql_db_string(db,SqlErrMessage,0,NULL):sqlite3_errstr(7);}
const void *SQLCALL sqlite3_errmsg16(SqlConnection *db){return db?(const void *)sql_db_string(db,SqlErrMessage16,0,NULL):L"out of memory";}
const char *SQLCALL sqlite3_db_name(SqlConnection *db,int i){return sql_db_string(db,SqlDbName,i,NULL);}
const char *SQLCALL sqlite3_db_filename(SqlConnection *db,const char *name){return sql_db_string(db,SqlDbFile,0,name);}

static int64_t sql_stmt_number(SqlStatement *s,unsigned kind,int index,int64_t val,const char *name,int fallback){
    if(!s)return fallback;
    SqlDbRequest q={.op=SqlStmtNumber,.flags=kind,.db=(uintptr_t)s->db,.stmt=(uintptr_t)s,
                    .index=index,.value=(uint64_t)val,.input=(uintptr_t)name};
    sqlite3_mutex_enter(s->db->mutex);
    int rc=sql_db_call(&q);
    sqlite3_mutex_leave(s->db->mutex);
    return rc?fallback:(int64_t)q.value;
}
static int sql_prepare(SqlConnection *db,const void *sql,int n,unsigned flags,int format,SqlStatement **out,const void **tail){
    if(tail)*tail=sql;
    if(!out)return 21;
    *out=NULL;
    if(!db)return 21;
    sqlite3_mutex_enter(db->mutex);
    SqlStatement *s=sqlite3_malloc(sizeof(*s));
    int rc=7;
    if(s){
        *s=(SqlStatement){.db=db};
        SqlDbRequest q={.op=SqlPrepare,.flags=flags,.db=(uintptr_t)db,.stmt=(uintptr_t)s,
                        .input=(uintptr_t)sql,.index=format,.length=n};
        rc=sql_db_call(&q);
        if(tail && sql)*tail=(const char *)sql+q.value;
        if(!rc && q.present){
            s->next=db->first;db->first=s;*out=s;
            s->count=(int)sql_stmt_number(s,SqlBindCount,0,0,NULL,0);
        }else sqlite3_free(s);
    }else sqlite3_set_errmsg(db,7,NULL);
    sqlite3_mutex_leave(db->mutex);
    return rc;
}
#define SQL_PREPARE8(name,version) \
int SQLCALL name(SqlConnection *db,const char *sql,int n,SqlStatement **s,const char **tail){ \
    const void *end;int rc=sql_prepare(db,sql,n,0,version,s,&end);if(tail)*tail=end;return rc; }
#define SQL_PREPARE16(name,version) \
int SQLCALL name(SqlConnection *db,const void *sql,int n,SqlStatement **s,const void **tail){ \
    return sql_prepare(db,sql,n,0,version+16,s,tail); }
SQL_PREPARE8(sqlite3_prepare,1)
SQL_PREPARE8(sqlite3_prepare_v2,2)
SQL_PREPARE16(sqlite3_prepare16,1)
SQL_PREPARE16(sqlite3_prepare16_v2,2)
int SQLCALL sqlite3_prepare_v3(SqlConnection *db,const char *sql,int n,unsigned flags,SqlStatement **s,const char **tail){
    const void *end;int rc=sql_prepare(db,sql,n,flags,3,s,&end);if(tail)*tail=end;return rc;
}
int SQLCALL sqlite3_prepare16_v3(SqlConnection *db,const void *sql,int n,unsigned flags,SqlStatement **s,const void **tail){
    return sql_prepare(db,sql,n,flags,19,s,tail);
}
SqlConnection *SQLCALL sqlite3_db_handle(SqlStatement *s){return s?s->db:NULL;}
SqlStatement *SQLCALL sqlite3_next_stmt(SqlConnection *db,SqlStatement *s){
    if(!db || (s && s->db!=db))return NULL;
    sqlite3_mutex_enter(db->mutex);
    SqlStatement *next=s?s->next:db->first;
    sqlite3_mutex_leave(db->mutex);
    return next;
}
static void sql_release_binding(SqlBinding *b){
    SqlBinding old=*b;
    *b=(SqlBinding){0};
    if(old.release)old.release(old.data);
}
static void sql_drop_bindings(SqlStatement *s){
    if(s->bindings)for(int i=0;i<s->count;++i)sql_release_binding(s->bindings+i);
}
static void sql_free_statement(SqlStatement *s){
    SqlStatement **p=&s->db->first;
    while(*p && *p!=s)p=&(*p)->next;
    if(*p)*p=s->next;
    sql_drop_bindings(s);sqlite3_free(s->bindings);
    sql_drop_row_values(s);
    sql_cache_free(s->row);sql_cache_free(s->metadata);sqlite3_free(s);
}
int SQLCALL sqlite3_finalize(SqlStatement *s){
    if(!s)return 0;
    SqlConnection *db=s->db;
    sqlite3_mutex_enter(db->mutex);
    SqlDbRequest q={.op=SqlFinalize,.db=(uintptr_t)db,.stmt=(uintptr_t)s,.present=1};
    int rc=sql_db_call(&q);
    if(!q.output){sqlite3_mutex_leave(db->mutex);return rc;}
    // finalize 可帶回上一次 step 的錯誤。客體仍須釋放陳述式及所有綁定。
    sql_free_statement(s);
    sqlite3_mutex_leave(db->mutex);
    if(!q.present)sql_db_free(db);
    return rc;
}
static int sql_advance(SqlStatement *s,unsigned operation){
    if(!s)return operation==SqlReset?0:21;
    sqlite3_mutex_enter(s->db->mutex);
    sql_drop_row_values(s);
    sql_cache_free(s->row);s->row=NULL;
    SqlDbRequest q={.op=operation,.db=(uintptr_t)s->db,.stmt=(uintptr_t)s};
    int rc=sql_db_call(&q);
    sqlite3_mutex_leave(s->db->mutex);
    return rc;
}
int SQLCALL sqlite3_step(SqlStatement *s){return sql_advance(s,SqlStep);}
int SQLCALL sqlite3_reset(SqlStatement *s){return sql_advance(s,SqlReset);}
int SQLCALL sqlite3_column_count(SqlStatement *s){return (int)sql_stmt_number(s,SqlColumnCount,0,0,NULL,0);}
int SQLCALL sqlite3_data_count(SqlStatement *s){return (int)sql_stmt_number(s,SqlDataCount,0,0,NULL,0);}
int SQLCALL sqlite3_column_type(SqlStatement *s,int i){return (int)sql_stmt_number(s,SqlColumnType,i,0,NULL,5);}
int SQLCALL sqlite3_column_int(SqlStatement *s,int i){return (int)sql_stmt_number(s,SqlColumnInt,i,0,NULL,0);}
int64_t SQLCALL sqlite3_column_int64(SqlStatement *s,int i){return sql_stmt_number(s,SqlColumnInt64,i,0,NULL,0);}
double SQLCALL sqlite3_column_double(SqlStatement *s,int i){
    union {int64_t bits;double d;} v={.bits=sql_stmt_number(s,SqlColumnDouble,i,0,NULL,0)};return v.d;
}
int SQLCALL sqlite3_column_bytes(SqlStatement *s,int i){return (int)sql_stmt_number(s,SqlColumnBytes,i,0,NULL,0);}
int SQLCALL sqlite3_column_bytes16(SqlStatement *s,int i){return (int)sql_stmt_number(s,SqlColumnBytes16,i,0,NULL,0);}
int SQLCALL sqlite3_bind_parameter_count(SqlStatement *s){
    if(!s)return 0;
    return s->borrowed?(int)sql_stmt_number(s,SqlBindCount,0,0,NULL,0):s->count;
}
int SQLCALL sqlite3_bind_parameter_index(SqlStatement *s,const char *name){return (int)sql_stmt_number(s,SqlBindIndex,0,0,name,0);}
int SQLCALL sqlite3_stmt_busy(SqlStatement *s){return (int)sql_stmt_number(s,SqlStmtBusy,0,0,NULL,0);}
int SQLCALL sqlite3_stmt_readonly(SqlStatement *s){return (int)sql_stmt_number(s,SqlStmtReadOnly,0,0,NULL,1);}
int SQLCALL sqlite3_stmt_isexplain(SqlStatement *s){return (int)sql_stmt_number(s,SqlStmtIsExplain,0,0,NULL,0);}
int SQLCALL sqlite3_stmt_explain(SqlStatement *s,int mode){return (int)sql_stmt_number(s,SqlStmtExplain,mode,0,NULL,21);}
int SQLCALL sqlite3_stmt_status(SqlStatement *s,int kind,int reset){return (int)sql_stmt_number(s,SqlStmtStatus,kind,reset,NULL,0);}
static const char *sql_stmt_string(SqlStatement *s,unsigned kind,int index){
    if(!s)return NULL;
    SqlDbRequest q={.op=SqlStmtString,.flags=kind,.db=(uintptr_t)s->db,.stmt=(uintptr_t)s,.index=index};
    sqlite3_mutex_enter(s->db->mutex);
    const char *result=sql_cached(kind<=SqlColumnBlob?&s->row:&s->metadata,&q,FALSE);
    sqlite3_mutex_leave(s->db->mutex);
    return result;
}
const unsigned char *SQLCALL sqlite3_column_text(SqlStatement *s,int i){return (const unsigned char *)sql_stmt_string(s,SqlColumnText,i);}
const void *SQLCALL sqlite3_column_blob(SqlStatement *s,int i){return sql_stmt_string(s,SqlColumnBlob,i);}
const void *SQLCALL sqlite3_column_text16(SqlStatement *s,int i){return sql_stmt_string(s,SqlColumnText16,i);}
#define SQL_COLUMN_NAME(name,op) \
const char *SQLCALL name(SqlStatement *s,int i){return sql_stmt_string(s,op,i);} \
const void *SQLCALL name##16(SqlStatement *s,int i){return sql_stmt_string(s,op##16,i);}
SQL_COLUMN_NAME(sqlite3_column_name,SqlColumnName)
SQL_COLUMN_NAME(sqlite3_column_decltype,SqlColumnDeclType)
SQL_COLUMN_NAME(sqlite3_column_database_name,SqlColumnDatabase)
SQL_COLUMN_NAME(sqlite3_column_table_name,SqlColumnTable)
SQL_COLUMN_NAME(sqlite3_column_origin_name,SqlColumnOrigin)
const char *SQLCALL sqlite3_bind_parameter_name(SqlStatement *s,int i){return sql_stmt_string(s,SqlBindName,i);}
const char *SQLCALL sqlite3_sql(SqlStatement *s){return sql_stmt_string(s,SqlOriginalSql,0);}
char *SQLCALL sqlite3_expanded_sql(SqlStatement *s){
    if(!s)return NULL;
    SqlDbRequest q={.op=SqlStmtString,.flags=SqlExpandedSql,.db=(uintptr_t)s->db,.stmt=(uintptr_t)s};
    sqlite3_mutex_enter(s->db->mutex);
    char *result=NULL;
    if(!sql_db_call(&q) && q.present && q.value<=INT32_MAX){
        result=sqlite3_malloc64(q.value);
        if(result){
            q.output=(uintptr_t)result;q.capacity=(unsigned)q.value;
            if(sql_db_call(&q) || !q.present || q.value!=q.capacity){sqlite3_free(result);result=NULL;}
        }
    }
    sqlite3_mutex_leave(s->db->mutex);
    return result;
}
static int sql_bind(SqlStatement *s,int i,unsigned type,uint64_t value,const void *data,
                    unsigned encoding,int terminated,SqlRelease release){
    BOOL owns=(data || type==SqlBindPointer) && release && (intptr_t)release!=-1;
    if(!s){if(owns && !terminated)release((void *)data);return 21;}
    sqlite3_mutex_enter(s->db->mutex);
    SqlDbRequest q={.op=SqlBind,.flags=type,.db=(uintptr_t)s->db,.stmt=(uintptr_t)s,.input=(uintptr_t)data,
                    .index=i,.length=terminated?-1:0,.value=value,.extra=encoding};
    int rc=0;
    if(owns && i>=1 && i<=s->count && !s->bindings){
        s->bindings=sqlite3_malloc64(sizeof(*s->bindings)*(uint64_t)s->count);
        if(!s->bindings){
            (void)sqlite3_set_errmsg(s->db,7,NULL);rc=7;
        }else for(int j=0;j<s->count;++j)s->bindings[j]=(SqlBinding){0};
    }
    if(!rc)rc=sql_db_call(&q);
    SqlBinding old={0};
    if(q.present && i>=1 && i<=s->count && s->bindings){
        old=s->bindings[i-1];
        s->bindings[i-1]=!rc && owns?(SqlBinding){release,(void *)data}:(SqlBinding){0};
    }
    if(old.release)old.release(old.data);
    if(rc && owns && !terminated)release((void *)data);
    sqlite3_mutex_leave(s->db->mutex);
    return rc;
}
int SQLCALL sqlite3_bind_null(SqlStatement *s,int i){return sql_bind(s,i,SqlBindNull,0,NULL,0,0,NULL);}
int SQLCALL sqlite3_bind_int(SqlStatement *s,int i,int n){return sql_bind(s,i,SqlBindInt,(uint64_t)(int64_t)n,NULL,0,0,NULL);}
int SQLCALL sqlite3_bind_int64(SqlStatement *s,int i,int64_t n){return sql_bind(s,i,SqlBindInt64,(uint64_t)n,NULL,0,0,NULL);}
int SQLCALL sqlite3_bind_double(SqlStatement *s,int i,double n){
    union {double d;uint64_t bits;} v={.d=n};return sql_bind(s,i,SqlBindDouble,v.bits,NULL,0,0,NULL);
}
int SQLCALL sqlite3_bind_zeroblob(SqlStatement *s,int i,int n){return sql_bind(s,i,SqlBindZero,(uint64_t)(int64_t)n,NULL,0,0,NULL);}
int SQLCALL sqlite3_bind_zeroblob64(SqlStatement *s,int i,uint64_t n){return sql_bind(s,i,SqlBindZero64,n,NULL,0,0,NULL);}
int SQLCALL sqlite3_bind_blob(SqlStatement *s,int i,const void *p,int n,SqlRelease d){
    return sql_bind(s,i,SqlBindBlob,(unsigned)n,p,0,n<0,d);
}
int SQLCALL sqlite3_bind_blob64(SqlStatement *s,int i,const void *p,uint64_t n,SqlRelease d){
    return sql_bind(s,i,SqlBindBlob,n,p,0,0,d);
}
int SQLCALL sqlite3_bind_text(SqlStatement *s,int i,const char *p,int n,SqlRelease d){
    return sql_bind(s,i,SqlBindText,(unsigned)n,p,SqlEncodingUtf8,n<0,d);
}
int SQLCALL sqlite3_bind_text16(SqlStatement *s,int i,const void *p,int n,SqlRelease d){
    return sql_bind(s,i,SqlBindText,(unsigned)n,p,SqlEncodingUtf16Le,n<0,d);
}
int SQLCALL sqlite3_bind_text64(SqlStatement *s,int i,const char *p,uint64_t n,SqlRelease d,unsigned char enc){
    return sql_bind(s,i,SqlBindText,n,p,enc,0,d);
}
int SQLCALL sqlite3_clear_bindings(SqlStatement *s){
    if(!s)return 21;
    sqlite3_mutex_enter(s->db->mutex);
    SqlDbRequest q={.op=SqlClearBindings,.db=(uintptr_t)s->db,.stmt=(uintptr_t)s};
    int rc=sql_db_call(&q);
    if(!rc)sql_drop_bindings(s);
    sqlite3_mutex_leave(s->db->mutex);
    return rc;
}
int SQLCALL sqlite3_transfer_bindings(SqlStatement *from,SqlStatement *to){
    if(!from || !to || from->db!=to->db)return 21;
    sqlite3_mutex_enter(from->db->mutex);
    SqlDbRequest q={.op=SqlTransferBindings,.db=(uintptr_t)from->db,.stmt=(uintptr_t)from,.extra=(uintptr_t)to};
    int rc=sql_db_call(&q);
    if(!rc){
        sql_drop_bindings(to);sqlite3_free(to->bindings);
        if(to==from)to->bindings=NULL;
        else{to->bindings=from->bindings;from->bindings=NULL;}
    }
    sqlite3_mutex_leave(from->db->mutex);
    return rc;
}
typedef int (SQLCALL *SqlRowCallback)(void *,int,char **,char **);
int SQLCALL sqlite3_exec(SqlConnection *db,const char *sql,SqlRowCallback callback,void *arg,char **error){
    if(error)*error=NULL;
    if(!db)return 21;
    sqlite3_mutex_enter(db->mutex);
    SqlDbRequest q={.op=SqlExec,.db=(uintptr_t)db,.input=(uintptr_t)sql,
                    .extra=(uintptr_t)callback,.value=(uintptr_t)arg};
    int rc=sql_db_call(&q);
    if(rc && error){
        *error=sqlite3_mprintf("%s",sqlite3_errmsg(db));
        if(!*error)rc=7;
    }
    sqlite3_mutex_leave(db->mutex);
    return rc;
}
