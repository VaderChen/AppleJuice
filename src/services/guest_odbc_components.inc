static const WCHAR core_section[]=L"SOFTWARE\\ODBC\\ODBCINST.INI\\ODBC Core";
static const WCHAR driver_list[]=L"SOFTWARE\\ODBC\\ODBCINST.INI\\ODBC Drivers";
static const WCHAR translator_list[]=L"SOFTWARE\\ODBC\\ODBCINST.INI\\ODBC Translators";
static BOOL equal_option(const WCHAR *a,const WCHAR *b){return CompareStringOrdinal(a,-1,b,-1,TRUE)==CSTR_EQUAL;}

/* 同一安裝元件的既有位置、引用計數與批次登錄提交必須使用同一個快照。 */
static HANDLE lock_components(void){
    HANDLE lock=CreateMutexW(NULL,FALSE,L"Global\\AppleJuice-ODBC-Installer");
    if(lock){
        DWORD status=WaitForSingleObject(lock,INFINITE);
        if(status==WAIT_OBJECT_0 || status==WAIT_ABANDONED)return lock;
        CloseHandle(lock);
    }
    return NULL;
}
static void unlock_components(HANDLE lock){ReleaseMutex(lock);CloseHandle(lock);}
static DWORD read_usage(const WCHAR *path,BOOL *present,DWORD *usage){
    HKEY key;*present=FALSE;*usage=0;
    LSTATUS status=RegOpenKeyExW(HKEY_LOCAL_MACHINE,path,0,KEY_QUERY_VALUE,&key);
    if(absent(status))return 0;
    if(status==ERROR_SUCCESS){
        *present=TRUE;
        DWORD size=sizeof(*usage);
        status=RegGetValueW(key,NULL,L"UsageCount",RRF_RT_REG_DWORD,NULL,usage,&size);
        RegCloseKey(key);
        if(absent(status)){*usage=1;return 0;}
        if(status==ERROR_SUCCESS && size==sizeof(*usage))return 0;
    }
    return registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_USAGE_UPDATE_FAILED;
}
static AjRegistryChange usage_change(const WCHAR *path,const DWORD *value){
    return (AjRegistryChange){AjRegSetValue,(uintptr_t)HKEY_LOCAL_MACHINE,(uintptr_t)path,(uintptr_t)L"UsageCount",
                              REG_DWORD,(uintptr_t)value,sizeof(*value)};
}
static DWORD commit_component(const AjRegistryChange *changes,DWORD count){
    LSTATUS status=ApplyRegistryChanges(changes,count,FALSE);
    if(status==ERROR_SUCCESS)return 0;
    return registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_WRITING_SYSINFO_FAILED;
}
static DWORD component_value(const WCHAR *section,const WCHAR *name,BOOL *present){
    DWORD bytes=0;
    LSTATUS status=RegGetValueW(HKEY_LOCAL_MACHINE,section,name,RRF_RT_REG_SZ,NULL,NULL,&bytes);
    *present=status==ERROR_SUCCESS;
    if(*present || absent(status))return 0;
    return registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_REQUEST_FAILED;
}
static DWORD component_count(const WCHAR *section,const WCHAR *kind,DWORD *usage){
    BOOL exists;
    DWORD error=read_usage(section,&exists,usage);
    if(!error && exists)error=component_value(section,kind,&exists);
    return error?error:exists?0:ODBC_ERROR_COMPONENT_NOT_FOUND;
}
static BOOL separator(WCHAR c){return c==L'\\' || c==L'/';}
static BOOL absolute_path(const WCHAR *path){
    return path && *path && ((separator(path[0]) && separator(path[1])) ||
        (((path[0]>=L'A' && path[0]<=L'Z') || (path[0]>=L'a' && path[0]<=L'z')) && path[1]==L':' && separator(path[2])));
}
static WCHAR *system_directory(void){
    UINT needed=GetSystemDirectoryW(NULL,0);
    WCHAR *path=needed?allocate((SIZE_T)needed*sizeof(WCHAR)):NULL;
    if(path){
        UINT size=GetSystemDirectoryW(path,needed);
        if(!size || size>=needed){release(path);path=NULL;}
    }
    return path;
}
static WCHAR *library_path(const WCHAR *dir,const WCHAR *filename){
    if(absolute_path(filename))return duplicate(filename);
    SIZE_T n=wide_length(dir),f=wide_length(filename);
    if(n>32767 || f>32767 || n+f+1>32767)return NULL;
    WCHAR *path=allocate((n+f+2)*sizeof(WCHAR));
    if(path){
        for(SIZE_T i=0;i<n;++i)path[i]=dir[i];
        if(n && !separator(path[n-1]))path[n++]=L'\\';
        for(SIZE_T i=0;i<=f;++i)path[n+i]=filename[i];
    }
    return path;
}
static DWORD target_directory(const WCHAR *section,const WCHAR *main_name,BOOL installed,const WCHAR *input,WCHAR **out){
    *out=NULL;
    if(installed){
        WCHAR *old=NULL;
        LSTATUS status=registry_string(HKEY_LOCAL_MACHINE,section,main_name,&old);
        if(status==ERROR_SUCCESS && absolute_path(old)){
            SIZE_T cut=wide_length(old);while(cut && !separator(old[cut-1]))--cut;
            if(cut){
                if(cut>3 || old[1]!=L':')--cut;
                old[cut]=0;*out=old;return 0;
            }
        }
        release(old);
        if(status!=ERROR_SUCCESS && !absent(status))return registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_INVALID_PATH;
    }
    if(input && (!absolute_path(input) || wide_length(input)>32767))return ODBC_ERROR_INVALID_PATH;
    *out=input?duplicate(input):system_directory();
    return *out?0:ODBC_ERROR_OUT_OF_MEM;
}
static DWORD output_directory(BOOL wide,const WCHAR *path,void *out,WORD capacity,WORD *length,BOOL complete){
    DWORD n=copy_text(wide,out,capacity,path);
    if(length)*length=(WORD)(n>UINT16_MAX?UINT16_MAX:n);
    if(complete && (!out || n>=capacity))return ODBC_ERROR_INVALID_BUFF_LEN;
    return 0;
}
static DWORD adjust_manager(BOOL install,DWORD *result){
    BOOL exists;DWORD usage;
    DWORD error=read_usage(core_section,&exists,&usage);
    if(error)return error;
    if(!install && !exists)return ODBC_ERROR_COMPONENT_NOT_FOUND;
    if(install && usage==UINT32_MAX)return ODBC_ERROR_USAGE_UPDATE_FAILED;
    DWORD next=install?usage+1:usage?usage-1:0;
    AjRegistryChange change=next?usage_change(core_section,&next):remove_section(HKEY_LOCAL_MACHINE,core_section);
    error=commit_component(&change,1);
    if(!error && result)*result=next;
    return error;
}
static BOOL install_manager(BOOL wide,void *out,WORD capacity,WORD *length){
    begin_call();
    if(!out || capacity<MAX_PATH)return failure(ODBC_ERROR_INVALID_BUFF_LEN);
    WCHAR *path=system_directory();
    if(!path)return failure(ODBC_ERROR_OUT_OF_MEM);
    DWORD error=output_directory(wide,path,out,capacity,length,TRUE);release(path);
    if(!error){
        HANDLE lock=lock_components();
        if(!lock)error=ODBC_ERROR_USAGE_UPDATE_FAILED;
        else{error=adjust_manager(TRUE,NULL);unlock_components(lock);}
    }
    return !error || failure(error);
}
BOOL WINAPI aj_SQLInstallDriverManager(LPSTR out,WORD capacity,WORD *length){return install_manager(FALSE,out,capacity,length);}
BOOL WINAPI aj_SQLInstallDriverManagerW(LPWSTR out,WORD capacity,WORD *length){return install_manager(TRUE,out,capacity,length);}
BOOL WINAPI aj_SQLRemoveDriverManager(DWORD *result){
    begin_call();HANDLE lock=lock_components();
    if(!lock)return failure(ODBC_ERROR_USAGE_UPDATE_FAILED);
    DWORD error=adjust_manager(FALSE,result);unlock_components(lock);return !error || failure(error);
}

