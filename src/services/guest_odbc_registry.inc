/* 設定模式套用於 ODBC.INI 及自訂設定。驅動程式與轉譯器的安裝資料由系統共用。 */
static const WCHAR installer_file[]=L"ODBCINST.INI";

static unsigned profile_hives(const WCHAR *file,HKEY hives[2]){
    UWORD mode=effective_mode();
    if(CompareStringOrdinal(file,-1,installer_file,-1,TRUE)==CSTR_EQUAL || mode==ODBC_SYSTEM_DSN){
        hives[0]=HKEY_LOCAL_MACHINE;return 1;
    }
    hives[0]=HKEY_CURRENT_USER;
    if(mode==ODBC_USER_DSN)return 1;
    hives[1]=HKEY_LOCAL_MACHINE;return 2;
}

typedef struct {
    void *data;
    DWORD capacity,used;
    BOOL wide;
} ProfileOutput;

static void *output_at(const ProfileOutput *out,DWORD index){
    if(out->wide)return (WCHAR *)out->data+index;
    return (char *)out->data+index;
}
static void output_zero(const ProfileOutput *out,DWORD index){
    if(out->wide)((WCHAR *)out->data)[index]=0;else ((char *)out->data)[index]=0;
}
static DWORD output_length(const ProfileOutput *out,DWORD from){
    if(out->wide)return (DWORD)wide_length(output_at(out,from));
    const char *s=output_at(out,from);DWORD n=0;while(s[n])++n;return n;
}
static void empty_list(ProfileOutput *out){
    out->used=0;output_zero(out,0);if(out->capacity>1)output_zero(out,1);
}
/* 設定鍵只傳回完整名稱，驅動程式清單允許截短最後一個名稱。兩種形式皆保留結尾。 */
static BOOL append_reg_name(ProfileOutput *out,const WCHAR *name,BOOL allow_partial){
    DWORD room=out->capacity-out->used;
    if(room<2)return FALSE;
    DWORD needed=copy_text(out->wide,NULL,0,name);
    if(needed>room-2 && !allow_partial)return FALSE;
    copy_text(out->wide,output_at(out,out->used),room-1,name);
    out->used+=output_length(out,out->used)+1;
    output_zero(out,out->used);
    return needed<=room-2;
}
static LSTATUS registry_names(HKEY root,const WCHAR *path,BOOL sections,BOOL allow_partial,ProfileOutput *out){
    HKEY key;
    LSTATUS status=RegOpenKeyExW(root,path,0,sections?KEY_ENUMERATE_SUB_KEYS:KEY_QUERY_VALUE,&key);
    if(status!=ERROR_SUCCESS)return status;
    DWORD capacity=128;
    WCHAR *name=allocate(capacity*sizeof(WCHAR));
    if(!name)status=ERROR_NOT_ENOUGH_MEMORY;
    for(DWORD index=0;status==ERROR_SUCCESS;){
        DWORD count=capacity;
        status=sections?RegEnumKeyExW(key,index,name,&count,NULL,NULL,NULL,NULL):
                        RegEnumValueW(key,index,name,&count,NULL,NULL,NULL,NULL);
        if(status==ERROR_MORE_DATA){
            if(capacity>=32768)break;
            capacity*=2;release(name);name=allocate(capacity*sizeof(WCHAR));
            status=name?ERROR_SUCCESS:ERROR_NOT_ENOUGH_MEMORY;
        }else if(status==ERROR_SUCCESS){
            ++index;
            if(count && !append_reg_name(out,name,allow_partial))break;
        }
    }
    release(name);RegCloseKey(key);
    return status==ERROR_NO_MORE_ITEMS?ERROR_SUCCESS:status;
}

