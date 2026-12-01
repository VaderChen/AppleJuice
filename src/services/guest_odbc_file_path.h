#pragma once
/* File DSN 是 Windows 私有設定檔。把相對路徑先轉成絕對客體路徑，避免 INI 服務將它重新解釋為 Windows 系統目錄。 */
static WCHAR *file_dsn_path(const WCHAR *name){
    if(!name || !*name)return NULL;
    const SIZE_T n=wide_length(name);
    if(n>32767)return NULL;
    const BOOL needs_ext=n<4 || CompareStringOrdinal(name+n-4,4,L".dsn",4,TRUE)!=CSTR_EQUAL;
    BOOL bare=TRUE;
    for(SIZE_T i=0;i<n;++i)if(name[i]==L'\\' || name[i]==L'/' || name[i]==L':'){bare=FALSE;break;}
    WCHAR *directory=NULL;
    if(bare){
        static const WCHAR branch[]=L"SOFTWARE\\ODBC\\ODBC.INI\\ODBC File DSN";
        DWORD size=0;
        if(RegGetValueW(HKEY_LOCAL_MACHINE,branch,L"DefaultDSNDir",RRF_RT_REG_SZ,NULL,NULL,&size)==ERROR_SUCCESS && size>=2){
            directory=allocate(size+sizeof(WCHAR));
            if(!directory)return NULL;
            if(RegGetValueW(HKEY_LOCAL_MACHINE,branch,L"DefaultDSNDir",RRF_RT_REG_SZ,NULL,directory,&size)!=ERROR_SUCCESS){
                release(directory);directory=NULL;
            }
        }
    }
    SIZE_T prefix=directory?wide_length(directory):0;
    WCHAR *local=allocate((prefix+n+6)*sizeof(WCHAR));
    if(!local){release(directory);return NULL;}
    for(SIZE_T i=0;i<prefix;++i)local[i]=directory[i];
    release(directory);
    if(prefix && local[prefix-1]!=L'\\' && local[prefix-1]!=L'/')local[prefix++]=L'\\';
    for(SIZE_T i=0;i<=n;++i)local[prefix+i]=name[i];
    if(needs_ext)for(unsigned i=0;i<5;++i)local[prefix+n+i]=L".dsn"[i];
    DWORD needed=GetFullPathNameW(local,0,NULL,NULL);
    WCHAR *full=needed?allocate((SIZE_T)needed*sizeof(WCHAR)):NULL;
    if(full){
        DWORD written=GetFullPathNameW(local,needed,full,NULL);
        if(!written || written>=needed){release(full);full=NULL;}
    }
    release(local);return full;
}
