/* ODBC 2.x 的安裝媒體用 INF 列出元件、檔案與登錄屬性。
 * 引號、字串代換、碼頁與客體檔案存取沿用 SetupAPI。 */
#include <setupapi.h>

static DWORD open_component_inf(const WCHAR *filename,HINF *inf){
    *inf=INVALID_HANDLE_VALUE;
    if(!filename || !*filename)return ODBC_ERROR_INVALID_INF;
    DWORD needed=GetFullPathNameW(filename,0,NULL,NULL);
    if(!needed || needed>32768)return ODBC_ERROR_INVALID_INF;
    WCHAR *path=allocate((SIZE_T)needed*sizeof(*path));
    if(!path)return ODBC_ERROR_OUT_OF_MEM;
    DWORD size=GetFullPathNameW(filename,needed,path,NULL);
    if(size && size<needed)*inf=SetupOpenInfFileW(path,NULL,INF_STYLE_OLDNT|INF_STYLE_WIN4,NULL);
    release(path);
    return *inf==INVALID_HANDLE_VALUE?ODBC_ERROR_INVALID_INF:0;
}

/* 負的索引讀取整行的值，保留 Extensions 等屬性的逗號。 */
static DWORD inf_text(INFCONTEXT *line,int field,WCHAR **result){
    DWORD needed=0;
    *result=NULL;
    if(field<0)SetupGetLineTextW(line,NULL,NULL,NULL,NULL,0,&needed);
    else SetupGetStringFieldW(line,(DWORD)field,NULL,0,&needed);
    SIZE_T bytes;
    if(!needed || __builtin_mul_overflow((SIZE_T)needed,sizeof(WCHAR),&bytes))return ODBC_ERROR_INVALID_INF;
    WCHAR *text=allocate(bytes);
    if(!text)return ODBC_ERROR_OUT_OF_MEM;
    BOOL ok=field<0?SetupGetLineTextW(line,NULL,NULL,NULL,text,needed,NULL):
                   SetupGetStringFieldW(line,(DWORD)field,text,needed,NULL);
    if(!ok){release(text);return ODBC_ERROR_INVALID_INF;}
    *result=text;
    return 0;
}

static DWORD inf_field(InstallSpec *spec,const WCHAR *key,const WCHAR *value){
    SIZE_T name=wide_length(key)+1,n=wide_length(value)+1;
    if(!*key || name>SIZE_MAX/sizeof(WCHAR)-n)return ODBC_ERROR_INVALID_INF;
    WCHAR *pair=allocate((name+n)*sizeof(*pair));
    if(!pair)return ODBC_ERROR_OUT_OF_MEM;
    for(SIZE_T i=0;i<name;++i)pair[i]=key[i];
    for(SIZE_T i=0;i<n;++i)pair[name+i]=value[i];
    spec->fields[spec->count++]=(InstallField){pair,pair+name,NULL};
    return 0;
}

static DWORD inf_library(InstallSpec *spec,HINF inf,const WCHAR *key,BOOL required){
    INFCONTEXT line;
    if(!SetupFindFirstLineW(inf,spec->description,key,&line))return required?ODBC_ERROR_INVALID_INF:0;
    WCHAR *file=NULL;
    DWORD count=SetupGetFieldCount(&line);
    /* 安裝套件檔案列的第 2 欄為來源名稱，第 12 欄可指定安裝後的名稱。 */
    DWORD error=count>=12?inf_text(&line,12,&file):0;
    if(!error && (!file || !*file)){release(file);error=inf_text(&line,2,&file);}
    if(!error)error=*file?inf_field(spec,key,file):ODBC_ERROR_INVALID_INF;
    release(file);
    return error;
}

static DWORD inf_component(InstallSpec *spec,const WCHAR *filename,const WCHAR *name,BOOL translator){
    if(!component_name(name))return ODBC_ERROR_INVALID_NAME;
    HINF inf;
    DWORD error=open_component_inf(filename,&inf);
    if(error)return error;
    INFCONTEXT line;
    const WCHAR *catalog=translator?L"ODBC Translators":L"ODBC Drivers";
    spec->description=name;
    spec->main_name=translator?L"Translator":L"Driver";
    if(!SetupFindFirstLineW(inf,catalog,name,&line))error=ODBC_ERROR_COMPONENT_NOT_FOUND;
    /* component_name 已將描述限制在 255 字元。 */
    WCHAR keywords[261];
    lstrcpyW(keywords,name);
    lstrcatW(keywords,L"-Keys");
    LONG rows=SetupGetLineCountW(inf,keywords);
    if(rows<0){
        if(!error && GetLastError()!=ERROR_SECTION_NOT_FOUND)error=ODBC_ERROR_INVALID_INF;
        rows=0;
    }
    if(!error){
        SIZE_T bytes;
        if(__builtin_mul_overflow((SIZE_T)rows+2,sizeof(InstallField),&bytes) ||
           !(spec->fields=allocate(bytes)))error=ODBC_ERROR_OUT_OF_MEM;
    }
    if(!error)error=inf_library(spec,inf,spec->main_name,TRUE);
    if(!error)error=inf_library(spec,inf,L"Setup",FALSE);
    for(LONG i=0;i<rows && !error;++i){
        WCHAR *key=NULL,*value=NULL;
        if(!SetupGetLineByIndexW(inf,keywords,(DWORD)i,&line))error=ODBC_ERROR_INVALID_INF;
        else error=inf_text(&line,0,&key);
        if(!error && !equal_option(key,spec->main_name) && !equal_option(key,L"Setup")){
            error=inf_text(&line,-1,&value);
            if(!error)error=inf_field(spec,key,value);
        }
        release(value);release(key);
    }
    SetupCloseInfFile(inf);
    return error;
}

static BOOL available_drivers(BOOL wide,const void *filename,void *buffer,WORD cap,WORD *length){
    begin_call();
    if(!buffer || !cap)return failure(ODBC_ERROR_INVALID_BUFF_LEN);
    ProfileOutput out={buffer,cap,0,wide};
    empty_list(&out);
    if(length)*length=0;
    WCHAR *converted=wide?NULL:convert_setup_text(FALSE,filename,FALSE);
    if(filename && !wide && !converted)return failure(ODBC_ERROR_OUT_OF_MEM);
    HINF inf;
    DWORD error=open_component_inf(wide?filename:converted,&inf);
    release(converted);
    if(error)return failure(error);
    LONG rows=SetupGetLineCountW(inf,L"ODBC Drivers");
    if(rows<0)error=ODBC_ERROR_INVALID_INF;
    for(LONG i=0;i<rows && !error;++i){
        INFCONTEXT line;
        WCHAR *name=NULL;
        if(!SetupGetLineByIndexW(inf,L"ODBC Drivers",(DWORD)i,&line))error=ODBC_ERROR_INVALID_INF;
        else error=inf_text(&line,0,&name);
        BOOL fits=error || !*name || append_reg_name(&out,name,TRUE);
        release(name);
        if(!fits)break;
    }
    SetupCloseInfFile(inf);
    if(length)*length=(WORD)out.used;
    return !error || failure(error);
}
BOOL WINAPI aj_SQLGetAvailableDrivers(LPCSTR inf,LPSTR out,WORD cap,WORD *n){
    return available_drivers(FALSE,inf,out,cap,n);
}
BOOL WINAPI aj_SQLGetAvailableDriversW(LPCWSTR inf,LPWSTR out,WORD cap,WORD *n){
    return available_drivers(TRUE,inf,out,cap,n);
}
