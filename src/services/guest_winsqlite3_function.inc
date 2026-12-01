#include "sqlite_function_call.h"

typedef struct {
    SqlConnection *db;
    void *user;
    uint64_t token;
} SqlContext;
typedef void (SQLCALL *SqlFunction)(SqlContext *,int,SqlValue **);
typedef void (SQLCALL *SqlFinal)(SqlContext *);

static int sql_register_function(SqlConnection *db,const void *name,int n,int flags,unsigned kind,SqlFunctionDef def){
    int rc=21;
    SqlDbRequest q={.op=SqlRegisterFunction,.flags=(unsigned)flags,.db=(uintptr_t)db,
                    .input=(uintptr_t)name,.extra=(uintptr_t)&def,.index=n,.length=(int)kind};
    def.free_guest=(uintptr_t)sqlite3_free;
    if(db){
        sqlite3_mutex_enter(db->mutex);
        rc=sql_db_call(&q);
        sqlite3_mutex_leave(db->mutex);
    }
    if(def.destroy && !q.present)((SqlRelease)(uintptr_t)def.destroy)((void *)(uintptr_t)def.user);
    return rc;
}
int SQLCALL sqlite3_create_function_v2(SqlConnection *db,const char *name,int n,int flags,void *user,
        SqlFunction scalar,SqlFunction step,SqlFinal final,SqlRelease destroy){
    SqlFunctionDef def={.user=(uintptr_t)user,.scalar=(uintptr_t)scalar,.step=(uintptr_t)step,
                        .final=(uintptr_t)final,.destroy=(uintptr_t)destroy};
    return sql_register_function(db,name,n,flags,SqlRegisterUtf8,def);
}
int SQLCALL sqlite3_create_function(SqlConnection *db,const char *name,int n,int flags,void *user,
        SqlFunction scalar,SqlFunction step,SqlFinal final){
    return sqlite3_create_function_v2(db,name,n,flags,user,scalar,step,final,NULL);
}
int SQLCALL sqlite3_create_function16(SqlConnection *db,const void *name,int n,int flags,void *user,
        SqlFunction scalar,SqlFunction step,SqlFinal final){
    SqlFunctionDef def={.user=(uintptr_t)user,.scalar=(uintptr_t)scalar,.step=(uintptr_t)step,.final=(uintptr_t)final};
    return sql_register_function(db,name,n,flags,SqlRegisterUtf16,def);
}
int SQLCALL sqlite3_create_window_function(SqlConnection *db,const char *name,int n,int flags,void *user,
        SqlFunction step,SqlFinal final,SqlFinal value,SqlFunction inverse,SqlRelease destroy){
    SqlFunctionDef def={.user=(uintptr_t)user,.step=(uintptr_t)step,.final=(uintptr_t)final,
                        .value=(uintptr_t)value,.inverse=(uintptr_t)inverse,.destroy=(uintptr_t)destroy};
    return sql_register_function(db,name,n,flags,SqlRegisterWindow,def);
}
int SQLCALL sqlite3_overload_function(SqlConnection *db,const char *name,int n){
    return sql_register_function(db,name,n,0,SqlOverload,(SqlFunctionDef){0});
}
void *SQLCALL sqlite3_user_data(SqlContext *c){return c?c->user:NULL;}
SqlConnection *SQLCALL sqlite3_context_db_handle(SqlContext *c){return c?c->db:NULL;}
static int sql_context_call(SqlContext *c,unsigned kind,SqlDbRequest *q){
    if(!c)return 21;
    q->op=SqlFunctionContext;q->flags=kind;q->db=(uintptr_t)c->db;q->stmt=c->token;
    return sql_db_call(q);
}
static int sql_result_number(SqlContext *c,unsigned kind,uint64_t value){
    SqlDbRequest q={.value=value};
    return sql_context_call(c,kind,&q);
}
void SQLCALL sqlite3_result_null(SqlContext *c){sql_result_number(c,SqlResultNull,0);}
void SQLCALL sqlite3_result_int(SqlContext *c,int n){sql_result_number(c,SqlResultInt,(uint64_t)(int64_t)n);}
void SQLCALL sqlite3_result_int64(SqlContext *c,int64_t n){sql_result_number(c,SqlResultInt64,(uint64_t)n);}
void SQLCALL sqlite3_result_double(SqlContext *c,double d){
    union {double d;uint64_t u;} v={.d=d};sql_result_number(c,SqlResultDouble,v.u);
}
void SQLCALL sqlite3_result_zeroblob(SqlContext *c,int n){sql_result_number(c,SqlResultZero,(uint64_t)(int64_t)n);}
int SQLCALL sqlite3_result_zeroblob64(SqlContext *c,uint64_t n){return sql_result_number(c,SqlResultZero64,n);}
void SQLCALL sqlite3_result_subtype(SqlContext *c,unsigned type){sql_result_number(c,SqlResultSubtype,type);}
void SQLCALL sqlite3_result_error_code(SqlContext *c,int code){sql_result_number(c,SqlResultErrorCode,(uint64_t)(int64_t)code);}
void SQLCALL sqlite3_result_error_nomem(SqlContext *c){sql_result_number(c,SqlResultNoMem,0);}
void SQLCALL sqlite3_result_error_toobig(SqlContext *c){sql_result_number(c,SqlResultTooBig,0);}
static void sql_result_data(SqlContext *c,unsigned kind,const void *data,uint64_t size,int terminated,
                            unsigned encoding,SqlRelease destroy){
    const BOOL owned=destroy && (uintptr_t)destroy!=UINTPTR_MAX;
    SqlDbRequest q={.input=(uintptr_t)data,.extra=owned?(uintptr_t)destroy:0,
                    .value=size,.index=(int)encoding,.length=terminated?-1:0};
    sql_context_call(c,kind,&q);
    if(data && owned && !q.present)destroy((void *)data);
}
void SQLCALL sqlite3_result_blob(SqlContext *c,const void *v,int n,SqlRelease d){
    sql_result_data(c,SqlResultBlob,v,(unsigned)n,n<0,0,d);
}
void SQLCALL sqlite3_result_blob64(SqlContext *c,const void *v,uint64_t n,SqlRelease d){
    sql_result_data(c,SqlResultBlob,v,n,0,0,d);
}
void SQLCALL sqlite3_result_text(SqlContext *c,const char *v,int n,SqlRelease d){
    sql_result_data(c,SqlResultText,v,(unsigned)n,n<0,SqlEncodingUtf8,d);
}
void SQLCALL sqlite3_result_text16le(SqlContext *c,const void *v,int n,SqlRelease d){
    sql_result_data(c,SqlResultText,v,(unsigned)n,n<0,SqlEncodingUtf16Le,d);
}
void SQLCALL sqlite3_result_text16be(SqlContext *c,const void *v,int n,SqlRelease d){
    sql_result_data(c,SqlResultText,v,(unsigned)n,n<0,SqlEncodingUtf16Be,d);
}
void SQLCALL sqlite3_result_text16(SqlContext *c,const void *v,int n,SqlRelease d){sqlite3_result_text16le(c,v,n,d);}
void SQLCALL sqlite3_result_text64(SqlContext *c,const char *v,uint64_t n,SqlRelease d,unsigned char enc){
    sql_result_data(c,SqlResultText,v,n,0,enc,d);
}
void SQLCALL sqlite3_result_error(SqlContext *c,const char *s,int n){
    sql_result_data(c,SqlResultError,s,(unsigned)n,n<0,SqlEncodingUtf8,NULL);
}
void SQLCALL sqlite3_result_error16(SqlContext *c,const void *s,int n){
    sql_result_data(c,SqlResultError16,s,(unsigned)n,n<0,SqlEncodingUtf16Le,NULL);
}
void SQLCALL sqlite3_result_value(SqlContext *c,SqlValue *v){
    if(v){
        sqlite3_mutex_enter(v->gate);
        SqlDbRequest q={.input=(uintptr_t)&v->ref};
        sql_context_call(c,SqlResultValue,&q);
        sqlite3_mutex_leave(v->gate);
    }else sqlite3_result_null(c);
}
void SQLCALL sqlite3_result_pointer(SqlContext *c,void *p,const char *tag,SqlRelease d){
    SqlDbRequest q={.input=(uintptr_t)p,.extra=(uintptr_t)d,.value=(uintptr_t)tag};
    sql_context_call(c,SqlResultPointer,&q);
    if(d && !q.present)d(p);
}
int SQLCALL sqlite3_aggregate_count(SqlContext *c){
    SqlDbRequest q={0};
    return sql_context_call(c,SqlAggregateCount,&q)?0:(int)q.value;
}
void *SQLCALL sqlite3_aggregate_context(SqlContext *c,int n){
    SqlDbRequest q={.index=n};
    if(sql_context_call(c,SqlAggregateMemory,&q) || !q.present)return NULL;
    if(q.value || n<=0)return (void *)(uintptr_t)q.value;
    unsigned char *block=sqlite3_malloc(n);
    if(!block){sqlite3_result_error_nomem(c);return NULL;}
    for(int i=0;i<n;++i)block[i]=0;
    q.value=(uintptr_t)block;
    if(sql_context_call(c,SqlAggregatePublish,&q)){sqlite3_free(block);return NULL;}
    if(q.value!=(uintptr_t)block)sqlite3_free(block);
    return (void *)(uintptr_t)q.value;
}
void *SQLCALL sqlite3_get_auxdata(SqlContext *c,int i){
    SqlDbRequest q={.index=i};
    return sql_context_call(c,SqlGetAux,&q)?NULL:(void *)(uintptr_t)q.value;
}
void SQLCALL sqlite3_set_auxdata(SqlContext *c,int i,void *p,SqlRelease d){
    SqlDbRequest q={.index=i,.input=(uintptr_t)p,.extra=(uintptr_t)d};
    sql_context_call(c,SqlSetAux,&q);
    if(d && !q.present)d(p);
}

