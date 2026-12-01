/* 以各環境自己的清單快照維持 SQL_FETCH_NEXT 的位置，不受其他環境或 A/W 切換干擾。 */
typedef LSTATUS (*RegistryVisitor)(const WCHAR*,DWORD,const BYTE*,DWORD,void*);
static LSTATUS visit_values(HKEY root,const WCHAR *path,RegistryVisitor visitor,void *context){
    HKEY key;LSTATUS status=RegOpenKeyExW(root,path,0,KEY_QUERY_VALUE,&key);
    if(absent(status))return ERROR_SUCCESS;
    if(status!=ERROR_SUCCESS)return status;
    DWORD name_cap=64,data_cap=256;
    WCHAR *name=allocate(name_cap*sizeof(WCHAR));BYTE *data=allocate(data_cap+sizeof(WCHAR));
    if(!name || !data)status=ERROR_NOT_ENOUGH_MEMORY;
    for(DWORD index=0;status==ERROR_SUCCESS;){
        DWORD n=name_cap,bytes=data_cap,type=0;
        status=RegEnumValueW(key,index,name,&n,NULL,&type,data,&bytes);
        if(status==ERROR_MORE_DATA){
            if(name_cap>=32768 && bytes<=data_cap)break;
            if(bytes>INT32_MAX || data_cap>INT32_MAX/2){status=ERROR_NOT_ENOUGH_MEMORY;break;}
            if(name_cap<32768)name_cap*=2;
            data_cap=bytes>data_cap?bytes:2*data_cap;
            release(name);release(data);
            name=allocate(name_cap*sizeof(WCHAR));data=allocate((SIZE_T)data_cap+sizeof(WCHAR));
            status=name && data?ERROR_SUCCESS:ERROR_NOT_ENOUGH_MEMORY;
        }else if(status==ERROR_SUCCESS){
            if(n>=name_cap || bytes>data_cap){status=ERROR_INVALID_DATA;break;}
            name[n]=0;data[bytes]=data[bytes+1]=0;
            if(n)status=visitor(name,type,data,bytes,context);
            ++index;
        }
    }
    release(data);release(name);RegCloseKey(key);
    return status==ERROR_NO_MORE_ITEMS?ERROR_SUCCESS:status;
}
static BOOL equal_name(const WCHAR *a,const WCHAR *b){return CompareStringOrdinal(a,-1,b,-1,TRUE)==CSTR_EQUAL;}
static void *resize_items(void *p,SIZE_T n,SIZE_T width){
    if(n>SIZE_MAX/width)return NULL;
    return p?HeapReAlloc(GetProcessHeap(),0,p,n*width):allocate(n*width);
}
typedef struct {WCHAR *data;DWORD used;} Attributes;
static LSTATUS add_attribute(const WCHAR *name,DWORD type,const BYTE *data,DWORD bytes,void *context){
    if(equal_name(name,L"CreateDSN"))return ERROR_SUCCESS;
    Attributes *attrs=context;
    WCHAR digits[11];const WCHAR *text;
    if(type==REG_SZ || type==REG_EXPAND_SZ){
        if(bytes%sizeof(WCHAR))return ERROR_INVALID_DATA;
        text=(const WCHAR*)data;
    }else if(type==REG_DWORD && bytes==sizeof(DWORD)){
        DWORD value=*(const DWORD*)data;WCHAR *p=digits+10;*p=0;
        do{*--p=(WCHAR)(L'0'+value%10);value/=10;}while(value);text=p;
    }else return ERROR_SUCCESS;
    const SIZE_T n=wide_length(name),v=wide_length(text);
    if(n>INT32_MAX || v>INT32_MAX || (uint64_t)attrs->used+n+v+3>INT32_MAX)return ERROR_NOT_ENOUGH_MEMORY;
    DWORD end=attrs->used+(DWORD)(n+v+2);
    WCHAR *out=resize_items(attrs->data,(SIZE_T)end+1,sizeof(WCHAR));
    if(!out)return ERROR_NOT_ENOUGH_MEMORY;
    attrs->data=out;DWORD at=attrs->used;
    for(SIZE_T i=0;i<n;++i)out[at++]=name[i];
    out[at++]=L'=';
    for(SIZE_T i=0;i<v;++i)out[at++]=text[i];
    out[at++]=0;out[at]=0;attrs->used=end;return ERROR_SUCCESS;
}
typedef struct {Catalog *catalog;BOOL drivers;} CatalogRequest;
static LSTATUS add_catalog_row(const WCHAR *name,DWORD type,const BYTE *bytes,DWORD size,void *context){
    CatalogRequest *request=context;Catalog *list=request->catalog;
    if(type!=REG_SZ || size%sizeof(WCHAR))return ERROR_SUCCESS;
    const WCHAR *text=(const WCHAR*)bytes;
    if(request->drivers && !equal_name(text,L"Installed"))return ERROR_SUCCESS;
    for(SIZE_T i=0;i<list->count;++i)if(equal_name(list->rows[i].name,name))return ERROR_SUCCESS;
    CatalogRow row={0};
    if(request->drivers){
        WCHAR *path=profile_key(L"ODBCINST.INI",name);if(!path)return ERROR_NOT_ENOUGH_MEMORY;
        Attributes attrs={0};
        LSTATUS status=visit_values(HKEY_LOCAL_MACHINE,path,add_attribute,&attrs);
        release(path);
        if(status!=ERROR_SUCCESS){release(attrs.data);return status;}
        if(!attrs.data){attrs.data=allocate(2*sizeof(WCHAR));attrs.used=1;}
        row.value=attrs.data;row.value_length=attrs.used;
    }else {row.value=duplicate(text);row.value_length=(DWORD)wide_length(text);}
    if(!row.value)return ERROR_NOT_ENOUGH_MEMORY;
    row.name=duplicate(name);
    if(!row.name){release(row.value);return ERROR_NOT_ENOUGH_MEMORY;}
    if(list->count==list->capacity){
        const SIZE_T capacity=list->capacity?list->capacity*2:8;
        CatalogRow *rows=capacity>list->capacity?resize_items(list->rows,capacity,sizeof(*rows)):NULL;
        if(!rows){release(row.name);release(row.value);return ERROR_NOT_ENOUGH_MEMORY;}
        list->rows=rows;list->capacity=capacity;
    }
    list->rows[list->count++]=row;return ERROR_SUCCESS;
}
static LSTATUS load_catalog(Catalog *list,BOOL drivers,SQLUSMALLINT scope){
    clear_catalog(list);list->scope=scope;
    CatalogRequest request={list,drivers};
    const WCHAR *sources=L"SOFTWARE\\ODBC\\ODBC.INI\\ODBC Data Sources";
    LSTATUS status=ERROR_SUCCESS;
    if(drivers)status=visit_values(HKEY_LOCAL_MACHINE,L"SOFTWARE\\ODBC\\ODBCINST.INI\\ODBC Drivers",add_catalog_row,&request);
    else{
        if(scope!=SQL_FETCH_FIRST_SYSTEM)status=visit_values(HKEY_CURRENT_USER,sources,add_catalog_row,&request);
        if(status==ERROR_SUCCESS && scope!=SQL_FETCH_FIRST_USER)status=visit_values(HKEY_LOCAL_MACHINE,sources,add_catalog_row,&request);
    }
    if(status==ERROR_SUCCESS)list->active=TRUE;else clear_catalog(list);
    return status;
}
static SQLRETURN catalog_entry(BOOL wide,BOOL drivers,DmHandle *h,SQLUSMALLINT direction,void *name,SQLSMALLINT name_cap,
                               SQLSMALLINT *name_len,void *value,SQLSMALLINT value_cap,SQLSMALLINT *value_len){
    if(!h)return SQL_INVALID_HANDLE;
    if(!h->version || h->busy)return recorded(h,SQL_ERROR,&sequence,0);
    if(name_cap<0 || value_cap<0)return recorded(h,SQL_ERROR,&bad_length,0);
    if(direction!=SQL_FETCH_NEXT && direction!=SQL_FETCH_FIRST &&
       (drivers || (direction!=SQL_FETCH_FIRST_USER && direction!=SQL_FETCH_FIRST_SYSTEM)))
        return recorded(h,SQL_ERROR,&bad_direction,0);
    Catalog *list=drivers?&h->drivers:&h->sources;
    if(direction!=SQL_FETCH_NEXT || !list->active){
        SQLUSMALLINT scope=direction==SQL_FETCH_NEXT?(list->scope?list->scope:SQL_FETCH_FIRST):direction;
        LSTATUS status=load_catalog(list,drivers,scope);
        if(status!=ERROR_SUCCESS)return recorded(h,SQL_ERROR,registry_memory_error(status)?&no_memory:&system_error,status);
    }
    if(list->position==list->count){
        const SQLUSMALLINT scope=list->scope;clear_catalog(list);list->scope=scope;
        return recorded(h,SQL_NO_DATA,NULL,0);
    }
    const CatalogRow *row=&list->rows[list->position++];
    DWORD nl=copy_text(wide,NULL,0,row->name),vl=copy_chars(wide,NULL,0,row->value,row->value_length);
    if(nl>INT16_MAX || vl>INT16_MAX)return recorded(h,SQL_ERROR,&bad_length,0);
    if(name_len)*name_len=(SQLSMALLINT)nl;
    if(value_len)*value_len=(SQLSMALLINT)vl;
    copy_text(wide,name,(DWORD)name_cap,row->name);
    BOOL partial=value && vl>=(DWORD)value_cap;
    if(drivers && partial && value_cap){
        /* 截斷時仍保留多字串結尾與完整的碼頁字元。 */
        const unsigned width=wide?sizeof(WCHAR):1;
        for(unsigned i=0;i<(unsigned)value_cap*width;++i)((BYTE*)value)[i]=0;
        copy_chars(wide,value,(DWORD)value_cap-1,row->value,row->value_length);
    }else copy_chars(wide,value,(DWORD)value_cap,row->value,row->value_length);
    if(partial || (name && nl>=(DWORD)name_cap))return recorded(h,SQL_SUCCESS_WITH_INFO,&truncated,0);
    return recorded(h,SQL_SUCCESS,NULL,0);
}
#define DM_CATALOG(name,wide,drivers,char_type) \
SQLRETURN SQL_API aj_##name(SQLHENV id,SQLUSMALLINT direction,char_type *first,SQLSMALLINT first_cap, \
    SQLSMALLINT *first_len,char_type *second,SQLSMALLINT second_cap,SQLSMALLINT *second_len){ \
    AcquireSRWLockExclusive(&handles_lock); \
    SQLRETURN result=catalog_entry(wide,drivers,find_handle(SQL_HANDLE_ENV,id),direction,first,first_cap,first_len,second,second_cap,second_len); \
    ReleaseSRWLockExclusive(&handles_lock);return result; \
}
DM_CATALOG(SQLDataSources,FALSE,FALSE,SQLCHAR)
DM_CATALOG(SQLDataSourcesA,FALSE,FALSE,SQLCHAR)
DM_CATALOG(SQLDataSourcesW,TRUE,FALSE,SQLWCHAR)
DM_CATALOG(SQLDrivers,FALSE,TRUE,SQLCHAR)
DM_CATALOG(SQLDriversA,FALSE,TRUE,SQLCHAR)
DM_CATALOG(SQLDriversW,TRUE,TRUE,SQLWCHAR)
#undef DM_CATALOG