typedef struct {WCHAR *entry,*value,*resolved;} InstallField;
typedef struct {const WCHAR *description,*main_name;InstallField *fields;DWORD count;} InstallSpec;
static void free_spec(InstallSpec *spec){
    for(DWORD i=0;i<spec->count;++i){release(spec->fields[i].entry);release(spec->fields[i].resolved);}
    release(spec->fields);
}
static BOOL component_name(const WCHAR *name){
    if(!name || !*name || wide_length(name)>255)return FALSE;
    for(const WCHAR *p=name;*p;++p)if(*p==L'\\')return FALSE;
    return !equal_option(name,L"ODBC Drivers") && !equal_option(name,L"ODBC Translators") &&
           !equal_option(name,L"ODBC Core") && !equal_option(name,L"Default");
}
static DWORD parse_spec(InstallSpec *spec,const WCHAR *list,BOOL translator){
    if(!component_name(list))return ODBC_ERROR_INVALID_NAME;
    spec->description=list;spec->main_name=translator?L"Translator":L"Driver";
    const WCHAR *first=list+wide_length(list)+1;
    SIZE_T count=0;
    for(const WCHAR *p=first;*p;p+=wide_length(p)+1)++count;
    if(!count)return ODBC_ERROR_INVALID_KEYWORD_VALUE;
    if(count>UINT32_MAX-2 || count>SIZE_MAX/sizeof(InstallField))return ODBC_ERROR_OUT_OF_MEM;
    spec->fields=allocate(count*sizeof(InstallField));
    if(!spec->fields)return ODBC_ERROR_OUT_OF_MEM;
    for(const WCHAR *p=first;*p;p+=wide_length(p)+1){
        InstallField *field=&spec->fields[spec->count++];
        field->entry=duplicate(p);
        if(!field->entry)return ODBC_ERROR_OUT_OF_MEM;
        WCHAR *split=field->entry;while(*split && *split!=L'=')++split;
        if(!*split || split==field->entry)return ODBC_ERROR_INVALID_KEYWORD_VALUE;
        *split++=0;field->value=split;
        if(spec->count==1 && (!equal_option(field->entry,spec->main_name) || !*split))return ODBC_ERROR_INVALID_KEYWORD_VALUE;
        if(equal_option(field->entry,L"Setup") && !*split)return ODBC_ERROR_INVALID_KEYWORD_VALUE;
    }
    return 0;
}
static DWORD write_component(InstallSpec *spec,BOOL translator,const WCHAR *section,const WCHAR *dir,DWORD usage){
    if((SIZE_T)spec->count+2>SIZE_MAX/sizeof(AjRegistryChange))return ODBC_ERROR_OUT_OF_MEM;
    AjRegistryChange *changes=allocate(((SIZE_T)spec->count+2)*sizeof(*changes));
    if(!changes)return ODBC_ERROR_OUT_OF_MEM;
    DWORD count=0,error=0;
    for(DWORD i=0;i<spec->count;++i){
        InstallField *field=&spec->fields[i];
        if(equal_option(field->entry,L"UsageCount"))continue;
        const WCHAR *value=field->value;
        if(equal_option(field->entry,spec->main_name) || equal_option(field->entry,L"Setup")){
            field->resolved=library_path(dir,value);
            if(!field->resolved){error=ODBC_ERROR_INVALID_PATH;break;}
            value=field->resolved;
        }
        changes[count++]=change_text(HKEY_LOCAL_MACHINE,section,field->entry,value);
    }
    if(!error){
        changes[count++]=usage_change(section,&usage);
        changes[count++]=change_text(HKEY_LOCAL_MACHINE,translator?translator_list:driver_list,spec->description,L"Installed");
        error=commit_component(changes,count);
    }
    release(changes);return error;
}
static DWORD install_spec(BOOL wide,BOOL translator,InstallSpec *spec,const WCHAR *dir,void *out,WORD cap,
                          WORD *length,WORD request,DWORD *result){
    WCHAR *section=profile_key(installer_file,spec->description),*selected=NULL;
    if(!section)return ODBC_ERROR_OUT_OF_MEM;
    BOOL exists,installed=FALSE;DWORD usage;
    DWORD error=read_usage(section,&exists,&usage);
    if(!error && exists)error=component_value(section,spec->main_name,&installed);
    if(!error && exists && !installed){
        BOOL other=FALSE;
        error=component_value(section,translator?L"Driver":L"Translator",&other);
        if(!error && other)error=ODBC_ERROR_INVALID_NAME;
    }
    if(!error)error=target_directory(section,spec->main_name,installed,dir,&selected);
    if(!error)error=output_directory(wide,selected,out,cap,length,request==ODBC_INSTALL_COMPLETE);
    if(!error && request==ODBC_INSTALL_COMPLETE){
        if(usage==UINT32_MAX)error=ODBC_ERROR_USAGE_UPDATE_FAILED;
        else if(installed){
            ++usage;
            AjRegistryChange changes[]={usage_change(section,&usage),
                change_text(HKEY_LOCAL_MACHINE,translator?translator_list:driver_list,spec->description,L"Installed")};
            error=commit_component(changes,2);
        }else error=write_component(spec,translator,section,selected,++usage);
    }
    if(!error && result)*result=usage;
    release(selected);release(section);return error;
}
#include "guest_odbc_component_inf.inc"

