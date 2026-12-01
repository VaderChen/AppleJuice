typedef struct {HMODULE library;FARPROC entry;BOOL wide;} SetupEntry;
typedef BOOL (WINAPI *ConfigureSource)(HWND,WORD,const void *,const void *);
typedef BOOL (WINAPI *ConfigureDriver)(HWND,WORD,const void *,const void *,void *,WORD,WORD *);

static SIZE_T setup_unit(BOOL wide,const void *data,SIZE_T index){
    return wide?((const WCHAR *)data)[index]:((const unsigned char *)data)[index];
}
/* 轉換整份 MULTI_SZ，保留中間的 NUL。使用空清單時只需要讀取呼叫端的第一個 NUL。 */
static void *convert_setup_text(BOOL from_wide,const void *data,BOOL list){
    if(!data)return NULL;
    SIZE_T units=0;
    while(setup_unit(from_wide,data,units)){
        while(setup_unit(from_wide,data,units))++units;
        if(!list)break;
        ++units;
    }
    if(units>=INT32_MAX)return NULL;
    const int count=(int)(units+1);
    int needed=from_wide?WideCharToMultiByte(CP_ACP,0,data,count,NULL,0,NULL,NULL):
                         MultiByteToWideChar(CP_ACP,0,data,count,NULL,0);
    if(!needed)return NULL;
    void *result=allocate(((SIZE_T)needed+1)*(from_wide?sizeof(char):sizeof(WCHAR)));
    if(!result)return NULL;
    int written=from_wide?WideCharToMultiByte(CP_ACP,0,data,count,result,needed,NULL,NULL):
                          MultiByteToWideChar(CP_ACP,0,data,count,result,needed);
    if(!written){release(result);return NULL;}
    return result;
}