static SqlValue *sql_allocate_arguments(const SqlHookFrame *frame,int n,SqlValue ***argv){
    *argv=NULL;
    if(!n)return NULL;
    SqlValue *values=sqlite3_malloc64((uint64_t)n*(sizeof(*values)+sizeof(SqlValue *)));
    if(!values)return NULL;
    SqlConnection *db=(SqlConnection *)(uintptr_t)frame->database;
    *argv=(SqlValue **)(values+n);
    for(int i=0;i<n;++i){
        values[i]=(SqlValue){.ref={.db=frame->database,.stmt=(uint64_t)frame->value,.column=i,.reserved=SqlValueArgument},
                             .gate=db->mutex};
        (*argv)[i]=values+i;
    }
    return values;
}
static void sql_free_arguments(SqlValue *values,int n){
    for(int i=0;i<n;++i)sql_cache_free(values[i].strings);
    sqlite3_free(values);
}
static int sql_invoke_function(const SqlHookFrame *frame){
    SqlContext c={(SqlConnection *)(uintptr_t)frame->database,(void *)(uintptr_t)frame->context,(uint64_t)frame->value};
    if(frame->kind==SqlUdfFinal || frame->kind==SqlUdfValue){
        ((SqlFinal)(uintptr_t)frame->function)(&c);return 0;
    }
    const int n=frame->event;
    if(n<0 || n>32767)return 1;
    SqlValue **argv;
    SqlValue *values=sql_allocate_arguments(frame,n,&argv);
    if(n && !values){sqlite3_result_error_nomem(&c);return 0;}
    ((SqlFunction)(uintptr_t)frame->function)(&c,n,argv);
    sql_free_arguments(values,n);
    return 0;
}
