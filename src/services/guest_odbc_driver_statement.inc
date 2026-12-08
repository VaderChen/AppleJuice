/* 敘述和驅動控制代碼成對建立。所有應用程式緩衝區均位於同一客體位址空間。 */
static const DmError invalid_option={L"HY092",L"S1092",L"[AppleJuice][ODBC Driver Manager] Invalid attribute or option identifier"};
static const DmError optional_feature={L"HYC00",L"S1C00",L"[AppleJuice][ODBC Driver Manager] Optional feature not implemented"};
static const DmError implicit_descriptor={L"HY017",L"S1017",L"[AppleJuice][ODBC Driver Manager] Invalid use of an automatically allocated descriptor"};
static SQLRETURN prepare_bound_parameters(DmHandle *,const DmError **);
static const DmError *return_bound_parameters(DmHandle *);
static void clear_parameter_stream(DmHandle *);
/* 持有 handles_lock。連線正在進入驅動時，不回收或改動其描述子對應。 */
static BOOL descriptor_in_use(DmHandle *h,const DmHandle *except){
    for(DmHandle *s=handles;s;s=s->next){
        if(s==except || s->type!=SQL_HANDLE_STMT || s->parent!=h->parent || (!s->busy && !s->canceling && !s->async_op && !s->need_data))continue;
        if(h->descriptor_owner==s)return TRUE;
        for(unsigned i=0;i<2;++i)if(s->statement_desc[i]==h)return TRUE;
    }
    return FALSE;
}
static void retire_implicit_descriptors(DmHandle *s){
    DmHandle **link=&handles;
    while(*link){
        DmHandle *h=*link;
        if(h->descriptor_owner!=s){link=&h->next;continue;}
        *link=h->next;--h->parent->children;dispose(h);
    }
}