static DWORD open_driver_key(const WCHAR *driver,REGSAM access,HKEY *key){
    if(!driver || !*driver || wide_length(driver)>255)return ODBC_ERROR_INVALID_NAME;
    for(const WCHAR *p=driver;*p;++p)if(*p==L'\\')return ODBC_ERROR_INVALID_NAME;
    WCHAR *path=profile_key(installer_file,driver);
    if(!path)return ODBC_ERROR_OUT_OF_MEM;
    LSTATUS status=RegOpenKeyExW(HKEY_LOCAL_MACHINE,path,0,access,key);release(path);
    if(status==ERROR_SUCCESS)return 0;
    if(absent(status))return ODBC_ERROR_COMPONENT_NOT_FOUND;
    return registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_REQUEST_FAILED;
}
static DWORD load_setup(HKEY key,BOOL caller_wide,const char *name,const char *name_w,SetupEntry *target,BOOL optional){
    WCHAR *path=NULL;
    LSTATUS status=registry_string(key,NULL,L"Setup",&path);
    if(absent(status) || (status==ERROR_SUCCESS && !*path)){
        release(path);status=registry_string(key,NULL,L"Driver",&path);
    }
    if(status!=ERROR_SUCCESS)return registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_LOAD_LIB_FAILED;
    if(*path)target->library=LoadLibraryW(path);
    DWORD load_error=*path && !target->library?GetLastError():ERROR_FILE_NOT_FOUND;
    release(path);
    if(!target->library)return optional && (absent(load_error) || load_error==ERROR_MOD_NOT_FOUND)?0:ODBC_ERROR_LOAD_LIB_FAILED;
    target->wide=caller_wide;
    target->entry=GetProcAddress(target->library,caller_wide?name_w:name);
    if(!target->entry){
        target->wide=!caller_wide;
        target->entry=GetProcAddress(target->library,caller_wide?name:name_w);
    }
    return target->entry || optional?0:ODBC_ERROR_LOAD_LIB_FAILED;
}
static BOOL valid_attributes(BOOL wide,const void *list){
    if(!list)return TRUE;
    SIZE_T pos=0;
    while(setup_unit(wide,list,pos)){
        SIZE_T first=pos;
        while(setup_unit(wide,list,pos) && setup_unit(wide,list,pos)!='=')++pos;
        if(pos==first || setup_unit(wide,list,pos)!='=')return FALSE;
        while(setup_unit(wide,list,pos))++pos;
        ++pos;
    }
    return TRUE;
}
/* 驅動的診斷須留給呼叫端讀取，只有驅動未提供訊息時才加上一般失敗原因。 */
static BOOL setup_result(BOOL ok,DWORD error){
    if(error)return failure(error);
    ErrorQueue *queue=FlsGetValue(error_slot);
    if(!ok && (!queue || !queue->count))return failure(ODBC_ERROR_REQUEST_FAILED);
    return ok;
}
static BOOL dispatch_source(BOOL wide,HWND parent,WORD request,const void *driver,const void *attrs,BOOL optional){
    if(request==ODBC_REMOVE_DEFAULT_DSN)return remove_default_data_source();
    if(request<ODBC_ADD_DSN || request>ODBC_REMOVE_SYS_DSN)return failure(ODBC_ERROR_INVALID_REQUEST_TYPE);
    if(parent && !IsWindow(parent))return failure(ODBC_ERROR_INVALID_HWND);
    if(!valid_attributes(wide,attrs))return failure(ODBC_ERROR_INVALID_KEYWORD_VALUE);
    WCHAR *driver_w=wide?NULL:convert_setup_text(FALSE,driver,FALSE);
    if(!wide && driver && !driver_w)return failure(ODBC_ERROR_OUT_OF_MEM);
    HKEY key;SetupEntry target={0};
    DWORD error=open_driver_key(wide?driver:driver_w,KEY_QUERY_VALUE,&key);
    if(!error){error=load_setup(key,wide,"ConfigDSN","ConfigDSNW",&target,optional);RegCloseKey(key);}
    if(!error && !target.entry){
        if(target.library)FreeLibrary(target.library);
        release(driver_w);return TRUE;
    }
    BOOL ok=FALSE;
    void *converted_driver=NULL,*converted_attrs=NULL;
    if(!error && wide!=target.wide){
        converted_driver=convert_setup_text(wide,driver,FALSE);converted_attrs=convert_setup_text(wide,attrs,TRUE);
        if(!converted_driver || (attrs && !converted_attrs))error=ODBC_ERROR_OUT_OF_MEM;
    }
    if(!error){
        ErrorQueue *queue=thread_queue();
        if(!queue)error=ODBC_ERROR_OUT_OF_MEM;
        else{
            const BOOL nested=queue->in_setup;const UWORD previous=queue->setup_mode;
            const BOOL system=request>=ODBC_ADD_SYS_DSN;
            queue->in_setup=TRUE;queue->setup_mode=system?ODBC_SYSTEM_DSN:ODBC_USER_DSN;
            ConfigureSource call=(ConfigureSource)(void *)target.entry;
            ok=call(parent,system?(WORD)(request-ODBC_ADD_SYS_DSN+ODBC_ADD_DSN):request,
                    wide==target.wide?driver:converted_driver,wide==target.wide?attrs:converted_attrs);
            queue->in_setup=nested;queue->setup_mode=previous;
        }
    }
    if(target.library)FreeLibrary(target.library);
    release(driver_w);release(converted_driver);release(converted_attrs);
    return setup_result(ok,error);
}
static BOOL configure_source(BOOL wide,HWND parent,WORD request,const void *driver,const void *attrs){
    begin_call();BOOL ok=dispatch_source(wide,parent,request,driver,attrs,FALSE);reset_setup_mode();return ok;
}
BOOL WINAPI aj_SQLConfigDataSourceW(HWND parent,WORD request,LPCWSTR driver,LPCWSTR attrs){
    return configure_source(TRUE,parent,request,driver,attrs);
}
BOOL WINAPI aj_SQLConfigDataSource(HWND parent,WORD request,LPCSTR driver,LPCSTR attrs){
    return configure_source(FALSE,parent,request,driver,attrs);
}

static DWORD set_driver_option(HKEY key,const WCHAR *args){
    if(!args)return ODBC_ERROR_INVALID_KEYWORD_VALUE;
    SIZE_T split=0;while(args[split] && args[split]!=L'=')++split;
    if(!split || !args[split])return ODBC_ERROR_INVALID_KEYWORD_VALUE;
    WCHAR *name=allocate((split+1)*sizeof(WCHAR));
    if(!name)return ODBC_ERROR_OUT_OF_MEM;
    for(SIZE_T i=0;i<split;++i)name[i]=args[i];
    const WCHAR *value=args+split+1;SIZE_T n=wide_length(value)+1;
    LSTATUS status=n<=UINT32_MAX/sizeof(WCHAR)?RegSetValueExW(key,name,0,REG_SZ,(const BYTE *)value,(DWORD)(n*sizeof(WCHAR))):ERROR_INVALID_DATA;
    release(name);
    return status==ERROR_SUCCESS?0:registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_WRITING_SYSINFO_FAILED;
}

