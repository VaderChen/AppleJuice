/* 列值在 step / reset 前借用陳述式的儲存空間。複製值有自己的鎖及配置，
   可在原陳述式及連線釋放後繼續使用。 */
struct SqlValue {
    SqlValueRef ref;
    struct SqlMutex *gate;
    SqlValue *next;
    SqlCache *strings;
};

static void sql_drop_row_values(SqlStatement *s){
    while(s->values){
        SqlValue *v=s->values;
        s->values=v->next;
        sql_cache_free(v->strings);
        sqlite3_free(v);
    }
}

static int sql_value_call(SqlValue *v,unsigned kind,const char *tag,uint64_t *result){
    if(!v)return 21;
    SqlDbRequest q={.op=SqlValueCall,.flags=kind,.db=v->ref.db,.input=(uintptr_t)&v->ref,
                    .extra=(uintptr_t)tag,.value=*result};
    sqlite3_mutex_enter(v->gate);
    int rc=sql_db_call(&q);
    sqlite3_mutex_leave(v->gate);
    if(!rc)*result=q.value;
    return rc;
}
SqlValue *SQLCALL sqlite3_column_value(SqlStatement *s,int column){
    if(!s)return NULL;
    sqlite3_mutex_enter(s->db->mutex);
    SqlValue *v=s->values;
    while(v && v->ref.column!=column)v=v->next;
    if(!v){
        v=sqlite3_malloc(sizeof(*v));
        if(v){
            *v=(SqlValue){.ref={(uintptr_t)s->db,(uintptr_t)s,0,column,0},.gate=s->db->mutex};
            uint64_t result=0;
            if(sql_value_call(v,SqlValueProbe,NULL,&result)){sqlite3_free(v);v=NULL;}
            else{v->next=s->values;s->values=v;}
        }else sqlite3_set_errmsg(s->db,7,NULL);
    }
    sqlite3_mutex_leave(s->db->mutex);
    return v;
}
SqlValue *SQLCALL sqlite3_value_dup(SqlValue *source){
    if(!source)return NULL;
    SqlValue *v=sqlite3_malloc(sizeof(*v));
    if(!v)return NULL;
    *v=(SqlValue){.ref={.key=(uintptr_t)v},.gate=sqlite3_mutex_alloc(1)};
    uint64_t key=v->ref.key;
    if(!v->gate || sql_value_call(source,SqlValueDuplicate,NULL,&key)){
        sqlite3_mutex_free(v->gate);sqlite3_free(v);return NULL;
    }
    return v;
}
void SQLCALL sqlite3_value_free(SqlValue *v){
    if(!v || !v->ref.key)return;
    uint64_t unused=0;
    sql_value_call(v,SqlValueFree,NULL,&unused);
    sql_cache_free(v->strings);
    sqlite3_mutex_free(v->gate);
    sqlite3_free(v);
}
static uint64_t sql_value_number(SqlValue *v,unsigned kind,const char *tag,uint64_t fallback){
    uint64_t value=0;
    return sql_value_call(v,kind,tag,&value)?fallback:value;
}
int SQLCALL sqlite3_value_type(SqlValue *v){return (int)sql_value_number(v,SqlValueType,NULL,5);}
int SQLCALL sqlite3_value_numeric_type(SqlValue *v){return (int)sql_value_number(v,SqlValueNumericType,NULL,5);}
int SQLCALL sqlite3_value_int(SqlValue *v){return (int)sql_value_number(v,SqlValueInt,NULL,0);}
int64_t SQLCALL sqlite3_value_int64(SqlValue *v){return (int64_t)sql_value_number(v,SqlValueInt64,NULL,0);}
double SQLCALL sqlite3_value_double(SqlValue *v){
    union {uint64_t bits;double number;} data={.bits=sql_value_number(v,SqlValueDouble,NULL,0)};
    return data.number;
}
int SQLCALL sqlite3_value_bytes(SqlValue *v){return (int)sql_value_number(v,SqlValueBytes,NULL,0);}
int SQLCALL sqlite3_value_bytes16(SqlValue *v){return (int)sql_value_number(v,SqlValueBytes16,NULL,0);}
int SQLCALL sqlite3_value_encoding(SqlValue *v){return (int)sql_value_number(v,SqlValueEncoding,NULL,0);}
unsigned SQLCALL sqlite3_value_subtype(SqlValue *v){return (unsigned)sql_value_number(v,SqlValueSubtype,NULL,0);}
int SQLCALL sqlite3_value_frombind(SqlValue *v){return (int)sql_value_number(v,SqlValueFrombind,NULL,0);}
int SQLCALL sqlite3_value_nochange(SqlValue *v){return (int)sql_value_number(v,SqlValueNochange,NULL,0);}
void *SQLCALL sqlite3_value_pointer(SqlValue *v,const char *type){
    return type?(void *)(uintptr_t)sql_value_number(v,SqlValuePointer,type,0):NULL;
}
static const void *sql_value_string(SqlValue *v,unsigned kind){
    if(!v)return NULL;
    SqlDbRequest q={.op=SqlValueCall,.flags=kind,.db=v->ref.db,.input=(uintptr_t)&v->ref};
    sqlite3_mutex_enter(v->gate);
    const char *text=sql_cached(&v->strings,&q,FALSE);
    sqlite3_mutex_leave(v->gate);
    return text;
}
const void *SQLCALL sqlite3_value_blob(SqlValue *v){return sql_value_string(v,SqlValueBlob);}
const unsigned char *SQLCALL sqlite3_value_text(SqlValue *v){return sql_value_string(v,SqlValueText);}
const void *SQLCALL sqlite3_value_text16(SqlValue *v){return sql_value_string(v,SqlValueText16);}
const void *SQLCALL sqlite3_value_text16le(SqlValue *v){return sql_value_string(v,SqlValueText16Le);}
const void *SQLCALL sqlite3_value_text16be(SqlValue *v){return sql_value_string(v,SqlValueText16Be);}
int SQLCALL sqlite3_bind_value(SqlStatement *s,int i,SqlValue *v){
    if(!v)return 21;
    return sql_bind(s,i,SqlBindValue,0,&v->ref,0,0,NULL);
}
int SQLCALL sqlite3_bind_pointer(SqlStatement *s,int i,void *p,const char *tag,SqlRelease drop){
    return sql_bind(s,i,SqlBindPointer,(uintptr_t)tag,p,0,0,drop);
}
