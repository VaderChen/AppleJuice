/* 最後一個使用者才解除驅動註冊。設定 DLL 可重入安裝程式，回呼期間釋放安裝鎖。 */
typedef struct {HKEY hive;WCHAR name[SQL_MAX_DSN_LENGTH+1];WCHAR *section;} DriverSource;
typedef struct {DriverSource *items;DWORD count,capacity;BOOL owns_default;} DriverSources;

static void free_sources(DriverSources *sources){
    for(DWORD i=0;i<sources->count;++i)release(sources->items[i].section);
    release(sources->items);*sources=(DriverSources){0};
}
static DWORD registry_removal_error(LSTATUS status){
    return registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_REQUEST_FAILED;
}
static DWORD add_source(DriverSources *sources,HKEY hive,const WCHAR *name){
    if(sources->count==sources->capacity){
        DWORD next=sources->capacity?sources->capacity*2:8;
        SIZE_T bytes;
        if(next<=sources->capacity || __builtin_mul_overflow((SIZE_T)next,sizeof(DriverSource),&bytes))return ODBC_ERROR_OUT_OF_MEM;
        DriverSource *items=sources->items?HeapReAlloc(GetProcessHeap(),0,sources->items,bytes):allocate(bytes);
        if(!items)return ODBC_ERROR_OUT_OF_MEM;
        sources->items=items;sources->capacity=next;
    }
    DriverSource *item=&sources->items[sources->count];
    item->section=profile_key(data_source_file,name);
    if(!item->section)return ODBC_ERROR_OUT_OF_MEM;
    item->hive=hive;
    for(unsigned i=0;(item->name[i]=name[i])!=0;++i){}
    ++sources->count;return 0;
}
/* 一般 DSN 用清單中的驅動描述識別。不同驅動可共用同一個 DLL。 */
static DWORD collect_hive_sources(DriverSources *sources,HKEY hive,const WCHAR *driver){
    HKEY key;LSTATUS status=RegOpenKeyExW(hive,data_source_list,0,KEY_QUERY_VALUE,&key);
    if(absent(status))return 0;
    if(status!=ERROR_SUCCESS)return registry_removal_error(status);
    DWORD error=0;
    for(DWORD index=0;!error;++index){
        WCHAR name[SQL_MAX_DSN_LENGTH+1];DWORD units=SQL_MAX_DSN_LENGTH+1,type=0;
        status=RegEnumValueW(key,index,name,&units,NULL,&type,NULL,NULL);
        if(status==ERROR_NO_MORE_ITEMS)break;
        if(status==ERROR_MORE_DATA)continue; /* 長度超過 Windows DSN 上限。 */
        if(status!=ERROR_SUCCESS){error=registry_removal_error(status);break;}
        if(type!=REG_SZ || !valid_dsn(name) || equal_option(name,L"Default") || equal_option(name,L"ODBC Data Sources"))continue;
        WCHAR *value=NULL;
        status=registry_string(key,NULL,name,&value);
        if(status==ERROR_SUCCESS){
            if(equal_option(value,driver))error=add_source(sources,hive,name);
        }else if(!absent(status))error=registry_removal_error(status);
        release(value);
    }
    RegCloseKey(key);return error;
}
static DWORD collect_driver_sources(DriverSources *sources,const WCHAR *driver,const WCHAR *section){
    WCHAR *description=NULL,*library=NULL;
    LSTATUS status=registry_string(HKEY_LOCAL_MACHINE,default_driver,L"Driver",&description);
    if(status!=ERROR_SUCCESS && !absent(status))return registry_removal_error(status);
    sources->owns_default=description && equal_option(description,driver);
    BOOL check_default=!description || sources->owns_default;
    release(description);
    if(check_default){
        status=registry_string(HKEY_LOCAL_MACHINE,section,L"Driver",&library);
        if(status!=ERROR_SUCCESS)return registry_removal_error(status);
    }
    const HKEY hives[]={HKEY_CURRENT_USER,HKEY_LOCAL_MACHINE};
    DWORD error=0;
    for(unsigned i=0;i<2 && !error;++i){
        error=collect_hive_sources(sources,hives[i],driver);
        if(!error && check_default){
            WCHAR *path=NULL;
            status=registry_string(hives[i],default_source,L"Driver",&path);
            if(status==ERROR_SUCCESS){
                if((library[0] || sources->owns_default) && equal_option(path,library))error=add_source(sources,hives[i],L"Default");
            }else if(!absent(status))error=registry_removal_error(status);
            release(path);
        }
    }
    release(library);return error;
}
static DWORD delete_driver(const WCHAR *driver,const WCHAR *section,const DriverSources *sources){
    if(sources->count>(UINT32_MAX-3)/2)return ODBC_ERROR_OUT_OF_MEM;
    DWORD capacity=2*sources->count+3;
    SIZE_T bytes;
    if(__builtin_mul_overflow((SIZE_T)capacity,sizeof(AjRegistryChange),&bytes))return ODBC_ERROR_OUT_OF_MEM;
    AjRegistryChange *changes=allocate(bytes);
    if(!changes)return ODBC_ERROR_OUT_OF_MEM;
    DWORD n=0;
    for(DWORD i=0;i<sources->count;++i){
        const DriverSource *item=&sources->items[i];
        changes[n++]=remove_section(item->hive,item->section);
        changes[n++]=change_text(item->hive,data_source_list,item->name,NULL);
    }
    if(sources->owns_default)changes[n++]=remove_section(HKEY_LOCAL_MACHINE,default_driver);
    changes[n++]=remove_section(HKEY_LOCAL_MACHINE,section);
    changes[n++]=change_text(HKEY_LOCAL_MACHINE,driver_list,driver,NULL);
    LSTATUS status=ApplyRegistryChanges(changes,n,FALSE);
    release(changes);return status==ERROR_SUCCESS?0:registry_removal_error(status);
}
/* 同一個驅動的最後卸載只發一次回呼。核心物件隨程序結束釋放，大小寫不同的登錄名稱共用同一個標記。 */
static HANDLE reserve_uninstall(const WCHAR *driver){
    WCHAR upper[256];DWORD units=(DWORD)wide_length(driver);
    for(DWORD i=0;i<units;++i)upper[i]=driver[i];
    CharUpperBuffW(upper,units);
    uint64_t hash=UINT64_C(14695981039346656037);
    for(DWORD i=0;i<units;++i)hash=(hash^upper[i])*UINT64_C(1099511628211);
    WCHAR key[]=L"Global\\AppleJuice-ODBC-Remove-0000000000000000";
    for(unsigned i=0;i<16;++i){key[sizeof(key)/sizeof(WCHAR)-2-i]=L"0123456789ABCDEF"[hash&15];hash>>=4;}
    HANDLE guard=CreateEventW(NULL,TRUE,FALSE,key);
    if(guard && GetLastError()==ERROR_ALREADY_EXISTS){CloseHandle(guard);return NULL;}
    return guard;
}
static DWORD notify_removed_sources(const DriverSources *sources,const WCHAR *driver){
    for(DWORD i=0;i<sources->count;++i){
        const DriverSource *item=&sources->items[i];
        WCHAR attrs[4+SQL_MAX_DSN_LENGTH+2]=L"DSN=";
        for(unsigned j=0;item->name[j];++j)attrs[4+j]=item->name[j];
        WORD request=item->hive==HKEY_CURRENT_USER?ODBC_REMOVE_DSN:ODBC_REMOVE_SYS_DSN;
        if(!dispatch_source(TRUE,NULL,request,driver,attrs,TRUE))return ODBC_ERROR_REQUEST_FAILED;
    }
    return 0;
}
static DWORD remove_driver(BOOL wide,const void *original,const WCHAR *driver,BOOL remove_dsns,DWORD *result){
    if(!component_name(driver))return ODBC_ERROR_INVALID_NAME;
    WCHAR *section=profile_key(installer_file,driver);
    if(!section)return ODBC_ERROR_OUT_OF_MEM;
    HANDLE lock=lock_components(),guard=NULL;
    DWORD usage=0,error=lock?component_count(section,L"Driver",&usage):ODBC_ERROR_USAGE_UPDATE_FAILED;
    DriverSources sources={0};
    if(!error && usage<=1){
        guard=reserve_uninstall(driver);
        if(!guard)error=ODBC_ERROR_REQUEST_FAILED;
        else{
            unlock_components(lock);lock=NULL;
            if(!configure_driver(wide,NULL,ODBC_REMOVE_DRIVER,original,NULL,NULL,0,NULL,TRUE))error=ODBC_ERROR_REQUEST_FAILED;
            if(!error){
                lock=lock_components();
                error=lock?component_count(section,L"Driver",&usage):ODBC_ERROR_USAGE_UPDATE_FAILED;
            }
        }
        if(!error && remove_dsns && usage<=1){
            error=collect_driver_sources(&sources,driver,section);
            if(!error && sources.count){
                unlock_components(lock);lock=NULL;
                error=notify_removed_sources(&sources,driver);
                free_sources(&sources);
                if(!error){
                    lock=lock_components();
                    error=lock?component_count(section,L"Driver",&usage):ODBC_ERROR_USAGE_UPDATE_FAILED;
                    if(!error && usage<=1)error=collect_driver_sources(&sources,driver,section);
                }
            }
        }
    }
    if(!error){
        if(usage)--usage;
        if(usage){
            AjRegistryChange change=usage_change(section,&usage);
            if(commit_component(&change,1))error=ODBC_ERROR_USAGE_UPDATE_FAILED;
        }else error=delete_driver(driver,section,&sources);
        if(!error && result)*result=usage;
    }
    free_sources(&sources);
    if(guard)CloseHandle(guard);
    if(lock)unlock_components(lock);
    release(section);return error;
}
static BOOL remove_driver_entry(BOOL wide,const void *name,BOOL remove_dsns,DWORD *usage){
    begin_call();
    WCHAR *text=wide?NULL:convert_setup_text(FALSE,name,FALSE);
    if(!wide && name && !text)return failure(ODBC_ERROR_OUT_OF_MEM);
    DWORD error=remove_driver(wide,name,wide?name:text,remove_dsns,usage);release(text);
    if(!error)return TRUE;
    ErrorQueue *queue=FlsGetValue(error_slot);
    if(!queue || !queue->count || queue->records[queue->count-1].code!=error)failure(error);
    return FALSE;
}
BOOL WINAPI aj_SQLRemoveDriver(LPCSTR name,BOOL remove_dsns,DWORD *usage){return remove_driver_entry(FALSE,name,remove_dsns,usage);}
BOOL WINAPI aj_SQLRemoveDriverW(LPCWSTR name,BOOL remove_dsns,DWORD *usage){return remove_driver_entry(TRUE,name,remove_dsns,usage);}