static SQLRETURN free_driver_child(DriverBinding *b,SQLSMALLINT type,SQLHANDLE raw){
    if(b->modern)return DM_PROC(b->library,"SQLFreeHandle",FreeHandleFn)(type,raw);
    __typeof__(&SQLFreeStmt) free_stmt=DM_PROC(b->library,"SQLFreeStmt",__typeof__(&SQLFreeStmt));
    return free_stmt?free_stmt(raw,SQL_DROP):SQL_ERROR;
}
static SQLRETURN alloc_driver_child(SQLSMALLINT type,SQLHDBC id,SQLHANDLE *out){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *dbc=find_handle(SQL_HANDLE_DBC,id);
    if(!dbc){ReleaseSRWLockExclusive(&handles_lock);return SQL_INVALID_HANDLE;}
    if(out)*out=NULL;
    const DmError *error=dbc->busy || dbc->connecting || dbc->browse_open?&sequence:!dbc->connected?&not_connected:!out?&null_argument:NULL;
    if(error){recorded(dbc,SQL_ERROR,error,0);ReleaseSRWLockExclusive(&handles_lock);return SQL_ERROR;}
    ++dbc->active_calls;
    DriverBinding *b=dbc->binding;
    ReleaseSRWLockExclusive(&handles_lock);

    SQLHANDLE raw=NULL;
    SQLRETURN rc=SQL_ERROR;
    DriverDiagnostics diags={0};
    if(b->modern)rc=DM_PROC(b->library,"SQLAllocHandle",AllocHandleFn)(type,dbc->raw,&raw);
    else if(type==SQL_HANDLE_STMT){
        __typeof__(&SQLAllocStmt) alloc=DM_PROC(b->library,"SQLAllocStmt",__typeof__(&SQLAllocStmt));
        if(alloc && GetProcAddress(b->library,"SQLFreeStmt"))rc=alloc(dbc->raw,&raw);
        else error=&no_function;
    }else error=&optional_feature;
    if(SQL_SUCCEEDED(rc) && !raw){rc=SQL_ERROR;error=&driver_error;}
    if(!error && warning_or_error(rc))collect_driver_diagnostics(b,SQL_HANDLE_DBC,dbc->raw,NULL,&diags);
    if(!error && rc==SQL_ERROR && !diags.count)error=&driver_error;
    AcquireSRWLockExclusive(&handles_lock);
    if(SQL_SUCCEEDED(rc)){
        DmHandle *s=new_handle(type,dbc);
        if(s){s->raw=raw;s->binding=b;s->legacy_paramset=1;*out=s->id;dbc->used_statements=TRUE;}
        else{
            ReleaseSRWLockExclusive(&handles_lock);
            free_driver_child(b,type,raw);
            AcquireSRWLockExclusive(&handles_lock);rc=SQL_ERROR;error=&no_memory;
        }
    }
    recorded(dbc,rc,error,0);dbc->driver_diagnostics=diags;--dbc->active_calls;
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
SQLRETURN SQL_API aj_SQLAllocStmt(SQLHDBC id,SQLHSTMT *out){return alloc_driver_child(SQL_HANDLE_STMT,id,out);}
static SQLRETURN begin_statement(SQLHSTMT id,StatementOp op,DmHandle **out){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *s=find_handle(SQL_HANDLE_STMT,id);
    SQLRETURN rc=SQL_INVALID_HANDLE;
    if(s){
        BOOL desc_busy=FALSE;
        for(unsigned i=0;i<4;++i)if(s->statement_desc[i] && s->statement_desc[i]->busy)desc_busy=TRUE;
        DmHandle *apd=parameter_owner(s);
        if(apd!=s && !s->binding->unicode && descriptor_in_use(apd,s))desc_busy=TRUE;
        if(op==stmt_release && !desc_busy)
            for(DmHandle *h=handles;h;h=h->next)if(h->descriptor_owner==s && h->busy){desc_busy=TRUE;break;}
        const BOOL data_call=op==stmt_param_data || op==stmt_put_data || op==stmt_param_progress ||
                             (op==stmt_data && s->need_data==SQL_PARAM_DATA_AVAILABLE);
        /* 結果集與參數的描述在已配置（S1）狀態由管理員回報函式順序錯誤，不交給驅動。 */
        const BOOL needs_statement=op==stmt_columns || op==stmt_params || op==stmt_describe_col || op==stmt_describe ||
                                   op==stmt_col_attr || op==stmt_old_col_attr;
        if(s->busy || desc_busy || s->canceling || s->parent->busy || s->parent->connecting || (s->async_op && s->async_op!=op) ||
           (s->need_data && !data_call) || (needs_statement && !s->async_op && !s->executed && !s->prepared))
            rc=recorded(s,SQL_ERROR,&sequence,0);
        else{
            s->busy=TRUE;s->active_op=op;++s->parent->active_calls;*out=s;rc=SQL_SUCCESS;
        }
    }
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
static void clear_fetch_mode(DmHandle *s){
    s->fetch_mode=no_fetch;s->has_fetched_rows=FALSE;s->legacy_single_fetch=FALSE;s->row_status_changed=FALSE;
}
static void update_fetch_mode(DmHandle *s,SQLRETURN rc){
    StatementOp op=s->active_op;
    if(rc==SQL_NEED_DATA || rc==SQL_PARAM_DATA_AVAILABLE){
        if(op!=stmt_param_data && op!=stmt_put_data)s->data_op=op;
        return;
    }
    if(op==stmt_param_data && rc!=SQL_STILL_EXECUTING){op=s->data_op;s->data_op=stmt_idle;}
    /* SQLPrepare／SQLExecDirect 失敗回到已配置狀態；成功的 SQLPrepare 才留下可重複執行的準備狀態。 */
    if(rc==SQL_ERROR && (op==stmt_prepare || op==stmt_query))s->prepared=FALSE;
    if(!SQL_SUCCEEDED(rc) && rc!=SQL_NO_DATA)return;
    if(op==stmt_prepare)s->prepared=TRUE;
    else if(op==stmt_query || (op>=stmt_tables && op<=stmt_type_info))s->prepared=FALSE;
    if(op==stmt_fetch || op==stmt_scroll || op==stmt_extended_fetch){
        s->fetch_mode=op==stmt_extended_fetch?fetch_extended:fetch_regular;
        s->has_fetched_rows=SQL_SUCCEEDED(rc);s->row_status_changed=FALSE;
    }else if(op==stmt_bulk){
        s->fetch_mode=after_bulk;
        s->has_fetched_rows=FALSE;
    }else if(op==stmt_query || op==stmt_execute || op==stmt_prepare || op==stmt_more || op==stmt_close ||
             (op>=stmt_tables && op<=stmt_type_info)){
        clear_fetch_mode(s);
        s->executed=op!=stmt_prepare && op!=stmt_close && (op!=stmt_more || rc!=SQL_NO_DATA);
    }
}
static SQLRETURN finish_statement_records(DmHandle *s,SQLRETURN rc,const DmError *error,BOOL drop,DriverDiagnostics *diags){
    StatementOp op=s->active_op==stmt_param_data?s->data_op:s->active_op;
    if(s->cursor)finish_cursor_query(s,op,rc);
    if(s->cursor && !drop && (SQL_SUCCEEDED(rc) || rc==SQL_NO_DATA) &&
       (op==stmt_query || op==stmt_execute || op==stmt_prepare || op==stmt_more || op==stmt_close ||
        (op>=stmt_tables && op<=stmt_type_info))){close_cursor_reader(s);reset_cursor_rows(s);}
    AcquireSRWLockExclusive(&handles_lock);
    --s->parent->active_calls;
    if(drop){retire_implicit_descriptors(s);unlink_handle(s);}
    else{
        update_fetch_mode(s,rc);
        s->async_op=rc==SQL_STILL_EXECUTING?s->active_op:stmt_idle;
        if(rc==SQL_NEED_DATA || rc==SQL_PARAM_DATA_AVAILABLE)s->need_data=rc;
        else if(rc!=SQL_STILL_EXECUTING && (s->active_op==stmt_param_data ||
                (s->active_op==stmt_put_data && rc==SQL_ERROR)))s->need_data=0;
        if(!s->async_op && !s->need_data)clear_statement_text(s);
        s->busy=FALSE;s->active_op=stmt_idle;recorded(s,rc,error,0);s->driver_diagnostics=*diags;
    }
    ReleaseSRWLockExclusive(&handles_lock);
    if(drop)dispose(s);
    return rc;
}
static SQLRETURN finish_driver_statement(DmHandle *s,SQLRETURN driver_rc,SQLRETURN rc,const DmError *error,BOOL drop){
    DriverDiagnostics diags={0};
    if(!drop && warning_or_error(driver_rc)){
        collect_driver_diagnostics(s->binding,SQL_HANDLE_STMT,s->raw,s->parent->raw,&diags);
        if(!error && rc==SQL_ERROR && !diags.count)error=&driver_error;
    }
    if(!drop && parameter_owner(s)->wide_params && (SQL_SUCCEEDED(rc) || rc==SQL_NO_DATA) &&
       (s->active_op==stmt_execute || s->active_op==stmt_query || s->active_op==stmt_more ||
        (s->active_op==stmt_param_data && (s->data_op==stmt_execute || s->data_op==stmt_query || s->data_op==stmt_more)))){
        const DmError *conversion=return_bound_parameters(s);
        if(conversion){error=conversion;rc=conversion==&truncated?SQL_SUCCESS_WITH_INFO:SQL_ERROR;}
    }
    return finish_statement_records(s,rc,error,drop,&diags);
}
static SQLRETURN finish_statement(DmHandle *s,SQLRETURN rc,const DmError *error,BOOL drop){
    return finish_driver_statement(s,error?SQL_SUCCESS:rc,rc,error,drop);
}
SQLRETURN SQL_API aj_SQLFreeStmt(SQLHSTMT id,SQLUSMALLINT option){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_release,&s);
    if(rc!=SQL_SUCCESS)return rc;
    if(option==SQL_DROP){
        close_cursor_reader(s);
        rc=free_driver_child(s->binding,SQL_HANDLE_STMT,s->raw);
        return finish_statement(s,rc,NULL,SQL_SUCCEEDED(rc));
    }
    if(option!=SQL_UNBIND && option!=SQL_RESET_PARAMS && option!=SQL_CLOSE)
        return finish_statement(s,SQL_ERROR,&invalid_option,FALSE);
    if(option==SQL_UNBIND && cursor_unbind_live(s))return finish_statement(s,SQL_SUCCESS,NULL,FALSE);
    __typeof__(&SQLFreeStmt) fn=DM_PROC(s->binding->library,"SQLFreeStmt",__typeof__(&SQLFreeStmt));
    rc=option==SQL_CLOSE && cursor_closed_underlying(s)?SQL_SUCCESS:fn?fn(s->raw,option):SQL_ERROR;
    if(option==SQL_RESET_PARAMS && SQL_SUCCEEDED(rc)){clear_parameter_stream(s);clear_parameters(parameter_owner(s));}
    if(option==SQL_CLOSE && SQL_SUCCEEDED(rc)){close_cursor_reader(s);reset_cursor_rows(s);clear_fetch_mode(s);s->executed=FALSE;}
    if(option==SQL_UNBIND && SQL_SUCCEEDED(rc))unbind_cursor(s);
    return finish_statement(s,rc,fn?NULL:&no_function,FALSE);
}
SQLRETURN SQL_API aj_SQLCancel(SQLHSTMT id){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *s=find_handle(SQL_HANDLE_STMT,id);
    if(!s){ReleaseSRWLockExclusive(&handles_lock);return SQL_INVALID_HANDLE;}
    if(s->canceling || s->parent->busy || s->parent->connecting || (s->busy && (s->active_op==stmt_release || s->active_op==stmt_idle))){
        recorded(s,SQL_ERROR,&sequence,0);ReleaseSRWLockExclusive(&handles_lock);return SQL_ERROR;
    }
    BOOL concurrent=s->busy;
    s->canceling=TRUE;++s->parent->active_calls;
    ReleaseSRWLockExclusive(&handles_lock);
    OneHandleFn cancel=DM_PROC(s->binding->library,"SQLCancel",OneHandleFn);
    SQLRETURN rc=cancel?cancel(s->raw):SQL_ERROR;
    DriverDiagnostics diags={0};
    const DmError *error=cancel?NULL:&no_function;
    if(!concurrent && cancel && warning_or_error(rc)){
        collect_driver_diagnostics(s->binding,SQL_HANDLE_STMT,s->raw,s->parent->raw,&diags);
        if(rc==SQL_ERROR && !diags.count)error=&driver_error;
    }
    AcquireSRWLockExclusive(&handles_lock);
    if(!concurrent){
        if(SQL_SUCCEEDED(rc) && s->need_data && !s->async_op){
            s->need_data=0;s->data_op=stmt_idle;clear_statement_text(s);clear_parameter_stream(s);
        }
        recorded(s,rc,error,0);s->driver_diagnostics=diags;
    }
    s->canceling=FALSE;--s->parent->active_calls;
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
static FARPROC text_proc(HMODULE lib,BOOL *wide,const char *bare,const char *ansi,const char *unicode){
    FARPROC a=GetProcAddress(lib,bare);
    if(!a)a=GetProcAddress(lib,ansi);
    FARPROC w=GetProcAddress(lib,unicode);
    if(!(*wide?w:a))*wide=!*wide;
    return *wide?w:a;
}
/* 同步同字寬直接借用呼叫端；跨字寬時把所有轉換緩衝區保留至最後一次非同步輪詢。 */
static const DmError *statement_inputs(DmHandle *s,BOOL app_wide,BOOL driver_wide,unsigned count,
                                       const void *const *inputs,const SQLINTEGER *lengths,SQLINTEGER limit,DriverText **args){
    if(s->pending_text){*args=s->pending_text;return NULL;}
    if(app_wide!=driver_wide){
        s->pending_text=allocate(count*sizeof(DriverText));
        if(!s->pending_text)return &no_memory;
        s->pending_count=count;*args=s->pending_text;
    }
    for(unsigned i=0;i<count;++i){
        const DmError *error=convert_driver_text(app_wide,driver_wide,inputs[i],lengths[i],limit,&(*args)[i]);
        if(error)return error;
    }
    return NULL;
}
static SQLRETURN statement_text(SQLHSTMT id,BOOL wide,StatementOp op,const void *sql,SQLINTEGER length){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,op,&s);
    if(rc!=SQL_SUCCESS)return rc;
    if(!sql)return finish_statement(s,SQL_ERROR,&null_argument,FALSE);
    if(op==stmt_query && !s->binding->modern && s->legacy_paramset==1){
        s->legacy_param_count=1;if(s->params_processed)*s->params_processed=1;
    }
    BOOL driver_wide=wide;
    HMODULE lib=s->binding->library;
    typedef SQLRETURN (SQL_API *TextFn)(SQLHSTMT,void*,SQLINTEGER);
    TextFn fn=(TextFn)(uintptr_t)(op==stmt_prepare?text_proc(lib,&driver_wide,"SQLPrepare","SQLPrepareA","SQLPrepareW"):
                                                  text_proc(lib,&driver_wide,"SQLExecDirect","SQLExecDirectA","SQLExecDirectW"));
    if(!fn)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    DriverText local,*args=&local;
    const DmError *error=statement_inputs(s,wide,driver_wide,1,&sql,&length,INT32_MAX,&args);
    if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    if(op==stmt_query && parameter_owner(s)->wide_params && !s->async_op){
        rc=prepare_bound_parameters(s,&error);if(!SQL_SUCCEEDED(rc))return finish_statement(s,rc,error,FALSE);
    }
    if(s->parent->client_cursors && !s->async_op){
        error=remember_cursor_query(s,driver_wide,args);
        if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    }
    return finish_statement(s,fn(s->raw,args->data,args->length),NULL,FALSE);
}
#define DM_SQL_TEXT(suffix,wide,character) \
SQLRETURN SQL_API aj_SQLPrepare##suffix(SQLHSTMT s,character *sql,SQLINTEGER n){return statement_text(s,wide,stmt_prepare,sql,n);} \
SQLRETURN SQL_API aj_SQLExecDirect##suffix(SQLHSTMT s,character *sql,SQLINTEGER n){return statement_text(s,wide,stmt_query,sql,n);}
DM_SQL_TEXT(,FALSE,SQLCHAR)
DM_SQL_TEXT(A,FALSE,SQLCHAR)
DM_SQL_TEXT(W,TRUE,SQLWCHAR)
#undef DM_SQL_TEXT

#define DM_STATEMENT(name,op,parameters,arguments) \
SQLRETURN SQL_API aj_##name parameters { \
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,op,&s); \
    if(rc!=SQL_SUCCESS)return rc; \
    if(op==stmt_execute && !s->binding->modern && s->legacy_paramset==1){ \
        s->legacy_param_count=1;if(s->params_processed)*s->params_processed=1; \
    } \
    __typeof__(&name) fn=DM_PROC(s->binding->library,#name,__typeof__(&name)); \
    return finish_statement(s,fn?fn arguments:SQL_ERROR,fn?NULL:&no_function,FALSE); \
}
DM_STATEMENT(SQLMoreResults,stmt_more,(SQLHSTMT id),(s->raw))
DM_STATEMENT(SQLNumParams,stmt_params,(SQLHSTMT id,SQLSMALLINT *count),(s->raw,count))
DM_STATEMENT(SQLNumResultCols,stmt_columns,(SQLHSTMT id,SQLSMALLINT *count),(s->raw,count))
#undef DM_STATEMENT
SQLRETURN SQL_API aj_SQLRowCount(SQLHSTMT id,SQLLEN *count){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_row_count,&s);if(rc!=SQL_SUCCESS)return rc;
    if(s->parent->client_cursors && cursor_row_count(s,count,&rc))return rc;
    __typeof__(&SQLRowCount) fn=DM_PROC(s->binding->library,"SQLRowCount",__typeof__(&SQLRowCount));
    return finish_statement(s,fn?fn(s->raw,count):SQL_ERROR,fn?NULL:&no_function,FALSE);
}
SQLRETURN SQL_API aj_SQLBindCol(SQLHSTMT id,SQLUSMALLINT col,SQLSMALLINT type,SQLPOINTER out,SQLLEN cap,SQLLEN *length){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_bind,&s);if(rc!=SQL_SUCCESS)return rc;
    if(s->parent->client_cursors)return cursor_bind(s,col,type,out,cap,length);
    __typeof__(&SQLBindCol) fn=DM_PROC(s->binding->library,"SQLBindCol",__typeof__(&SQLBindCol));
    return finish_statement(s,fn?fn(s->raw,col,type,out,cap,length):SQL_ERROR,fn?NULL:&no_function,FALSE);
}
SQLRETURN SQL_API aj_SQLGetData(SQLHSTMT id,SQLUSMALLINT col,SQLSMALLINT type,SQLPOINTER out,SQLLEN cap,SQLLEN *length){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_data,&s);if(rc!=SQL_SUCCESS)return rc;
    if(s->parent->client_cursors && !s->need_data)return cursor_data(s,col,type,out,cap,length);
    __typeof__(&SQLGetData) fn=DM_PROC(s->binding->library,"SQLGetData",__typeof__(&SQLGetData));
    return finish_statement(s,fn?fn(s->raw,col,type,out,cap,length):SQL_ERROR,fn?NULL:&no_function,FALSE);
}
static SQLSMALLINT app_sql_type(DmHandle *s,SQLSMALLINT type){
    const SQLSMALLINT delta=SQL_TYPE_DATE-SQL_DATE;
    if(s->version==SQL_OV_ODBC2 && type>=SQL_TYPE_DATE && type<=SQL_TYPE_TIMESTAMP)return type-delta;
    if(s->version!=SQL_OV_ODBC2 && !s->binding->modern && type>=SQL_DATE && type<=SQL_TIMESTAMP)return type+delta;
    return type;
}
SQLRETURN SQL_API aj_SQLDescribeParam(SQLHSTMT id,SQLUSMALLINT index,SQLSMALLINT *type,SQLULEN *size,SQLSMALLINT *scale,SQLSMALLINT *nullable){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_describe,&s);
    if(rc!=SQL_SUCCESS)return rc;
    __typeof__(&SQLDescribeParam) describe=DM_PROC(s->binding->library,"SQLDescribeParam",__typeof__(&SQLDescribeParam));
    if(!describe)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    rc=describe(s->raw,index,type,size,scale,nullable);
    if(type && SQL_SUCCEEDED(rc))*type=app_sql_type(s,*type);
    return finish_statement(s,rc,NULL,FALSE);
}