static BOOL install_component(BOOL wide,BOOL translator,const void *inf,const void *list,const void *dir,void *out,WORD cap,
                              WORD *length,WORD request,DWORD *result){
    begin_call();
    if(request!=ODBC_INSTALL_INQUIRY && request!=ODBC_INSTALL_COMPLETE)return failure(ODBC_ERROR_INVALID_REQUEST_TYPE);
    if(request==ODBC_INSTALL_COMPLETE && (!out || !cap))return failure(ODBC_ERROR_INVALID_BUFF_LEN);
    WCHAR *items=wide?NULL:convert_setup_text(FALSE,list,inf==NULL),*path=wide?NULL:convert_setup_text(FALSE,dir,FALSE);
    WCHAR *filename=wide?NULL:convert_setup_text(FALSE,inf,FALSE);
    const WCHAR *description=wide?list:items;
    InstallSpec spec={0};
    DWORD error=!wide && ((list && !items) || (dir && !path) || (inf && !filename))?ODBC_ERROR_OUT_OF_MEM:0;
    if(!error)error=inf?inf_component(&spec,wide?inf:filename,description,translator):parse_spec(&spec,description,translator);
    if(!error){
        HANDLE lock=lock_components();
        if(!lock)error=ODBC_ERROR_USAGE_UPDATE_FAILED;
        else{
            error=install_spec(wide,translator,&spec,wide?dir:path,out,cap,length,request,result);
            unlock_components(lock);
        }
    }
    free_spec(&spec);release(filename);release(items);release(path);return !error || failure(error);
}
#define COMPONENT_INSTALL(name,chars,wide,translator) \
    BOOL WINAPI aj_##name(const chars *list,const chars *dir,chars *out,WORD cap,WORD *n,WORD request,DWORD *usage){ \
        return install_component(wide,translator,NULL,list,dir,out,cap,n,request,usage); \
    }
