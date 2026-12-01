/* Windows ODBC 的追蹤開關與檔名屬於程序，可在配置第一個 HDBC 前使用。 */
volatile LONG aj_trace_enabled=-1;
static SRWLOCK trace_lock=SRWLOCK_INIT;
static WCHAR *trace_path;
static const WCHAR default_trace_path[]=L"\\SQL.LOG";
static const DmError trace_error={L"IM013",L"IM013",L"[AppleJuice][ODBC Driver Manager] Trace file error"};

static WCHAR *trace_profile(const WCHAR *key){
    const WCHAR section[]=L"SOFTWARE\\ODBC\\ODBC.INI\\ODBC";
    WCHAR *value=NULL;
    if(registry_string(HKEY_CURRENT_USER,section,key,&value)!=ERROR_SUCCESS)
        registry_string(HKEY_LOCAL_MACHINE,section,key,&value);
    return value;
}
static void initialize_trace_locked(void){
    if(aj_trace_enabled>=0)return;
    trace_path=trace_profile(L"TraceFile");
    if(trace_path && !*trace_path){release(trace_path);trace_path=NULL;}
    WCHAR *enabled=trace_profile(L"Trace");
    InterlockedExchange(&aj_trace_enabled,enabled && (equal_name(enabled,L"Yes") || equal_name(enabled,L"On") || equal_name(enabled,L"1")));
    release(enabled);
}
static HANDLE open_trace(const WCHAR *path){
    return CreateFileW(path,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
}
void __cdecl aj_trace_call(const char *name){
    DWORD saved=GetLastError();
    AcquireSRWLockExclusive(&trace_lock);
    initialize_trace_locked();
    if(aj_trace_enabled){
        HANDLE file=open_trace(trace_path?trace_path:default_trace_path);
        if(file!=INVALID_HANDLE_VALUE){
            char line[128];DWORD used=0,written=0;
            while(name[used] && used+2<sizeof(line)){line[used]=name[used];++used;}
            line[used++]='\r';line[used++]='\n';
            LARGE_INTEGER end={0};
            if(SetFilePointerEx(file,end,NULL,FILE_END))WriteFile(file,line,used,&written,NULL);
            CloseHandle(file);
        }
    }
    ReleaseSRWLockExclusive(&trace_lock);
    SetLastError(saved);
}
static void clear_connection_trace(void){release(trace_path);trace_path=NULL;}
static SQLRETURN trace_attribute(BOOL set,BOOL wide,SQLHDBC id,SQLINTEGER attr,void *value,SQLINTEGER len,SQLINTEGER *size){
    const DmError *error=NULL;SQLRETURN rc=SQL_SUCCESS;
    AcquireSRWLockExclusive(&trace_lock);
    initialize_trace_locked();
    if(attr==SQL_ATTR_TRACE){
        if(!set){
            if(value)*(SQLUINTEGER*)value=(SQLUINTEGER)aj_trace_enabled;
            if(size)*size=sizeof(SQLUINTEGER);
        }else if((uintptr_t)value>1)error=&invalid_value;
        else{
            if(value){
                HANDLE file=open_trace(trace_path?trace_path:default_trace_path);
                if(file==INVALID_HANDLE_VALUE)error=&trace_error;else CloseHandle(file);
            }
            if(!error)InterlockedExchange(&aj_trace_enabled,value!=NULL);
        }
    }else if(!set){
        const WCHAR *path=trace_path?trace_path:default_trace_path;
        rc=connection_text_result(wide,path,(DWORD)wide_length(path),value,len,size,&error);
    }else{
        WCHAR *path=NULL;SQLINTEGER bytes=0;
        error=copy_connection_text(wide,value,len,&path,&bytes);
        if(!error && (!bytes || !*path))error=&invalid_value;
        if(!error && aj_trace_enabled){
            HANDLE file=open_trace(path);
            if(file==INVALID_HANDLE_VALUE)error=&trace_error;else CloseHandle(file);
        }
        if(!error){release(trace_path);trace_path=path;}else release(path);
    }
    ReleaseSRWLockExclusive(&trace_lock);
    if(error && error!=&truncated)rc=SQL_ERROR;
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *h=find_handle(SQL_HANDLE_DBC,id);
    if(h)recorded(h,rc,error,0);
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