SQLRETURN SQL_API aj_SQLCloseCursor(SQLHSTMT id){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_close,&s);
    if(rc!=SQL_SUCCESS)return rc;
    if(cursor_closed_underlying(s))return finish_statement(s,SQL_SUCCESS,NULL,FALSE);
    HMODULE lib=s->binding->library;
    OneHandleFn close=DM_PROC(lib,"SQLCloseCursor",OneHandleFn);
    if(close)return finish_statement(s,close(s->raw),NULL,FALSE);
    __typeof__(&SQLFreeStmt) free_stmt=DM_PROC(lib,"SQLFreeStmt",__typeof__(&SQLFreeStmt));
    if(!s->binding->modern && free_stmt)return finish_statement(s,free_stmt(s->raw,SQL_CLOSE),NULL,FALSE);
    return finish_statement(s,SQL_ERROR,&no_function,FALSE);
}
static SQLRETURN fetch_rows(SQLHSTMT id,BOOL scroll,SQLSMALLINT orientation,SQLLEN offset){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,scroll?stmt_scroll:stmt_fetch,&s);
    if(rc!=SQL_SUCCESS)return rc;
    if(s->fetch_mode==fetch_extended)return finish_statement(s,SQL_ERROR,&sequence,FALSE);
    if(s->parent->client_cursors)return cursor_fetch(s,orientation,offset,NULL,NULL,FALSE);
    HMODULE lib=s->binding->library;
    if(scroll && s->binding->modern){
        __typeof__(&SQLFetchScroll) fn=DM_PROC(lib,"SQLFetchScroll",__typeof__(&SQLFetchScroll));
        return finish_statement(s,fn?fn(s->raw,orientation,offset):SQL_ERROR,fn?NULL:&no_function,FALSE);
    }
    if(!s->binding->modern && (scroll || s->version!=SQL_OV_ODBC2)){
        __typeof__(&SQLExtendedFetch) fn=DM_PROC(lib,"SQLExtendedFetch",__typeof__(&SQLExtendedFetch));
        if(fn){
            BOOL bookmark=orientation==SQL_FETCH_BOOKMARK;
            static const DmError missing_bookmark={L"HY111",L"S1111",L"[AppleJuice][ODBC Driver Manager] Invalid bookmark value"};
            static const DmError bookmark_offset={L"01S10",L"01S10",L"[AppleJuice][ODBC Driver Manager] Bookmark offset ignored"};
            if(bookmark && !s->fetch_bookmark)return finish_statement(s,SQL_ERROR,&missing_bookmark,FALSE);
            SQLULEN *count=s->rows_fetched?s->rows_fetched:&s->legacy_row_count;
            rc=fn(s->raw,(SQLUSMALLINT)orientation,bookmark?(SQLLEN)*(SQLUINTEGER*)s->fetch_bookmark:offset,count,s->row_status);
            if(SQL_SUCCEEDED(rc) || rc==SQL_NO_DATA)s->legacy_single_fetch=FALSE;
            if(bookmark && offset && SQL_SUCCEEDED(rc))return finish_driver_statement(s,rc,SQL_SUCCESS_WITH_INFO,&bookmark_offset,FALSE);
            return finish_statement(s,rc,NULL,FALSE);
        }
    }
    OneHandleFn fetch=orientation==SQL_FETCH_NEXT?DM_PROC(lib,"SQLFetch",OneHandleFn):NULL;
    if(!fetch)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    rc=fetch(s->raw);
    if(!s->binding->modern && rc!=SQL_STILL_EXECUTING){
        if(SQL_SUCCEEDED(rc) || rc==SQL_NO_DATA)s->legacy_single_fetch=TRUE;
        s->legacy_row_count=SQL_SUCCEEDED(rc)?1:0;
        if(s->rows_fetched)*s->rows_fetched=s->legacy_row_count;
        if(s->row_status)*s->row_status=rc==SQL_SUCCESS?SQL_ROW_SUCCESS:rc==SQL_SUCCESS_WITH_INFO?SQL_ROW_SUCCESS_WITH_INFO:
                                          rc==SQL_NO_DATA?SQL_ROW_NOROW:SQL_ROW_ERROR;
    }
    return finish_statement(s,rc,NULL,FALSE);
}
SQLRETURN SQL_API aj_SQLFetch(SQLHSTMT id){return fetch_rows(id,FALSE,SQL_FETCH_NEXT,0);}
SQLRETURN SQL_API aj_SQLFetchScroll(SQLHSTMT id,SQLSMALLINT orientation,SQLLEN offset){return fetch_rows(id,TRUE,orientation,offset);}

