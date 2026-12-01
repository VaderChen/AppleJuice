/* 資料列欄位與游標描述。輸出長度依各函式的契約使用位元組或字元。 */
typedef struct {
    BOOL app_wide,driver_wide,byte_length;
    void *target,*driver_target;
    SQLSMALLINT capacity,driver_capacity,*length,*driver_length;
} ResultText;
static const DmError *result_text(DmHandle *s,BOOL app_wide,BOOL driver_wide,BOOL byte_length,
                                  void *target,SQLSMALLINT cap,SQLSMALLINT *length,ResultText *v){
    if(cap<0)return &bad_length;
    *v=(ResultText){app_wide,driver_wide,byte_length,target,target,cap,cap,length,length};
    if(app_wide==driver_wide || (!target && !length))return NULL;
    SQLSMALLINT max=driver_wide && byte_length?INT16_MAX-1:INT16_MAX;
    if(!s->output_text){
        SIZE_T bytes=(SIZE_T)max*(driver_wide && !byte_length?sizeof(WCHAR):1);
        s->output_text=allocate(bytes+sizeof(WCHAR));if(!s->output_text)return &no_memory;
        s->output_length=0;
    }
    v->driver_target=s->output_text;v->driver_capacity=max;v->driver_length=&s->output_length;
    return NULL;
}
static SQLRETURN convert_result_output(DmHandle *s,SQLRETURN driver_rc,const ResultText *v,const DmError **diagnostic){
    SQLRETURN rc=driver_rc;const DmError *error=NULL;
    if(SQL_SUCCEEDED(rc) && s->output_text){
        const unsigned driver_unit=v->driver_wide && v->byte_length?sizeof(WCHAR):1;
        const unsigned app_unit=v->app_wide && v->byte_length?sizeof(WCHAR):1;
        const unsigned cap=(unsigned)v->driver_capacity/driver_unit;
        int count=s->output_length<0?-1:(int)((unsigned)s->output_length/driver_unit);
        if(count<0 || (unsigned)count>=cap){
            unsigned n=0;
            while(n+1<cap && (v->driver_wide?((WCHAR*)s->output_text)[n]:((BYTE*)s->output_text)[n]))++n;
            count=(int)n;
        }
        DriverText utf16={0};
        error=convert_driver_text(v->driver_wide,TRUE,s->output_text,count,INT32_MAX,&utf16);
        if(error)rc=SQL_ERROR;
        else{
            const DWORD needed=copy_chars(v->app_wide,v->target,(unsigned)v->capacity/app_unit,utf16.data,(DWORD)utf16.length)*app_unit;
            if(v->length)*v->length=(SQLSMALLINT)(needed>INT16_MAX?INT16_MAX:needed);
            if(v->target && needed+app_unit>(unsigned)v->capacity){rc=SQL_SUCCESS_WITH_INFO;error=&truncated;}
        }
        free_text(&utf16);
    }
    *diagnostic=error;return rc;
}
static SQLRETURN finish_result_text(DmHandle *s,SQLRETURN driver_rc,const ResultText *v){
    const DmError *error=NULL;
    SQLRETURN rc=convert_result_output(s,driver_rc,v,&error);
    return finish_driver_statement(s,driver_rc,rc,error,FALSE);
}
static SQLRETURN cursor_name(SQLHSTMT id,BOOL wide,void *name,SQLSMALLINT cap,SQLSMALLINT *length){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_get_cursor_name,&s);
    if(rc!=SQL_SUCCESS)return rc;
    BOOL driver_wide=wide;
    typedef SQLRETURN (SQL_API *GetNameFn)(SQLHSTMT,void*,SQLSMALLINT,SQLSMALLINT*);
    GetNameFn get=(GetNameFn)(uintptr_t)text_proc(s->binding->library,&driver_wide,"SQLGetCursorName","SQLGetCursorNameA","SQLGetCursorNameW");
    if(!get)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    ResultText v;const DmError *error=result_text(s,wide,driver_wide,FALSE,name,cap,length,&v);
    if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    return finish_result_text(s,get(s->raw,v.driver_target,v.driver_capacity,v.driver_length),&v);
}
static SQLRETURN set_cursor_name(SQLHSTMT id,BOOL wide,const void *name,SQLSMALLINT length){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_set_cursor_name,&s);
    if(rc!=SQL_SUCCESS)return rc;
    if(!name)return finish_statement(s,SQL_ERROR,&null_argument,FALSE);
    BOOL driver_wide=wide;
    typedef SQLRETURN (SQL_API *SetNameFn)(SQLHSTMT,void*,SQLSMALLINT);
    SetNameFn set=(SetNameFn)(uintptr_t)text_proc(s->binding->library,&driver_wide,"SQLSetCursorName","SQLSetCursorNameA","SQLSetCursorNameW");
    if(!set)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    DriverText local,*v=&local;SQLINTEGER n=length;
    const DmError *error=statement_inputs(s,wide,driver_wide,1,&name,&n,INT16_MAX,&v);
    if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    return finish_statement(s,set(s->raw,v->data,(SQLSMALLINT)v->length),NULL,FALSE);
}
static SQLRETURN describe_column(SQLHSTMT id,BOOL wide,SQLUSMALLINT col,void *name,SQLSMALLINT cap,SQLSMALLINT *length,
                                 SQLSMALLINT *type,SQLULEN *size,SQLSMALLINT *scale,SQLSMALLINT *nullable){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_describe_col,&s);
    if(rc!=SQL_SUCCESS)return rc;
    BOOL driver_wide=wide;
    __typeof__(&SQLDescribeCol) describe=(__typeof__(&SQLDescribeCol))(uintptr_t)text_proc(s->binding->library,&driver_wide,
                                                                  "SQLDescribeCol","SQLDescribeColA","SQLDescribeColW");
    if(!describe)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    ResultText v;const DmError *error=result_text(s,wide,driver_wide,FALSE,name,cap,length,&v);
    if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    rc=describe(s->raw,col,v.driver_target,v.driver_capacity,v.driver_length,type,size,scale,nullable);
    if(type && SQL_SUCCEEDED(rc))*type=app_sql_type(s,*type);
    return finish_result_text(s,rc,&v);
}
static BOOL text_column_field(SQLUSMALLINT field){
    switch(field){
    case SQL_COLUMN_NAME:case SQL_DESC_NAME:case SQL_DESC_BASE_COLUMN_NAME:case SQL_DESC_BASE_TABLE_NAME:
    case SQL_DESC_LABEL:case SQL_DESC_CATALOG_NAME:case SQL_DESC_SCHEMA_NAME:case SQL_DESC_TABLE_NAME:
    case SQL_DESC_LITERAL_PREFIX:case SQL_DESC_LITERAL_SUFFIX:case SQL_DESC_LOCAL_TYPE_NAME:case SQL_DESC_TYPE_NAME:
        return TRUE;
    default:return FALSE;
    }
}
static const DmError invalid_field={L"HY091",L"S1091",L"[AppleJuice][ODBC Driver Manager] Invalid descriptor field identifier"};
static const DmError *map_column_field(BOOL modern,SQLUSMALLINT *field){
    enum { legacy_driver_field_start=1000 }; /* ODBC 2 標頭的 SQL_COLUMN_DRIVER_START。 */
    /* ODBC 2 的 LENGTH、PRECISION、SCALE 與 ODBC 3 欄位有不同語義；新版驅動須接受原三個值。 */
    if(modern){
        if(*field==SQL_COLUMN_COUNT)*field=SQL_DESC_COUNT;
        else if(*field==SQL_COLUMN_NAME)*field=SQL_DESC_NAME;
        else if(*field==SQL_COLUMN_NULLABLE)*field=SQL_DESC_NULLABLE;
    }else{
        if(*field==SQL_DESC_COUNT)*field=SQL_COLUMN_COUNT;
        else if(*field==SQL_DESC_NAME)*field=SQL_COLUMN_NAME;
        else if(*field==SQL_DESC_NULLABLE)*field=SQL_COLUMN_NULLABLE;
        else if((*field>SQL_COLUMN_LABEL && *field<legacy_driver_field_start) ||
                (*field>=SQL_DESC_COUNT && *field<=SQL_DESC_OCTET_LENGTH) || *field==SQL_DESC_ALLOC_TYPE)return &invalid_field;
    }
    return NULL;
}
static SQLRETURN column_attribute(SQLHSTMT id,BOOL wide,BOOL legacy,SQLUSMALLINT col,SQLUSMALLINT field,
                                  void *target,SQLSMALLINT cap,SQLSMALLINT *length,SQLLEN *numeric){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,legacy?stmt_old_col_attr:stmt_col_attr,&s);
    if(rc!=SQL_SUCCESS)return rc;
    BOOL driver_wide=wide,modern=s->binding->modern;
    HMODULE lib=s->binding->library;
    FARPROC entry=modern?text_proc(lib,&driver_wide,"SQLColAttribute","SQLColAttributeA","SQLColAttributeW"):
                         text_proc(lib,&driver_wide,"SQLColAttributes","SQLColAttributesA","SQLColAttributesW");
    if(!entry)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    const DmError *error=map_column_field(modern,&field);
    if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    __typeof__(&SQLColAttributes) get=(__typeof__(&SQLColAttributes))(uintptr_t)entry;
    if(!text_column_field(field)){
        rc=get(s->raw,col,field,target,cap,length,numeric);
        if(numeric && field==SQL_DESC_CONCISE_TYPE && SQL_SUCCEEDED(rc))*numeric=app_sql_type(s,(SQLSMALLINT)*numeric);
        return finish_statement(s,rc,NULL,FALSE);
    }
    ResultText v;error=result_text(s,wide,driver_wide,TRUE,target,cap,length,&v);
    if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    rc=get(s->raw,col,field,v.driver_target,v.driver_capacity,v.driver_length,numeric);
    return finish_result_text(s,rc,&v);
}
#define RESULT_VARIANTS(S,T,W) \
SQLRETURN SQL_API aj_SQLGetCursorName##S(SQLHSTMT id,T *v,SQLSMALLINT cap,SQLSMALLINT *length){return cursor_name(id,W,v,cap,length);} \
SQLRETURN SQL_API aj_SQLSetCursorName##S(SQLHSTMT id,T *v,SQLSMALLINT length){return set_cursor_name(id,W,v,length);} \
SQLRETURN SQL_API aj_SQLDescribeCol##S(SQLHSTMT id,SQLUSMALLINT col,T *name,SQLSMALLINT cap,SQLSMALLINT *length, \
        SQLSMALLINT *type,SQLULEN *size,SQLSMALLINT *scale,SQLSMALLINT *nullable){ \
    return describe_column(id,W,col,name,cap,length,type,size,scale,nullable); \
} \
SQLRETURN SQL_API aj_SQLColAttribute##S(SQLHSTMT id,SQLUSMALLINT col,SQLUSMALLINT field,void *target,SQLSMALLINT cap,SQLSMALLINT *length,SQLLEN *number){ \
    return column_attribute(id,W,FALSE,col,field,target,cap,length,number); \
} \
SQLRETURN SQL_API aj_SQLColAttributes##S(SQLHSTMT id,SQLUSMALLINT col,SQLUSMALLINT field,void *target,SQLSMALLINT cap,SQLSMALLINT *length,SQLLEN *number){ \
    return column_attribute(id,W,TRUE,col,field,target,cap,length,number); \
}
RESULT_VARIANTS(,SQLCHAR,FALSE)
RESULT_VARIANTS(A,SQLCHAR,FALSE)
RESULT_VARIANTS(W,SQLWCHAR,TRUE)
#undef RESULT_VARIANTS