static BOOL configure_driver(BOOL wide,HWND parent,WORD request,const void *driver,const void *args,
                             void *message,WORD capacity,WORD *length,BOOL optional){
    begin_call();
    if(!request || (request>ODBC_CONFIG_DRIVER && request<=ODBC_CONFIG_DRIVER_MAX))return failure(ODBC_ERROR_INVALID_REQUEST_TYPE);
    if(parent && !IsWindow(parent))return failure(ODBC_ERROR_INVALID_HWND);
    if(!message && capacity)return failure(ODBC_ERROR_INVALID_BUFF_LEN);
    WCHAR *driver_w=wide?NULL:convert_setup_text(FALSE,driver,FALSE);
    if(!wide && driver && !driver_w)return failure(ODBC_ERROR_OUT_OF_MEM);
    HKEY key;SetupEntry target={0};
    DWORD error=open_driver_key(wide?driver:driver_w,request==ODBC_CONFIG_DRIVER?KEY_SET_VALUE:KEY_QUERY_VALUE,&key);
    if(!error && request==ODBC_CONFIG_DRIVER){
        WCHAR *option=wide?NULL:convert_setup_text(FALSE,args,FALSE);
        error=!wide && args && !option?ODBC_ERROR_OUT_OF_MEM:set_driver_option(key,wide?args:option);
        if(!error){if(length)*length=0;copy_text(wide,message,capacity,L"");}
        release(option);release(driver_w);RegCloseKey(key);return setup_result(!error,error);
    }
    if(!error){error=load_setup(key,wide,"ConfigDriver","ConfigDriverW",&target,optional);RegCloseKey(key);}
    BOOL ok=!error && !target.entry;
    if(!error && target.entry){
        ConfigureDriver call=(ConfigureDriver)(void *)target.entry;
        if(wide==target.wide)ok=call(parent,request,driver,args,message,capacity,length);
        else{
            void *d=convert_setup_text(wide,driver,FALSE),*a=convert_setup_text(wide,args,FALSE);
            /* 不重複呼叫具有副作用的驅動。先收取 WORD 可表達的最長訊息再以呼叫端碼頁截短。 */
            const BOOL wanted=message || length;
            void *reply=wanted?allocate((UINT16_MAX+1u)*(target.wide?sizeof(WCHAR):sizeof(char))):NULL;
            if(!d || (args && !a) || (wanted && !reply))error=ODBC_ERROR_OUT_OF_MEM;
            else{
                WORD full=0;
                ok=call(parent,request,d,a,reply,wanted?UINT16_MAX:0,wanted?&full:NULL);
                if(reply){
                    WCHAR *decoded=target.wide?reply:convert_setup_text(FALSE,reply,FALSE);
                    if(!decoded)error=ODBC_ERROR_OUT_OF_MEM;
                    else{
                        DWORD n=copy_text(wide,message,capacity,decoded);
                        if(length)*length=(WORD)(n>UINT16_MAX || full==UINT16_MAX?UINT16_MAX:n);
                    }
                    if(!target.wide)release(decoded);
                }
            }
            release(reply);release(a);release(d);
        }
    }
    if(target.library)FreeLibrary(target.library);
    release(driver_w);
    return setup_result(ok,error);
}
BOOL WINAPI aj_SQLConfigDriverW(HWND parent,WORD request,LPCWSTR driver,LPCWSTR args,LPWSTR message,WORD cap,WORD *n){
    return configure_driver(TRUE,parent,request,driver,args,message,cap,n,FALSE);
}
BOOL WINAPI aj_SQLConfigDriver(HWND parent,WORD request,LPCSTR driver,LPCSTR args,LPSTR message,WORD cap,WORD *n){
    return configure_driver(FALSE,parent,request,driver,args,message,cap,n,FALSE);
}
