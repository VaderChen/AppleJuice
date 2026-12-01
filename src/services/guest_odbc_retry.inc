/* 錯誤只屬於同一安全主體、實際驅動、連線方式與認證摘要。驅動自行評分允許重用實體連線，
   但不能把一個使用者或資料來源的錯誤轉給同群組中的其他要求。 */
static BOOL same_failure_scope(const PoolEntry *a,const PoolEntry *b){
    if(a->binding!=b->binding || a->wide!=b->wide || a->string_method!=b->string_method ||
       !EqualSid((PSID)a->sid,(PSID)b->sid))return FALSE;
    for(unsigned i=0;i<sizeof(a->identity);++i)if(a->identity[i]!=b->identity[i])return FALSE;
    return TRUE;
}
static PoolEntry *remove_failures_locked(const PoolEntry *key){
    PoolEntry *removed=NULL,**link=&idle_connections;
    while(*link){
        PoolEntry *p=*link;
        if(p->failed && same_failure_scope(p,key)){
            *link=p->next;p->next=removed;removed=p;
        }else link=&p->next;
    }
    return removed;
}
static BOOL pool_retry_failure(const PoolEntry *key,const DmError **error,DriverDiagnostics *diagnostics){
    BOOL found=FALSE;
    AcquireSRWLockShared(&handles_lock);
    for(const PoolEntry *p=idle_connections;p;p=p->next){
        if(!p->failed || p->expires<=GetTickCount64() || !same_failure_scope(p,key))continue;
        *error=copy_diagnostics(diagnostics,&p->failure)?p->failure_error:&no_memory;
        found=TRUE;break;
    }
    ReleaseSRWLockShared(&handles_lock);
    return found;
}
static void finish_pool_attempt(DmHandle *d,SQLRETURN rc,const DmError *error,const DriverDiagnostics *diagnostics){
    PoolEntry *p=d->pool_entry;
    if(!p)return;
    if(SQL_SUCCEEDED(rc)){
        AcquireSRWLockExclusive(&handles_lock);
        PoolEntry *stale=remove_failures_locked(p);
        ReleaseSRWLockExclusive(&handles_lock);
        close_pool_list(stale);return;
    }
    if(rc!=SQL_ERROR || !p->retry_after_dead || !p->driver_failed)return;
    const DWORD seconds=aj_ODBCGetTryWaitValue();
    if(!seconds || !copy_diagnostics(&p->failure,diagnostics))return;
    p->failed=TRUE;p->failure_error=error;p->raw=NULL;
    p->failed_at=GetTickCount64();p->expires=p->failed_at+(ULONGLONG)seconds*1000;
    AcquireSRWLockExclusive(&handles_lock);
    PoolEntry *stale=remove_failures_locked(p);
    ++p->binding->users;
    p->next=idle_connections;idle_connections=p;d->pool_entry=NULL;
    notify_pool_worker();
    ReleaseSRWLockExclusive(&handles_lock);
    close_pool_list(stale);
}
