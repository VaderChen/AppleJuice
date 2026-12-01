/* 只在實際連線時載入客體驅動。進入驅動程式時釋放管理員鎖，保留 HDBC 的操作權。 */
#define DM_PROC(module,name,type) ((type)(uintptr_t)GetProcAddress(module,name))
typedef SQLRETURN (SQL_API *AllocHandleFn)(SQLSMALLINT,SQLHANDLE,SQLHANDLE*);
typedef SQLRETURN (SQL_API *FreeHandleFn)(SQLSMALLINT,SQLHANDLE);
typedef SQLRETURN (SQL_API *AllocEnvFn)(SQLHENV*);
typedef SQLRETURN (SQL_API *AllocConnectFn)(SQLHENV,SQLHDBC*);
typedef SQLRETURN (SQL_API *OneHandleFn)(SQLHANDLE);
typedef SQLRETURN (SQL_API *SetEnvFn)(SQLHENV,SQLINTEGER,SQLPOINTER,SQLINTEGER);
typedef SQLRETURN (SQL_API *ConnectFn)(SQLHDBC,const void*,SQLSMALLINT,const void*,SQLSMALLINT,const void*,SQLSMALLINT);
typedef SQLRETURN (SQL_API *GetRecordFn)(SQLSMALLINT,SQLHANDLE,SQLSMALLINT,void*,SQLINTEGER*,void*,SQLSMALLINT,SQLSMALLINT*);
typedef SQLRETURN (SQL_API *ErrorFn)(SQLHENV,SQLHDBC,SQLHSTMT,void*,SQLINTEGER*,void*,SQLSMALLINT,SQLSMALLINT*);
static const DmError missing_driver={L"IM002",L"IM002",L"[AppleJuice][ODBC Driver Manager] Data source name not found and no default driver specified"};
static const DmError load_failed={L"IM003",L"IM003",L"[AppleJuice][ODBC Driver Manager] Specified driver could not be loaded"};
static const DmError no_function={L"IM001",L"IM001",L"[AppleJuice][ODBC Driver Manager] Driver does not support this function"};
static const DmError env_failed={L"IM004",L"IM004",L"[AppleJuice][ODBC Driver Manager] Driver could not allocate an environment"};
static const DmError dbc_failed={L"IM005",L"IM005",L"[AppleJuice][ODBC Driver Manager] Driver could not allocate a connection"};
static const DmError driver_error={L"HY000",L"S1000",L"[AppleJuice][ODBC Driver Manager] Driver returned an error without diagnostics"};
static const DmError already_connected={L"08002",L"08002",L"[AppleJuice][ODBC Driver Manager] Connection in use"};
static const DmError not_connected={L"08003",L"08003",L"[AppleJuice][ODBC Driver Manager] Connection not open"};
static const DmError long_dsn={L"IM010",L"IM010",L"[AppleJuice][ODBC Driver Manager] Data source name too long"};
static const DmError null_argument={L"HY009",L"S1009",L"[AppleJuice][ODBC Driver Manager] Invalid use of null pointer"};

static const DmError *convert_driver_text(BOOL from_wide,BOOL to_wide,const void *input,SQLINTEGER length,
                                          SQLINTEGER limit,DriverText *out){
    if(length<0 && length!=SQL_NTS)return &bad_length;
    *out=(DriverText){(void*)input,length,FALSE};
    if(!input || from_wide==to_wide)return NULL;
    const int size=length==SQL_NTS?-1:length;
    int count=0;
    if(size)count=to_wide?MultiByteToWideChar(CP_ACP,0,input,size,NULL,0):
        WideCharToMultiByte(CP_ACP,0,input,size,NULL,0,NULL,NULL);
    if(size && !count)return &bad_length;
    if(length!=SQL_NTS && count>limit)return &bad_length;
    if((SIZE_T)count>=SIZE_MAX/(to_wide?sizeof(WCHAR):1))return &no_memory;
    out->data=allocate(((SIZE_T)count+1)*(to_wide?sizeof(WCHAR):1));if(!out->data)return &no_memory;
    out->owned=TRUE;out->length=length==SQL_NTS?SQL_NTS:count;
    if(count){
        int n=to_wide?MultiByteToWideChar(CP_ACP,0,input,size,out->data,count):
            WideCharToMultiByte(CP_ACP,0,input,size,out->data,count,NULL,NULL);
        if(n!=count)return &bad_length;
    }
    return NULL;
}
static const DmError *driver_text(BOOL from_wide,BOOL to_wide,const void *input,SQLSMALLINT length,DriverText *out){
    return convert_driver_text(from_wide,to_wide,input,length,INT16_MAX,out);
}
static BOOL warning_or_error(SQLRETURN r){return r==SQL_ERROR || r==SQL_SUCCESS_WITH_INFO;}

