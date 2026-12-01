/* 登錄值 CPTimeout 控制各驅動的實體連線壽命。一個實體 HDBC 只屬於目前呼叫者或待用串列。 */
typedef struct PoolGroup {SQLULEN id;unsigned references;struct PoolGroup *next;} PoolGroup;
typedef struct PoolEntry {
    DriverBinding *binding;
    SQLHDBC raw;
    DWORD timeout;
    ULONGLONG expires;
    BYTE identity[32],sid[SECURITY_MAX_SID_SIZE];
    BOOL wide,string_method;
    WCHAR *completed;
    DriverDiagnostics failure;
    const DmError *failure_error;
    ULONGLONG failed_at;
    BOOL failed,retry_after_dead,driver_failed;
    PoolGroup *group;
    struct PoolEntry *next;
} PoolEntry;
static PoolEntry *idle_connections;
static HANDLE pool_wake;
static const WCHAR pooling_section[]=L"SOFTWARE\\ODBC\\ODBCINST.INI\\ODBC Connection Pooling";
DWORD SQL_API aj_ODBCGetTryWaitValue(void){
    WCHAR text[12];DWORD bytes=sizeof(text),value=0;
    if(RegGetValueW(HKEY_LOCAL_MACHINE,pooling_section,L"Retry Wait",RRF_RT_REG_SZ,NULL,text,&bytes) ||
       bytes<2*sizeof(WCHAR) || bytes%sizeof(WCHAR) || bytes>sizeof(text))return 120;
    const DWORD digits=bytes/sizeof(WCHAR)-1;
    for(DWORD i=0;i<digits;++i){
        if(text[i]<L'0' || text[i]>L'9')return 120;
        const DWORD digit=(DWORD)(text[i]-L'0');
        if(value>(UINT32_MAX-digit)/10)return 120;
        value=value*10+digit;
    }
    return value;
}
BOOL SQL_API aj_ODBCSetTryWaitValue(DWORD seconds){
    WCHAR text[11];unsigned pos=10;text[pos]=0;
    DWORD value=seconds;
    do{text[--pos]=(WCHAR)(L'0'+value%10);value/=10;}while(value);
    if(RegSetKeyValueW(HKEY_LOCAL_MACHINE,pooling_section,L"Retry Wait",REG_SZ,text+pos,(11-pos)*sizeof(WCHAR)))return FALSE;
    AcquireSRWLockExclusive(&handles_lock);
    for(PoolEntry *p=idle_connections;p;p=p->next)
        if(p->failed)p->expires=p->failed_at+(ULONGLONG)seconds*1000;
    if(pool_wake)SetEvent(pool_wake);
    ReleaseSRWLockExclusive(&handles_lock);
    return TRUE;
}
typedef struct {const WCHAR *path;DWORD seconds;BOOL found;} DriverTimeout;
static LSTATUS read_driver_timeout(const WCHAR *name,DriverTimeout *config){
    WCHAR *section=profile_key(L"ODBCINST.INI",name),*path=NULL;
    if(!section)return ERROR_NOT_ENOUGH_MEMORY;
    if(!registry_string(HKEY_LOCAL_MACHINE,section,L"Driver",&path) && equal_name(config->path,path)){
        config->found=TRUE;
        DWORD size=sizeof(config->seconds);
        if(RegGetValueW(HKEY_LOCAL_MACHINE,section,L"CPTimeout",RRF_RT_REG_DWORD,NULL,&config->seconds,&size)){
            config->seconds=0;WCHAR *value=NULL;
            if(!registry_string(HKEY_LOCAL_MACHINE,section,L"CPTimeout",&value)){
                for(const WCHAR *p=value;*p;++p){
                    if(*p<L'0' || *p>L'9' || config->seconds>(UINT32_MAX-(DWORD)(*p-L'0'))/10){config->seconds=0;break;}
                    config->seconds=config->seconds*10+(DWORD)(*p-L'0');
                }
                release(value);
            }
        }
    }
    release(path);release(section);return ERROR_SUCCESS;
}
static LSTATUS find_pooled_driver(const WCHAR *name,DWORD type,const BYTE *value,DWORD size,void *context){
    DriverTimeout *config=context;
    if(!config->found && type==REG_SZ && size%sizeof(WCHAR)==0 && equal_name((const WCHAR*)value,L"Installed"))
        return read_driver_timeout(name,config);
    return ERROR_SUCCESS;
}
static DWORD driver_timeout(const WCHAR *dsn,const WCHAR *path){
    DriverTimeout config={path,0,FALSE};
    const HKEY roots[]={HKEY_CURRENT_USER,HKEY_LOCAL_MACHINE};
    for(unsigned i=0;i<2 && !config.found;++i){
        WCHAR *name=NULL;
        if(!registry_string(roots[i],L"SOFTWARE\\ODBC\\ODBC.INI\\ODBC Data Sources",dsn,&name)){
            read_driver_timeout(name,&config);release(name);break;
        }
    }
    if(!config.found)visit_values(HKEY_LOCAL_MACHINE,L"SOFTWARE\\ODBC\\ODBCINST.INI\\ODBC Drivers",find_pooled_driver,&config);
    return config.seconds;
}
static BOOL pool_identity(PoolEntry *entry,DmHandle *d,BOOL wide,const void *input[3],const SQLSMALLINT lengths[3]){
    HANDLE token=NULL;
    if(!OpenThreadToken(GetCurrentThread(),TOKEN_QUERY,TRUE,&token) &&
       (GetLastError()!=ERROR_NO_TOKEN || !OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)))return FALSE;
    union {TOKEN_USER aligned;BYTE bytes[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE];} user;
    DWORD used=0;
    BOOL ok=GetTokenInformation(token,TokenUser,&user,sizeof(user),&used) &&
            CopySid(sizeof(entry->sid),entry->sid,user.aligned.User.Sid);
    CloseHandle(token);
    if(!ok)return FALSE;
    /* 密碼不存入連線池。各欄位加長度，保留 NULL、空字串及內含零字元的差異。 */
    HCRYPTPROV provider=0;HCRYPTHASH hash=0;
    ok=CryptAcquireContextW(&provider,NULL,NULL,PROV_RSA_AES,CRYPT_VERIFYCONTEXT) &&
       CryptCreateHash(provider,CALG_SHA_256,0,0,&hash);
    for(unsigned i=0;ok && i<3;++i){
        SQLINTEGER units=!input[i]?-1:lengths[i]==SQL_NTS?
            (wide?lstrlenW(input[i]):lstrlenA(input[i])):lengths[i];
        ok=CryptHashData(hash,(const BYTE*)&units,sizeof(units),0);
        if(ok && units>0)ok=CryptHashData(hash,input[i],(DWORD)units*(wide?sizeof(WCHAR):1),0);
    }
    DWORD bytes=sizeof(entry->identity);
    if(ok)ok=hash_connection_settings(d,hash);
    if(ok)ok=CryptGetHashParam(hash,HP_HASHVAL,entry->identity,&bytes,0) && bytes==sizeof(entry->identity);
    if(hash)CryptDestroyHash(hash);
    if(provider)CryptReleaseContext(provider,0);
    entry->wide=wide;return ok;
}
typedef SQLRETURN (SQL_API *CleanupPoolFn)(SQLHENV,SQLULEN);
static void drop_pool_entry(PoolEntry *p){
    if(p->group){
        DriverBinding *b=p->binding;PoolGroup *g=p->group;
        AcquireSRWLockExclusive(&b->rating_lock);
        if(--g->references==0){
            PoolGroup **link=&b->groups;while(*link!=g)link=&(*link)->next;*link=g->next;
            DM_PROC(b->library,"SQLCleanupConnectionPoolID",CleanupPoolFn)(b->env,g->id);release(g);
        }
        ReleaseSRWLockExclusive(&b->rating_lock);
    }
    if(p->completed){SecureZeroMemory(p->completed,wide_length(p->completed)*sizeof(WCHAR));release(p->completed);}
    clear_driver_diagnostics(&p->failure);
    release(p);
}
static void close_idle(PoolEntry *p){
    DriverBinding *b=p->binding;
    if(!p->failed){
        OneHandleFn disconnect=DM_PROC(b->library,"SQLDisconnect",OneHandleFn);
        if(disconnect)disconnect(p->raw);
        driver_free(b,SQL_HANDLE_DBC,p->raw);
    }
    drop_pool_entry(p);release_binding(b);
}
static void close_pool_list(PoolEntry *list){
    while(list){PoolEntry *p=list;list=p->next;close_idle(p);}
}
static BOOL binding_has_environment(const DriverBinding *b){
    for(DmHandle *h=handles;h;h=h->next)if(h->type==SQL_HANDLE_ENV && same_binding_scope(b,h))return TRUE;
    return FALSE;
}
static void purge_idle_connections(void){
    PoolEntry *expired=NULL;
    AcquireSRWLockExclusive(&handles_lock);
    const ULONGLONG now=GetTickCount64();
    PoolEntry **link=&idle_connections;
    BOOL read_wait=FALSE;DWORD seconds=0;
    while(*link){
        PoolEntry *p=*link;
        if(p->failed){
            if(!read_wait){seconds=aj_ODBCGetTryWaitValue();read_wait=TRUE;}
            p->expires=p->failed_at+(ULONGLONG)seconds*1000;
        }
        if(p->expires<=now || !binding_has_environment(p->binding)){
            *link=p->next;p->next=expired;expired=p;
        }else link=&p->next;
    }
    if(expired && pool_wake)SetEvent(pool_wake);
    ReleaseSRWLockExclusive(&handles_lock);
    close_pool_list(expired);
}
/* 工作執行緒阻塞到最近的到期時間。所有連線歸還或回收後結束並放開模組參照。 */
static DWORD WINAPI expire_connections(void *module){
    for(;;){
        purge_idle_connections();
        AcquireSRWLockExclusive(&handles_lock);
        HANDLE wake=pool_wake;
        if(!idle_connections){
            pool_wake=NULL;ReleaseSRWLockExclusive(&handles_lock);
            CloseHandle(wake);FreeLibraryAndExitThread((HMODULE)module,0);
        }
        ULONGLONG deadline=idle_connections->expires;
        for(PoolEntry *p=idle_connections->next;p;p=p->next)if(p->expires<deadline)deadline=p->expires;
        ULONGLONG now=GetTickCount64();
        ULONGLONG wait=deadline>now?deadline-now:0;
        ReleaseSRWLockExclusive(&handles_lock);
        WaitForSingleObject(wake,wait>=INFINITE?INFINITE-1:(DWORD)wait);
    }
}
static void notify_pool_worker(void){
    if(pool_wake){SetEvent(pool_wake);return;}
    HMODULE self=NULL;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,(const WCHAR*)(uintptr_t)expire_connections,&self))return;
    pool_wake=CreateEventW(NULL,FALSE,FALSE,NULL);
    HANDLE thread=pool_wake?CreateThread(NULL,0,expire_connections,self,0,NULL):NULL;
    if(thread)CloseHandle(thread);
    else{
        if(pool_wake)CloseHandle(pool_wake);
        pool_wake=NULL;FreeLibrary(self);
    }
}
#include "guest_odbc_retry.inc"
static BOOL connection_alive(PoolEntry *p){
    HMODULE lib=p->binding->library;BOOL wide=p->wide;
    __typeof__(&SQLGetConnectAttr) get=(__typeof__(&SQLGetConnectAttr))(uintptr_t)
        text_proc(lib,&wide,"SQLGetConnectAttr","SQLGetConnectAttrA","SQLGetConnectAttrW");
    SQLUINTEGER dead=SQL_CD_TRUE;
    if(get)return SQL_SUCCEEDED(get(p->raw,SQL_ATTR_CONNECTION_DEAD,&dead,sizeof(dead),NULL)) && dead==SQL_CD_FALSE;
    __typeof__(&SQLGetConnectOption) old=(__typeof__(&SQLGetConnectOption))(uintptr_t)
        text_proc(lib,&wide,"SQLGetConnectOption","SQLGetConnectOptionA","SQLGetConnectOptionW");
    return old && SQL_SUCCEEDED(old(p->raw,SQL_ATTR_CONNECTION_DEAD,&dead)) && dead==SQL_CD_FALSE;
}
static __typeof__(&SQLSetConnectAttr) pool_setter(HMODULE lib,BOOL wide){
    return (__typeof__(&SQLSetConnectAttr))(uintptr_t)text_proc(lib,&wide,"SQLSetConnectAttr","SQLSetConnectAttrA","SQLSetConnectAttrW");
}
static BOOL return_to_pool(DmHandle *d){
    /* 尚有子資源時由實際 SQLDisconnect 一次清理，並保留其失敗重試契約。 */
    if(d->children)return FALSE;
    PoolEntry *p=d->pool_entry;p->raw=d->raw;
    if(!connection_alive(p))return FALSE;
    __typeof__(&SQLSetConnectAttr) set=pool_setter(d->binding->library,p->wide);
    if(set){
        if(!SQL_SUCCEEDED(set(d->raw,SQL_ATTR_RESET_CONNECTION,(SQLPOINTER)(uintptr_t)SQL_RESET_CONNECTION_YES,0)))return FALSE;
    }else if(d->used_statements)return FALSE;
    p->expires=GetTickCount64()+(ULONGLONG)p->timeout*1000;
    AcquireSRWLockExclusive(&handles_lock);
    PoolEntry *stale=remove_failures_locked(p);
    p->next=idle_connections;idle_connections=p;
    d->pool_entry=NULL;d->binding=NULL;d->raw=NULL;d->used_statements=FALSE;
    notify_pool_worker();
    ReleaseSRWLockExclusive(&handles_lock);
    close_pool_list(stale);
    return TRUE;
}

