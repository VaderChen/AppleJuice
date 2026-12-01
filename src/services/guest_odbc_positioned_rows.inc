static const DmError invalid_fetch={L"HY106",L"S1106",L"[AppleJuice][ODBC Driver Manager] Fetch type out of range"};
static const DmError row_range={L"HY107",L"S1107",L"[AppleJuice][ODBC Driver Manager] Row value out of range"};
static const DmError concurrency_range={L"HY108",L"S1108",L"[AppleJuice][ODBC Driver Manager] Concurrency option out of range"};
static const DmError invalid_position={L"HY109",L"S1109",L"[AppleJuice][ODBC Driver Manager] Invalid cursor position"};
static const DmError no_positioned_row={L"24000",L"24000",L"[AppleJuice][ODBC Driver Manager] Invalid cursor state"};
static const DmError changed_row_status={L"HY011",L"S1011",L"[AppleJuice][ODBC Driver Manager] Row status array changed after fetch"};
static BOOL fetch_direction(SQLUSMALLINT dir){
    return (dir>=SQL_FETCH_NEXT && dir<=SQL_FETCH_RELATIVE) || dir==SQL_FETCH_BOOKMARK;
}
SQLRETURN SQL_API aj_SQLExtendedFetch(SQLHSTMT id,SQLUSMALLINT dir,SQLLEN pos,SQLULEN *count,SQLUSMALLINT *status){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_extended_fetch,&s);if(rc!=SQL_SUCCESS)return rc;
    if(!fetch_direction(dir))return finish_statement(s,SQL_ERROR,&invalid_fetch,FALSE);
    if(!s->executed || s->fetch_mode==fetch_regular || s->fetch_mode==after_bulk)return finish_statement(s,SQL_ERROR,&sequence,FALSE);
    if(s->parent->client_cursors)return cursor_fetch(s,(SQLSMALLINT)dir,pos,count,status,TRUE);
    __typeof__(&SQLExtendedFetch) fn=DM_PROC(s->binding->library,"SQLExtendedFetch",__typeof__(&SQLExtendedFetch));
    if(!fn)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    return finish_statement(s,fn(s->raw,dir,pos,count,status),NULL,FALSE);
}
SQLRETURN SQL_API aj_SQLSetPos(SQLHSTMT id,SQLSETPOSIROW row,SQLUSMALLINT operation,SQLUSMALLINT lock){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_set_pos,&s);if(rc!=SQL_SUCCESS)return rc;
    if(operation>SQL_ADD || lock>SQL_LOCK_UNLOCK)return finish_statement(s,SQL_ERROR,&invalid_option,FALSE);
    if(!row && operation==SQL_POSITION)return finish_statement(s,SQL_ERROR,&invalid_position,FALSE);
    if(!s->executed || (s->fetch_mode==fetch_regular && s->legacy_single_fetch))return finish_statement(s,SQL_ERROR,&sequence,FALSE);
    if(s->fetch_mode==after_bulk)return finish_statement(s,SQL_ERROR,&invalid_position,FALSE);
    if(!s->has_fetched_rows)return finish_statement(s,SQL_ERROR,&no_positioned_row,FALSE);
    if(s->parent->client_cursors)return cursor_position(s,row,operation,lock);
    if(!s->binding->modern && s->fetch_mode==fetch_regular && s->row_status_changed)
        return finish_statement(s,SQL_ERROR,&changed_row_status,FALSE);
    __typeof__(&SQLSetPos) fn=DM_PROC(s->binding->library,"SQLSetPos",__typeof__(&SQLSetPos));
    return finish_statement(s,fn?fn(s->raw,row,operation,lock):SQL_ERROR,fn?NULL:&no_function,FALSE);
}
SQLRETURN SQL_API aj_SQLBulkOperations(SQLHSTMT id,SQLSMALLINT op){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_bulk,&s);if(rc!=SQL_SUCCESS)return rc;
    if(op<SQL_ADD || op>SQL_FETCH_BY_BOOKMARK)return finish_statement(s,SQL_ERROR,&invalid_option,FALSE);
    if(!s->executed || s->fetch_mode==fetch_extended)return finish_statement(s,SQL_ERROR,&sequence,FALSE);
    if(s->parent->client_cursors)return finish_statement(s,SQL_ERROR,&optional_feature,FALSE);
    if(s->binding->modern){
        __typeof__(&SQLBulkOperations) fn=DM_PROC(s->binding->library,"SQLBulkOperations",__typeof__(&SQLBulkOperations));
        return finish_statement(s,fn?fn(s->raw,op):SQL_ERROR,fn?NULL:&no_function,FALSE);
    }
    if(op!=SQL_ADD)return finish_statement(s,SQL_ERROR,&invalid_option,FALSE);
    if(s->fetch_mode==no_fetch || s->legacy_single_fetch)return finish_statement(s,SQL_ERROR,&sequence,FALSE);
    if(s->row_status_changed)return finish_statement(s,SQL_ERROR,&changed_row_status,FALSE);
    __typeof__(&SQLSetPos) pos=DM_PROC(s->binding->library,"SQLSetPos",__typeof__(&SQLSetPos));
    return finish_statement(s,pos?pos(s->raw,0,SQL_ADD,SQL_LOCK_NO_CHANGE):SQL_ERROR,pos?NULL:&no_function,FALSE);
}
typedef struct {SQLULEN type;SQLUSMALLINT info;} ScrollCursor;
static BOOL scroll_cursor(SQLLEN keyset,SQLUSMALLINT rows,ScrollCursor *out){
    if(!rows)return FALSE;
    switch(keyset){
    case SQL_SCROLL_FORWARD_ONLY:*out=(ScrollCursor){SQL_CURSOR_FORWARD_ONLY,SQL_FORWARD_ONLY_CURSOR_ATTRIBUTES2};return TRUE;
    case SQL_SCROLL_STATIC:*out=(ScrollCursor){SQL_CURSOR_STATIC,SQL_STATIC_CURSOR_ATTRIBUTES2};return TRUE;
    case SQL_SCROLL_DYNAMIC:*out=(ScrollCursor){SQL_CURSOR_DYNAMIC,SQL_DYNAMIC_CURSOR_ATTRIBUTES2};return TRUE;
    case SQL_SCROLL_KEYSET_DRIVEN:break;
    default:if(keyset<=(SQLLEN)rows)return FALSE;break;
    }
    *out=(ScrollCursor){SQL_CURSOR_KEYSET_DRIVEN,SQL_KEYSET_CURSOR_ATTRIBUTES2};return TRUE;
}
static SQLUINTEGER concurrency_flag(SQLUSMALLINT mode){
    switch(mode){
    case SQL_CONCUR_READ_ONLY:return SQL_CA2_READ_ONLY_CONCURRENCY;
    case SQL_CONCUR_LOCK:return SQL_CA2_LOCK_CONCURRENCY;
    case SQL_CONCUR_ROWVER:return SQL_CA2_OPT_ROWVER_CONCURRENCY;
    case SQL_CONCUR_VALUES:return SQL_CA2_OPT_VALUES_CONCURRENCY;
    default:return 0;
    }
}
SQLRETURN SQL_API aj_SQLSetScrollOptions(SQLHSTMT id,SQLUSMALLINT concurrency,SQLLEN keyset,SQLUSMALLINT rows){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_scroll_options,&s);if(rc!=SQL_SUCCESS)return rc;
    if(s->parent->client_cursors)return cursor_scroll_options(s,concurrency,keyset,rows);
    HMODULE lib=s->binding->library;
    __typeof__(&SQLSetScrollOptions) direct=DM_PROC(lib,"SQLSetScrollOptions",__typeof__(&SQLSetScrollOptions));
    if(direct)return finish_statement(s,direct(s->raw,concurrency,keyset,rows),NULL,FALSE);
    if(!s->binding->modern)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    ScrollCursor cursor;if(!scroll_cursor(keyset,rows,&cursor))return finish_statement(s,SQL_ERROR,&row_range,FALSE);
    SQLUINTEGER flag=concurrency_flag(concurrency);if(!flag)return finish_statement(s,SQL_ERROR,&concurrency_range,FALSE);
    BOOL wide=TRUE;
    __typeof__(&SQLGetInfo) get=(__typeof__(&SQLGetInfo))(uintptr_t)text_proc(lib,&wide,"SQLGetInfo","SQLGetInfoA","SQLGetInfoW");
    __typeof__(&SQLSetStmtAttr) set=(__typeof__(&SQLSetStmtAttr))(uintptr_t)text_proc(lib,&wide,"SQLSetStmtAttr","SQLSetStmtAttrA","SQLSetStmtAttrW");
    if(!get || !set)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    DriverDiagnostics diags={0};const DmError *error=NULL;SQLUINTEGER caps=0;
    rc=get(s->parent->raw,cursor.info,&caps,sizeof(caps),NULL);
    if(warning_or_error(rc))collect_driver_diagnostics(s->binding,SQL_HANDLE_DBC,s->parent->raw,NULL,&diags);
    BOOL warned=rc==SQL_SUCCESS_WITH_INFO;
    if(SQL_SUCCEEDED(rc) && !(caps&flag)){rc=SQL_ERROR;error=&optional_feature;}
    const SQLINTEGER attr[]={SQL_ATTR_CURSOR_TYPE,SQL_ATTR_CONCURRENCY,SQL_ATTR_KEYSET_SIZE,SQL_ROWSET_SIZE};
    const SQLULEN value[]={cursor.type,concurrency,(SQLULEN)keyset,rows};
    for(unsigned i=0;SQL_SUCCEEDED(rc) && i<4;++i){
        if(attr[i]==SQL_ATTR_KEYSET_SIZE && keyset<=0)continue;
        rc=set(s->raw,attr[i],(void*)(uintptr_t)value[i],0);
        if(warning_or_error(rc))collect_driver_diagnostics(s->binding,SQL_HANDLE_STMT,s->raw,s->parent->raw,&diags);
        if(rc==SQL_SUCCESS_WITH_INFO)warned=TRUE;
    }
    if(rc==SQL_ERROR && !error && !diags.count)error=&driver_error;
    if(rc==SQL_SUCCESS && warned)rc=SQL_SUCCESS_WITH_INFO;
    return finish_statement_records(s,rc,error,FALSE,&diags);
}
