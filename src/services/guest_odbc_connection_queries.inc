/* 固定 HDBC 等待驅動回覆，無須持有管理員鎖。函式能力與 SQL 翻譯不執行 SQL。 */
static SQLRETURN begin_connected_query(SQLHDBC id,const DmError *closed,DmHandle **out){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *d=find_handle(SQL_HANDLE_DBC,id);
    SQLRETURN rc=SQL_INVALID_HANDLE;
    if(d){
        const DmError *error=d->busy || d->parent->busy || d->active_calls || d->connecting || d->browse_open?&sequence:!d->connected?closed:NULL;
        if(!error){
            for(DmHandle *h=handles;h;h=h->next)
                if(h->parent==d && h->need_data==SQL_PARAM_DATA_AVAILABLE){error=&sequence;break;}
        }
        if(error)rc=recorded(d,SQL_ERROR,error,0);
        else{d->busy=TRUE;*out=d;rc=SQL_SUCCESS;}
    }
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
static SQLRETURN finish_connected_query(DmHandle *d,SQLRETURN driver_rc,SQLRETURN rc,const DmError *error){
    DriverDiagnostics records={0};
    if(warning_or_error(driver_rc))collect_driver_diagnostics(d->binding,SQL_HANDLE_DBC,d->raw,NULL,&records);
    if(!error && rc==SQL_ERROR && !records.count)error=&driver_error;
    AcquireSRWLockExclusive(&handles_lock);
    recorded(d,rc,error,0);d->driver_diagnostics=records;d->busy=FALSE;
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
typedef SQLRETURN (SQL_API *NativeSqlFn)(SQLHDBC,void*,SQLINTEGER,void*,SQLINTEGER,SQLINTEGER*);
static SQLRETURN native_sql(BOOL wide,SQLHDBC id,void *input,SQLINTEGER in_length,void *output,SQLINTEGER capacity,SQLINTEGER *length){
    DmHandle *d=NULL;SQLRETURN rc=begin_connected_query(id,&not_connected,&d);
    if(rc!=SQL_SUCCESS)return rc;
    const DmError *error=!input?&null_argument:capacity<0?&bad_length:NULL;
    BOOL driver_wide=wide;
    NativeSqlFn translate=(NativeSqlFn)(uintptr_t)text_proc(d->binding->library,&driver_wide,"SQLNativeSql","SQLNativeSqlA","SQLNativeSqlW");
    if(!error && !translate)error=&no_function;
    DriverText sql={0},unicode={0};
    void *buffer=NULL;
    if(!error)error=convert_driver_text(wide,driver_wide,input,in_length,INT32_MAX,&sql);
    SQLRETURN native_rc=SQL_SUCCESS;
    if(error)goto done;
    if(wide==driver_wide || (!output && !length)){
        native_rc=translate(d->raw,sql.data,sql.length,output,capacity,length);rc=native_rc;goto done;
    }
    SQLINTEGER size=256,actual=0;
    for(;;){
        const SIZE_T width=driver_wide?sizeof(WCHAR):1;
        if((SIZE_T)size>=SIZE_MAX/width){error=&no_memory;break;}
        release(buffer);buffer=allocate(((SIZE_T)size+1)*width);
        if(!buffer){error=&no_memory;break;}
        native_rc=translate(d->raw,sql.data,sql.length,buffer,size,&actual);
        rc=native_rc;
        if(!SQL_SUCCEEDED(rc))break;
        if(actual==SQL_NO_TOTAL && rc==SQL_SUCCESS_WITH_INFO){
            if(size>INT32_MAX/2){error=&bad_length;break;}
            size*=2;continue;
        }
        if(actual<0 || actual==INT32_MAX){error=&bad_length;break;}
        if(actual>=size){size=actual+1;continue;}
        error=convert_driver_text(driver_wide,TRUE,buffer,actual,INT32_MAX,&unicode);
        if(error)break;
        DWORD needed=copy_chars(wide,output,(DWORD)capacity,unicode.data,(DWORD)unicode.length);
        if(length)*length=(SQLINTEGER)needed;
        if(output && needed>=(DWORD)capacity){error=&truncated;rc=SQL_SUCCESS_WITH_INFO;}
        break;
    }
done:
    release(buffer);free_text(&unicode);free_text(&sql);
    if(error && error!=&truncated)rc=SQL_ERROR;
    return finish_connected_query(d,native_rc,rc,error);
}
#define DM_NATIVE_SQL(S,T,W) \
SQLRETURN SQL_API aj_SQLNativeSql##S(SQLHDBC id,T *in,SQLINTEGER n,T *out,SQLINTEGER cap,SQLINTEGER *len){ \
    return native_sql(W,id,in,n,out,cap,len); \
}
DM_NATIVE_SQL(,SQLCHAR,FALSE)
DM_NATIVE_SQL(A,SQLCHAR,FALSE)
DM_NATIVE_SQL(W,SQLWCHAR,TRUE)
#undef DM_NATIVE_SQL

typedef struct {SQLUSMALLINT id;const char *name,*ansi,*unicode;} OdbcFeature;
#define DM_FEATURE(id,name) {SQL_API_##id,#name,#name "A",#name "W"},
static const OdbcFeature odbc_features[]={
#include "odbc_function_ids.inc"
};
#undef DM_FEATURE
static const OdbcFeature *feature_from_id(SQLUSMALLINT id){
    for(unsigned i=0;i<sizeof(odbc_features)/sizeof(*odbc_features);++i)if(odbc_features[i].id==id)return &odbc_features[i];
    return NULL;
}
enum {manager_feature=65535,no_feature=65534};
static SQLUSMALLINT driver_feature(const DriverBinding *binding,SQLUSMALLINT id){
    const BOOL modern=binding->modern;
    switch(id){
    case SQL_API_SQLGETFUNCTIONS:case SQL_API_SQLDATASOURCES:case SQL_API_SQLDRIVERS:
    case SQL_API_SQLGETENVATTR:case SQL_API_SQLSETENVATTR:case SQL_API_SQLGETINFO:
    case SQL_API_SQLGETDIAGREC:case SQL_API_SQLGETDIAGFIELD:case SQL_API_SQLERROR:
        return manager_feature;
    case SQL_API_SQLALLOCENV:case SQL_API_SQLALLOCCONNECT:case SQL_API_SQLALLOCSTMT:
        return modern?SQL_API_SQLALLOCHANDLE:id;
    case SQL_API_SQLALLOCHANDLE:case SQL_API_SQLALLOCHANDLESTD:return modern?SQL_API_SQLALLOCHANDLE:SQL_API_SQLALLOCENV;
    case SQL_API_SQLFREEHANDLE:return modern?SQL_API_SQLFREEHANDLE:SQL_API_SQLFREEENV;
    case SQL_API_SQLFREEENV:case SQL_API_SQLFREECONNECT:return modern?SQL_API_SQLFREEHANDLE:id;
    case SQL_API_SQLCLOSECURSOR:return modern?id:SQL_API_SQLFREESTMT;
    case SQL_API_SQLBULKOPERATIONS:return modern?id:SQL_API_SQLSETPOS;
    case SQL_API_SQLBINDPARAM:case SQL_API_SQLSETPARAM:case SQL_API_SQLBINDPARAMETER:
        if(GetProcAddress(binding->library,"SQLBindParameter"))return SQL_API_SQLBINDPARAMETER;
        return id;
    case SQL_API_SQLPARAMOPTIONS:return modern?SQL_API_SQLSETSTMTATTR:id;
    case SQL_API_SQLGETSTMTATTR:case SQL_API_SQLGETSTMTOPTION:return modern?SQL_API_SQLGETSTMTATTR:SQL_API_SQLGETSTMTOPTION;
    case SQL_API_SQLSETSTMTATTR:case SQL_API_SQLSETSTMTOPTION:return modern?SQL_API_SQLSETSTMTATTR:SQL_API_SQLSETSTMTOPTION;
    case SQL_API_SQLGETCONNECTATTR:case SQL_API_SQLGETCONNECTOPTION:return modern?SQL_API_SQLGETCONNECTATTR:SQL_API_SQLGETCONNECTOPTION;
    case SQL_API_SQLSETCONNECTATTR:case SQL_API_SQLSETCONNECTOPTION:return modern?SQL_API_SQLSETCONNECTATTR:SQL_API_SQLSETCONNECTOPTION;
    case SQL_API_SQLENDTRAN:case SQL_API_SQLTRANSACT:return modern?SQL_API_SQLENDTRAN:SQL_API_SQLTRANSACT;
    case SQL_API_SQLFETCHSCROLL:
        if(!modern)return GetProcAddress(binding->library,"SQLExtendedFetch")?SQL_API_SQLEXTENDEDFETCH:SQL_API_SQLFETCH;
        return id;
    default:return id;
    }
}
static BOOL has_driver_entry(DriverBinding *b,const OdbcFeature *f){
    BOOL wide=FALSE;
    if(f->id==SQL_API_SQLCOLATTRIBUTE && !b->modern)
        return text_proc(b->library,&wide,"SQLColAttributes","SQLColAttributesA","SQLColAttributesW")!=NULL;
    return text_proc(b->library,&wide,f->name,f->ansi,f->unicode)!=NULL;
}
static SQLUSMALLINT reachable_feature(DmHandle *d,HMODULE self,const OdbcFeature *f,BOOL implicit_transaction){
    if(!GetProcAddress(self,f->name))return no_feature;
    if(d->client_cursors && f->id==SQL_API_SQLBULKOPERATIONS)return no_feature;
    if(d->client_cursors && (f->id==SQL_API_SQLSETSCROLLOPTIONS || f->id==SQL_API_SQLSETPOS ||
       ((f->id==SQL_API_SQLFETCHSCROLL || f->id==SQL_API_SQLEXTENDEDFETCH) && GetProcAddress(d->binding->library,"SQLFetch"))))
        return manager_feature;
    SQLUSMALLINT id=driver_feature(d->binding,f->id);
    if(id==manager_feature)return id;
    const OdbcFeature *raw=feature_from_id(id);
    if(raw && has_driver_entry(d->binding,raw))return id;
    if(f->id==SQL_API_SQLSETSCROLLOPTIONS && d->binding->modern &&
       has_driver_entry(d->binding,feature_from_id(SQL_API_SQLSETSTMTATTR)) &&
       has_driver_entry(d->binding,feature_from_id(SQL_API_SQLGETINFO)))return manager_feature;
    if(implicit_transaction && (f->id==SQL_API_SQLENDTRAN || f->id==SQL_API_SQLTRANSACT))return manager_feature;
    return no_feature;
}
static const DmError invalid_feature={L"HY095",L"S1095",L"[AppleJuice][ODBC Driver Manager] Function type out of range"};
SQLRETURN SQL_API aj_SQLGetFunctions(SQLHDBC id,SQLUSMALLINT function,SQLUSMALLINT *supported){
    DmHandle *d=NULL;SQLRETURN rc=begin_connected_query(id,&sequence,&d);
    if(rc!=SQL_SUCCESS)return rc;
    if(!supported)return finish_connected_query(d,SQL_SUCCESS,SQL_ERROR,&null_argument);
    BOOL aggregate=function==SQL_API_ALL_FUNCTIONS || function==SQL_API_ODBC3_ALL_FUNCTIONS;
    const OdbcFeature *single=aggregate?NULL:feature_from_id(function);
    if(!aggregate && !single)return finish_connected_query(d,SQL_SUCCESS,SQL_ERROR,&invalid_feature);
    HMODULE self=GetModuleHandleW(L"odbc32.dll");
    BOOL implicit_transaction=(aggregate || function==SQL_API_SQLENDTRAN || function==SQL_API_SQLTRANSACT) && no_transactions(d);
    __typeof__(&SQLGetFunctions) get=DM_PROC(d->binding->library,"SQLGetFunctions",__typeof__(&SQLGetFunctions));
    if(single){
        SQLUSMALLINT actual=reachable_feature(d,self,single,implicit_transaction);
        if(actual==manager_feature || actual==no_feature || !get)*supported=actual==no_feature?SQL_FALSE:SQL_TRUE;
        else rc=get(d->raw,actual,supported);
    }else{
        const BOOL modern=d->binding->modern;
        SQLUSMALLINT *driver_bits=get?allocate(SQL_API_ODBC3_ALL_FUNCTIONS_SIZE*sizeof(*driver_bits)):NULL;
        if(get && !driver_bits)return finish_connected_query(d,SQL_SUCCESS,SQL_ERROR,&no_memory);
        if(get)rc=get(d->raw,modern?SQL_API_ODBC3_ALL_FUNCTIONS:SQL_API_ALL_FUNCTIONS,driver_bits);
        if(SQL_SUCCEEDED(rc)){
            unsigned count=function==SQL_API_ALL_FUNCTIONS?100:SQL_API_ODBC3_ALL_FUNCTIONS_SIZE;
            for(unsigned i=0;i<count;++i)supported[i]=0;
            for(unsigned i=0;i<sizeof(odbc_features)/sizeof(*odbc_features);++i){
                const OdbcFeature *f=&odbc_features[i];
                if(function==SQL_API_ALL_FUNCTIONS && f->id>=100)continue;
                SQLUSMALLINT actual=reachable_feature(d,self,f,implicit_transaction);
                if(actual==no_feature)continue;
                if(get && actual!=manager_feature){
                    BOOL advertised=modern?SQL_FUNC_EXISTS(driver_bits,actual):(actual<100 && driver_bits[actual]);
                    if(!advertised)continue;
                }
                if(function==SQL_API_ALL_FUNCTIONS)supported[f->id]=SQL_TRUE;
                else supported[f->id>>4]|=(SQLUSMALLINT)(1u<<(f->id&15));
            }
        }
        release(driver_bits);
    }
    return finish_connected_query(d,rc,rc,NULL);
}