enum {driver_info_token=6,driver_info_token_attr=118};
typedef SQLRETURN (SQL_API *PoolIdFn)(SQLHANDLE,SQLULEN*);
typedef SQLRETURN (SQL_API *RateFn)(SQLHANDLE,SQLHDBC,BOOL,DWORD_PTR,DWORD*);
typedef SQLRETURN (SQL_API *PoolConnectFn)(SQLHDBC,SQLHANDLE,void*,SQLSMALLINT,SQLSMALLINT*);
typedef SQLRETURN (SQL_API *PoolStringInfoFn)(SQLHANDLE,const void*,SQLSMALLINT);
typedef struct {ConnectFn info;PoolStringInfoFn string_info;PoolConnectFn connect;BOOL wide,string_wide,connect_wide;} PoolSpi;
static PoolSpi pooling_spi(DriverBinding *b,BOOL wide){
    PoolSpi spi={0};
    if(!b->modern)return spi;
    HMODULE lib=b->library;
    if(!GetProcAddress(lib,"SQLRateConnection") || !GetProcAddress(lib,"SQLGetPoolID") ||
       !GetProcAddress(lib,"SQLCleanupConnectionPoolID"))return spi;
    spi.wide=wide;
    spi.info=(ConnectFn)(uintptr_t)text_proc(lib,&spi.wide,"SQLSetConnectInfo","SQLSetConnectInfoA","SQLSetConnectInfoW");
    spi.string_wide=wide;
    spi.string_info=(PoolStringInfoFn)(uintptr_t)text_proc(lib,&spi.string_wide,"SQLSetDriverConnectInfo","SQLSetDriverConnectInfoA","SQLSetDriverConnectInfoW");
    if(!spi.info || !text_proc(lib,&wide,"SQLSetConnectAttrForDbcInfo","SQLSetConnectAttrForDbcInfoA","SQLSetConnectAttrForDbcInfoW") ||
       !spi.string_info || !pool_setter(lib,wide))return (PoolSpi){0};
    spi.connect_wide=spi.wide;
    spi.connect=(PoolConnectFn)(uintptr_t)text_proc(lib,&spi.connect_wide,"SQLPoolConnect","SQLPoolConnectA","SQLPoolConnectW");
    return spi;
}
static BOOL same_request(const PoolEntry *p,const PoolEntry *request){
    if(p->binding!=request->binding || p->group!=request->group || p->wide!=request->wide ||
       p->string_method!=request->string_method || !EqualSid((PSID)p->sid,(PSID)request->sid))return FALSE;
    if(p->group)return TRUE;
    for(unsigned i=0;i<sizeof(p->identity);++i)if(p->identity[i]!=request->identity[i])return FALSE;
    return TRUE;
}
static void keep_candidates(PoolEntry *list){
    if(!list)return;
    AcquireSRWLockExclusive(&handles_lock);
    while(list){PoolEntry *p=list;list=p->next;p->next=idle_connections;idle_connections=p;}
    notify_pool_worker();
    ReleaseSRWLockExclusive(&handles_lock);
}
static PoolEntry *take_candidate(PoolEntry *request,SQLHANDLE token){
    PoolEntry *list=NULL,*keep=NULL,*best=NULL;
    DWORD score=0;
    AcquireSRWLockExclusive(&handles_lock);
    PoolEntry **link=&idle_connections;
    while(*link){
        PoolEntry *p=*link;
        if(p->failed || !same_request(p,request)){link=&p->next;continue;}
        *link=p->next;p->next=list;list=p;
    }
    if(pool_wake)SetEvent(pool_wake);
    ReleaseSRWLockExclusive(&handles_lock);
    DriverBinding *b=request->binding;
    RateFn rate=token?DM_PROC(b->library,"SQLRateConnection",RateFn):NULL;
    while(list){
        PoolEntry *p=list;list=p->next;
        if(p->expires<=GetTickCount64()){close_idle(p);continue;}
        if(!connection_alive(p)){request->retry_after_dead=TRUE;close_idle(p);continue;}
        DWORD rating=100;
        if(rate){
            AcquireSRWLockShared(&b->rating_lock);
            SQLRETURN rc=rate(token,p->raw,FALSE,0,&rating);
            ReleaseSRWLockShared(&b->rating_lock);
            if(rc!=SQL_SUCCESS || rating>100){close_idle(p);continue;}
        }
        if(rating>score){
            if(best){best->next=keep;keep=best;}
            best=p;score=rating;
            if(score>=99)break;
        }else{p->next=keep;keep=p;}
    }
    keep_candidates(keep);keep_candidates(list);
    if(best && score<100){
        __typeof__(&SQLSetConnectAttr) set=pool_setter(b->library,request->wide);
        if(!SQL_SUCCEEDED(set(best->raw,driver_info_token_attr,token,SQL_IS_POINTER))){close_idle(best);best=NULL;}
    }
    return best;
}
static SQLRETURN set_pool_group(PoolEntry *p,SQLHANDLE token,const DmError **error){
    DriverBinding *b=p->binding;SQLULEN id=0;
    AcquireSRWLockExclusive(&b->rating_lock);
    SQLRETURN rc=DM_PROC(b->library,"SQLGetPoolID",PoolIdFn)(token,&id);
    if(SQL_SUCCEEDED(rc)){
        PoolGroup *g=b->groups;
        while(g && g->id!=id)g=g->next;
        if(!g){
            g=allocate(sizeof(*g));
            if(g){g->id=id;g->next=b->groups;b->groups=g;}
            else{
                DM_PROC(b->library,"SQLCleanupConnectionPoolID",CleanupPoolFn)(b->env,id);
                *error=&no_memory;rc=SQL_ERROR;
            }
        }
        if(g){++g->references;p->group=g;}
    }
    ReleaseSRWLockExclusive(&b->rating_lock);return rc;
}
static SQLRETURN start_pool_token(DmHandle *d,PoolEntry *p,PoolSpi spi,const void *inputs[3],const SQLSMALLINT lengths[3],
                                  BOOL fallback,const WCHAR *connection_string,SQLHANDLE *token,const DmError **error,DriverDiagnostics *diags){
    DriverBinding *b=p->binding;SQLRETURN rc=DM_PROC(b->library,"SQLAllocHandle",AllocHandleFn)(driver_info_token,b->env,token);
    BOOL warned=rc==SQL_SUCCESS_WITH_INFO;
    if(warning_or_error(rc))collect_driver_diagnostics(b,SQL_HANDLE_ENV,b->env,NULL,diags);
    if(!SQL_SUCCEEDED(rc))return rc;
    if(!*token){*error=&driver_error;return SQL_ERROR;}
    DriverText arg[3]={{0}};
    if(connection_string)*error=driver_text(TRUE,spi.string_wide,connection_string,SQL_NTS,&arg[0]);
    else for(unsigned i=0;i<3 && !*error;++i){
        if(i==0 && fallback)arg[i]=(DriverText){spi.wide?(void*)L"DEFAULT":(void*)"DEFAULT",SQL_NTS,FALSE};
        else *error=driver_text(p->wide,spi.wide,inputs[i],lengths[i],&arg[i]);
    }
    if(!*error){
        rc=connection_string?spi.string_info(*token,arg[0].data,SQL_NTS):
            spi.info(*token,arg[0].data,(SQLSMALLINT)arg[0].length,arg[1].data,(SQLSMALLINT)arg[1].length,arg[2].data,(SQLSMALLINT)arg[2].length);
        if(warning_or_error(rc))collect_driver_diagnostics(b,driver_info_token,*token,NULL,diags);
        warned|=rc==SQL_SUCCESS_WITH_INFO;
        if(SQL_SUCCEEDED(rc)){
            rc=set_token_attributes(d,*token,diags);
            warned|=rc==SQL_SUCCESS_WITH_INFO;
        }
        if(SQL_SUCCEEDED(rc)){
            rc=set_pool_group(p,*token,error);
            if(!*error && warning_or_error(rc))collect_driver_diagnostics(b,driver_info_token,*token,NULL,diags);
        }
    }else rc=SQL_ERROR;
    for(unsigned i=0;i<3;++i)free_text(&arg[i]);
    return rc==SQL_SUCCESS && warned?SQL_SUCCESS_WITH_INFO:rc;
}
static BOOL connect_from_pool(DmHandle *d,BOOL wide,const void *input[3],const SQLSMALLINT lengths[3],BOOL fallback,
                              const WCHAR *dsn,const WCHAR *path,const WCHAR *driver_name,const WCHAR *connection_string,
                              WCHAR **completed,SQLRETURN *rc,const DmError **error,DriverDiagnostics *diags){
    purge_idle_connections();
    DriverTimeout registered={path,0,FALSE};
    if(driver_name)read_driver_timeout(driver_name,&registered);
    DWORD seconds=registered.found?registered.seconds:driver_timeout(dsn,path);
    if(!seconds || !may_pool_connection(d))return FALSE;
    PoolEntry *p=allocate(sizeof(*p));
    const void *string_args[]={connection_string,NULL,NULL};
    const SQLSMALLINT string_lengths[]={SQL_NTS,0,0};
    if(!p || !pool_identity(p,d,connection_string?TRUE:wide,connection_string?string_args:input,connection_string?string_lengths:lengths)){
        release(p);return FALSE;
    }
    p->wide=wide;p->string_method=connection_string!=NULL;
    DriverBinding *b=d->binding;
    p->binding=b;p->timeout=seconds;d->pool_entry=p;
    if(pool_retry_failure(p,error,diags)){*rc=SQL_ERROR;return TRUE;}
    PoolSpi spi=b->pool_mode==SQL_CP_DRIVER_AWARE?pooling_spi(b,wide):(PoolSpi){0};
    SQLHANDLE token=NULL;BOOL warned=FALSE;
    if(spi.connect){
        *rc=start_pool_token(d,p,spi,input,lengths,fallback,connection_string,&token,error,diags);
        if(!SQL_SUCCEEDED(*rc))goto done;
        warned=*rc==SQL_SUCCESS_WITH_INFO;
    }
    PoolEntry *candidate=take_candidate(p,token);
    if(candidate){
        if(completed){
            BOOL exact=TRUE;for(unsigned i=0;i<sizeof(p->identity);++i)if(p->identity[i]!=candidate->identity[i])exact=FALSE;
            *completed=duplicate(exact && candidate->completed?candidate->completed:connection_string);
            if(!*completed){candidate->next=NULL;keep_candidates(candidate);*error=&no_memory;*rc=SQL_ERROR;goto done;}
        }
        driver_free(b,SQL_HANDLE_DBC,d->raw);
        d->raw=candidate->raw;drop_pool_entry(candidate);release_binding(b);
        d->used_statements=FALSE;
        replay_connection_settings(d,replay_pooled);
        *rc=SQL_SUCCESS;
    }else if(spi.connect){
        *error=ensure_driver_connection(d,wide,diags);
        if(*error){*rc=SQL_ERROR;goto done;}
        void *output=completed?allocate((SIZE_T)INT16_MAX*(spi.connect_wide?sizeof(WCHAR):1)):NULL;
        if(completed && !output){*error=&no_memory;*rc=SQL_ERROR;goto done;}
        SQLSMALLINT actual=0;
        AcquireSRWLockShared(&b->rating_lock);
        *rc=spi.connect(d->raw,token,output,output?INT16_MAX:0,output?&actual:NULL);
        p->driver_failed=*rc==SQL_ERROR;
        ReleaseSRWLockShared(&b->rating_lock);
        if(warning_or_error(*rc)){
            collect_driver_diagnostics(b,driver_info_token,token,NULL,diags);
            if(!diags->count)collect_driver_diagnostics(b,SQL_HANDLE_DBC,d->raw,NULL,diags);
        }
        if(output && SQL_SUCCEEDED(*rc)){
            if(spi.connect_wide)((WCHAR*)output)[INT16_MAX-1]=0;else ((SQLCHAR*)output)[INT16_MAX-1]=0;
            DriverText text={0};
            const DmError *convert=convert_driver_text(spi.connect_wide,TRUE,output,SQL_NTS,INT32_MAX,&text);
            if(!convert)*completed=duplicate(text.data);
            free_text(&text);
            if(!*completed){
                OneHandleFn disconnect=DM_PROC(b->library,"SQLDisconnect",OneHandleFn);
                if(disconnect)disconnect(d->raw);
                *rc=SQL_ERROR;*error=convert?convert:&no_memory;
            }
        }
        if(output){SecureZeroMemory(output,(SIZE_T)INT16_MAX*(spi.connect_wide?sizeof(WCHAR):1));release(output);}
    }else return FALSE;
done:
    if(token)driver_free(b,driver_info_token,token);
    if(*rc==SQL_SUCCESS && warned)*rc=SQL_SUCCESS_WITH_INFO;
    if(*rc==SQL_ERROR && !*error && !diags->count)*error=&driver_error;
    return TRUE;
}
