#include "guest_registry_batch.h"
_Static_assert(sizeof(AjRegistryChange)==AjRegChangeFields*sizeof(void *),"登錄變更的客體 ABI");
__declspec(dllimport) LSTATUS WINAPI ApplyRegistryChanges(const AjRegistryChange *,DWORD,BOOL);

static const WCHAR data_source_file[]=L"ODBC.INI";
static const WCHAR data_source_list[]=L"SOFTWARE\\ODBC\\ODBC.INI\\ODBC Data Sources";
static const WCHAR default_source[]=L"SOFTWARE\\ODBC\\ODBC.INI\\Default";
static const WCHAR default_driver[]=L"SOFTWARE\\ODBC\\ODBCINST.INI\\Default";
static HANDLE lock_components(void);
static void unlock_components(HANDLE);

static AjRegistryChange remove_section(HKEY root,const WCHAR *path){
    return (AjRegistryChange){AjRegDeleteTree,(uintptr_t)root,(uintptr_t)path,0,0,0,0};
}
static AjRegistryChange change_text(HKEY root,const WCHAR *path,const WCHAR *name,const WCHAR *value){
    return (AjRegistryChange){value?AjRegSetValue:AjRegDeleteValue,(uintptr_t)root,(uintptr_t)path,(uintptr_t)name,
                              REG_SZ,(uintptr_t)value,value?(wide_length(value)+1)*sizeof(WCHAR):0};
}
static BOOL update_data_source(const WCHAR *name,const WCHAR *driver,BOOL write){
    if(!valid_dsn(name) || CompareStringOrdinal(name,-1,L"ODBC Data Sources",-1,TRUE)==CSTR_EQUAL)
        return failure(ODBC_ERROR_INVALID_DSN);
    WCHAR *driver_dll=NULL;
    if(write){
        if(!driver || !*driver || wide_length(driver)>255)return failure(ODBC_ERROR_INVALID_NAME);
        for(const WCHAR *p=driver;*p;++p)if(*p==L'\\')return failure(ODBC_ERROR_INVALID_NAME);
        WCHAR *driver_key=profile_key(installer_file,driver);
        if(!driver_key)return failure(ODBC_ERROR_OUT_OF_MEM);
        LSTATUS status=registry_string(HKEY_LOCAL_MACHINE,driver_key,L"Driver",&driver_dll);
        release(driver_key);
        /* Windows 也記錄尚未安裝的驅動描述，這時資料來源的 Driver 路徑為空字串。 */
        if(status!=ERROR_SUCCESS && !absent(status))return failure(registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_REQUEST_FAILED);
    }
    WCHAR *section=profile_key(data_source_file,name);
    if(!section){release(driver_dll);return failure(ODBC_ERROR_OUT_OF_MEM);}
    HKEY hives[2];unsigned count=profile_hives(data_source_file,hives);
    const BOOL is_default=CompareStringOrdinal(name,-1,L"Default",-1,TRUE)==CSTR_EQUAL;
    LSTATUS status=ERROR_SUCCESS;
    for(unsigned i=0;i<count;++i){
        AjRegistryChange changes[5];DWORD used=0;
        changes[used++]=remove_section(hives[i],section);
        if(write)changes[used++]=change_text(hives[i],section,L"Driver",driver_dll?driver_dll:L"");
        changes[used++]=change_text(hives[i],data_source_list,name,write && !is_default?driver:NULL);
        if(write && is_default){
            changes[used++]=remove_section(HKEY_LOCAL_MACHINE,default_driver);
            changes[used++]=change_text(HKEY_LOCAL_MACHINE,default_driver,L"Driver",driver);
        }
        status=ApplyRegistryChanges(changes,used,!write);
        if(status==ERROR_SUCCESS || registry_memory_error(status))break;
    }
    release(section);release(driver_dll);
    if(status==ERROR_SUCCESS || (!write && absent(status)))return TRUE;
    return failure(registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_REQUEST_FAILED);
}
static BOOL change_data_source(const WCHAR *name,const WCHAR *driver,BOOL write){
    HANDLE lock=lock_components();
    if(!lock)return failure(ODBC_ERROR_REQUEST_FAILED);
    BOOL ok=update_data_source(name,driver,write);
    unlock_components(lock);return ok;
}
BOOL WINAPI aj_SQLWriteDSNToIniW(LPCWSTR name,LPCWSTR driver){begin_call();return change_data_source(name,driver,TRUE);}
BOOL WINAPI aj_SQLWriteDSNToIni(LPCSTR name,LPCSTR driver){
    begin_call();WideArgs args;if(!convert_args(&args,name,driver,NULL,NULL))return failure(ODBC_ERROR_OUT_OF_MEM);
    BOOL ok=change_data_source(args.text[0],args.text[1],TRUE);free_args(&args);return ok;
}
BOOL WINAPI aj_SQLRemoveDSNFromIniW(LPCWSTR name){begin_call();return change_data_source(name,NULL,FALSE);}
BOOL WINAPI aj_SQLRemoveDSNFromIni(LPCSTR name){
    begin_call();WideArgs args;if(!convert_args(&args,name,NULL,NULL,NULL))return failure(ODBC_ERROR_OUT_OF_MEM);
    BOOL ok=change_data_source(args.text[0],NULL,FALSE);free_args(&args);return ok;
}
static BOOL remove_default_data_source(void){
    HKEY hives[2];unsigned count=profile_hives(data_source_file,hives);
    AjRegistryChange changes[5];DWORD used=0;
    for(unsigned i=0;i<count;++i){
        changes[used++]=remove_section(hives[i],default_source);
        changes[used++]=change_text(hives[i],data_source_list,L"Default",NULL);
    }
    changes[used++]=remove_section(HKEY_LOCAL_MACHINE,default_driver);
    HANDLE lock=lock_components();
    LSTATUS status=lock?ApplyRegistryChanges(changes,used,TRUE):ERROR_LOCK_FAILED;
    if(lock)unlock_components(lock);
    reset_setup_mode();
    return status==ERROR_SUCCESS?TRUE:failure(registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_REQUEST_FAILED);
}
BOOL WINAPI aj_SQLRemoveDefaultDataSource(void){begin_call();return remove_default_data_source();}