static void collect_driver_diagnostics(DriverBinding *binding,SQLSMALLINT type,SQLHANDLE raw,SQLHDBC parent,DriverDiagnostics *out){
    HMODULE lib=binding->library;
    BOOL wide=TRUE,legacy=FALSE;
    FARPROC fn=GetProcAddress(lib,"SQLGetDiagRecW");
    if(!fn){wide=FALSE;fn=GetProcAddress(lib,"SQLGetDiagRec");if(!fn)fn=GetProcAddress(lib,"SQLGetDiagRecA");}
    if(!fn && type!=SQL_HANDLE_DESC){
        legacy=TRUE;wide=TRUE;fn=GetProcAddress(lib,"SQLErrorW");
        if(!fn){wide=FALSE;fn=GetProcAddress(lib,"SQLError");if(!fn)fn=GetProcAddress(lib,"SQLErrorA");}
    }
    if(!fn)return;
    /* SQLError 讀後即消耗記錄，一次給足 SQLSMALLINT 可表達的完整緩衝區。 */
    void *message=allocate((SIZE_T)INT16_MAX*(wide?sizeof(WCHAR):1));
    if(!message)return;
    for(int index=1;index<=INT16_MAX && out->count<INT16_MAX;++index){
        WCHAR state[6]={0};SQLSMALLINT length=0;SQLINTEGER native=0;SQLRETURN status;
        if(legacy){
            ErrorFn get=(ErrorFn)(uintptr_t)fn;
            status=get(binding->env,type==SQL_HANDLE_DBC?raw:parent,type==SQL_HANDLE_STMT?raw:NULL,state,&native,message,INT16_MAX,&length);
        }else status=((GetRecordFn)(uintptr_t)fn)(type,raw,(SQLSMALLINT)index,state,&native,message,INT16_MAX,&length);
        if(!SQL_SUCCEEDED(status) || length<0)break;
        ((BYTE*)message)[((SIZE_T)INT16_MAX-1)*(wide?2:1)]=0;
        if(wide)((WCHAR*)message)[INT16_MAX-1]=0;
        const int size=wide?(int)wide_length(message)+1:MultiByteToWideChar(CP_ACP,0,message,-1,NULL,0);
        if(size<=0)break;
        DriverRecord record={0};record.native=native;
        record.message=wide?duplicate(message):allocate((SIZE_T)size*sizeof(WCHAR));
        if(!record.message)break;
        if(!wide && !MultiByteToWideChar(CP_ACP,0,message,-1,record.message,size)){release(record.message);break;}
        for(unsigned i=0;i<5;++i)record.state[i]=wide?state[i]:((const BYTE*)state)[i];
        DriverRecord *rows=resize_items(out->rows,(SIZE_T)out->count+1,sizeof(*rows));
        if(!rows){release(record.message);break;}
        out->rows=rows;out->rows[out->count++]=record;
    }
    release(message);
}
static void driver_free(DriverBinding *b,SQLSMALLINT type,SQLHANDLE h){
    if(!h)return;
    if(b->modern)DM_PROC(b->library,"SQLFreeHandle",FreeHandleFn)(type,h);
    else DM_PROC(b->library,type==SQL_HANDLE_ENV?"SQLFreeEnv":"SQLFreeConnect",OneHandleFn)(h);
}
static void discard_binding(DriverBinding *b){
    driver_free(b,SQL_HANDLE_ENV,b->env);FreeLibrary(b->library);release(b);
}
static BOOL same_binding_scope(const DriverBinding *b,const DmHandle *env){
    SQLHENV scope=env->pool_mode==SQL_CP_ONE_PER_DRIVER?NULL:env->id;
    return b->scope==scope && b->version==env->version && b->pool_mode==env->pool_mode && b->pool_match==env->pool_match;
}
static DriverBinding *shared_binding(DmHandle *env,HMODULE library){
    for(DriverBinding *b=bindings;b;b=b->next)if(b->library==library && same_binding_scope(b,env)){++b->users;return b;}
    return NULL;
}
static const DmError *get_binding(DmHandle *env,HMODULE library,DriverBinding **result){
    AcquireSRWLockExclusive(&handles_lock);
    *result=shared_binding(env,library);
    ReleaseSRWLockExclusive(&handles_lock);
    if(*result){FreeLibrary(library);return NULL;}
    DriverBinding *b=allocate(sizeof(*b));
    if(!b){FreeLibrary(library);return &no_memory;}
    b->library=library;b->scope=env->pool_mode==SQL_CP_ONE_PER_DRIVER?NULL:env->id;
    b->version=env->version;b->pool_mode=env->pool_mode;b->pool_match=env->pool_match;
    AllocHandleFn alloc=DM_PROC(library,"SQLAllocHandle",AllocHandleFn);
    SetEnvFn set=DM_PROC(library,"SQLSetEnvAttr",SetEnvFn);
    AllocEnvFn old=DM_PROC(library,"SQLAllocEnv",AllocEnvFn);
    b->modern=alloc && set && GetProcAddress(library,"SQLFreeHandle");
    b->unicode=GetProcAddress(library,"SQLConnectW")!=NULL;
    SQLRETURN rc=SQL_ERROR;
    if(b->modern){
        rc=alloc(SQL_HANDLE_ENV,NULL,&b->env);
        if(SQL_SUCCEEDED(rc) && b->env){
            rc=set(b->env,SQL_ATTR_ODBC_VERSION,(SQLPOINTER)(uintptr_t)env->version,0);
            if(rc==SQL_ERROR && env->version==SQL_OV_ODBC3_80)
                rc=set(b->env,SQL_ATTR_ODBC_VERSION,(SQLPOINTER)(uintptr_t)SQL_OV_ODBC3,0);
        }
    }else if(old && GetProcAddress(library,"SQLFreeEnv") && GetProcAddress(library,"SQLAllocConnect") && GetProcAddress(library,"SQLFreeConnect"))
        rc=old(&b->env);
    if(!SQL_SUCCEEDED(rc) || !b->env){discard_binding(b);return &env_failed;}
    /* 並行載入同一個驅動時，發布單一 HENV。丟棄的 HENV 在解鎖後交還驅動。 */
    AcquireSRWLockExclusive(&handles_lock);
    *result=shared_binding(env,library);
    if(!*result){b->users=1;b->next=bindings;bindings=b;*result=b;b=NULL;}
    ReleaseSRWLockExclusive(&handles_lock);
    if(b)discard_binding(b);
    return NULL;
}
static void release_binding(DriverBinding *b){
    AcquireSRWLockExclusive(&handles_lock);
    if(--b->users){ReleaseSRWLockExclusive(&handles_lock);return;}
    DriverBinding **link=&bindings;while(*link!=b)link=&(*link)->next;*link=b->next;
    ReleaseSRWLockExclusive(&handles_lock);discard_binding(b);
}
static void unbind_connection(DmHandle *h){
    if(!h->binding)return;
    DriverBinding *b=h->binding;
    driver_free(b,SQL_HANDLE_DBC,h->raw);h->raw=NULL;h->binding=NULL;
    release_binding(b);
}
static LSTATUS dsn_library(const WCHAR *dsn,WCHAR **value){
    WCHAR *section=profile_key(L"ODBC.INI",dsn);if(!section)return ERROR_NOT_ENOUGH_MEMORY;
    HKEY roots[]={HKEY_CURRENT_USER,HKEY_LOCAL_MACHINE};
    LSTATUS status=ERROR_FILE_NOT_FOUND;
    for(unsigned i=0;i<2;++i){
        status=registry_string(roots[i],section,L"Driver",value);
        if(status==ERROR_SUCCESS && **value)break;
        if(status==ERROR_SUCCESS){release(*value);*value=NULL;}else if(!absent(status))break;
        WCHAR *driver=NULL;
        status=registry_string(roots[i],L"SOFTWARE\\ODBC\\ODBC.INI\\ODBC Data Sources",dsn,&driver);
        if(!status){
            WCHAR *path=profile_key(L"ODBCINST.INI",driver);release(driver);
            if(!path){status=ERROR_NOT_ENOUGH_MEMORY;break;}
            status=registry_string(HKEY_LOCAL_MACHINE,path,L"Driver",value);release(path);
            // 已選到目前範圍的 DSN，不能換用另一個同名的系統 DSN。
            if(absent(status))status=ERROR_MOD_NOT_FOUND;
            break;
        }
        if(!absent(status))break;
    }
    release(section);return status;
}
SQLRETURN SQL_API aj_SQLAllocConnect(SQLHENV id,SQLHDBC *out){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *env=find_handle(SQL_HANDLE_ENV,id),*dbc=NULL;
    SQLRETURN rc=SQL_INVALID_HANDLE;
    if(env){
        const DmError *error=env->busy || !env->version?&sequence:!out?&null_argument:NULL;
        if(!error){dbc=new_handle(SQL_HANDLE_DBC,env);if(!dbc)error=&no_memory;}
        if(out)*out=dbc?dbc->id:NULL;
        rc=recorded(env,dbc?SQL_SUCCESS:SQL_ERROR,error,0);
    }
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
SQLRETURN SQL_API aj_SQLFreeConnect(SQLHDBC id){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *h=find_handle(SQL_HANDLE_DBC,id);
    if(!h){ReleaseSRWLockExclusive(&handles_lock);return SQL_INVALID_HANDLE;}
    if(h->busy || h->parent->busy || h->connected || h->children || h->connecting || h->browse_open){
        recorded(h,SQL_ERROR,&sequence,0);ReleaseSRWLockExclusive(&handles_lock);return SQL_ERROR;
    }
    h->busy=TRUE;ReleaseSRWLockExclusive(&handles_lock);
    unbind_connection(h);
    AcquireSRWLockExclusive(&handles_lock);unlink_handle(h);ReleaseSRWLockExclusive(&handles_lock);
    dispose(h);return SQL_SUCCESS;
}
static SQLRETURN begin_connection(SQLHDBC id,ConnectMethod op,DmHandle **handle){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *h=find_handle(SQL_HANDLE_DBC,id);SQLRETURN rc=SQL_INVALID_HANDLE;
    if(h){
        BOOL disconnect=op==disconnect_method;
        const DmError *error=NULL;
        if(h->busy || h->parent->busy || h->active_calls || (h->connecting && h->connecting!=op) ||
           (h->browse_open && op!=connect_browse_method && !disconnect))error=&sequence;
        else if(disconnect && !h->connected && !h->browse_open)error=&not_connected;
        else if(!disconnect && h->connected)error=&already_connected;
        if(!error && disconnect){
            for(DmHandle *s=handles;s;s=s->next)
                if(s->parent==h && (s->need_data || s->async_op!=stmt_idle)){error=&sequence;break;}
        }
        rc=recorded(h,error?SQL_ERROR:SQL_SUCCESS,error,0);
        if(!error){h->busy=TRUE;*handle=h;}
    }
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
static SQLRETURN end_connection(DmHandle *h,SQLRETURN rc,const DmError *error,SQLINTEGER native,DriverDiagnostics *diagnostics,BOOL connected){
    if(connected && !h->connected && SQL_SUCCEEDED(rc)){
        choose_client_cursor(h);
        replay_connection_settings(h,replay_after_connect);
        if(h->attribute_warning){rc=SQL_SUCCESS_WITH_INFO;if(h->attribute_failed && !error)error=&setting_failed;}
    }
    if(rc!=SQL_STILL_EXECUTING && rc!=SQL_NEED_DATA && h->attribute_diagnostics.count){
        DriverDiagnostics *saved=&h->attribute_diagnostics;
        if(!diagnostics->count){*diagnostics=*saved;*saved=(DriverDiagnostics){0};}
        else{
            SIZE_T append=(SIZE_T)diagnostics->count;
            if(append>(SIZE_T)(INT16_MAX-saved->count))append=(SIZE_T)(INT16_MAX-saved->count);
            DriverRecord *rows=resize_items(saved->rows,(SIZE_T)saved->count+append,sizeof(*rows));
            if(rows){
                saved->rows=rows;
                for(SIZE_T i=0;i<append;++i){rows[saved->count++]=diagnostics->rows[i];diagnostics->rows[i].message=NULL;}
                clear_driver_diagnostics(diagnostics);*diagnostics=*saved;*saved=(DriverDiagnostics){0};
            }else clear_driver_diagnostics(saved);
        }
    }
    AcquireSRWLockExclusive(&handles_lock);
    recorded(h,rc,error,native);h->driver_diagnostics=*diagnostics;
    if(h->connected && !connected && SQL_SUCCEEDED(rc)){
        /* SQLDisconnect 的驅動已銷毀這些原始控制代碼。取消發布管理員端對應。 */
        DmHandle **link=&handles;
        while(*link){
            DmHandle *child=*link;
            if(child->parent!=h){link=&child->next;continue;}
            *link=child->next;--h->children;dispose(child);
        }
    }
    h->connected=connected;h->busy=FALSE;
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
static const DmError *bind_connection(DmHandle *h,HMODULE module){
    if(h->binding && h->binding->library==module){FreeLibrary(module);return NULL;}
    unbind_connection(h);return get_binding(h->parent,module,&h->binding);
}
static FARPROC text_proc(HMODULE,BOOL*,const char*,const char*,const char*);
static const DmError *ensure_driver_connection(DmHandle *h,BOOL application_wide,DriverDiagnostics *diags){
    if(!h->raw){
        DriverBinding *b=h->binding;HMODULE module=b->library;
        SQLHDBC raw=NULL;
        SQLRETURN rc=b->modern?DM_PROC(module,"SQLAllocHandle",AllocHandleFn)(SQL_HANDLE_DBC,b->env,&raw):
                                DM_PROC(module,"SQLAllocConnect",AllocConnectFn)(b->env,&raw);
        if(!SQL_SUCCEEDED(rc) || !raw){
            collect_driver_diagnostics(b,SQL_HANDLE_ENV,b->env,NULL,diags);return &dbc_failed;
        }
        h->raw=raw;
    }
    if(!h->browse_open){
        if(h->binding->unicode && h->binding->modern){
            BOOL wide=TRUE;
            __typeof__(&SQLSetConnectAttr) set=(__typeof__(&SQLSetConnectAttr))(uintptr_t)
                text_proc(h->binding->library,&wide,"SQLSetConnectAttr","SQLSetConnectAttrA","SQLSetConnectAttrW");
            /* Unicode 驅動以 SQL_ERROR 表示兩種應用程式採相同行為。 */
            if(set)set(h->raw,SQL_ATTR_ANSI_APP,(void*)(uintptr_t)(application_wide?SQL_AA_FALSE:SQL_AA_TRUE),0);
        }
        replay_connection_settings(h,replay_before_connect);
    }
    return NULL;
}
#include "guest_odbc_pool.inc"
static SQLRETURN connect_dsn(BOOL wide,SQLHDBC id,const void *inputs[3],SQLSMALLINT lengths[3]){
    DmHandle *h=NULL;SQLRETURN rc=begin_connection(id,connect_dsn_method,&h);if(rc!=SQL_SUCCESS)return rc;
    rc=SQL_ERROR;DriverDiagnostics diagnostics={0};DriverText dsn={0};
    WCHAR name[SQL_MAX_DSN_LENGTH+1]={0},*path=NULL;
    DWORD native=0;
    ConnectFn connect=NULL;BOOL driver_wide=wide;
    const DmError *error=NULL;
    if(h->connecting){
        if(wide!=h->connect_wide)return end_connection(h,SQL_ERROR,&sequence,0,&diagnostics,FALSE);
        copy_text(TRUE,name,SQL_MAX_DSN_LENGTH+1,h->data_source);
        connect=(ConnectFn)(uintptr_t)text_proc(h->binding->library,&driver_wide,"SQLConnect","SQLConnectA","SQLConnectW");
        goto call_driver;
    }
    error=driver_text(wide,TRUE,inputs[0],lengths[0],&dsn);
    for(unsigned i=1;!error && i<3;++i)if(lengths[i]<0 && lengths[i]!=SQL_NTS)error=&bad_length;
    if(error)goto done;
    if(dsn.data){
        const SIZE_T n=dsn.length==SQL_NTS?wide_length(dsn.data):(SIZE_T)dsn.length;
        if(n>SQL_MAX_DSN_LENGTH){error=&long_dsn;goto done;}
        for(SIZE_T i=0;i<n;++i){name[i]=((WCHAR*)dsn.data)[i];if(!name[i] || name[i]==L'\\'){error=&missing_driver;goto done;}}
    }
    LSTATUS status=name[0]?dsn_library(name,&path):ERROR_FILE_NOT_FOUND;
    BOOL fallback=absent(status) && !equal_name(name,L"DEFAULT");
    if(fallback)status=dsn_library(L"Default",&path);
    if(status!=ERROR_SUCCESS || !path || !*path){
        error=registry_memory_error(status)?&no_memory:status==ERROR_MOD_NOT_FOUND?&load_failed:&missing_driver;goto done;
    }
    HMODULE module=LoadLibraryW(path);
    if(!module){native=GetLastError();error=&load_failed;goto done;}
    error=bind_connection(h,module);if(error)goto done;
    connect=(ConnectFn)(uintptr_t)text_proc(module,&driver_wide,"SQLConnect","SQLConnectA","SQLConnectW");
    if(!connect){error=&no_function;goto done;}
    if(h->parent->pool_mode && connect_from_pool(h,wide,inputs,lengths,fallback,fallback?L"Default":name,path,NULL,NULL,NULL,
                                                  &rc,&error,&diagnostics))goto done;
    error=ensure_driver_connection(h,wide,&diagnostics);if(error)goto done;
    h->pending_text=allocate(3*sizeof(*h->pending_text));if(!h->pending_text){error=&no_memory;goto done;}
    h->pending_count=3;h->connect_wide=wide;
    for(unsigned i=0;i<3;++i){
        if(!i && fallback){h->pending_text[i]=(DriverText){driver_wide?(void*)L"DEFAULT":(void*)"DEFAULT",SQL_NTS,FALSE};continue;}
        error=driver_text(wide,driver_wide,inputs[i],lengths[i],&h->pending_text[i]);if(error)goto done;
    }
call_driver:{
    DriverText *args=h->pending_text;
    rc=connect(h->raw,args[0].data,args[0].length,args[1].data,args[1].length,args[2].data,args[2].length);
    if(h->pool_entry)h->pool_entry->driver_failed=rc==SQL_ERROR;
    if(warning_or_error(rc))collect_driver_diagnostics(h->binding,SQL_HANDLE_DBC,h->raw,NULL,&diagnostics);
    if(rc==SQL_ERROR && !diagnostics.count)error=&driver_error;
    }
done:
    h->connecting=rc==SQL_STILL_EXECUTING?connect_dsn_method:connect_idle;
    if(!h->connecting){
        finish_pool_attempt(h,rc,error,&diagnostics);
        if(!SQL_SUCCEEDED(rc) && h->pool_entry){drop_pool_entry(h->pool_entry);h->pool_entry=NULL;}
        clear_statement_text(h);
    }
    if(SQL_SUCCEEDED(rc) || h->connecting)copy_text(TRUE,h->data_source,SQL_MAX_DSN_LENGTH+1,name);
    free_text(&dsn);release(path);
    return end_connection(h,rc,error,(SQLINTEGER)native,&diagnostics,SQL_SUCCEEDED(rc));
}
#define DM_CONNECT(suffix,wide,char_type) \
SQLRETURN SQL_API aj_SQLConnect##suffix(SQLHDBC id,char_type *dsn,SQLSMALLINT dlen,char_type *user,SQLSMALLINT ulen, \
    char_type *password,SQLSMALLINT plen){ \
    const void *inputs[]={dsn,user,password};SQLSMALLINT lengths[]={dlen,ulen,plen};return connect_dsn(wide,id,inputs,lengths); \
}
DM_CONNECT(,FALSE,SQLCHAR)
DM_CONNECT(A,FALSE,SQLCHAR)
DM_CONNECT(W,TRUE,SQLWCHAR)
#undef DM_CONNECT
SQLRETURN SQL_API aj_SQLDisconnect(SQLHDBC id){
    DmHandle *h=NULL;SQLRETURN rc=begin_connection(id,disconnect_method,&h);if(rc!=SQL_SUCCESS)return rc;
    DriverDiagnostics diagnostics={0};const DmError *error=NULL;
    if(h->pool_entry && may_pool_connection(h) && return_to_pool(h))return end_connection(h,SQL_SUCCESS,NULL,0,&diagnostics,FALSE);
    OneHandleFn disconnect=DM_PROC(h->binding->library,"SQLDisconnect",OneHandleFn);
    rc=disconnect?disconnect(h->raw):SQL_ERROR;
    if(!disconnect)error=&no_function;
    else if(warning_or_error(rc)){
        collect_driver_diagnostics(h->binding,SQL_HANDLE_DBC,h->raw,NULL,&diagnostics);
        if(rc==SQL_ERROR && !diagnostics.count)error=&driver_error;
    }
    h->connecting=rc==SQL_STILL_EXECUTING?disconnect_method:connect_idle;
    if(SQL_SUCCEEDED(rc)){
        if(h->pool_entry){drop_pool_entry(h->pool_entry);h->pool_entry=NULL;}
        h->used_statements=FALSE;h->data_source[0]=0;h->browse_open=FALSE;
    }
    return end_connection(h,rc,error,0,&diagnostics,!SQL_SUCCEEDED(rc) && h->connected);
}
