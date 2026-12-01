/* 環境交易對每個 ODBC 3 驅動呼叫一次，ODBC 2 驅動則逐一使用實際連線。 */
typedef struct {
    DmHandle *dbc;
    SQLRETURN rc;
    const DmError *error;
    DriverDiagnostics diagnostics;
} TransactionMember;
struct DmTransaction {
    DmHandle *owner;
    SQLSMALLINT completion;
    BOOL running;
    SIZE_T count,position;
    SQLRETURN result;
    const DmError *error;
    DriverDiagnostics diagnostics;
    TransactionMember members[];
};
static const DmError invalid_transaction={L"HY012",L"S1012",L"[AppleJuice][ODBC Driver Manager] Invalid transaction operation code"};
static void release_transaction(struct DmTransaction *t){
    if(!t)return;
    for(SIZE_T i=0;i<t->count;++i)clear_driver_diagnostics(&t->members[i].diagnostics);
    clear_driver_diagnostics(&t->diagnostics);release(t);
}
static BOOL copy_diagnostics(DriverDiagnostics *dest,const DriverDiagnostics *src){
    for(unsigned i=0;i<(unsigned)src->count && dest->count<INT16_MAX;++i){
        DriverRecord *rows=resize_items(dest->rows,(SIZE_T)dest->count+1,sizeof(*rows));
        if(!rows)return FALSE;
        dest->rows=rows;DriverRecord record=src->rows[i];record.message=duplicate(record.message);
        if(!record.message)return FALSE;
        rows[dest->count++]=record;
    }
    return TRUE;
}
static BOOL connection_in_transaction_scope(DmHandle *owner,DmHandle *h){
    return h->type==SQL_HANDLE_DBC && h->connected && (h==owner || h->parent==owner);
}
static SQLRETURN begin_transaction(SQLSMALLINT type,SQLHANDLE id,SQLSMALLINT op,struct DmTransaction **out){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *h=find_handle(type,id);SQLRETURN rc=SQL_INVALID_HANDLE;
    if(!h)goto done;
    const DmError *error=NULL;
    if(type!=SQL_HANDLE_ENV && type!=SQL_HANDLE_DBC)error=&invalid_option;
    else if(!h->version)error=&sequence;
    else if((type==SQL_HANDLE_ENV?h:h->parent)->pool_mode!=SQL_CP_OFF)error=&invalid_option;
    else if(op!=SQL_COMMIT && op!=SQL_ROLLBACK)error=&invalid_transaction;
    else if(h->transaction){
        struct DmTransaction *t=h->transaction;
        if(t->running || t->completion!=op)error=&sequence;
        else{t->running=TRUE;*out=t;rc=SQL_SUCCESS;goto done;}
    }else if(h->busy || h->connecting || h->browse_open || (h->parent && h->parent->busy))error=&sequence;
    else if(type==SQL_HANDLE_DBC && !h->connected)error=&not_connected;
    SIZE_T count=0;
    for(DmHandle *p=handles;!error && p;p=p->next){
        if(connection_in_transaction_scope(h,p)){
            if(p->busy || p->connecting || p->active_calls)error=&sequence;
            ++count;
        }else if(type==SQL_HANDLE_ENV && p->type==SQL_HANDLE_DBC && p->parent==h && (p->busy || p->connecting || p->browse_open))error=&sequence;
        else if(p->type==SQL_HANDLE_STMT && connection_in_transaction_scope(h,p->parent) &&
                (p->need_data || p->async_op))error=&sequence;
    }
    if(!error && count>(SIZE_MAX-sizeof(struct DmTransaction))/sizeof(TransactionMember))error=&no_memory;
    struct DmTransaction *t=error?NULL:allocate(sizeof(*t)+count*sizeof(TransactionMember));
    if(!t && !error)error=&no_memory;
    if(error){rc=recorded(h,SQL_ERROR,error,0);goto done;}
    t->owner=h;t->completion=op;t->running=TRUE;t->result=SQL_SUCCESS;
    for(DmHandle *p=handles;p;p=p->next)if(connection_in_transaction_scope(h,p)){
        t->members[t->count++].dbc=p;p->busy=TRUE;
    }
    h->transaction=t;h->busy=TRUE;*out=t;rc=SQL_SUCCESS;
done:
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
static BOOL no_transactions(DmHandle *d){
    DriverBinding *b=d->binding;
    if(GetProcAddress(b->library,b->modern?"SQLEndTran":"SQLTransact"))return FALSE;
    BOOL wide=FALSE;
    __typeof__(&SQLGetInfo) get=(__typeof__(&SQLGetInfo))(uintptr_t)text_proc(b->library,&wide,"SQLGetInfo","SQLGetInfoA","SQLGetInfoW");
    SQLUSMALLINT value=SQL_TC_ALL;
    return get && SQL_SUCCEEDED(get(d->raw,SQL_TXN_CAPABLE,&value,sizeof(value),NULL)) && value==SQL_TC_NONE;
}
static SQLRETURN driver_transaction(DmHandle *d,BOOL group,SQLSMALLINT op,const DmError **error){
    DriverBinding *b=d->binding;
    if(b->modern){
        __typeof__(&SQLEndTran) end=DM_PROC(b->library,"SQLEndTran",__typeof__(&SQLEndTran));
        if(end)return end(group?SQL_HANDLE_ENV:SQL_HANDLE_DBC,group?b->env:d->raw,op);
    }else{
        __typeof__(&SQLTransact) end=DM_PROC(b->library,"SQLTransact",__typeof__(&SQLTransact));
        if(end)return end(SQL_NULL_HENV,d->raw,(SQLUSMALLINT)op);
    }
    /* 永遠自動提交的資料來源無須傳送交易；由驅動實際回報交易能力。 */
    if(no_transactions(d))return SQL_SUCCESS;
    *error=&no_function;return SQL_ERROR;
}
static BOOL pending_driver_group(const struct DmTransaction *t,SIZE_T index){
    DriverBinding *b=t->members[index].dbc->binding;
    if(!b->modern || t->owner->type!=SQL_HANDLE_ENV)return FALSE;
    for(SIZE_T i=0;i<index;++i)if(t->members[i].dbc->binding==b)return TRUE;
    return FALSE;
}
static void save_transaction_result(struct DmTransaction *t,SIZE_T index,SQLRETURN rc,const DmError *error,BOOL group){
    DmHandle *d=t->members[index].dbc;DriverBinding *b=d->binding;
    if(rc==SQL_ERROR || (rc==SQL_SUCCESS_WITH_INFO && t->result==SQL_SUCCESS))t->result=rc;
    if(!warning_or_error(rc))return;
    BOOL have_group=FALSE;
    if(group && !error){
        SQLSMALLINT before=t->diagnostics.count;
        collect_driver_diagnostics(b,SQL_HANDLE_ENV,b->env,NULL,&t->diagnostics);
        have_group=t->diagnostics.count>before;
    }
    BOOL individual=FALSE;
    for(SIZE_T i=index;i<t->count;++i){
        TransactionMember *m=&t->members[i];
        if(m->dbc->binding!=b || (!group && i!=index))continue;
        if(!error)collect_driver_diagnostics(b,SQL_HANDLE_DBC,m->dbc->raw,NULL,&m->diagnostics);
        if(m->diagnostics.count){
            individual=TRUE;m->rc=rc;
            if(!have_group && t->owner->type==SQL_HANDLE_ENV && !copy_diagnostics(&t->diagnostics,&m->diagnostics))
                t->error=&no_memory;
        }else if(!group || error){
            m->rc=rc;m->error=error?error:rc==SQL_ERROR?&driver_error:NULL;
        }
    }
    if(!t->error && (error || (!have_group && !individual && rc==SQL_ERROR)))t->error=error?error:&driver_error;
}
static SQLRETURN end_transaction(SQLSMALLINT type,SQLHANDLE id,SQLSMALLINT op){
    struct DmTransaction *t=NULL;SQLRETURN rc=begin_transaction(type,id,op,&t);
    if(rc!=SQL_SUCCESS)return rc;
    while(t->position<t->count){
        SIZE_T index=t->position;
        if(pending_driver_group(t,index)){++t->position;continue;}
        DmHandle *d=t->members[index].dbc;
        BOOL group=type==SQL_HANDLE_ENV && d->binding->modern;
        const DmError *error=NULL;
        rc=driver_transaction(d,group,op,&error);
        if(rc==SQL_STILL_EXECUTING){
            AcquireSRWLockExclusive(&handles_lock);recorded(t->owner,rc,NULL,0);t->running=FALSE;
            ReleaseSRWLockExclusive(&handles_lock);return rc;
        }
        if(rc!=SQL_SUCCESS && !warning_or_error(rc)){rc=SQL_ERROR;error=&driver_error;}
        save_transaction_result(t,index,rc,error,group);++t->position;
        if(SQL_SUCCEEDED(rc)){
            if(group){
                for(SIZE_T i=index;i<t->count;++i)if(t->members[i].dbc->binding==d->binding)
                    complete_cursor_transaction(t->members[i].dbc,op);
            }else complete_cursor_transaction(d,op);
        }
    }
    AcquireSRWLockExclusive(&handles_lock);
    for(SIZE_T i=0;i<t->count;++i){
        TransactionMember *m=&t->members[i];
        recorded(m->dbc,m->rc,m->error,0);m->dbc->driver_diagnostics=m->diagnostics;
        m->diagnostics=(DriverDiagnostics){0};m->dbc->busy=FALSE;
    }
    rc=t->result;
    if(type==SQL_HANDLE_ENV){
        recorded(t->owner,rc,t->error,0);t->owner->driver_diagnostics=t->diagnostics;t->diagnostics=(DriverDiagnostics){0};
    }
    t->owner->busy=FALSE;t->owner->transaction=NULL;
    ReleaseSRWLockExclusive(&handles_lock);release_transaction(t);return rc;
}
SQLRETURN SQL_API aj_SQLEndTran(SQLSMALLINT type,SQLHANDLE id,SQLSMALLINT op){return end_transaction(type,id,op);}
SQLRETURN SQL_API aj_SQLTransact(SQLHENV env,SQLHDBC dbc,SQLUSMALLINT op){
    return end_transaction(dbc?SQL_HANDLE_DBC:SQL_HANDLE_ENV,dbc?dbc:env,(SQLSMALLINT)op);
}
