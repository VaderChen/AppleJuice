/* ODBC 的文字資訊以位元組傳入容量、傳回長度。數值與驅動私有欄位直接使用原 ABI。 */
static BOOL textual_info(SQLUSMALLINT type){
    switch(type){
    case SQL_ACCESSIBLE_PROCEDURES:case SQL_ACCESSIBLE_TABLES:case SQL_CATALOG_NAME:
    case SQL_CATALOG_NAME_SEPARATOR:case SQL_CATALOG_TERM:case SQL_COLLATION_SEQ:case SQL_COLUMN_ALIAS:
    case SQL_DATABASE_NAME:case SQL_DATA_SOURCE_NAME:case SQL_DATA_SOURCE_READ_ONLY:case SQL_DBMS_NAME:
    case SQL_DBMS_VER:case SQL_DESCRIBE_PARAMETER:case SQL_DM_VER:case SQL_DRIVER_NAME:
    case SQL_DRIVER_ODBC_VER:case SQL_DRIVER_VER:case SQL_EXPRESSIONS_IN_ORDERBY:case SQL_IDENTIFIER_QUOTE_CHAR:
    case SQL_INTEGRITY:case SQL_KEYWORDS:case SQL_LIKE_ESCAPE_CLAUSE:case SQL_MAX_ROW_SIZE_INCLUDES_LONG:
    case SQL_MULT_RESULT_SETS:case SQL_MULTIPLE_ACTIVE_TXN:case SQL_NEED_LONG_DATA_LEN:case SQL_ODBC_VER:
    case SQL_ORDER_BY_COLUMNS_IN_SELECT:case SQL_OUTER_JOINS:case SQL_PROCEDURES:case SQL_PROCEDURE_TERM:
    case SQL_ROW_UPDATES:case SQL_SCHEMA_TERM:case SQL_SEARCH_PATTERN_ESCAPE:case SQL_SERVER_NAME:
    case SQL_SPECIAL_CHARACTERS:case SQL_TABLE_TERM:case SQL_USER_NAME:case SQL_XOPEN_CLI_YEAR:return TRUE;
    default:return FALSE;
    }
}
static SQLRETURN info_string(DmHandle *d,BOOL wide,const WCHAR *text,SQLPOINTER out,SQLSMALLINT cap,SQLSMALLINT *length){
    unsigned unit=wide?sizeof(WCHAR):1;
    DWORD bytes=copy_text(wide,out,(unsigned)cap/unit,text)*unit;
    if(length)*length=(SQLSMALLINT)bytes;
    BOOL cut=out && bytes+unit>(unsigned)cap;
    return finish_connected_query(d,SQL_SUCCESS,cut?SQL_SUCCESS_WITH_INFO:SQL_SUCCESS,cut?&truncated:NULL);
}
static SQLRETURN info_handle(DmHandle *d,SQLUSMALLINT type,SQLPOINTER out,SQLSMALLINT *length){
    SQLHANDLE value=NULL;
    if(type==SQL_DRIVER_HDBC)value=d->raw;
    else if(type==SQL_DRIVER_HENV)value=d->binding->env;
    else if(type==SQL_DRIVER_HLIB)value=d->binding->library;
    else if(out){
        AcquireSRWLockShared(&handles_lock);
        DmHandle *h=find_handle(type==SQL_DRIVER_HSTMT?SQL_HANDLE_STMT:SQL_HANDLE_DESC,*(SQLHANDLE*)out);
        if(h && (h->parent==d || (h->parent && h->parent->type==SQL_HANDLE_STMT && h->parent->parent==d)))value=h->raw;
        ReleaseSRWLockShared(&handles_lock);
        if(!value)return finish_connected_query(d,SQL_SUCCESS,SQL_ERROR,&invalid_value);
    }
    if(out)*(SQLHANDLE*)out=value;
    if(length)*length=sizeof(value);
    return finish_connected_query(d,SQL_SUCCESS,SQL_SUCCESS,NULL);
}
static SQLRETURN source_info(BOOL wide,SQLHDBC id,SQLUSMALLINT type,SQLPOINTER out,SQLSMALLINT cap,SQLSMALLINT *length){
    DmHandle *d=NULL;SQLRETURN rc=begin_connected_query(id,type==SQL_ODBC_VER?NULL:&not_connected,&d);
    if(rc!=SQL_SUCCESS)return rc;
    BOOL text=textual_info(type);
    if(text && (cap<0 || (wide && (cap&1))))return finish_connected_query(d,SQL_SUCCESS,SQL_ERROR,&bad_length);
    SQLUINTEGER capability;
    if(d->client_cursors && cursor_info(type,&capability)){
        if(out)*(SQLUINTEGER*)out=capability;
        if(length)*length=sizeof(capability);
        return finish_connected_query(d,SQL_SUCCESS,SQL_SUCCESS,NULL);
    }
    switch(type){
    case SQL_ODBC_VER:return info_string(d,wide,L"03.80.0000",out,cap,length);
    case SQL_DM_VER:return info_string(d,wide,L"03.80.0000.0001",out,cap,length);
    case SQL_DATA_SOURCE_NAME:return info_string(d,wide,d->data_source,out,cap,length);
    case SQL_DRIVER_HDBC:case SQL_DRIVER_HENV:case SQL_DRIVER_HLIB:case SQL_DRIVER_HSTMT:case SQL_DRIVER_HDESC:
        return info_handle(d,type,out,length);
    case SQL_DRIVER_AWARE_POOLING_SUPPORTED:
        if(out)*(SQLUINTEGER*)out=pooling_spi(d->binding,wide).connect?SQL_DRIVER_AWARE_POOLING_CAPABLE:SQL_DRIVER_AWARE_POOLING_NOT_CAPABLE;
        if(length)*length=sizeof(SQLUINTEGER);
        return finish_connected_query(d,SQL_SUCCESS,SQL_SUCCESS,NULL);
    }
    BOOL driver_wide=wide;
    __typeof__(&SQLGetInfo) get=(__typeof__(&SQLGetInfo))(uintptr_t)text_proc(d->binding->library,&driver_wide,"SQLGetInfo","SQLGetInfoA","SQLGetInfoW");
    if(d->client_cursors && type==SQL_GETDATA_EXTENSIONS){
        SQLUINTEGER flags=0;
        if(get && !SQL_SUCCEEDED(get(d->raw,type,&flags,sizeof(flags),NULL)))flags=0;
        if(out)*(SQLUINTEGER*)out=flags|SQL_GD_BLOCK|SQL_GD_ANY_COLUMN|SQL_GD_BOUND;
        if(length)*length=sizeof(flags);
        return finish_connected_query(d,SQL_SUCCESS,SQL_SUCCESS,NULL);
    }
    if(!get)return finish_connected_query(d,SQL_SUCCESS,SQL_ERROR,&no_function);
    /* ODBC 2.01 的外部聯結能力使用舊編號 65003。 */
    if(type==SQL_OJ_CAPABILITIES && !d->binding->modern)type=65003;
    else if(type==65003 && d->binding->modern)type=SQL_OJ_CAPABILITIES;
    if(!text || driver_wide==wide){
        rc=get(d->raw,type,out,cap,length);return finish_connected_query(d,rc,rc,NULL);
    }
    ResultText v;const DmError *error=result_text(d,wide,driver_wide,TRUE,out,cap,length,&v);
    if(error)return finish_connected_query(d,SQL_SUCCESS,SQL_ERROR,error);
    SQLRETURN driver_rc=get(d->raw,type,v.driver_target,v.driver_capacity,v.driver_length);
    rc=convert_result_output(d,driver_rc,&v,&error);
    release(d->output_text);d->output_text=NULL;
    return finish_connected_query(d,driver_rc,rc,error);
}
#define DM_INFO(suffix,wide) \
SQLRETURN SQL_API aj_SQLGetInfo##suffix(SQLHDBC id,SQLUSMALLINT type,SQLPOINTER out,SQLSMALLINT cap,SQLSMALLINT *length){ \
    return source_info(wide,id,type,out,cap,length); \
}
DM_INFO(,FALSE)
DM_INFO(A,FALSE)
DM_INFO(W,TRUE)
#undef DM_INFO
