#include "guest_odbc_file_path.h"
static const DmError dialog_error={L"IM008",L"IM008",L"[AppleJuice][ODBC Driver Manager] Dialog failed"};
static const DmError invalid_file_dsn={L"IM014",L"IM014",L"[AppleJuice][ODBC Driver Manager] Invalid name of File DSN"};
static const DmError unreadable_file_dsn={L"HY000",L"S1000",L"[AppleJuice][ODBC Driver Manager] File DSN could not be read"};
static const DmError save_failed={L"01S08",L"01S08",L"[AppleJuice][ODBC Driver Manager] Error saving File DSN"};
static const DmError save_keyword={L"01S09",L"01S09",L"[AppleJuice][ODBC Driver Manager] Invalid SAVEFILE keyword"};
typedef struct {Catalog list;WCHAR selected[SQL_MAX_DSN_LENGTH+1];} SourceDialog;
static INT_PTR CALLBACK data_source_dialog(HWND dialog,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){
        SourceDialog *s=(void*)l;SetWindowLongPtrW(dialog,DWLP_USER,(LONG_PTR)s);
        for(SIZE_T i=0;i<s->list.count;++i){
            const WCHAR *name=s->list.rows[i].name;
            if(wide_length(name)<=SQL_MAX_DSN_LENGTH && !equal_name(name,L"Default"))
                SendDlgItemMessageW(dialog,1001,LB_ADDSTRING,0,(LPARAM)name);
        }
        SendDlgItemMessageW(dialog,1001,LB_SETCURSEL,0,0);return TRUE;
    }
    if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(w)==IDCANCEL)){EndDialog(dialog,IDCANCEL);return TRUE;}
    if(msg==WM_COMMAND && (LOWORD(w)==IDOK || (LOWORD(w)==1001 && HIWORD(w)==LBN_DBLCLK))){
        SourceDialog *s=(void*)GetWindowLongPtrW(dialog,DWLP_USER);
        LRESULT ix=SendDlgItemMessageW(dialog,1001,LB_GETCURSEL,0,0);
        if(s && ix!=LB_ERR)SendDlgItemMessageW(dialog,1001,LB_GETTEXT,(WPARAM)ix,(LPARAM)s->selected);
        EndDialog(dialog,IDOK);return TRUE;
    }
    return FALSE;
}
static SQLRETURN select_source(HWND owner,ConnectionFields *fields,const DmError **error){
    SourceDialog dialog={0};
    LSTATUS status=load_catalog(&dialog.list,FALSE,SQL_FETCH_FIRST);
    if(status){*error=registry_memory_error(status)?&no_memory:&system_error;return SQL_ERROR;}
    INT_PTR result=DialogBoxParamW(GetModuleHandleW(L"odbc32.dll"),MAKEINTRESOURCEW(101),owner,data_source_dialog,(LPARAM)&dialog);
    clear_catalog(&dialog.list);
    if(result==IDCANCEL)return SQL_NO_DATA;
    if(result!=IDOK){*error=&dialog_error;return SQL_ERROR;}
    if(!append_field(fields,L"DSN",dialog.selected[0]?dialog.selected:L"DEFAULT")){*error=&no_memory;return SQL_ERROR;}
    return SQL_SUCCESS;
}
static BOOL filename_valid(const WCHAR *s){
    if(!s || !*s)return FALSE;
    for(SIZE_T i=0;s[i];++i){
        WCHAR c=s[i];
        if(c<32 || c=='<' || c=='>' || c=='"' || c=='|' || c=='?' || c=='*' || (c==':' && i!=1))return FALSE;
        if(!s[i+1] && (c=='/' || c=='\\' || c==':'))return FALSE;
    }
    return TRUE;
}
static SQLRETURN select_dsn_file(HWND owner,BOOL save,SQLUSMALLINT completion,const WCHAR *name,WCHAR **path,const DmError **error){
    *path=filename_valid(name)?file_dsn_path(name):NULL;
    if(*path){
        DWORD attr=GetFileAttributesW(*path);
        if(attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_DIRECTORY)){release(*path);*path=NULL;}
        else if(!save || attr==INVALID_FILE_ATTRIBUTES || completion==SQL_DRIVER_NOPROMPT)return SQL_SUCCESS;
        else{
            int choice=MessageBoxW(owner,*path,L"覆寫 ODBC 資料來源檔案？",MB_YESNOCANCEL|MB_ICONQUESTION);
            if(choice==IDYES)return SQL_SUCCESS;
            release(*path);*path=NULL;
            if(choice==IDCANCEL)return SQL_NO_DATA;
        }
    }
    if(completion==SQL_DRIVER_NOPROMPT){*error=&invalid_file_dsn;return SQL_ERROR;}
    WCHAR *file=allocate(32768*sizeof(WCHAR));if(!file){*error=&no_memory;return SQL_ERROR;}
    OPENFILENAMEW ofn={0};ofn.lStructSize=sizeof(ofn);ofn.hwndOwner=owner;
    ofn.lpstrFile=file;ofn.nMaxFile=32768;ofn.lpstrDefExt=L"dsn";ofn.lpstrFilter=L"ODBC (*.dsn)\0*.dsn\0\0";
    ofn.Flags=OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    if(save?GetSaveFileNameW(&ofn):GetOpenFileNameW(&ofn)){*path=file;return SQL_SUCCESS;}
    release(file);if(!CommDlgExtendedError())return SQL_NO_DATA;
    *error=&dialog_error;return SQL_ERROR;
}
static const DmError *merge_file_dsn(const WCHAR *path,ConnectionFields *app){
    HANDLE readable=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(readable==INVALID_HANDLE_VALUE)return &unreadable_file_dsn;
    CloseHandle(readable);
    DWORD room=512,n=0;WCHAR *section=NULL;
    for(;;){
        section=allocate((SIZE_T)room*sizeof(WCHAR));if(!section)return &no_memory;
        n=GetPrivateProfileSectionW(L"ODBC",section,room,path);
        if(n<room-2)break;
        SecureZeroMemory(section,room*sizeof(WCHAR));release(section);
        if(room>=1u<<24)return &bad_length;
        room*=2;
    }
    ConnectionFields file={0};const DmError *error=NULL;
    for(WCHAR *p=section;*p && !error;){
        WCHAR *end=p+wide_length(p),*sep=p;while(*sep && *sep!='=')++sep;
        if(sep==p || !*sep){error=&unreadable_file_dsn;break;}
        *sep=0;
        /* File DSN 以 INI 欄位邊界分隔值，分號可直接出現在值中。 */
        if(!append_field(&file,p,sep+1))error=&no_memory;
        p=end+1;
    }
    SecureZeroMemory(section,room*sizeof(WCHAR));release(section);
    ConnectionField *fd=field(&file,L"DRIVER"),*ad=field(app,L"DRIVER");
    if(!error && !fd && !field(&file,L"DSN"))error=&bad_driver_keyword;
    if(!error && !(fd && ad && !equal_name(fd->value,ad->value))){
        for(ConnectionField *v=file.first;v;v=v->next){
            if(equal_name(v->name,L"FILEDSN") || equal_name(v->name,L"SAVEFILE"))continue;
            if(!append_field(app,v->name,v->value)){error=&no_memory;break;}
        }
    }
    clear_fields(&file);return error;
}
static BOOL write_dsn_chars(HANDLE f,const WCHAR *s){
    DWORD size=(DWORD)(wide_length(s)*sizeof(WCHAR)),written=0;
    return WriteFile(f,s,size,&written,NULL) && written==size;
}
static BOOL save_connection_file(const WCHAR *path,const WCHAR *completed){
    ConnectionFields result={0};BOOL ok=FALSE;
    if(parse_fields(completed,&result))goto done;
    WCHAR *directory=duplicate(path);if(!directory)goto done;
    WCHAR *slash=NULL;for(WCHAR *p=directory;*p;++p)if(*p=='\\' || *p=='/')slash=p;
    if(!slash){release(directory);goto done;}
    slash[1]=0;
    WCHAR temp[MAX_PATH];UINT created=GetTempFileNameW(directory,L"dsn",0,temp);release(directory);
    if(!created)goto done;
    HANDLE handle=CreateFileW(temp,GENERIC_WRITE,0,NULL,TRUNCATE_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(handle!=INVALID_HANDLE_VALUE){
        ok=write_dsn_chars(handle,L"\xfeff[ODBC]\r\n");
        for(ConnectionField *p=result.first;ok && p;p=p->next){
            if(equal_name(p->name,L"PWD") || equal_name(p->name,L"PASSWORD") || equal_name(p->name,L"SAVEFILE") ||
               equal_name(p->name,L"FILEDSN"))continue;
            for(const WCHAR *v=p->value;*v;++v)if(*v=='\r' || *v=='\n')ok=FALSE;
            for(const WCHAR *v=p->name;*v;++v)if(*v=='\r' || *v=='\n' || *v=='[' || *v==']')ok=FALSE;
            if(ok)ok=write_dsn_chars(handle,p->name) && write_dsn_chars(handle,L"=") && write_dsn_chars(handle,p->value) && write_dsn_chars(handle,L"\r\n");
        }
        if(ok)ok=FlushFileBuffers(handle);
        CloseHandle(handle);
        if(ok)ok=MoveFileExW(temp,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
    }
    if(!ok)DeleteFileW(temp);
done:
    clear_fields(&result);return ok;
}