static SQLRETURN driver_diag_field(BOOL wide,DmHandle *s,SQLSMALLINT rec,SQLSMALLINT field,
                                   void *out,SQLSMALLINT bytes,SQLSMALLINT *length){
    HMODULE lib=s->binding->library;
    BOOL native_wide=wide;
    __typeof__(&SQLGetDiagField) fn=(__typeof__(&SQLGetDiagField))(uintptr_t)text_proc(lib,&native_wide,
                                               "SQLGetDiagField","SQLGetDiagFieldA","SQLGetDiagFieldW");
    if(!fn){
        if(field==SQL_DIAG_ROW_COUNT || field==SQL_DIAG_CURSOR_ROW_COUNT || field==SQL_DIAG_DYNAMIC_FUNCTION ||
           field==SQL_DIAG_DYNAMIC_FUNCTION_CODE || field==SQL_DIAG_COLUMN_NUMBER || field==SQL_DIAG_ROW_NUMBER)
            return SQL_ERROR;
        AcquireSRWLockShared(&handles_lock);
        SQLRETURN rc=diag_field(wide,s,rec,field,out,bytes,length);
        ReleaseSRWLockShared(&handles_lock);return rc;
    }
    BOOL text=field==SQL_DIAG_DYNAMIC_FUNCTION || field==SQL_DIAG_CONNECTION_NAME || field==SQL_DIAG_SERVER_NAME ||
              field==SQL_DIAG_CLASS_ORIGIN || field==SQL_DIAG_SUBCLASS_ORIGIN;
    if(!text || native_wide==wide)return fn(SQL_HANDLE_STMT,s->raw,rec,field,out,bytes,length);
    if(bytes<0)return SQL_ERROR;
    /* SQLGetDiagFieldW 使用位元組，SQLGetDiagRecW 的訊息長度才以字元計。 */
    const SQLSMALLINT capacity=native_wide?INT16_MAX-1:INT16_MAX;
    void *buffer=allocate((SIZE_T)capacity+sizeof(WCHAR));
    if(!buffer)return SQL_ERROR;
    SQLSMALLINT used=0;
    SQLRETURN rc=fn(SQL_HANDLE_STMT,s->raw,rec,field,buffer,capacity,&used);
    if(SQL_SUCCEEDED(rc)){
        DriverText utf16={0};
        if(convert_driver_text(native_wide,TRUE,buffer,SQL_NTS,INT32_MAX,&utf16))rc=SQL_ERROR;
        else{
            const DWORD width=wide?sizeof(WCHAR):1u;
            const DWORD size=copy_text(wide,out,(DWORD)bytes/width,utf16.data)*width;
            if(length)*length=(SQLSMALLINT)(size>INT16_MAX?INT16_MAX:size);
            if(out && size+width>(DWORD)bytes)rc=SQL_SUCCESS_WITH_INFO;
        }
        free_text(&utf16);
    }
    release(buffer);return rc;
}
static SQLRETURN manager_diag_field(BOOL wide,SQLSMALLINT type,SQLHANDLE id,SQLSMALLINT rec,SQLSMALLINT field,
                                    SQLPOINTER out,SQLSMALLINT bytes,SQLSMALLINT *length){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *s=find_handle(type,id);
    if(s && type==SQL_HANDLE_STMT && (field==SQL_DIAG_ROW_NUMBER || field==SQL_DIAG_COLUMN_NUMBER)){
        int index=rec-1-(s->diagnostic!=NULL);
        if(index>=0 && index<s->driver_diagnostics.count && s->driver_diagnostics.rows[index].row>0){
            const DriverRecord *r=&s->driver_diagnostics.rows[index];
            if(out){if(field==SQL_DIAG_ROW_NUMBER)*(SQLLEN*)out=r->row;else *(SQLINTEGER*)out=r->column;}
            ReleaseSRWLockExclusive(&handles_lock);return SQL_SUCCESS;
        }
    }
    BOOL header=field==SQL_DIAG_ROW_COUNT || field==SQL_DIAG_CURSOR_ROW_COUNT ||
                field==SQL_DIAG_DYNAMIC_FUNCTION_CODE || field==SQL_DIAG_DYNAMIC_FUNCTION;
    BOOL extra=field==SQL_DIAG_ROW_NUMBER || field==SQL_DIAG_COLUMN_NUMBER || field==SQL_DIAG_CONNECTION_NAME ||
               field==SQL_DIAG_SERVER_NAME || field==SQL_DIAG_CLASS_ORIGIN || field==SQL_DIAG_SUBCLASS_ORIGIN;
    DiagnosticView record;
    if(!s || type!=SQL_HANDLE_STMT || (!header && !(extra && !s->diagnostic && diagnostic_view(s,rec,&record)))){
        SQLRETURN rc=diag_field(wide,s,rec,field,out,bytes,length);
        ReleaseSRWLockExclusive(&handles_lock);return rc;
    }
    if(s->busy || s->canceling || s->parent->busy){
        ReleaseSRWLockExclusive(&handles_lock);return SQL_ERROR;
    }
    /* 驅動回呼時固定敘述與連線生命週期，診斷查詢不更動上一筆回傳碼或記錄。 */
    s->busy=TRUE;++s->parent->active_calls;
    ReleaseSRWLockExclusive(&handles_lock);
    SQLRETURN rc=driver_diag_field(wide,s,rec,field,out,bytes,length);
    AcquireSRWLockExclusive(&handles_lock);s->busy=FALSE;--s->parent->active_calls;
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
