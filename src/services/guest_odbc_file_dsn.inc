#include "guest_odbc_file_path.h"
static BOOL valid_ini_part(const WCHAR *text,const WCHAR *forbidden){
    if(!text || !*text)return FALSE;
    for(;*text;++text)for(const WCHAR *f=forbidden;*f;++f)if(*text==*f)return FALSE;
    return TRUE;
}
static BOOL create_file_dsn(HANDLE handle,const WCHAR *section,const WCHAR *key,const WCHAR *value){
    const WCHAR *parts[]={L"\xfeff[",section,L"]\r\n",key,L"=",value,L"\r\n"};
    BOOL result=TRUE;
    for(unsigned i=0;result && i<sizeof(parts)/sizeof(*parts);++i){
        DWORD size=(DWORD)(wide_length(parts[i])*sizeof(WCHAR)),written=0;
        if(size)result=WriteFile(handle,parts[i],size,&written,NULL) && written==size;
    }
    if(!result){
        FILE_DISPOSITION_INFO deletion={TRUE};
        SetFileInformationByHandle(handle,FileDispositionInfo,&deletion,sizeof(deletion));
    }
    CloseHandle(handle);return result;
}
static BOOL write_file_dsn(const WCHAR *filename,const WCHAR *app,const WCHAR *key,const WCHAR *value){
    if(!valid_ini_part(app,L"[]\r\n") || (key && !valid_ini_part(key,L"=\r\n")) ||
       (!key && value) || (value && *value && !valid_ini_part(value,L"\r\n")))return failure(ODBC_ERROR_INVALID_REQUEST_TYPE);
    if(value && wide_length(value)>32767)return failure(ODBC_ERROR_INVALID_BUFF_LEN);
    WCHAR *path=file_dsn_path(filename);
    if(!path)return failure(ODBC_ERROR_INVALID_PATH);
    BOOL result=FALSE;
    if(value){
        /* 新檔直接寫入帶 BOM 的內容，匯出的寬字串可保留目前 ANSI 碼頁以外的字元。 */
        HANDLE h=CreateFileW(path,GENERIC_WRITE|DELETE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
        if(h!=INVALID_HANDLE_VALUE){
            result=create_file_dsn(h,app,key,value);
            release(path);return result?TRUE:failure(ODBC_ERROR_REQUEST_FAILED);
        }
        const DWORD error=GetLastError();
        if(error!=ERROR_FILE_EXISTS && error!=ERROR_ALREADY_EXISTS){
            release(path);return failure(ODBC_ERROR_INVALID_PATH);
        }
    }
    result=WritePrivateProfileStringW(app,key,value,path);
    release(path);return result?TRUE:failure(ODBC_ERROR_REQUEST_FAILED);
}
/* 列舉與純文字沿用同一個成長緩衝區，保留空值和「不存在」的區別。 */
static WCHAR *ini_text(const WCHAR *path,const WCHAR *section,const WCHAR *key,DWORD *length){
    const BOOL multi=key==NULL;
    for(DWORD capacity=256;capacity<=0x1000000;capacity*=2){
        WCHAR *text=allocate((SIZE_T)capacity*sizeof(WCHAR));
        if(!text)return NULL;
        DWORD n=GetPrivateProfileStringW(section,key,L"",text,capacity,path);
        if(n<capacity-(multi?2u:1u)){*length=n;return text;}
        release(text);
    }
    return NULL;
}
static BOOL ini_contains(const WCHAR *list,const WCHAR *wanted){
    while(*list){
        if(CompareStringOrdinal(list,-1,wanted,-1,TRUE)==CSTR_EQUAL)return TRUE;
        list+=wide_length(list)+1;
    }
    return FALSE;
}
static BOOL read_file_dsn(BOOL wide,const WCHAR *filename,const WCHAR *app,const WCHAR *key,
                          void *output,WORD capacity,WORD *length){
    if(!output || !capacity)return failure(ODBC_ERROR_INVALID_BUFF_LEN);
    if(length)*length=0;
    if(wide)((WCHAR *)output)[0]=0;else ((char *)output)[0]=0;
    if((!app && key) || (app && !*app) || (key && !*key))return failure(ODBC_ERROR_INVALID_REQUEST_TYPE);
    WCHAR *path=file_dsn_path(filename);
    if(!path)return failure(ODBC_ERROR_INVALID_PATH);
    const DWORD attributes=GetFileAttributesW(path);
    if(attributes==INVALID_FILE_ATTRIBUTES || (attributes&FILE_ATTRIBUTE_DIRECTORY)){
        release(path);return failure(ODBC_ERROR_INVALID_PATH);
    }
    DWORD n=0;WCHAR *text=ini_text(path,app,NULL,&n);
    if(text && key){
        BOOL found=ini_contains(text,key);release(text);
        if(!found){release(path);return failure(ODBC_ERROR_REQUEST_FAILED);}
        text=ini_text(path,app,key,&n);
    }else if(text){
        for(DWORD i=0;i<n;++i)if(!text[i])text[i]=L';';
    }
    release(path);
    if(!text)return failure(ODBC_ERROR_OUT_OF_MEM);
    const DWORD needed=copy_text(wide,output,capacity,text);
    release(text);if(length)*length=(WORD)(needed>UINT16_MAX?UINT16_MAX:needed);
    return needed<capacity?TRUE:failure(ODBC_ERROR_OUTPUT_STRING_TRUNCATED);
}
BOOL WINAPI aj_SQLWriteFileDSNW(LPCWSTR name,LPCWSTR app,LPCWSTR key,LPCWSTR value){
    begin_call();return write_file_dsn(name,app,key,value);
}
BOOL WINAPI aj_SQLWriteFileDSN(LPCSTR name,LPCSTR app,LPCSTR key,LPCSTR value){
    begin_call();WideArgs a;if(!convert_args(&a,name,app,key,value))return failure(ODBC_ERROR_OUT_OF_MEM);
    BOOL result=write_file_dsn(a.text[0],a.text[1],a.text[2],a.text[3]);free_args(&a);return result;
}
BOOL WINAPI aj_SQLReadFileDSNW(LPCWSTR name,LPCWSTR app,LPCWSTR key,LPWSTR out,WORD cap,WORD *n){
    begin_call();return read_file_dsn(TRUE,name,app,key,out,cap,n);
}
BOOL WINAPI aj_SQLReadFileDSN(LPCSTR name,LPCSTR app,LPCSTR key,LPSTR out,WORD cap,WORD *n){
    begin_call();WideArgs a;if(!convert_args(&a,name,app,key,NULL))return failure(ODBC_ERROR_OUT_OF_MEM);
    BOOL result=read_file_dsn(FALSE,a.text[0],a.text[1],a.text[2],out,cap,n);free_args(&a);return result;
}