static BOOL write_profile(const WCHAR *section,const WCHAR *entry,const WCHAR *value,const WCHAR *file){
    if(!section || !*section || !file || !*file)return failure(ODBC_ERROR_INVALID_STR);
    WCHAR *path=profile_key(file,section);
    if(!path)return failure(ODBC_ERROR_OUT_OF_MEM);
    HKEY hives[2];unsigned count=profile_hives(file,hives);
    LSTATUS status=ERROR_SUCCESS;
    SIZE_T n=value && entry?wide_length(value):0;
    if(n>=UINT32_MAX/sizeof(WCHAR)){release(path);return failure(ODBC_ERROR_INVALID_BUFF_LEN);}
    for(unsigned i=0;i<count;++i){
        if(!entry)status=RegDeleteTreeW(hives[i],path);
        else if(!value)status=RegDeleteKeyValueW(hives[i],path,entry);
        else status=RegSetKeyValueW(hives[i],path,entry,REG_SZ,value,(DWORD)((n+1)*sizeof(WCHAR)));
        if(status==ERROR_SUCCESS || registry_memory_error(status))break;
    }
    release(path);
    if(status==ERROR_SUCCESS || ((!entry || !value) && absent(status)))return TRUE;
    return failure(registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_WRITING_SYSINFO_FAILED);
}
static int read_profile(BOOL wide,const WCHAR *section,const WCHAR *entry,const WCHAR *fallback,
                        void *data,int capacity,const WCHAR *file){
    if(!data || capacity<=0)return 0;
    ProfileOutput out={data,(DWORD)capacity,0,wide};
    if(!section && entry){if(!wide)output_zero(&out,0);return 0;}
    if(!entry)empty_list(&out);else output_zero(&out,0);
    if(!fallback || !file || !*file || (section && !*section))return 0;
    WCHAR *path=profile_key(file,section);
    if(!path){failure(ODBC_ERROR_OUT_OF_MEM);return 0;}
    HKEY hives[2];unsigned count=profile_hives(file,hives);
    LSTATUS status=ERROR_SUCCESS;
    WCHAR *value=NULL;
    for(unsigned i=0;i<count;++i){
        if(entry)status=registry_string(hives[i],path,entry,&value);
        else {empty_list(&out);status=registry_names(hives[i],path,!section,FALSE,&out);}
        if(status==ERROR_SUCCESS || registry_memory_error(status))break;
    }
    release(path);
    if(registry_memory_error(status)){failure(ODBC_ERROR_OUT_OF_MEM);return 0;}
    if(!entry)return (int)out.used;
    copy_text(wide,data,(DWORD)capacity,value?value:fallback);release(value);
    return (int)output_length(&out,0);
}
BOOL WINAPI aj_SQLWritePrivateProfileStringW(LPCWSTR section,LPCWSTR entry,LPCWSTR value,LPCWSTR file){
    begin_call();return write_profile(section,entry,value,file);
}
BOOL WINAPI aj_SQLWritePrivateProfileString(LPCSTR section,LPCSTR entry,LPCSTR value,LPCSTR file){
    begin_call();WideArgs args;
    if(!convert_args(&args,section,entry,value,file))return failure(ODBC_ERROR_OUT_OF_MEM);
    BOOL ok=write_profile(args.text[0],args.text[1],args.text[2],args.text[3]);free_args(&args);return ok;
}
int WINAPI aj_SQLGetPrivateProfileStringW(LPCWSTR section,LPCWSTR entry,LPCWSTR fallback,LPWSTR data,int capacity,LPCWSTR file){
    begin_call();return read_profile(TRUE,section,entry,fallback,data,capacity,file);
}
int WINAPI aj_SQLGetPrivateProfileString(LPCSTR section,LPCSTR entry,LPCSTR fallback,LPSTR data,int capacity,LPCSTR file){
    begin_call();WideArgs args;
    if(!convert_args(&args,section,entry,fallback,file)){failure(ODBC_ERROR_OUT_OF_MEM);return 0;}
    int n=read_profile(FALSE,args.text[0],args.text[1],args.text[2],data,capacity,args.text[3]);free_args(&args);return n;
}
static BOOL installed_drivers(BOOL wide,void *data,WORD capacity,WORD *count){
    begin_call();
    if(!data || !capacity)return failure(ODBC_ERROR_INVALID_BUFF_LEN);
    ProfileOutput out={data,capacity,0,wide};empty_list(&out);
    LSTATUS status=registry_names(HKEY_LOCAL_MACHINE,L"SOFTWARE\\ODBC\\ODBCINST.INI\\ODBC Drivers",FALSE,TRUE,&out);
    if(status!=ERROR_SUCCESS)return failure(absent(status)?ODBC_ERROR_COMPONENT_NOT_FOUND:
                                            registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_GENERAL_ERR);
    if(count)*count=(WORD)(out.used?out.used+1:capacity<2?1:2);
    return TRUE;
}
BOOL WINAPI aj_SQLGetInstalledDriversW(LPWSTR data,WORD capacity,WORD *count){return installed_drivers(TRUE,data,capacity,count);}
BOOL WINAPI aj_SQLGetInstalledDrivers(LPSTR data,WORD capacity,WORD *count){return installed_drivers(FALSE,data,capacity,count);}
