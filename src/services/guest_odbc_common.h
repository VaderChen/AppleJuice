#pragma once
/* 兩個 ODBC 客體模組共用 Windows 字碼頁、緩衝區長度與登錄路徑。 */
static inline void *allocate(SIZE_T size){return HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,size);}
static inline void release(void *p){if(p)HeapFree(GetProcessHeap(),0,p);}
static inline SIZE_T wide_length(const WCHAR *s){SIZE_T n=0;while(s[n])++n;return n;}
static inline WCHAR *duplicate(const WCHAR *s){
    SIZE_T n=wide_length(s)+1;
    WCHAR *p=allocate(n*sizeof(WCHAR));
    if(p)for(SIZE_T i=0;i<n;++i)p[i]=s[i];
    return p;
}

/* 回傳完整長度，只有足夠容納終止符號的完整字元才寫入；ANSI 長度以客體碼頁計算。 */
static inline DWORD copy_chars(BOOL wide,void *output,DWORD capacity,const WCHAR *text,DWORD length){
    DWORD needed=length;
    if(!wide && length)needed=(DWORD)WideCharToMultiByte(CP_ACP,0,text,(int)length,NULL,0,NULL,NULL);
    if(!output || !capacity)return needed;
    DWORD fit=length;
    if(wide){
        if(fit>=capacity)fit=capacity-1;
        if(fit<length && fit && text[fit-1]>=0xd800 && text[fit-1]<=0xdbff && text[fit]>=0xdc00 && text[fit]<=0xdfff)--fit;
        WCHAR *dest=output;for(DWORD i=0;i<fit;++i)dest[i]=text[i];dest[fit]=0;
    }else{
        if(needed>=capacity){
            DWORD low=0,high=length;
            while(low<high){
                const DWORD middle=low+(high-low+1)/2;
                const int bytes=WideCharToMultiByte(CP_ACP,0,text,(int)middle,NULL,0,NULL,NULL);
                if(bytes>0 && (DWORD)bytes<capacity)low=middle;else high=middle-1;
            }
            fit=low;
            if(fit<length && fit && text[fit-1]>=0xd800 && text[fit-1]<=0xdbff && text[fit]>=0xdc00 && text[fit]<=0xdfff)--fit;
        }
        char *dest=output;
        int bytes=fit?WideCharToMultiByte(CP_ACP,0,text,(int)fit,dest,(int)(capacity-1),NULL,NULL):0;
        dest[bytes]=0;
    }
    return needed;
}
static inline DWORD copy_text(BOOL wide,void *output,DWORD capacity,const WCHAR *text){
    return copy_chars(wide,output,capacity,text,(DWORD)wide_length(text));
}

static inline WCHAR *profile_key(const WCHAR *file,const WCHAR *section){
    const WCHAR prefix[]=L"SOFTWARE\\ODBC\\";
    SIZE_T pos=0,n=wide_length(file),s=section?wide_length(section):0;
    if(n>32767 || s>32767 || n+s+sizeof(prefix)/sizeof(WCHAR)+1>32767)return NULL;
    WCHAR *path=allocate((sizeof(prefix)/sizeof(WCHAR)+n+s+1)*sizeof(WCHAR));
    if(path){
        for(SIZE_T i=0;prefix[i];++i)path[pos++]=prefix[i];
        for(SIZE_T i=0;i<n;++i)path[pos++]=file[i];
        if(section){path[pos++]=L'\\';for(SIZE_T i=0;i<s;++i)path[pos++]=section[i];}
        path[pos]=0;
    }
    return path;
}

static inline BOOL absent(LSTATUS status){return status==ERROR_FILE_NOT_FOUND || status==ERROR_PATH_NOT_FOUND;}
static inline BOOL registry_memory_error(LSTATUS status){return status==ERROR_NOT_ENOUGH_MEMORY || status==ERROR_OUTOFMEMORY;}

/* 兩次查詢間資料可能變長。RegGetValue 確保所傳回的 REG_SZ 有終止符號。 */
static inline LSTATUS registry_string(HKEY root,const WCHAR *path,const WCHAR *entry,WCHAR **result){
    *result=NULL;
    for(;;){
        DWORD bytes=0;
        LSTATUS status=RegGetValueW(root,path,entry,RRF_RT_REG_SZ,NULL,NULL,&bytes);
        if(status!=ERROR_SUCCESS)return status;
        if(bytes>INT32_MAX)return ERROR_NOT_ENOUGH_MEMORY;
        WCHAR *value=allocate((SIZE_T)bytes+sizeof(WCHAR));
        if(!value)return ERROR_NOT_ENOUGH_MEMORY;
        status=RegGetValueW(root,path,entry,RRF_RT_REG_SZ,NULL,value,&bytes);
        if(status==ERROR_SUCCESS){*result=value;return status;}
        release(value);
        if(status!=ERROR_MORE_DATA)return status;
    }
}

