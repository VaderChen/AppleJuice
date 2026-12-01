#include "guest_odbc_connection_fields.inc"
#include "guest_odbc_connection_files.inc"

typedef SQLRETURN (SQL_API *DriverConnectStringFn)(SQLHDBC,SQLHWND,void*,SQLSMALLINT,void*,SQLSMALLINT,SQLSMALLINT*,SQLUSMALLINT);
typedef SQLRETURN (SQL_API *BrowseConnectFn)(SQLHDBC,void*,SQLSMALLINT,void*,SQLSMALLINT,SQLSMALLINT*);
typedef struct ConnectionStringCall {
    ConnectMethod method;
    BOOL wide,driver_wide,save_warning;
    SQLHWND window;
    SQLUSMALLINT completion;
    SQLSMALLINT input_length,returned_length;
    WCHAR *request,*path,*driver_name,*save_path,*completed;
    WCHAR source[SQL_MAX_DSN_LENGTH+1];
    DriverText argument;
    void *returned;
    FARPROC procedure;
} ConnectionStringCall;
static void release_string_call(ConnectionStringCall *c){
    if(!c)return;
    if(c->argument.owned && c->argument.data){
        SIZE_T n=c->driver_wide?wide_length(c->argument.data)*sizeof(WCHAR):(SIZE_T)lstrlenA(c->argument.data);
        SecureZeroMemory(c->argument.data,n);
    }
    free_text(&c->argument);
    if(c->returned)SecureZeroMemory(c->returned,(SIZE_T)INT16_MAX*(c->driver_wide?sizeof(WCHAR):1));
    release(c->returned);release_secret(c->request);release_secret(c->completed);release(c->path);
    release(c->driver_name);release(c->save_path);release(c);
}
static const DmError long_driver={L"IM011",L"IM011",L"[AppleJuice][ODBC Driver Manager] Driver name too long"};
static const DmError invalid_completion={L"HY110",L"S1110",L"[AppleJuice][ODBC Driver Manager] Invalid driver completion"};
static const DmError select_prohibited={L"IM007",L"IM007",L"[AppleJuice][ODBC Driver Manager] No data source or driver specified; dialog prohibited"};
static BOOL precedes(const ConnectionFields *f,const ConnectionField *a,const ConnectionField *b){
    for(ConnectionField *p=f->first;p;p=p->next){if(p==a)return TRUE;if(p==b)return FALSE;}
    return FALSE;
}
static const DmError *named_driver_path(const WCHAR *name,WCHAR **path){
    if(!*name)return &bad_driver_keyword;
    SIZE_T n=wide_length(name);if(n>255)return &long_driver;
    /* DRIVER 也可指定驅動檔的客體路徑。 */
    for(SIZE_T i=0;i<n;++i)if(name[i]=='/' || name[i]=='\\' || name[i]==':'){
        *path=duplicate(name);return *path?NULL:&no_memory;
    }
    WCHAR *key=profile_key(L"ODBCINST.INI",name);if(!key)return &no_memory;
    LSTATUS status=registry_string(HKEY_LOCAL_MACHINE,key,L"Driver",path);release(key);
    return !status && *path && **path?NULL:registry_memory_error(status)?&no_memory:&load_failed;
}
static const DmError *resolve_string_driver(ConnectionStringCall *c,ConnectionFields *f,BOOL *rebuild){
    ConnectionField *driver=field(f,L"DRIVER"),*dsn=field(f,L"DSN");
    if(driver && (!dsn || precedes(f,driver,dsn))){
        c->driver_name=duplicate(driver->value);if(!c->driver_name)return &no_memory;
        return named_driver_path(c->driver_name,&c->path);
    }
    const WCHAR *name=dsn?dsn->value:L"";
    if(wide_length(name)>SQL_MAX_DSN_LENGTH)return &long_dsn;
    for(const WCHAR *p=name;*p;++p)if(*p=='\\')return &missing_driver;
    LSTATUS status=*name?dsn_library(name,&c->path):ERROR_FILE_NOT_FOUND;
    if(absent(status) && !equal_name(name,L"DEFAULT")){
        status=dsn_library(L"Default",&c->path);
        if(!status){
            if(dsn){WCHAR *v=duplicate(L"DEFAULT");if(!v)return &no_memory;release(dsn->value);dsn->value=v;}
            else if(!append_field(f,L"DSN",L"DEFAULT"))return &no_memory;
            name=L"DEFAULT";*rebuild=TRUE;
        }
    }
    if(status || !c->path || !*c->path){
        if(registry_memory_error(status))return &no_memory;
        if(!dsn && c->method==connect_driver_method && c->completion==SQL_DRIVER_NOPROMPT)return &select_prohibited;
        return status==ERROR_MOD_NOT_FOUND?&load_failed:&missing_driver;
    }
    copy_text(TRUE,c->source,SQL_MAX_DSN_LENGTH+1,name);return NULL;
}
static SQLRETURN select_string_driver(ConnectionStringCall *c,ConnectionFields *f,BOOL *rebuild,const DmError **error){
    ConnectionField *file=field(f,L"FILEDSN"),*dsn=field(f,L"DSN"),*save=field(f,L"SAVEFILE");
    if(c->method==connect_driver_method){
        if(file){
            *rebuild=TRUE;
            if(!dsn || precedes(f,file,dsn)){
                WCHAR *path=NULL;SQLRETURN rc=select_dsn_file(c->window,FALSE,c->completion,file->value,&path,error);
                if(rc!=SQL_SUCCESS)return rc;
                /* FILEDSN 先出現時，同一連線字串後面的 DSN 不參與檔案合併。 */
                if(dsn){
                    ConnectionField **link=&f->first;while(*link!=dsn)link=&(*link)->next;*link=dsn->next;
                    if(f->last==dsn){f->last=f->first;while(f->last && f->last->next)f->last=f->last->next;}
                    release(dsn->name);release_secret(dsn->value);release(dsn);dsn=NULL;
                }
                *error=merge_file_dsn(path,f);release(path);if(*error)return SQL_ERROR;
            }
        }
        if(save){
            if(!file && !field(f,L"DRIVER"))c->save_warning=TRUE;
            else{
                SQLRETURN rc=select_dsn_file(c->window,TRUE,c->completion,save->value,&c->save_path,error);
                if(rc!=SQL_SUCCESS)return rc;
            }
        }
        if(!field(f,L"DSN") && !field(f,L"DRIVER") && !file && c->completion!=SQL_DRIVER_NOPROMPT){
            SQLRETURN rc=select_source(c->window,f,error);if(rc!=SQL_SUCCESS)return rc;
            *rebuild=TRUE;
        }
    }
    *error=resolve_string_driver(c,f,rebuild);return *error?SQL_ERROR:SQL_SUCCESS;
}
static SQLRETURN setup_string_call(DmHandle *d,ConnectionStringCall *c,void *input,SQLSMALLINT length,
                                   const DmError **error,DWORD *native,DriverDiagnostics *diags){
    DriverText unicode={0};
    *error=driver_text(c->wide,TRUE,input,length,&unicode);
    if(*error){free_text(&unicode);return SQL_ERROR;}
    const WCHAR *text=unicode.data?unicode.data:L"";
    SIZE_T n=unicode.data && unicode.length!=SQL_NTS?(SIZE_T)unicode.length:wide_length(text);
    for(SIZE_T i=0;i<n;++i)if(!text[i]){free_text(&unicode);*error=&bad_keyword;return SQL_ERROR;}
    c->request=copy_range(text,n);free_text(&unicode);if(!c->request){*error=&no_memory;return SQL_ERROR;}
    if(!d->browse_open){
        ConnectionFields f={0};*error=parse_fields(c->request,&f);BOOL rebuild=FALSE;
        SQLRETURN rc=*error?SQL_ERROR:select_string_driver(c,&f,&rebuild,error);
        if(rc==SQL_SUCCESS && rebuild){
            WCHAR *s=serialize_fields(&f,TRUE);
            if(s){release_secret(c->request);c->request=s;}
            else{*error=&no_memory;rc=SQL_ERROR;}
        }
        clear_fields(&f);if(rc!=SQL_SUCCESS)return rc;
        HMODULE module=LoadLibraryW(c->path);
        if(!module){*error=&load_failed;*native=GetLastError();return SQL_ERROR;}
        *error=bind_connection(d,module);if(*error)return SQL_ERROR;
    }else copy_text(TRUE,c->source,SQL_MAX_DSN_LENGTH+1,d->data_source);
    c->driver_wide=c->wide;
    HMODULE module=d->binding->library;
    c->procedure=c->method==connect_browse_method?text_proc(module,&c->driver_wide,"SQLBrowseConnect","SQLBrowseConnectA","SQLBrowseConnectW"):
        text_proc(module,&c->driver_wide,"SQLDriverConnect","SQLDriverConnectA","SQLDriverConnectW");
    if(!c->procedure){*error=&no_function;return SQL_ERROR;}
    SIZE_T size=wide_length(c->request);
    SQLSMALLINT units=length==SQL_NTS || size>INT16_MAX?SQL_NTS:(SQLSMALLINT)size;
    *error=driver_text(TRUE,c->driver_wide,c->request,units,&c->argument);if(*error)return SQL_ERROR;
    c->input_length=(SQLSMALLINT)c->argument.length;
    c->returned=allocate((SIZE_T)INT16_MAX*(c->driver_wide?sizeof(WCHAR):1));
    if(!c->returned){*error=&no_memory;return SQL_ERROR;}
    if(c->method==connect_driver_method && d->parent->pool_mode && !c->save_warning && !c->save_path){
        SQLRETURN rc=SQL_ERROR;
        if(connect_from_pool(d,c->wide,NULL,NULL,FALSE,c->source,c->path,c->driver_name,c->request,&c->completed,&rc,error,diags))return rc;
    }
    *error=ensure_driver_connection(d,c->wide,diags);return *error?SQL_ERROR:SQL_SUCCESS;
}
static const DmError *read_connection_result(ConnectionStringCall *c){
    if(c->completed)return NULL;
    SQLINTEGER length=c->returned_length;
    if(length<0 || length>=INT16_MAX){
        length=0;
        while(length<INT16_MAX-1 && (c->driver_wide?((WCHAR*)c->returned)[length]:((BYTE*)c->returned)[length]))++length;
    }
    DriverText utf={0};const DmError *error=convert_driver_text(c->driver_wide,TRUE,c->returned,length,INT32_MAX,&utf);
    if(!error){c->completed=copy_range(utf.data,(SIZE_T)utf.length);if(!c->completed)error=&no_memory;}
    free_text(&utf);return error;
}
static SQLRETURN connect_string(ConnectMethod method,BOOL wide,SQLHDBC id,SQLHWND window,void *input,SQLSMALLINT n,
                                void *out,SQLSMALLINT cap,SQLSMALLINT *length,SQLUSMALLINT completion){
    DmHandle *d=NULL;SQLRETURN rc=begin_connection(id,method,&d);if(rc!=SQL_SUCCESS)return rc;
    const DmError *error=NULL;DriverDiagnostics diags={0};DWORD native=0;
    ConnectionStringCall *c=d->string_call;
    if(c && (c->wide!=wide || c->completion!=completion))return end_connection(d,SQL_ERROR,&sequence,0,&diags,FALSE);
    if(cap<0 || (n<0 && n!=SQL_NTS))error=&bad_length;
    else if(method==connect_browse_method && !input)error=&null_argument;
    else if(completion>SQL_DRIVER_COMPLETE_REQUIRED || (d->parent->pool_mode && completion!=SQL_DRIVER_NOPROMPT))error=&invalid_completion;
    else if(completion!=SQL_DRIVER_NOPROMPT && !window)error=completion==SQL_DRIVER_PROMPT?&invalid_option:&dialog_error;
    if(error)return end_connection(d,SQL_ERROR,error,0,&diags,FALSE);
    if(!c){
        c=allocate(sizeof(*c));if(!c)return end_connection(d,SQL_ERROR,&no_memory,0,&diags,FALSE);
        d->string_call=c;c->wide=wide;c->method=method;c->window=window;c->completion=completion;
        rc=setup_string_call(d,c,input,n,&error,&native,&diags);
        if(!SQL_SUCCEEDED(rc) || c->completed)goto returned;
    }
    if(method==connect_browse_method)
        rc=((BrowseConnectFn)(uintptr_t)c->procedure)(d->raw,c->argument.data,c->input_length,c->returned,INT16_MAX,&c->returned_length);
    else rc=((DriverConnectStringFn)(uintptr_t)c->procedure)(d->raw,c->window,c->argument.data,c->input_length,
                                                        c->returned,INT16_MAX,&c->returned_length,c->completion);
    if(d->pool_entry)d->pool_entry->driver_failed=rc==SQL_ERROR;
    if(warning_or_error(rc) || rc==SQL_NEED_DATA)collect_driver_diagnostics(d->binding,SQL_HANDLE_DBC,d->raw,NULL,&diags);
    if(rc==SQL_ERROR && !diags.count)error=&driver_error;
returned:
    if(rc==SQL_STILL_EXECUTING){
        d->connecting=method;return end_connection(d,rc,NULL,0,&diags,FALSE);
    }
    d->connecting=connect_idle;
    BOOL connected=SQL_SUCCEEDED(rc);
    if(connected || rc==SQL_NEED_DATA){
        error=read_connection_result(c);
        if(error){
            OneHandleFn disconnect=DM_PROC(d->binding->library,"SQLDisconnect",OneHandleFn);
            if(connected && disconnect)disconnect(d->raw);
            connected=FALSE;rc=SQL_ERROR;
        }else{
            BOOL write_file=rc==SQL_SUCCESS && c->save_path;
            DWORD needed=copy_text(wide,out,(DWORD)cap,c->completed);
            if(length)*length=(SQLSMALLINT)(needed>INT16_MAX?INT16_MAX:needed);
            if(out && needed>=(DWORD)cap){error=&truncated;if(connected)rc=SQL_SUCCESS_WITH_INFO;}
            if(connected && c->save_warning){error=&save_keyword;rc=SQL_SUCCESS_WITH_INFO;}
            if(write_file && !save_connection_file(c->save_path,c->completed)){error=&save_failed;rc=SQL_SUCCESS_WITH_INFO;}
            copy_text(TRUE,d->data_source,SQL_MAX_DSN_LENGTH+1,c->source);
        }
    }
    finish_pool_attempt(d,rc,error,&diags);
    if(d->pool_entry){
        if(connected)d->pool_entry->completed=duplicate(c->completed);
        if(!connected || !d->pool_entry->completed){drop_pool_entry(d->pool_entry);d->pool_entry=NULL;}
    }
    d->browse_open=method==connect_browse_method && rc==SQL_NEED_DATA;
    release_string_call(c);d->string_call=NULL;
    return end_connection(d,rc,error,(SQLINTEGER)native,&diags,connected);
}
#define DM_STRING_CONNECT(suffix,T,wide) \
SQLRETURN SQL_API aj_SQLDriverConnect##suffix(SQLHDBC id,SQLHWND w,T *in,SQLSMALLINT n,T *out,SQLSMALLINT cap,SQLSMALLINT *len,SQLUSMALLINT mode){ \
    return connect_string(connect_driver_method,wide,id,w,in,n,out,cap,len,mode); \
} \
SQLRETURN SQL_API aj_SQLBrowseConnect##suffix(SQLHDBC id,T *in,SQLSMALLINT n,T *out,SQLSMALLINT cap,SQLSMALLINT *len){ \
    return connect_string(connect_browse_method,wide,id,NULL,in,n,out,cap,len,SQL_DRIVER_NOPROMPT); \
}
DM_STRING_CONNECT(,SQLCHAR,FALSE)
DM_STRING_CONNECT(A,SQLCHAR,FALSE)
DM_STRING_CONNECT(W,SQLWCHAR,TRUE)
#undef DM_STRING_CONNECT