COMPONENT_INSTALL(SQLInstallDriverEx,char,FALSE,FALSE)
COMPONENT_INSTALL(SQLInstallDriverExW,WCHAR,TRUE,FALSE)
COMPONENT_INSTALL(SQLInstallTranslatorEx,char,FALSE,TRUE)
COMPONENT_INSTALL(SQLInstallTranslatorExW,WCHAR,TRUE,TRUE)
#undef COMPONENT_INSTALL
BOOL WINAPI aj_SQLInstallDriver(LPCSTR inf,LPCSTR items,LPSTR out,WORD cap,WORD *n){
    return install_component(FALSE,FALSE,inf,items,NULL,out,cap,n,ODBC_INSTALL_COMPLETE,NULL);
}
BOOL WINAPI aj_SQLInstallDriverW(LPCWSTR inf,LPCWSTR items,LPWSTR out,WORD cap,WORD *n){
    return install_component(TRUE,FALSE,inf,items,NULL,out,cap,n,ODBC_INSTALL_COMPLETE,NULL);
}
BOOL WINAPI aj_SQLInstallTranslator(LPCSTR inf,LPCSTR items,LPCSTR dir,LPSTR out,WORD cap,WORD *n,WORD request,DWORD *usage){
    return install_component(FALSE,TRUE,inf,items,dir,out,cap,n,request,usage);
}
BOOL WINAPI aj_SQLInstallTranslatorW(LPCWSTR inf,LPCWSTR items,LPCWSTR dir,LPWSTR out,WORD cap,WORD *n,WORD request,DWORD *usage){
    return install_component(TRUE,TRUE,inf,items,dir,out,cap,n,request,usage);
}
static DWORD remove_translator(const WCHAR *name,DWORD *result){
    if(!component_name(name))return ODBC_ERROR_INVALID_NAME;
    WCHAR *section=profile_key(installer_file,name);
    if(!section)return ODBC_ERROR_OUT_OF_MEM;
    DWORD usage,error=component_count(section,L"Translator",&usage);
    if(!error){
        if(usage)--usage;
        AjRegistryChange changes[2];DWORD n=0;
        if(usage)changes[n++]=usage_change(section,&usage);
        else{
            changes[n++]=remove_section(HKEY_LOCAL_MACHINE,section);
            changes[n++]=change_text(HKEY_LOCAL_MACHINE,translator_list,name,NULL);
        }
        error=commit_component(changes,n);
    }
    if(!error && result)*result=usage;
    release(section);return error;
}
static BOOL remove_translator_entry(BOOL wide,const void *name,DWORD *usage){
    begin_call();WCHAR *converted=wide?NULL:convert_setup_text(FALSE,name,FALSE);
    if(!wide && name && !converted)return failure(ODBC_ERROR_OUT_OF_MEM);
    HANDLE lock=lock_components();DWORD error=ODBC_ERROR_USAGE_UPDATE_FAILED;
    if(lock){error=remove_translator(wide?name:converted,usage);unlock_components(lock);}
    release(converted);return !error || failure(error);
}
BOOL WINAPI aj_SQLRemoveTranslator(LPCSTR name,DWORD *usage){return remove_translator_entry(FALSE,name,usage);}
BOOL WINAPI aj_SQLRemoveTranslatorW(LPCWSTR name,DWORD *usage){return remove_translator_entry(TRUE,name,usage);}
